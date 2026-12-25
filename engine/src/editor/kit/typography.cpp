#include "editor/kit/typography.h"

#include "editor/kit/text/baked_characters.h"
#include "editor/kit/text/font_loader.h"
#include "editor/kit/text/ligature_atlas.h"

#include "conjure/editor/log_category.h"

#include "conjure/core/log.h"
#include "conjure/core/string_utils.h"
#include "conjure/text/opentype_font.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <format>
#include <optional>
#include <utility>

namespace conjure::editor::kit {

    namespace {
        // The glyph ranges of every role (text/baked_characters.h); ImGui keeps the pointer until the atlas builds.
        constexpr ImWchar ROLE_GLYPH_RANGES[] = {0x0020, 0x00FF, 0x2026, 0x2026, 0x2192, 0x2192, 0};

        // The chrome font bakes its space alone: its spacer glyphs are added once the atlas is built.
        constexpr ImWchar CHROME_GLYPH_RANGES[] = {0x0020, 0x0020, 0};

        static_assert(
          CHROME_BLANK <= 0xFFFF && CHROME_SPACER_COUNT <= 8,
          "the chrome glyphs fit ImGui's 16-bit characters and the spacers' widths fit a byte's bits"
        );

        static_assert(
          text::BAKED_CHARACTERS.size() == 3 && text::BAKED_CHARACTERS[0].first == 0x0020 &&
            text::BAKED_CHARACTERS[0].last == 0x00FF && text::BAKED_CHARACTERS[1].first == 0x2026 &&
            text::BAKED_CHARACTERS[2].first == 0x2192,
          "ROLE_GLYPH_RANGES bakes BAKED_CHARACTERS"
        );

        // The serial of the last rebuild in this process: each one stamps its atlas with a new value.
        u64 sAtlasStamps = 0;

        [[nodiscard]] void *atlas_stamp(u64 serial) noexcept {
            return reinterpret_cast<void *>(static_cast<std::uintptr_t>(serial));
        }

        // The ellipsis a clipped text ends in, and the three dots that stand in for a font without it.
        constexpr std::string_view ELLIPSIS_TEXT = "\xE2\x80\xA6";
        constexpr std::string_view THREE_DOTS = "...";

        // U+FFFD, which ImGui draws as its fallback glyph: the roles bake no glyph for it.
        constexpr std::string_view REPLACEMENT_TEXT = "\xEF\xBF\xBD";

        // The lead bytes of every UTF-8 character from U+E000 to U+FFFF, the private codepoints among them.
        constexpr std::string_view PRIVATE_USE_LEAD_BYTES = "\xEE\xEF";

        [[nodiscard]] f32 positive_or_one(f32 value) noexcept {
            return std::isfinite(value) && value > 0.0f ? value : 1.0f;
        }

        /// <summary>
        /// The next raster density the roles give way to for the GPU's texture limit: a whole step at a time down to
        /// 1, then half as fine down to MIN_RASTERIZER_DENSITY; 0 past it.
        /// </summary>
        [[nodiscard]] f32 coarser_density(f32 density) noexcept {
            if (density > 1.0f) {
                return std::max(1.0f, std::ceil(density) - 1.0f);
            }
            const f32 half = density * 0.5f;
            return half >= MIN_RASTERIZER_DENSITY ? half : 0.0f;
        }

        /// <summary>
        /// The font texture an attempt at the atlas needs: the one ImGui allocates, or, when its rows do not fit the
        /// tallest texture ImGui packs into (not 'whole'), more than that.
        /// </summary>
        struct texture_need {
            i32 width = 0;
            i32 height = 0;
            bool whole = true;

            [[nodiscard]] bool within(u32 limit) const noexcept {
                return whole && width >= 0 && height >= 0 && static_cast<u32>(width) <= limit &&
                  static_cast<u32>(height) <= limit;
            }

            [[nodiscard]] std::string describe() const {
                if (!whole) {
                    return std::format("more than {} x {}", width, text::ATLAS_MAX_HEIGHT);
                }
                return std::format("{} x {}", width, height);
            }
        };

        /// <summary>
        /// Calls 'visit' with each character of 'text' as ImGui decodes it (so the characters are the ones it draws)
        /// and its bytes.
        /// </summary>
        template <typename VisitFunction>
        void for_each_character(std::string_view text, const VisitFunction &visit) {
            const char *cursor = text.data();
            const char *end = text.data() + text.size();
            while (cursor < end) {
                unsigned int character = 0;
                const int decoded = ImTextCharFromUtf8(&character, cursor, end);
                if (decoded <= 0) {
                    return;
                }
                const usize length = std::min(static_cast<usize>(decoded), static_cast<usize>(end - cursor));
                visit(static_cast<char32_t>(character), std::string_view(cursor, length));
                cursor += length;
            }
        }

        /// <summary>
        /// True when 'text' holds a private-use character an alternate is baked under.
        /// </summary>
        [[nodiscard]] bool holds_masked(const text::code_ligatures &ligatures, std::string_view text) {
            if (text.find_first_of(PRIVATE_USE_LEAD_BYTES) == std::string_view::npos) {
                return false;
            }
            bool found = false;
            for_each_character(text, [&](char32_t character, std::string_view) {
                found = found || ligatures.masked(character);
            });
            return found;
        }

        /// <summary>
        /// Writes 'text' with every private-use character an alternate is baked under replaced by U+FFFD to 'out';
        /// true when it replaced any. The characters are the ones ImGui decodes, in text that is not valid UTF-8 too,
        /// and every other character still decodes as before: U+FFFD takes the three bytes of the private-use
        /// character it replaces, and all six are non-zero (ImGui counts the non-zero bytes it loads past a damaged
        /// character to decide how many that character takes).
        /// </summary>
        [[nodiscard]] bool mask_alternates(
          const text::code_ligatures &ligatures,
          std::string_view text,
          std::string &out
        ) {
            out.clear();
            if (text.find_first_of(PRIVATE_USE_LEAD_BYTES) == std::string_view::npos) {
                return false;
            }
            bool replaced = false;
            out.reserve(text.size());
            for_each_character(text, [&](char32_t character, std::string_view bytes) {
                const bool masked = ligatures.masked(character);
                replaced = replaced || masked;
                out += masked ? REPLACEMENT_TEXT : bytes;
            });
            // A run the text draws as it is holds no cells (text::shaped_run).
            if (!replaced) {
                out.clear();
            }
            return replaced;
        }

        [[nodiscard]] std::string_view font_weight_name(u16 weight) noexcept {
            return text::weight_name(static_cast<text::font_weight>(weight));
        }

        [[nodiscard]] text::font_weight weight_of(u16 weight) noexcept {
            if (weight == static_cast<u16>(text::font_weight::MEDIUM)) {
                return text::font_weight::MEDIUM;
            }
            if (weight == static_cast<u16>(text::font_weight::SEMI_BOLD)) {
                return text::font_weight::SEMI_BOLD;
            }
            return text::font_weight::REGULAR;
        }

        void name_font(ImFontConfig &config, std::string_view name) {
            const usize length = std::min(name.size(), sizeof(config.Name) - 1);
            std::copy_n(name.data(), length, config.Name);
            config.Name[length] = '\0';
        }

        /// <summary>
        /// How add_file_font treats the size: ImGui 1.91.9b truncates a font's size to whole pixels when it adds it.
        /// </summary>
        enum class font_size_kind : u8 {
            WHOLE_PIXELS = 0,   // as ImGui leaves it (the editor's own UI and code fonts, as before the kit)
            EXACT               // written back before the atlas builds (the roles: their em is exact)
        };

        /// <summary>
        /// Adds a checked file to the atlas at 'size' (ImGui's size) with a config and a name; ImGui copies the bytes.
        /// </summary>
        [[nodiscard]] ImFont *add_file_font(
          ImFontAtlas &atlas,
          const text::font_file &file,
          f32 size,
          std::string_view name,
          ImFontConfig config,
          font_size_kind kind
        ) {
            config.FontDataOwnedByAtlas = false;
            name_font(config, name);
            // The data is only read: ImGui's signature takes a non-const pointer and copies it into the atlas.
            void *bytes = const_cast<std::byte *>(file.data.data());
            ImFont *font = atlas.AddFontFromMemoryTTF(bytes, static_cast<int>(file.data.size()), size, &config);
            if (font != nullptr && kind == font_size_kind::EXACT && !atlas.Sources.empty()) {
                atlas.Sources.back().SizePixels = size;
            }
            return font;
        }

        /// <summary>
        /// ImGui's built-in font (ProggyClean) at a size, set up as AddFontDefault() sets it up for 13 px.
        /// </summary>
        [[nodiscard]] ImFont *add_builtin_font(ImFontAtlas &atlas, f32 size, f32 density) {
            ImFontConfig config = {};
            config.OversampleH = 1;
            config.OversampleV = 1;
            config.PixelSnapH = true;
            config.SizePixels = std::max(size, 1.0f);
            config.RasterizerDensity = density;
            return atlas.AddFontDefault(&config);
        }

        /// <summary>
        /// Adds the dock chrome's font: the UI face (ImGui's built-in font without a file) at 'size' exactly, baked
        /// with its space glyph alone. Nothing of it reaches the screen; its spacer glyphs come after Build()
        /// (ensure_chrome_glyphs).
        /// </summary>
        ImFont *add_chrome_font(ImFontAtlas &atlas, const text::font_file *file, f32 size) {
            ImFontConfig config = {};
            config.GlyphRanges = CHROME_GLYPH_RANGES;
            config.OversampleH = 1;
            config.OversampleV = 1;
            config.PixelSnapH = true;
            const f32 pixels = std::max(size, 1.0f);
            if (file != nullptr) {
                return add_file_font(atlas, *file, pixels, CHROME_FONT_TAG, config, font_size_kind::EXACT);
            }
            config.SizePixels = pixels;
            name_font(config, CHROME_FONT_TAG);
            ImFont *font = atlas.AddFontDefault(&config);
            // ImGui truncates the size to whole pixels when it adds a font; the chrome's is exact, as the roles' are.
            if (font != nullptr && !atlas.Sources.empty()) {
                atlas.Sources.back().SizePixels = pixels;
            }
            return font;
        }

        /// <summary>
        /// A face's files: Regular and the weights its roles use, each nullopt when the face has none.
        /// </summary>
        struct face_files {
            const text::font_file *regular = nullptr;
            std::optional<text::font_file> medium = std::nullopt;
            std::optional<text::font_file> semiBold = std::nullopt;

            [[nodiscard]] const text::font_file *weight(u16 value) const noexcept {
                if (value == static_cast<u16>(text::font_weight::MEDIUM) && medium.has_value()) {
                    return &*medium;
                }
                if (value == static_cast<u16>(text::font_weight::SEMI_BOLD) && semiBold.has_value()) {
                    return &*semiBold;
                }
                return regular;
            }
        };

        /// <summary>
        /// How far a letter may reach past 'x', in line heights, before an accent placed by hand makes way for it: the
        /// round of an 'e' does not move it, a capital or the accent below it does.
        /// </summary>
        constexpr f32 ACCENT_TOLERANCE = 0.08f;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The chrome font

    ImFont *find_chrome_font(const ImFontAtlas &atlas) noexcept {
        for (ImFont *font : atlas.Fonts) {
            const bool named = font != nullptr && font->Sources != nullptr;
            if (named && std::string_view(font->Sources->Name) == CHROME_FONT_TAG) {
                return font;
            }
        }
        return nullptr;
    }

    bool ensure_chrome_glyphs(ImFont &font) {
        if (font.ContainerAtlas == nullptr || !font.ContainerAtlas->IsBuilt()) {
            return false;
        }
        const bool present = font.FindGlyphNoFallback(static_cast<ImWchar>(CHROME_SPACER_FIRST)) != nullptr &&
          font.FindGlyphNoFallback(static_cast<ImWchar>(CHROME_BLANK)) != nullptr;
        if (!present) {
            for (u32 index = 0; index < CHROME_SPACER_COUNT; ++index) {
                const f32 advance = static_cast<f32>(1u << index);
                // A glyph without a box has no ink (ImFont::AddGlyph): it advances and draws nothing.
                const ImWchar spacer = static_cast<ImWchar>(CHROME_SPACER_FIRST + index);
                font.AddGlyph(nullptr, spacer, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, advance);
            }
            const ImWchar blankGlyph = static_cast<ImWchar>(CHROME_BLANK);
            font.AddGlyph(nullptr, blankGlyph, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
        }
        const ImWchar blank = static_cast<ImWchar>(CHROME_BLANK);
        const bool blankFallback = font.FallbackChar == blank && font.EllipsisChar == blank;
        if (!present || !blankFallback) {
            font.FallbackChar = blank;
            font.EllipsisChar = blank;
            font.BuildLookupTable();
        }
        return true;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Constructors and destructors

    typography::typography() :
        mRuns(text::DEFAULT_SHAPED_RUNS) {}

    typography::~typography() = default;

    /*===========================================================================*/
    /*===========================================================================*/
    // Baking

    void typography::rebuild(
      const theme &value,
      f32 uiScale,
      std::span<const std::filesystem::path> fontFolders,
      f32 rasterizerDensity,
      u32 maxTextureSize
    ) {
        (void) try_rebuild(value, uiScale, fontFolders, rasterizerDensity, maxTextureSize);
    }

    core::result<void> typography::try_rebuild(
      const theme &value,
      f32 uiScale,
      std::span<const std::filesystem::path> fontFolders,
      f32 rasterizerDensity,
      u32 maxTextureSize
    ) {
        ImGuiContext *context = ImGui::GetCurrentContext();
        if (context == nullptr) {
            return core::error(core::error_code::INVALID_STATE, "the typography needs an ImGui context");
        }
        ImFontAtlas *atlas = context->IO.Fonts;
        if (atlas == nullptr || atlas->Locked || context->WithinFrameScope) {
            return core::error(core::error_code::INVALID_STATE, "the typography bakes outside an ImGui frame");
        }
        const f32 scale = kit_scale(value.fonts.size, uiScale);
        const f32 density = std::clamp(positive_or_one(rasterizerDensity), 1.0f, MAX_RASTERIZER_DENSITY);

        // The theme's families and the shipped ones, each looked up, read and checked once (a refused file warns
        // once, however many roles name its family).
        std::vector<text::font_file> files = {};
        std::vector<std::string_view> examined = {};
        for (const std::string_view family : {
          std::string_view(value.fonts.ui),
          std::string_view(value.fonts.mono),
          DEFAULT_UI_FONT,
          DEFAULT_MONO_FONT,
        }) {
            const bool seen = std::any_of(examined.begin(), examined.end(), [family](std::string_view earlier) {
                return core::str::iequals(earlier, family);
            });
            if (family.empty() || seen) {
                continue;
            }
            examined.push_back(family);
            std::optional<text::font_file> file = text::usable_font_file(fontFolders, family);
            if (file.has_value()) {
                files.push_back(std::move(*file));
            }
        }
        std::vector<std::string_view> available = {};
        for (const text::font_file &file : files) {
            available.push_back(file.family);
        }
        const theme_fonts resolved = resolve_theme_fonts(value, available);
        const auto find_family = [&files](std::string_view family) -> const text::font_file * {
            for (const text::font_file &file : files) {
                if (!family.empty() && core::str::iequals(file.family, family)) {
                    return &file;
                }
            }
            return nullptr;
        };
        const text::font_file *uiFile = find_family(resolved.ui);
        const text::font_file *monoFile = find_family(resolved.mono);
        if (monoFile != nullptr && uiFile != nullptr && monoFile->path == uiFile->path) {
            // One file for both: the UI font serves the code roles too, and mono_font() finds no font of its own.
            monoFile = nullptr;
        }

        // The weights the roles use, next to each face's file; a missing one falls back to Regular with one WARN.
        typography_report report = {};
        face_files uiFace = {};
        face_files monoFace = {};
        uiFace.regular = uiFile;
        monoFace.regular = monoFile != nullptr ? monoFile : uiFile;
        for (const type_face face : {type_face::UI, type_face::MONO}) {
            face_files &target = face == type_face::UI ? uiFace : monoFace;
            if (target.regular == nullptr || (face == type_face::MONO && monoFile == nullptr)) {
                continue;
            }
            std::vector<u16> missing = {};
            for (usize index = 0; index < TYPE_ROLE_COUNT; ++index) {
                const type_spec spec = spec_of(static_cast<type_role>(index));
                const text::font_weight weight = weight_of(spec.weight);
                if (spec.face != face || weight == text::font_weight::REGULAR) {
                    continue;
                }
                std::optional<text::font_file> &slot = weight == text::font_weight::MEDIUM ? target.medium
                                                                                            : target.semiBold;
                const bool known = slot.has_value() ||
                  std::find(missing.begin(), missing.end(), spec.weight) != missing.end();
                if (known) {
                    continue;
                }
                slot = text::usable_weight_file(target.regular->path.parent_path(), target.regular->family, weight);
                if (!slot.has_value()) {
                    missing.push_back(spec.weight);
                }
            }
            if (missing.empty()) {
                continue;
            }
            std::string names = {};
            for (const u16 weight : missing) {
                const std::string_view separator = names.empty() ? "" : " and ";
                names += std::format("{}{}-{}", separator, target.regular->family, font_weight_name(weight));
            }
            std::string message = std::format(
              "font '{}': no {} file beside {}; those roles use the Regular weight",
              target.regular->family,
              names,
              text::font_path_text(target.regular->path)
            );
            log_once(true, std::move(message));
            report.missingWeights.insert(report.missingWeights.end(), missing.begin(), missing.end());
        }

        // The code font's ligatures, read once from its own file.
        mLigatures.reset();
        if (monoFile != nullptr) {
            core::result<conjure::text::opentype_font> parsed = conjure::text::opentype_font::parse(monoFile->data);
            if (parsed.has_value()) {
                mLigatures = std::make_unique<text::code_ligatures>(
                  text::code_ligatures::build(std::move(parsed).value())
                );
            } else {
                std::string message = std::format(
                  "font '{}': {} has no code ligatures: {}",
                  monoFile->family,
                  text::font_path_text(monoFile->path),
                  parsed.get_error().message()
                );
                log_once(true, std::move(message));
            }
        }
        if (mLigatures != nullptr) {
            report.ligatures = mLigatures->state();
            const std::string shown = text::font_path_text(monoFile->path);
            if (!mLigatures->problem().empty()) {
                std::string message = std::format(
                  "font '{}': {} has no code ligatures: {}",
                  monoFile->family,
                  shown,
                  mLigatures->problem()
                );
                log_once(true, std::move(message));
            }
            if (mLigatures->active() && !mLigatures->skipped().empty()) {
                std::string lookups = {};
                for (const text::skipped_lookup &skipped : mLigatures->skipped()) {
                    lookups += std::format("{}{} (type {})", lookups.empty() ? "" : ", ", skipped.index, skipped.type);
                }
                std::string message = std::format(
                  "font '{}': {}: the code ligatures skip calt lookups {}, which the kit does not replay; their "
                  "glyphs draw plainly",
                  monoFile->family,
                  shown,
                  lookups
                );
                log_once(false, std::move(message));
            }
        }

        // The atlas, at the display's raster density unless the GPU's texture limit makes the type give way (see the
        // header comment). A size that is not a positive finite number would trip ImGui's own check when the font is
        // added.
        mAdded.reset();
        const u32 limit = maxTextureSize > 0 ? maxTextureSize : DEFAULT_MAX_TEXTURE_SIZE;
        const f32 themeSize = kit_font_size(value.fonts.size);
        const bool ligaturesActive = mLigatures != nullptr && mLigatures->active();
        report.fonts = resolved;
        report.scale = scale;
        report.requestedDensity = density;
        report.maxTextureSize = limit;
        std::array<role_font, TYPE_ROLE_COUNT> roles = {};
        std::array<text::ligature_glyphs, TYPE_ROLE_COUNT> alternates = {};
        std::array<bool, TYPE_ROLE_COUNT> carriesAlternates = {};

        // One attempt's fonts, in the cleared atlas: the editor's UI and code fonts first, at the theme's size and
        // never scaled, then the roles in type_role order, rasterised at 'rasterDensity'. The UI and code fonts bake
        // the roles' characters: the panels not yet drawn by the kit show the shared texts (display_text.h), whose
        // cut values end in the ellipsis, which ImGui's default range (0x20 to 0xFF) leaves out.
        ImFontConfig stock = {};
        stock.GlyphRanges = ROLE_GLYPH_RANGES;
        const auto add_fonts = [&](f32 rasterDensity) {
            atlas->Clear();
            roles = {};
            alternates = {};
            carriesAlternates = {};
            if (uiFile != nullptr) {
                const std::string name = std::format("{}: {}", text::UI_FONT_TAG, uiFile->family);
                (void) add_file_font(*atlas, *uiFile, themeSize, name, stock, font_size_kind::WHOLE_PIXELS);
                report.uiFile = uiFile->path;
            } else {
                (void) add_builtin_font(*atlas, themeSize, 1.0f);
                report.fonts.ui.clear();
            }
            if (monoFile != nullptr) {
                const std::string name = std::format("{}: {}", text::MONO_FONT_TAG, monoFile->family);
                (void) add_file_font(*atlas, *monoFile, themeSize, name, stock, font_size_kind::WHOLE_PIXELS);
                report.monoFile = monoFile->path;
                report.monoTagged = true;
            }
            for (usize index = 0; index < TYPE_ROLE_COUNT; ++index) {
                const type_role role = static_cast<type_role>(index);
                const type_spec spec = spec_of(role);
                const face_files &face = spec.face == type_face::UI ? uiFace : monoFace;
                const text::font_file *file = face.weight(spec.weight);
                const f32 em = spec.size * scale;
                roles[index].atlasIndex = atlas->Fonts.Size;
                if (file == nullptr) {
                    roles[index].font = add_builtin_font(*atlas, em, rasterDensity);
                    roles[index].lineHeight = spec.lineHeight > 0.0f ? spec.lineHeight * scale : std::max(em, 1.0f);
                    report.roleWeights[index] = static_cast<u16>(text::font_weight::REGULAR);
                    report.roleSizes[index] = std::max(em, 1.0f);
                    continue;
                }
                const core::result<conjure::text::face_metrics> metrics = conjure::text::read_face_metrics(file->data);
                const f32 ratio = metrics.has_value() ? metrics.value().line_ratio() : 1.0f;
                const f32 size = em * ratio;
                const bool mono = spec.face == type_face::MONO;
                ImFontConfig config = {};
                config.GlyphRanges = ROLE_GLYPH_RANGES;
                config.RasterizerDensity = rasterDensity;
                if (mono) {
                    config.OversampleH = 1;
                    config.OversampleV = 1;
                    config.PixelSnapH = true;
                }
                const std::string name = std::format("{} {}: {}", text::ROLE_FONT_TAG, to_string(role), file->family);
                roles[index].font = add_file_font(*atlas, *file, size, name, config, font_size_kind::EXACT);
                roles[index].lineHeight = spec.lineHeight > 0.0f ? spec.lineHeight * scale : size;
                report.roleFiles[index] = file->path;
                report.roleWeights[index] = file == face.regular ? static_cast<u16>(text::font_weight::REGULAR)
                                                                 : spec.weight;
                report.roleSizes[index] = size;
                carriesAlternates[index] = mono && ligaturesActive && file == monoFile;
            }
            // The dock chrome's font goes last, so Fonts[0] stays the UI font and the roles keep their places.
            (void) add_chrome_font(*atlas, uiFile, CHROME_FONT_SIZE * scale);
        };

        // The alternates, once every font is in the atlas: each reserve() foresees the whole build from the fonts and
        // the rectangles reserved before it, so the last one that succeeds has checked the atlas Build() packs, in a
        // texture the GPU takes. A refusal is logged once per font file, whichever roles and sizes it hits.
        std::vector<std::string_view> refusedRoles = {};
        std::string refusal = {};
        const auto reserve_alternates = [&](f32 rasterDensity) {
            for (usize index = 0; index < TYPE_ROLE_COUNT; ++index) {
                if (!carriesAlternates[index]) {
                    continue;
                }
                roles[index].shaped = alternates[index].reserve(
                  *atlas,
                  roles[index].font,
                  *mLigatures,
                  report.roleSizes[index],
                  rasterDensity,
                  limit
                );
                if (roles[index].shaped || alternates[index].refusal().empty()) {
                    continue;
                }
                refusedRoles.push_back(to_string(static_cast<type_role>(index)));
                if (refusal.empty()) {
                    refusal = alternates[index].refusal();
                }
            }
        };

        // Each attempt is foreseen before it is built, so a texture past the limit is never rasterised; the built
        // texture is checked as well, since an atlas built by another builder than ImGui's stb_truetype one is not
        // foreseen. Past the limit the alternates give way first, then the raster density, a step at a time.
        f32 rasterDensity = density;
        bool withAlternates = ligaturesActive;
        bool built = false;
        bool tooLarge = false;
        i32 usedRows = 0;               // of the built texture; 0: built by a builder predict_packing does not know
        texture_need needAtRequested = {};
        texture_need needAtOne = {};
        texture_need needAtCoarsest = {};
        for (;;) {
            add_fonts(rasterDensity);
            if (withAlternates) {
                reserve_alternates(rasterDensity);
            }
            const text::atlas_packing packing = text::predict_packing(*atlas, {});
            texture_need need = {packing.width, packing.textureHeight, packing.placed};
            if (!packing.known || packing.fits(limit)) {
                built = atlas->Build();
                usedRows = packing.known ? packing.height : 0;
                need = texture_need{atlas->TexWidth, atlas->TexHeight, true};
                if (!built || need.within(limit)) {
                    break;
                }
            }
            if (rasterDensity == density) {
                needAtRequested = need;
            }
            if (rasterDensity == 1.0f) {
                needAtOne = need;
            }
            const f32 coarser = coarser_density(rasterDensity);
            if (coarser == 0.0f) {
                built = false;
                tooLarge = true;
                needAtCoarsest = need;
                break;
            }
            // The alternates have given way already: reserve() takes none the texture would not hold, and none is
            // reserved for an atlas it does not foresee, so an attempt past the limit holds none. The coarser attempts
            // do without them.
            withAlternates = false;
            rasterDensity = coarser;
        }

        if (!refusedRoles.empty()) {
            std::string names = {};
            for (usize index = 0; index < refusedRoles.size(); ++index) {
                const bool last = index + 1 == refusedRoles.size();
                const std::string_view separator = index == 0 ? "" : (last ? " and " : ", ");
                names += std::format("{}{}", separator, refusedRoles[index]);
            }
            const std::string shown = text::font_path_text(monoFile->path);
            std::string message = std::format(
              "font '{}': {}: no code ligatures in the {} text: {}; it draws plain glyphs",
              monoFile->family,
              shown,
              names,
              refusal
            );
            log_once(true, std::move(message), std::format("code ligatures refused: {}", shown));
        }

        if (!built) {
            // The rasteriser refused the data after all, or the type does not fit the GPU's texture at any raster
            // scale: the UI must never go blank.
            if (tooLarge) {
                std::string message = std::format(
                  "the type roles need a font texture of {} even rasterised at {} % of their size, past the GPU's "
                  "limit of {} a side; the editor uses ImGui's built-in font",
                  needAtCoarsest.describe(),
                  std::lround(MIN_RASTERIZER_DENSITY * 100.0f),
                  limit
                );
                log_once(true, std::move(message), "font texture limit: built-in font");
            } else {
                log_once(true, "the theme's fonts did not build; the editor uses ImGui's built-in font");
            }
            atlas->Clear();
            ImFont *builtin = add_builtin_font(*atlas, themeSize, 1.0f);
            for (usize index = 0; index < TYPE_ROLE_COUNT; ++index) {
                roles[index] = role_font{builtin, std::max(themeSize, 1.0f), 0, false};
            }
            (void) add_chrome_font(*atlas, nullptr, CHROME_FONT_SIZE * scale);
            if (!atlas->Build()) {
                // The last resort holds ImGui's default font alone: no dock chrome, the panels keep plain names.
                atlas->Clear();
                builtin = atlas->AddFontDefault();
                for (usize index = 0; index < TYPE_ROLE_COUNT; ++index) {
                    roles[index].font = builtin;
                }
                (void) atlas->Build();
            }
            const theme_fonts requested = resolved;
            report = {};
            report.fonts = requested;
            report.fonts.ui.clear();
            report.fonts.mono.clear();
            report.scale = scale;
            report.requestedDensity = density;
            report.rasterizerDensity = 1.0f;
            report.maxTextureSize = limit;
            report.fellBack = true;
            report.ligatures = text::ligature_state::NO_RULES;
            mLigatures.reset();
        } else {
            for (usize index = 0; index < TYPE_ROLE_COUNT; ++index) {
                if (roles[index].shaped) {
                    alternates[index].draw(*atlas);
                }
            }
            report.rasterizerDensity = rasterDensity;
            if (rasterDensity < density && density > 1.0f) {
                std::string message = std::format(
                  "the type roles need a font texture of {} at rasterizer density {}, past the GPU's limit of {} a "
                  "side; they are rasterised at density {} instead, so text is less sharp on this display",
                  needAtRequested.describe(),
                  density,
                  limit,
                  std::max(rasterDensity, 1.0f)
                );
                log_once(true, std::move(message), "font texture limit: rasterizer density");
            }
            if (rasterDensity < 1.0f) {
                std::string message = std::format(
                  "the type roles need a font texture of {} even at rasterizer density 1, past the GPU's limit of {} "
                  "a side; they are rasterised at {} % of their size, so text keeps its size and draws coarser",
                  needAtOne.describe(),
                  limit,
                  std::lround(rasterDensity * 100.0f)
                );
                log_once(true, std::move(message), "font texture limit: raster scale");
            }
        }
        report.textureSize = math::uvec2(
          static_cast<u32>(std::max(atlas->TexWidth, 0)),
          static_cast<u32>(std::max(atlas->TexHeight, 0))
        );
        // The chrome font's spacers exist only once the atlas is built (3.16.8).
        if (ImFont *chrome = find_chrome_font(*atlas); chrome != nullptr) {
            report.chromeFont = ensure_chrome_glyphs(*chrome);
        }

        // The faces a role's font takes its other characters from (see the header comment): its own file, Inter in its
        // weight, Fira Code. Each file is handed over once, and read when a character first needs it.
        if (built && usedRows > 0) {
            mAdded.begin(*atlas, usedRows, limit);
            const text::font_file *interFile = find_family(DEFAULT_UI_FONT);
            face_files ownInter = {};
            ownInter.regular = interFile;
            if (interFile != nullptr && interFile != uiFile) {
                const std::filesystem::path folder = interFile->path.parent_path();
                ownInter.medium = text::usable_weight_file(folder, interFile->family, text::font_weight::MEDIUM);
                ownInter.semiBold = text::usable_weight_file(folder, interFile->family, text::font_weight::SEMI_BOLD);
            }
            const face_files &inter = interFile == uiFile ? uiFace : ownInter;
            std::vector<std::pair<const text::font_file *, usize>> handed = {};
            const auto add_font = [&](ImFont *font, const text::font_file *own, u16 weight, type_face face) {
                if (font == nullptr || own == nullptr) {
                    return;
                }
                std::vector<usize> faces = {};
                for (const text::font_file *file : {own, inter.weight(weight), find_family(DEFAULT_MONO_FONT)}) {
                    if (file == nullptr) {
                        continue;
                    }
                    auto found = std::find_if(handed.begin(), handed.end(), [file](const auto &entry) {
                        return entry.first == file;
                    });
                    if (found == handed.end()) {
                        const usize added = mAdded.add_face(file->path.filename().string(), file->data);
                        found = handed.emplace(handed.end(), file, added);
                    }
                    if (std::find(faces.begin(), faces.end(), found->second) == faces.end()) {
                        faces.push_back(found->second);
                    }
                }
                const bool mono = face == type_face::MONO;
                mAdded.add_font(*font, faces, mono ? text::glyph_cells::FIXED : text::glyph_cells::PROPORTIONAL);
            };
            constexpr u16 REGULAR = static_cast<u16>(text::font_weight::REGULAR);
            if (uiFile != nullptr) {
                add_font(atlas->Fonts[0], uiFile, REGULAR, type_face::UI);
            }
            if (monoFile != nullptr) {
                add_font(atlas->Fonts[1], monoFile, REGULAR, type_face::MONO);
            }
            for (usize index = 0; index < TYPE_ROLE_COUNT; ++index) {
                const type_spec spec = spec_of(static_cast<type_role>(index));
                const face_files &face = spec.face == type_face::UI ? uiFace : monoFace;
                add_font(roles[index].font, face.weight(spec.weight), spec.weight, spec.face);
            }
            (void) mAdded.make_room();
        }

        // Fonts[0] is the UI font; a FontDefault left from before would point into the cleared atlas.
        context->IO.FontDefault = nullptr;
        mRoles = roles;
        mAtlas = atlas;
        mAtlasFonts = atlas->Fonts.Size;
        ++sAtlasStamps;
        mAtlasStamp = sAtlasStamps;
        atlas->UserData = atlas_stamp(mAtlasStamp);
        mScale = scale;
        mReport = std::move(report);
        mRuns.clear();
        ++mBuilds;
        return core::result<void>::success();
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Fonts and measurement

    ImFont *typography::font(type_role role) const {
        const usize index = static_cast<usize>(role);
        if (index >= TYPE_ROLE_COUNT || !atlas_current()) {
            return nullptr;
        }
        return mRoles[index].font;
    }

    bool typography::built() const {
        if (!atlas_current()) {
            return false;
        }
        return std::all_of(mRoles.begin(), mRoles.end(), [](const role_font &role) { return role.font != nullptr; });
    }

    void typography::prepare(type_role role, std::string_view text) const {
        if (ImFont *roleFont = font(role); roleFont != nullptr) {
            mAdded.prepare(*roleFont, text);
        }
    }

    math::vec2 typography::measure(type_role role, std::string_view text) const {
        ImFont *roleFont = font(role);
        if (roleFont == nullptr) {
            return math::vec2(0.0f);
        }
        const f32 lineHeight = mRoles[static_cast<usize>(role)].lineHeight;
        if (text.empty()) {
            return math::vec2(0.0f, lineHeight);
        }
        const std::string_view shown = readied(*roleFont, text);
        const char *end = shown.data() + shown.size();
        const ImVec2 size = roleFont->CalcTextSizeA(roleFont->FontSize, FLT_MAX, 0.0f, shown.data(), end);
        const f32 lines = roleFont->FontSize > 0.0f ? std::max(1.0f, std::round(size.y / roleFont->FontSize)) : 1.0f;
        return math::vec2(size.x, lines * lineHeight);
    }

    f32 typography::line_height(type_role role) const noexcept {
        const usize index = static_cast<usize>(role);
        if (index >= TYPE_ROLE_COUNT || mRoles[index].font == nullptr) {
            return 0.0f;
        }
        return mRoles[index].lineHeight;
    }

    f32 typography::cell_width(type_role role) const {
        ImFont *roleFont = font(role);
        return roleFont != nullptr ? roleFont->GetCharAdvance(static_cast<ImWchar>('0')) : 0.0f;
    }

    usize typography::fitting_length(type_role role, std::string_view text, f32 width) const {
        ImFont *roleFont = font(role);
        if (roleFont == nullptr || text.empty()) {
            return 0;
        }
        // ImGui's own decoder, so the characters are the ones it draws; a small tolerance absorbs float sums.
        constexpr f32 TOLERANCE = 0.001f;
        if (text::holds_accents(text)) {
            // A letter and its accents fit or do not fit together, as wide as they are drawn.
            const auto drawable = [this, roleFont](char32_t character) { return mAdded.ready(*roleFont, character); };
            const auto advance_of = [this, roleFont](char32_t character) {
                (void) mAdded.ready(*roleFont, character);
                return roleFont->GetCharAdvance(static_cast<ImWchar>(character));
            };
            text::accent_cluster cluster = {};
            usize fitted = 0;
            f32 taken = 0.0f;
            while (fitted < text.size()) {
                const usize length = text::next_cluster(text.substr(fitted), drawable, cluster);
                if (cluster.letter == U'\n') {
                    break;
                }
                taken += advance_of(cluster.letter);
                for (usize index = 0; index < cluster.missing; ++index) {
                    taken += advance_of(cluster.unknown[index]);
                }
                if (taken > width + TOLERANCE) {
                    break;
                }
                fitted += length;
            }
            return fitted;
        }
        mAdded.prepare(*roleFont, text);
        const char *start = text.data();
        const char *end = text.data() + text.size();
        const char *cursor = start;
        f32 advance = 0.0f;
        while (cursor < end) {
            unsigned int character = 0;
            const int length = ImTextCharFromUtf8(&character, cursor, end);
            if (length <= 0 || character == '\n') {
                break;
            }
            const f32 next = advance + roleFont->GetCharAdvance(static_cast<ImWchar>(character));
            if (next > width + TOLERANCE) {
                break;
            }
            advance = next;
            cursor += length;
        }
        return static_cast<usize>(cursor - start);
    }

    usize whole_words_length(std::string_view text, usize fitting) noexcept {
        if (fitting >= text.size()) {
            return text.size();
        }
        usize end = fitting;
        if (text[end] != ' ') {
            const usize space = text.substr(0, end).rfind(' ');
            if (space == std::string_view::npos) {
                return fitting;
            }
            end = space;
        }
        while (end > 0 && text[end - 1] == ' ') {
            --end;
        }
        return end > 0 ? end : fitting;
    }

    bool typography::shapes(type_role role) const noexcept {
        const usize index = static_cast<usize>(role);
        return mCodeLigatures && index < TYPE_ROLE_COUNT && mRoles[index].shaped && mLigatures != nullptr;
    }

    std::string_view typography::cells(type_role role, std::string_view text) const {
        const usize index = static_cast<usize>(role);
        if (text.empty() || index >= TYPE_ROLE_COUNT || !mRoles[index].shaped || mLigatures == nullptr) {
            return text;
        }
        // The role's font holds the alternates whether or not they are replayed, so with the ligatures off a literal
        // private-use character they are baked under must still not draw one. Such text is rare: the rest draws as
        // it is, without a cache lookup.
        if (!mCodeLigatures && !holds_masked(*mLigatures, text)) {
            return text;
        }
        // The plain runs are cached under keys of their own, after the shaped runs' roles.
        const usize variant = mCodeLigatures ? index : TYPE_ROLE_COUNT + index;
        const u64 key = text::shaped_run_cache::key_of(static_cast<u32>(variant), text);
        const text::shaped_run *found = mRuns.find(key, text);
        if (found == nullptr) {
            text::shaped_run &run = mRuns.insert(key, text);
            run.changed = mCodeLigatures && mLigatures->shape(text, run.cells, mScratch);
            // shape() leaves text that is not valid UTF-8 alone, and ImGui still decodes the valid characters in it:
            // such text draws plainly, its masked characters masked as with the ligatures off.
            if (!run.changed) {
                run.changed = mask_alternates(*mLigatures, text, run.cells);
            }
            found = &run;
        }
        return found->changed ? std::string_view(found->cells) : text;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Drawing

    void typography::draw(
      ImDrawList *drawList,
      type_role role,
      math::vec2 pos,
      u32 colour,
      std::string_view text,
      f32 clipWidth,
      text_cut cut
    ) const {
        ImFont *roleFont = font(role);
        if (drawList == nullptr || roleFont == nullptr || text.empty()) {
            return;
        }
        const f32 size = roleFont->FontSize;
        const f32 leading = mRoles[static_cast<usize>(role)].lineHeight - size;
        const ImVec2 origin(std::round(pos.x), std::round(pos.y + leading * 0.5f));

        std::string_view drawn = text;
        std::string_view ellipsis = {};
        if (clipWidth > 0.0f && measure(role, text).x > clipWidth) {
            ellipsis = mAdded.ready(*roleFont, text::ELLIPSIS_CHARACTER) ? ELLIPSIS_TEXT : THREE_DOTS;
            const f32 ellipsisWidth = measure(role, ellipsis).x;
            if (ellipsisWidth <= clipWidth) {
                const usize fitting = fitting_length(role, text, clipWidth - ellipsisWidth);
                drawn = text.substr(0, cut == text_cut::WORDS ? whole_words_length(text, fitting) : fitting);
            } else {
                drawn = {};
                ellipsis = {};
            }
        }
        if (!drawn.empty()) {
            const std::string_view composed = readied(*roleFont, drawn);
            const std::string_view shown = cells(role, composed);
            drawList->AddText(roleFont, size, origin, colour, shown.data(), shown.data() + shown.size());
            draw_accents(*drawList, *roleFont, math::vec2(origin.x, origin.y), colour, composed);
        }
        if (!ellipsis.empty()) {
            const f32 offset = drawn.empty() ? 0.0f : measure(role, drawn).x;
            const ImVec2 at(origin.x + offset, origin.y);
            drawList->AddText(roleFont, size, at, colour, ellipsis.data(), ellipsis.data() + ellipsis.size());
        }

        // The source text, never the shaped cells: tests, copy and paste see what the text says.
        ImGuiContext &imgui = *ImGui::GetCurrentContext();
        if (imgui.LogEnabled && imgui.CurrentWindow != nullptr) {
            const ImVec2 linePosition(pos.x, pos.y);
            ImGui::LogRenderedText(&linePosition, text.data(), text.data() + text.size());
        }
    }

    std::string_view typography::edit_cells(type_role role, std::string_view text, usize caret) const {
        const std::string_view shaped = cells(role, text);
        if (shaped.data() == text.data() || !shapes(role) || caret > text.size()) {
            // Nothing changed, the ligatures are off (only masked characters changed), or no caret holds a run.
            return shaped;
        }
        // The cells one to one with the text's characters (shape() keeps one cell per character): the run of changed
        // cells around the caret's cell, [first, end).
        constexpr usize NONE = ~static_cast<usize>(0);
        usize caretCell = NONE;
        usize runStart = NONE;
        usize first = NONE;
        usize end = NONE;
        usize index = 0;
        bool beforeCaretChanged = false;
        const char *source = text.data();
        const char *const sourceEnd = text.data() + text.size();
        const char *cell = shaped.data();
        const char *const cellEnd = shaped.data() + shaped.size();
        while (source < sourceEnd && cell < cellEnd) {
            if (caretCell == NONE && static_cast<usize>(source - text.data()) >= caret) {
                caretCell = index;
                beforeCaretChanged = runStart != NONE;
                first = runStart != NONE ? runStart : index;
            }
            unsigned int sourceCharacter = 0;
            unsigned int cellCharacter = 0;
            const int sourceLength = ImTextCharFromUtf8(&sourceCharacter, source, sourceEnd);
            const int cellLength = ImTextCharFromUtf8(&cellCharacter, cell, cellEnd);
            if (sourceLength <= 0 || cellLength <= 0) {
                return shaped;
            }
            const bool changed = sourceCharacter != cellCharacter;
            if (caretCell != NONE && end == NONE && !changed) {
                end = index;
            }
            if (!changed) {
                runStart = NONE;
            } else if (runStart == NONE) {
                runStart = index;
            }
            source += sourceLength;
            cell += cellLength;
            ++index;
        }
        if (source != sourceEnd || cell != cellEnd) {
            // Not one cell per character: the cells as they are.
            return shaped;
        }
        if (caretCell == NONE) {
            // The caret at the text's end: the run the last cells end.
            caretCell = index;
            beforeCaretChanged = runStart != NONE;
            first = runStart != NONE ? runStart : index;
        }
        if (end == NONE) {
            end = index;
        }
        if (!beforeCaretChanged && end == caretCell) {
            // Neither the cell before the caret nor the one after it changed: every ligature shows.
            return shaped;
        }
        // The cells of the run take the text's characters; the rest keep theirs.
        const usize room = std::max<usize>(shaped.size() + text.size() * 3, 4096);
        if (mEditCells.capacity() < room) {
            mEditCells.reserve(room);
        }
        mEditCells.clear();
        source = text.data();
        cell = shaped.data();
        index = 0;
        while (source < sourceEnd && cell < cellEnd) {
            unsigned int sourceCharacter = 0;
            unsigned int cellCharacter = 0;
            const int sourceLength = ImTextCharFromUtf8(&sourceCharacter, source, sourceEnd);
            const int cellLength = ImTextCharFromUtf8(&cellCharacter, cell, cellEnd);
            if (index >= first && index < end) {
                const bool masked = mLigatures != nullptr && mLigatures->masked(static_cast<char32_t>(sourceCharacter));
                if (masked) {
                    mEditCells.append(REPLACEMENT_TEXT);
                } else {
                    mEditCells.append(source, static_cast<usize>(sourceLength));
                }
            } else {
                mEditCells.append(cell, static_cast<usize>(cellLength));
            }
            source += sourceLength;
            cell += cellLength;
            ++index;
        }
        return mEditCells;
    }

    void typography::draw_edit(
      ImDrawList *drawList,
      type_role role,
      math::vec2 origin,
      u32 colour,
      std::string_view text,
      usize caret,
      const rect &clip
    ) const {
        ImFont *roleFont = font(role);
        if (drawList == nullptr || roleFont == nullptr || text.empty()) {
            return;
        }
        const std::string_view composed = readied(*roleFont, text, &caret);
        const std::string_view shown = edit_cells(role, composed, caret);
        const ImVec4 fine(clip.min.x, clip.min.y, clip.max.x, clip.max.y);
        drawList->AddText(
          roleFont,
          roleFont->FontSize,
          ImVec2(origin.x, origin.y),
          colour,
          shown.data(),
          shown.data() + shown.size(),
          0.0f,
          &fine
        );
        draw_accents(*drawList, *roleFont, origin, colour, composed);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Added glyphs

    bool typography::make_room() {
        const ImGuiContext *context = ImGui::GetCurrentContext();
        if (!atlas_current() || mAtlas->Locked || context->WithinFrameScope) {
            return false;
        }
        const bool grown = mAdded.make_room();
        if (mAdded.full()) {
            std::string message = std::format(
              "the font texture is full at {} x {}, the most the GPU takes: characters not shown so far draw as '?'",
              mAtlas->TexWidth,
              mAtlas->TexHeight
            );
            log_once(true, std::move(message), "font texture limit: added characters");
        }
        return grown;
    }

    void typography::add_stock_characters() {
        const ImGuiContext *context = ImGui::GetCurrentContext();
        if (!atlas_current() || mAtlas->Locked || context->WithinFrameScope) {
            return;
        }
        // The stock widgets' fonts are the ones before the roles'.
        for (i32 index = 0; index < mRoles.front().atlasIndex; ++index) {
            mAdded.add_all(*mAtlas->Fonts[index]);
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Private methods

    void typography::release() noexcept {
        mRoles = {};
        mAtlas = nullptr;
        mAtlasFonts = 0;
        mAtlasStamp = 0;
        mLigatures.reset();
        mAdded.reset();
        mRuns.clear();
    }

    std::string_view typography::readied(ImFont &font, std::string_view text, usize *caret) const {
        mAccented.accents.clear();
        if (!text::holds_non_ascii(text)) {
            return text;
        }
        if (!text::holds_accents(text)) {
            mAdded.prepare(font, text);
            return text;
        }
        const auto drawable = [this, &font](char32_t character) { return mAdded.ready(font, character); };
        text::compose_accents(text, drawable, mAccented, caret != nullptr ? *caret : 0);
        if (caret != nullptr) {
            *caret = mAccented.caret;
        }
        mAdded.prepare(font, mAccented.text);
        return mAccented.text;
    }

    void typography::draw_accents(
      ImDrawList &drawList,
      ImFont &font,
      math::vec2 origin,
      u32 colour,
      std::string_view shown
    ) const {
        const ImFontGlyph *plain = font.FindGlyph(static_cast<ImWchar>('x'));
        if (mAccented.accents.empty() || plain == nullptr || (colour & IM_COL32_A_MASK) == 0) {
            return;
        }
        const f32 tolerance = font.FontSize * ACCENT_TOLERANCE;
        const ImVec4 clip = drawList._CmdHeader.ClipRect;
        // The pen as ImFont::RenderText moves it: from the origin in whole pixels, by each character's advance.
        const f32 start = IM_TRUNC(origin.x);
        ImVec2 pen(start, IM_TRUNC(origin.y));
        usize next = 0;
        const char *cursor = shown.data();
        const char *const end = shown.data() + shown.size();
        while (cursor < end && next < mAccented.accents.size()) {
            const usize offset = static_cast<usize>(cursor - shown.data());
            unsigned int character = 0;
            cursor += std::max(ImTextCharFromUtf8(&character, cursor, end), 1);
            if (character == '\n') {
                pen = ImVec2(start, pen.y + font.FontSize);
                continue;
            }
            if (character == '\r') {
                continue;
            }
            const ImFontGlyph *letter = font.FindGlyph(static_cast<ImWchar>(character));
            if (letter == nullptr) {
                continue;
            }
            // The accents are drawn for a small letter: a taller one, or an accent already there, lifts them by whole
            // pixels, so they stay sharp; one that reaches below the line lowers those below it.
            const bool inked = letter->Visible;
            const f32 centre = inked ? (letter->X0 + letter->X1) * 0.5f : letter->AdvanceX * 0.5f;
            f32 top = inked ? letter->Y0 : plain->Y0;
            f32 bottom = inked ? letter->Y1 : plain->Y1;
            for (; next < mAccented.accents.size() && mAccented.accents[next].letter == offset; ++next) {
                const text::placed_accent &placed = mAccented.accents[next];
                const ImFontGlyph *accent = font.FindGlyphNoFallback(static_cast<ImWchar>(placed.accent));
                if (accent == nullptr || !accent->Visible) {
                    continue;
                }
                f32 rise = 0.0f;
                if (placed.place == text::accent_place::ABOVE) {
                    rise = top < plain->Y0 - tolerance ? std::round(top - plain->Y0) : 0.0f;
                    top = accent->Y0 + rise;
                } else if (placed.place == text::accent_place::BELOW) {
                    rise = bottom > plain->Y1 + tolerance ? std::round(bottom - plain->Y1) : 0.0f;
                    bottom = accent->Y1 + rise;
                }
                const f32 left = pen.x + centre - (accent->X0 + accent->X1) * 0.5f;
                const ImVec2 from(left + accent->X0, pen.y + accent->Y0 + rise);
                const ImVec2 to(left + accent->X1, pen.y + accent->Y1 + rise);
                if (from.x > clip.z || to.x < clip.x || from.y > clip.w || to.y < clip.y) {
                    continue;
                }
                drawList.PrimReserve(6, 4);
                drawList.PrimRectUV(from, to, ImVec2(accent->U0, accent->V0), ImVec2(accent->U1, accent->V1), colour);
            }
            pen.x += letter->AdvanceX;
        }
    }

    bool typography::atlas_current() const {
        const ImGuiContext *context = ImGui::GetCurrentContext();
        if (mAtlas == nullptr || context == nullptr || context->IO.Fonts != mAtlas) {
            return false;
        }
        // Another typography's rebuild restamps the atlas; any other rebuild leaves other fonts behind the pointers.
        if (mAtlas->UserData != atlas_stamp(mAtlasStamp) || mAtlas->Fonts.Size != mAtlasFonts) {
            return false;
        }
        const role_font &first = mRoles.front();
        return first.atlasIndex >= 0 && first.atlasIndex < mAtlas->Fonts.Size &&
          mAtlas->Fonts[first.atlasIndex] == first.font;
    }

    void typography::log_once(bool warning, std::string message, std::string key) {
        if (key.empty()) {
            key = message;
        }
        if (std::find(mLogged.begin(), mLogged.end(), key) != mLogged.end()) {
            return;
        }
        if (warning) {
            CONJURE_LOG_WARN(LOG_EDITOR, "{}", message);
        } else {
            CONJURE_LOG_INFO(LOG_EDITOR, "{}", message);
        }
        mLogged.push_back(std::move(key));
    }
}
