#include "editor/ui/panels/sprite_sheet_window.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

#include "editor/kit/prompt_box.h"
#include "editor/ui/ui_forms.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/core/assert.h"
#include "conjure/core/error.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/json/value.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/ui/prompt.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/project.h"
#include "conjure/renderer/imgui_renderer.h"
#include "conjure/renderer/renderer.h"
#include "conjure/renderer/sprite_sheet.h"
#include "conjure/renderer/texture_asset.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace conjure::editor::ui {

    namespace {
        // Sizes at 100 %.
        constexpr f32 SHEET_WINDOW_WIDTH = 544.0f;
        constexpr f32 SHEET_GAP = 12.0f;                // the prompt's own, between its blocks
        constexpr f32 SHEET_ROW_GAP = 7.0f;
        constexpr f32 SHEET_PREVIEW_LEAST = 120.0f;
        constexpr f32 SHEET_PREVIEW_MOST = 260.0f;
        constexpr f32 SHEET_CLIP_PITCH = 32.0f;
        constexpr f32 SHEET_CLIP_GAP = 6.0f;
        constexpr f32 SHEET_CLIPS_SHOWN = 4.5f;         // half a row tells that there are more
        constexpr f32 SHEET_CAPTIONS = 25.0f;
        constexpr f32 SHEET_SCROLLBAR = 10.0f;

        // What the window needs beside its preview: always, and for a second row of numbers with the line below it.
        constexpr f32 SHEET_OTHER_ROWS = 227.0f;
        constexpr f32 SHEET_CELL_ROWS = 59.0f;

        // In pixels of the picture's place in the window. Smaller cells are drawn without lines and squares.
        constexpr f32 SHEET_SQUARE = 8.0f;

        constexpr std::string_view PREVIOUS_ICON = "sprite_sheet.previous";
        constexpr std::string_view NEXT_ICON = "sprite_sheet.next";
        constexpr std::string_view DELETE_ICON = "sprite_sheet.delete";

        constexpr kit::widget_options SHEET_BLOCK = {
            .kind = kit::widget_kind::CONTAINER, .interactive = false, .hoverable = false, .focusable = false,
        };

        [[nodiscard]] f32 sheet_px(f32 base) {
            return kit::popup_px(base, kit::require_kit().tokens());
        }

        // Private to this window, like the lock in Properties. The general icon catalogue is unchanged.
        void add_sheet_icons() {
            struct drawing {
                std::string_view name = {};
                std::string_view svg = {};
            };
            constexpr std::array DRAWINGS = {
                drawing{PREVIOUS_ICON,
                  R"(<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="2" )"
                  R"(stroke-linejoin="round" stroke-linecap="round"><path d="M10.5 3 5.5 8l5 5"/></svg>)"},
                drawing{NEXT_ICON,
                  R"(<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="2" )"
                  R"(stroke-linejoin="round" stroke-linecap="round"><path d="M5.5 3 10.5 8l-5 5"/></svg>)"},
                drawing{DELETE_ICON,
                  R"(<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.4" )"
                  R"(stroke-linejoin="round" stroke-linecap="round">)"
                  R"(<path d="M5.75 1.25h4.5"/><path d="M0.9 3.75h14.2"/>)"
                  R"(<path d="M2.75 4 3.75 14.5h8.5L13.25 4"/>)"
                  R"(<path d="M6.5 6.5v5.25"/><path d="M9.5 6.5v5.25"/></svg>)"},
            };
            auto &icons = kit::require_kit().icons();
            for (const auto &icon : DRAWINGS) {
                if (!icons.contains(icon.name)) {
                    const auto added = icons.add(icon.name, icon.svg);
                    CONJURE_ASSERT(added.has_value(), "the sprite sheet's icons must be kit icons");
                    (void) added;
                }
            }
        }

        // The parser speaks to agents too, and names the setting first. An import names the file before that. In the
        // setting's own window neither says anything.
        [[nodiscard]] std::string sheet_sentence(std::string_view message) {
            constexpr std::string_view SETTING = "spriteSheet: ";
            if (const auto start = message.find(SETTING); start != std::string_view::npos) {
                message.remove_prefix(start + SETTING.size());
            }
            std::string sentence(message);
            if (!sentence.empty()) {
                sentence.front() = core::str::to_upper(sentence.front());
                if (!sentence.ends_with('.')) {
                    sentence += '.';
                }
            }
            return sentence;
        }

        // Another project keeps the asset database's address, and may hold a copy of the same picture.
        [[nodiscard]] std::filesystem::path sheet_project(const editor_context &context) {
            const auto *project = context.project();
            return project != nullptr ? project->root_directory() : std::filesystem::path();
        }

        [[nodiscard]] std::string numbered_frame(usize index) {
            return std::format("Frame {}", index + 1);
        }

        [[nodiscard]] core::json::document sheet_document(const renderer::sprite_sheet &sheet) {
            core::json::writer out = {};
            sheet.to_json(out);
            auto parsed = core::json::document::parse(out.finish());
            CONJURE_ASSERT(parsed.has_value(), "a sprite sheet writes valid JSON");
            return parsed.has_value() ? std::move(parsed).value() : core::json::document::object();
        }

        /*---------------------------------------------------------------*/
        // The picture

        struct sheet_read {
            std::atomic<bool> ready = false;
            bool skipped = false;                       // no worker took it
            math::uvec2 pixels = {};                    // of the whole picture
            std::optional<renderer::texture_asset> texture = std::nullopt;
        };

        /// <summary>
        /// Reads the picture's own file: the cooked one may be older, and a failed import has none. A job's work, as a
        /// large picture takes seconds. Only the level that fills 'room' in the window is kept of it.
        /// </summary>
        [[nodiscard]] core::result<void> read_sheet_picture(
          const std::filesystem::path &root,
          const std::string &path,
          const math::vec2 &room,
          sheet_read &answer
        ) {
            constexpr auto SRGB = renderer::texture_colour_space::SRGB;
            core::vfs::native_file_system files(root, true);
            CONJURE_TRY_ASSIGN(const auto bytes, files.read_file(path));
            CONJURE_TRY_ASSIGN(const auto whole, renderer::texture_asset::decode(bytes, SRGB));
            const math::vec2 size(static_cast<f32>(whole.width()), static_cast<f32>(whole.height()));
            const f32 scale = std::min(room.x / size.x, room.y / size.y);
            const auto levels = whole.mips();
            usize index = 0;
            while (index + 1 < levels.size() && static_cast<f32>(levels[index + 1].width) >= size.x * scale &&
              static_cast<f32>(levels[index + 1].height) >= size.y * scale) {
                ++index;
            }
            const auto &level = levels[index];
            CONJURE_TRY_ASSIGN(
              auto shown, renderer::texture_asset::from_rgba8(level.width, level.height, level.pixels, SRGB, false)
            );
            // Enlarged, the pixels stay as hard as the person drew them.
            shown.set_filter(scale > 1.0f ? renderer::sampler_filter::POINT : renderer::sampler_filter::LINEAR);
            answer.pixels = math::uvec2(whole.width(), whole.height());
            answer.texture = std::move(shown);
            return core::result<void>::success();
        }

        class sheet_preview final {
            private:
                // An id no asset has: "sheet" and "preview" as two numbers.
                static constexpr assets::asset_id TEXTURE_ID{0x7368656574637574ull, 0x7072657669657721ull};

                std::shared_ptr<sheet_read> mRead = {};
                std::optional<math::uvec2> mPixels = std::nullopt;
                std::optional<renderer::texture_asset> mPicture = std::nullopt;
                bool mFailed = false;
                const void *mBackend = nullptr;         // the ImGui renderer the texture is registered with
                renderer::gpu_texture_id mTexture = {};
                u64 mImguiTexture = 0;
                bool mUploaded = false;                 // asked for once from this renderer

            public:
                /// <summary>
                /// The size of the whole picture, once a job has read it.
                /// </summary>
                [[nodiscard]] const std::optional<math::uvec2> &pixels() const noexcept {
                    return mPixels;
                }

                [[nodiscard]] bool failed() const noexcept {
                    return mFailed;
                }

                /// <summary>
                /// Starts reading the picture, or takes what a job has read. True in the frame the answer comes.
                /// </summary>
                bool read(editor_context &context, const assets::asset_id &id, const math::vec2 &room) {
                    if (mPixels.has_value() || mFailed) {
                        return false;
                    }
                    if (mRead == nullptr) {
                        mFailed = !start(context, id, room);
                        return mFailed;
                    }
                    if (!mRead->ready.load(std::memory_order_acquire)) {
                        return false;
                    }
                    const auto answer = std::exchange(mRead, nullptr);
                    if (answer->skipped) {
                        return false;
                    }
                    mFailed = !answer->texture.has_value();
                    if (!mFailed) {
                        mPixels = answer->pixels;
                        mPicture = std::move(answer->texture);
                    }
                    return true;
                }

                /// <summary>
                /// The ImGui texture of the whole picture, 0 while there is none.
                /// </summary>
                [[nodiscard]] u64 texture(editor_context &context) {
                    renderer::renderer *instance = context.renderer();
                    renderer::imgui_renderer *backend = instance != nullptr ? instance->imgui() : nullptr;
                    if (backend == nullptr || !mPicture.has_value()) {
                        return 0;
                    }
                    if (backend != mBackend ||
                        (mImguiTexture != 0 && instance->find_texture(TEXTURE_ID) != mTexture)) {
                        // Another renderer (an engine restart): what the last one held went with it.
                        mBackend = backend;
                        mTexture = {};
                        mImguiTexture = 0;
                        mUploaded = false;
                    }
                    if (!mUploaded) {
                        mUploaded = true;
                        mTexture = instance->upload_texture(TEXTURE_ID, *mPicture);
                        mImguiTexture = mTexture.is_valid() ? backend->register_texture(mTexture) : 0;
                    }
                    return mImguiTexture != 0 && instance->is_texture_ready(mTexture) ? mImguiTexture : 0;
                }

                void clear(editor_context &context) {
                    renderer::renderer *instance = context.renderer();
                    if (mImguiTexture != 0 && instance != nullptr && instance->imgui() == mBackend) {
                        instance->imgui()->unregister_texture(mImguiTexture);
                        instance->release_texture(mTexture);
                    }
                    mRead.reset();
                    mPixels.reset();
                    mPicture.reset();
                    mFailed = false;
                    mTexture = {};
                    mImguiTexture = 0;
                    mUploaded = false;
                }

            private:
                [[nodiscard]] bool start(editor_context &context, const assets::asset_id &id, const math::vec2 &room) {
                    auto *jobs = context.engine_context().jobs;
                    const auto *database = context.asset_database();
                    const auto file = database != nullptr ? database->find(id) : std::nullopt;
                    const auto path = file ? database->file_path_of(id) : std::nullopt;
                    if (jobs == nullptr || !path) {
                        return false;
                    }
                    const auto *files = dynamic_cast<const core::vfs::native_file_system *>(
                      database->mounts()[file->mountIndex].fileSystem
                    );
                    if (files == nullptr) {
                        return false;
                    }
                    mRead = std::make_shared<sheet_read>();
                    // LOW: a main-thread wait never runs it inside a frame. The job owns all it needs, so the window
                    // may close while it runs.
                    (void) jobs->schedule([answer = mRead, root = files->root(), path = *path, room] {
                        if (core::jobs::is_main_thread()) {
                            answer->skipped = true;
                        } else {
                            (void) read_sheet_picture(root, path, room, *answer).has_value();
                        }
                        answer->ready.store(true, std::memory_order_release);
                    }, core::jobs::job_priority::LOW);
                    return true;
                }
        };

        /// <summary>
        /// Where the picture lies in the window, and a cell on it.
        /// </summary>
        struct sheet_view {
            math::vec2 origin = {};
            f32 scale = 1.0f;

            [[nodiscard]] math::vec2 at(u32 x, u32 y) const noexcept {
                return math::vec2(
                  std::round(origin.x + static_cast<f32>(x) * scale),
                  std::round(origin.y + static_cast<f32>(y) * scale)
                );
            }

            [[nodiscard]] kit::rect cell(const renderer::sprite_grid &grid, u32 index) const noexcept {
                const u32 left = grid.margin + index % grid.columns * (grid.width + grid.spacing);
                const u32 top = grid.margin + index / grid.columns * (grid.height + grid.spacing);
                return kit::rect{at(left, top), at(left + grid.width, top + grid.height)};
            }

            /// <summary>
            /// The cell under a point of the window. None between two cells, and none on what is left over.
            /// </summary>
            [[nodiscard]] std::optional<u32> cell_at(
              const renderer::sprite_grid &grid,
              const math::vec2 &point
            ) const noexcept {
                const auto along = [&grid](f32 place, u32 size, u32 count) -> std::optional<u32> {
                    const f32 inside = place - static_cast<f32>(grid.margin);
                    const f32 step = static_cast<f32>(size + grid.spacing);
                    if (inside < 0.0f || inside >= step * static_cast<f32>(count)) {
                        return std::nullopt;
                    }
                    const f32 index = std::floor(inside / step);
                    if (inside - index * step >= static_cast<f32>(size)) {
                        return std::nullopt;
                    }
                    return static_cast<u32>(index);
                };
                const math::vec2 place = (point - origin) / scale;
                const auto column = along(place.x, grid.width, grid.columns);
                const auto row = along(place.y, grid.height, grid.rows);
                if (!column || !row) {
                    return std::nullopt;
                }
                return *row * grid.columns + *column;
            }
        };

        // The squares behind the clear parts of a picture, counted from the cell's own corner.
        void paint_sheet_cell(
          const kit::painter &paint,
          const kit::rect &cell,
          const theme_colour &dark,
          const theme_colour &light
        ) {
            const f32 side = sheet_px(SHEET_SQUARE);
            paint.fill_colour(cell, dark);
            if (std::min(cell.width(), cell.height()) < side) {
                return;
            }
            bool odd = true;
            for (f32 y = cell.min.y; y < cell.max.y; y += side) {
                for (f32 x = cell.min.x + (odd ? side : 0.0f); x < cell.max.x; x += 2.0f * side) {
                    const math::vec2 end(std::min(x + side, cell.max.x), std::min(y + side, cell.max.y));
                    paint.fill_colour({math::vec2(x, y), end}, light);
                }
                odd = !odd;
            }
        }

        // Slanting lines over a part of the picture that no cell takes, veiled so that they stay behind the cells.
        void paint_unused(const kit::painter &paint, const kit::rect &area, const math::vec2 &origin) {
            if (area.empty()) {
                return;
            }
            constexpr u8 VEIL = 148;
            const kit::clip_scope clip(paint, area);
            const f32 step = sheet_px(SHEET_SQUARE);
            const f32 height = area.height();
            // The lines of both parts meet, so they are counted from the picture's corner.
            const f32 shift = std::fmod((area.min.x - origin.x) - (area.min.y - origin.y), step);
            for (f32 x = area.min.x - std::ceil(height / step) * step - shift; x < area.max.x; x += step) {
                paint.line({x, area.min.y}, {x + height, area.max.y}, kit::colour_token::WARNING);
            }
            theme_colour veil = kit::require_kit().tokens().colour(kit::colour_token::OVERLAY);
            veil.a = VEIL;
            paint.fill_colour(area, veil);
        }

        /*---------------------------------------------------------------*/
        // Pieces of the window

        // The room for the window's next block. What stands in it is placed by hand.
        [[nodiscard]] kit::rect sheet_block(std::string_view key, f32 width, f32 height) {
            const auto area = kit::rect::at(kit::layout_cursor(), math::vec2(width, height));
            const kit::widget_scope block(key, area, SHEET_BLOCK);
            return area;
        }

        // Resting the pointer on a label that is cut shows all of it.
        void sheet_label(const kit::label_props &props, const kit::rect &area) {
            kit::label(props, area);
            if (kit::cuts_text(kit::require_kit().metrics().measure(props.role, props.text).x, area.width())) {
                (void) kit::tooltip(props.text);
            }
        }

        void sheet_note(std::string_view text, const kit::rect &area) {
            if (!text.empty()) {
                sheet_label({.text = text, .colour = kit::colour_token::MUTED, .align = kit::text_align::RIGHT}, area);
            }
        }

        // The columns of a clip, counted from the right end of its line. The name takes what is left of them.
        [[nodiscard]] kit::rect clip_slot(const kit::rect &line, f32 from, f32 to) {
            return kit::rect{{line.max.x - sheet_px(from), line.min.y}, {line.max.x - sheet_px(to), line.max.y}};
        }

        [[nodiscard]] kit::rect clip_name_slot(const kit::rect &line) {
            return kit::rect{line.min, {line.max.x - sheet_px(311.0f), line.max.y}};
        }

        // What of the picture is left over, as the drawing under it shows.
        [[nodiscard]] std::string unused_text(const renderer::sprite_grid &grid) {
            const std::string right = std::format("{} px on the right", grid.unusedRight);
            const std::string bottom = std::format("{} px at the bottom", grid.unusedBottom);
            if (grid.unusedRight == 0 && grid.unusedBottom == 0) {
                return {};
            }
            if (grid.unusedBottom == 0) {
                return right + " will be ignored.";
            }
            if (grid.unusedRight == 0) {
                return bottom + " will be ignored.";
            }
            return std::format("{} and {} will be ignored.", right, bottom);
        }
    }

    struct sprite_sheet_window::state {
        struct clip_row {
            u64 key = 0;                                // stays with the clip when one before it goes
            std::string name = {};
            i64 first = 1;
            i64 last = 1;
            i64 fps = 12;
        };

        // The picture as it was when the window opened. Apply only writes while it still is.
        struct opened_picture {
            std::filesystem::path project = {};
            assets::asset_id id = {};
            std::string name = {};
            std::string path = {};
            std::string importer = {};
            core::json::document settings = core::json::document::object();
            core::vfs::file_stat source = {};
        };

        std::optional<opened_picture> picture = std::nullopt;   // empty: the window is closed, or closes next
        bool requested = false;
        sheet_preview preview = {};

        // The cut as the person sees it. Each way to cut keeps its own numbers.
        bool cellSize = false;
        i64 columns = 1;
        i64 rows = 1;
        i64 cellWidth = 32;
        i64 cellHeight = 32;
        i64 margin = 0;
        i64 spacing = 0;
        std::vector<std::string> names = {};            // by frame; empty: the frame has its number for a name
        std::vector<clip_row> clips = {};
        u64 lastKey = 0;
        u64 newClip = 0;                                // the clip whose name is to be typed next
        u32 frame = 0;

        // What check() found out about it.
        bool checked = false;
        std::optional<renderer::sprite_grid> grid = std::nullopt;
        u32 count = 0;
        std::string problem = {};

        std::string failure = {};                       // of the last import, until something is changed
        std::string blocked = {};                       // the picture is another one now; nothing can be applied
        bool applying = false;
        u32 saidFor = 0;                                // the frames that have shown that it is

        void changed() {
            checked = false;
            failure.clear();
        }

        /*---------------------------------------------------------------*/
        // The setting

        void load(const core::json::value &setting) {
            const auto stored = renderer::sprite_sheet::from_json(setting);
            if (!stored.has_value()) {
                return;     // not cut yet
            }
            const auto &cut = stored.value();
            cellSize = cut.cellSize;
            if (cellSize) {
                cellWidth = cut.x;
                cellHeight = cut.y;
            } else {
                columns = cut.x;
                rows = cut.y;
            }
            margin = cut.margin;
            spacing = cut.spacing;
            // The setting names every frame as soon as one has a name; those with their numbers have none here.
            names = cut.names;
            for (usize index = 0; index < names.size(); ++index) {
                if (names[index] == numbered_frame(index)) {
                    names[index].clear();
                }
            }
            for (const auto &clip : cut.clips) {
                clips.push_back({++lastKey, clip.name, clip.first, clip.last, clip.fps});
            }
        }

        [[nodiscard]] std::string frame_name(usize index) const {
            return index < names.size() && !names[index].empty() ? names[index] : numbered_frame(index);
        }

        [[nodiscard]] renderer::sprite_sheet numbers() const {
            renderer::sprite_sheet cut = {};
            cut.cellSize = cellSize;
            cut.x = static_cast<u32>(cellSize ? cellWidth : columns);
            cut.y = static_cast<u32>(cellSize ? cellHeight : rows);
            cut.margin = static_cast<u32>(cellSize ? margin : 0);
            cut.spacing = static_cast<u32>(cellSize ? spacing : 0);
            return cut;
        }

        [[nodiscard]] renderer::sprite_sheet sheet() const {
            auto cut = numbers();
            // Names of frames this cut no longer has stay here until the window closes, as the next one may.
            const auto used = std::span(names).first(std::min<usize>(names.size(), count));
            if (std::ranges::any_of(used, [](const std::string &name) { return !name.empty(); })) {
                cut.names.reserve(count);
                for (usize index = 0; index < count; ++index) {
                    cut.names.push_back(frame_name(index));
                }
            }
            for (const auto &clip : clips) {
                cut.clips.push_back({
                  clip.name, static_cast<u32>(clip.first), static_cast<u32>(clip.last), static_cast<u32>(clip.fps)
                });
            }
            return cut;
        }

        [[nodiscard]] core::json::document option() const {
            auto value = sheet_document(sheet());
            // An import merges its options into the stored settings, so it has to be told what the new cut leaves out.
            const auto stored = picture->settings.root()["spriteSheet"];
            for (const auto &member : stored.members()) {
                if (!value.root().contains(member.key)) {
                    value.set_null(member.key);
                }
            }
            return value;
        }

        void check() {
            if (checked) {
                return;
            }
            checked = true;
            grid.reset();
            count = 0;
            problem.clear();
            const auto pixels = preview.pixels();
            if (pixels) {
                const auto cut = numbers().layout(pixels->x, pixels->y);
                if (!cut.has_value()) {
                    problem = sheet_sentence(cut.get_error().message());
                    return;
                }
                grid = cut.value();
                count = grid->columns * grid->rows;
            } else if (preview.failed()) {
                // The import counts the cells. Here only a grid says how many there are, and names that were given.
                const i64 cells = cellSize ? static_cast<i64>(names.size()) : columns * rows;
                count = static_cast<u32>(std::min<i64>(cells, renderer::sprite_sheet::MAX_FRAMES));
            } else {
                return;
            }
            frame = std::min(frame, std::max(count, 1u) - 1);
            for (const auto &clip : clips) {
                if (clip.last < clip.first) {
                    problem = std::format("Clip '{}' ends before it starts.", clip.name);
                    return;
                }
            }
            const auto cut = sheet();
            const auto valid = renderer::sprite_sheet::from_json(sheet_document(cut).root());
            if (!valid.has_value()) {
                problem = sheet_sentence(valid.get_error().message());
                return;
            }
            if (pixels) {
                const auto fits = cut.layout(pixels->x, pixels->y);
                if (!fits.has_value()) {
                    problem = sheet_sentence(fits.get_error().message());
                }
            }
        }

        [[nodiscard]] bool ready() const {
            return picture.has_value() && checked && !applying && blocked.empty() && problem.empty() &&
              (grid.has_value() || preview.failed());
        }

        // Why the picture is not the one this window was opened for, or nothing.
        [[nodiscard]] std::string changed_meanwhile(editor_context &context) const {
            const auto &seen = *picture;
            const auto *database = sheet_project(context) == seen.project ? context.asset_database() : nullptr;
            const auto file = database != nullptr ? database->find(seen.id) : std::nullopt;
            if (file && file->relativePath != seen.path) {
                return std::format(
                  "{} was renamed or moved. Nothing was applied. Open this window again to cut it.", seen.name
                );
            }
            const auto path = file ? database->asset_path_of(seen.id) : std::nullopt;
            const auto source = path ? std::optional(context.filesystem().stat(*path)) : std::nullopt;
            if (!source || !source->has_value() || !source->value().isRegular) {
                return std::format("{} was deleted or moved. Nothing was applied.", seen.name);
            }
            if (source->value().size != seen.source.size ||
                source->value().writeTimeNanoseconds != seen.source.writeTimeNanoseconds) {
                return std::format(
                  "{} has changed since this window opened. Nothing was applied. Open the window again to cut it.",
                  seen.name
                );
            }
            const auto meta = database->read_meta(seen.id);
            if (!meta.has_value() || meta.value().id != seen.id || meta.value().importerId != seen.importer ||
                assets::canonical_settings_hash(meta.value().settings.root()) !=
                  assets::canonical_settings_hash(seen.settings.root())) {
                return std::format(
                  "The import settings of {} have changed since this window opened. Nothing was applied. "
                  "Open the window again to cut it.",
                  seen.name
                );
            }
            return {};
        }

        void apply(editor_context &context) {
            check();
            if (!ready()) {
                return;
            }
            failure.clear();
            blocked = changed_meanwhile(context);
            applying = blocked.empty();
            saidFor = 0;
        }

        /*---------------------------------------------------------------*/
        // The window

        void number(std::string_view key, i64 &value, i64 least, i64 most, const kit::rect &area) {
            i64 edited = value;
            (void) kit::number_field(key, edited, {
              .speed = 0.1,
              .minimum = static_cast<f64>(least),
              .maximum = static_cast<f64>(most),
              .height = kit::field_height::REGULAR
            }, area);
            edited = std::clamp(edited, least, most);
            if (edited != value) {
                value = edited;
                changed();
            }
        }

        void name_field(std::string_view key, std::string &value, bool takeFocus, const kit::rect &area) {
            std::string edited = value;
            (void) kit::text_field(key, edited, {
              .height = kit::field_height::REGULAR, .takeFocus = takeFocus, .live = true
            }, area);
            if (edited != value) {
                value = std::move(edited);
                changed();
            }
        }

        // The file and its size, at the right end of the title's line.
        void draw_subject(f32 width) const {
            constexpr f32 TITLE_SCALE = 1.25f;          // of a prompt's title over HEADING
            const kit::layout_guard below;
            const auto &metrics = kit::require_kit().metrics();
            const f32 height = sheet_px(kit::PROMPT_TITLE_HEIGHT);
            const f32 gap = sheet_px(14.0f);
            const math::vec2 corner = kit::layout_cursor() - math::vec2(0.0f, sheet_px(SHEET_GAP) + height);
            const f32 left = corner.x + metrics.measure(kit::type_role::HEADING, TITLE).x * TITLE_SCALE + gap;
            f32 right = corner.x + width;
            if (const auto pixels = preview.pixels()) {
                const std::string size = std::format("{} × {} px", pixels->x, pixels->y);
                const f32 room = std::ceil(metrics.measure(kit::type_role::BODY, size).x);
                sheet_note(size, kit::rect::at({right - room, corner.y}, {room, height}));
                right -= room + gap;
            }
            sheet_note(picture->name, {{left, corner.y}, {std::max(left + 1.0f, right), corner.y + height}});
        }

        // The other way to cut starts from the same cells while there are any.
        void cut_by(bool cells) {
            if (grid && cells) {
                cellWidth = grid->width;
                cellHeight = grid->height;
                margin = 0;
                spacing = 0;
            } else if (grid) {
                columns = grid->columns;
                rows = grid->rows;
            }
            cellSize = cells;
            changed();
        }

        void draw_numbers(f32 width) {
            constexpr i64 MOST = 16384;
            constexpr std::array<std::string_view, 2> WAYS = {"Grid", "Cell Size"};
            const f32 height = kit::require_kit().tokens().px(kit::metric::CONTROL_HEIGHT);
            const f32 pitch = height + sheet_px(SHEET_ROW_GAP);
            const auto area = sheet_block("cut", width, cellSize ? pitch + height : height);
            const kit::layout_guard below;
            const auto slot = [&](f32 row, f32 x, f32 room) {
                return kit::rect::at(area.min + math::vec2(sheet_px(x), row * pitch), {sheet_px(room), height});
            };
            const auto rest = [&](f32 row, f32 x) {
                const f32 left = area.min.x + sheet_px(x);
                return kit::rect::at({left, area.min.y + row * pitch}, {std::max(1.0f, area.max.x - left), height});
            };

            kit::label({.text = "Cut By"}, slot(0.0f, 0.0f, 44.0f));
            usize way = cellSize ? 1 : 0;
            const bool other = kit::enum_field("cut_by", way, {
              .names = WAYS, .height = kit::field_height::REGULAR
            }, slot(0.0f, 46.0f, 100.0f)).committed;
            if (cellSize) {
                kit::label({.text = "Width"}, slot(0.0f, 160.0f, 58.0f));
                number("width", cellWidth, 1, MOST, slot(0.0f, 220.0f, 46.0f));
                kit::label({.text = "Height"}, slot(0.0f, 278.0f, 59.0f));
                number("height", cellHeight, 1, MOST, slot(0.0f, 339.0f, 46.0f));
                kit::label({.text = "Margin"}, slot(1.0f, 160.0f, 58.0f));
                number("margin", margin, 0, MOST, slot(1.0f, 220.0f, 46.0f));
                kit::label({.text = "Spacing"}, slot(1.0f, 278.0f, 59.0f));
                number("spacing", spacing, 0, MOST, slot(1.0f, 339.0f, 46.0f));
                sheet_note(grid ? std::format("{} × {} frames", grid->columns, grid->rows) : "", rest(0.0f, 391.0f));
                sheet_note("Pixels", rest(1.0f, 391.0f));
            } else {
                kit::label({.text = "Columns"}, slot(0.0f, 160.0f, 58.0f));
                number("columns", columns, 1, MOST, slot(0.0f, 220.0f, 46.0f));
                kit::label({.text = "Rows"}, slot(0.0f, 278.0f, 37.0f));
                number("rows", rows, 1, MOST, slot(0.0f, 317.0f, 46.0f));
                if (grid) {
                    std::string size = std::format("{} × {} px", grid->width, grid->height);
                    // Beside more than six digits there is no room for the last words.
                    constexpr usize ROOMY = std::string_view("512 × 512 px").size();
                    if (size.size() <= ROOMY) {
                        size += " per frame";
                    }
                    sheet_note(size, rest(0.0f, 369.0f));
                }
            }
            if (other) {
                cut_by(way == 1);
            }
        }

        // The preview gets lower before the window has to scroll.
        [[nodiscard]] f32 preview_room() const {
            f32 others = SHEET_OTHER_ROWS + (cellSize ? SHEET_CELL_ROWS : 0.0f);
            if (!clips.empty()) {
                const f32 listed = std::min(static_cast<f32>(clips.size()), SHEET_CLIPS_SHOWN);
                others += SHEET_CAPTIONS + listed * SHEET_CLIP_PITCH;
            }
            return std::clamp(
              kit::panel_shell::prompt_room() - sheet_px(others),
              sheet_px(SHEET_PREVIEW_LEAST),
              sheet_px(SHEET_PREVIEW_MOST)
            );
        }

        void draw_preview(editor_context &context, f32 width) {
            const f32 room = preview_room();
            const auto pixels = preview.pixels();
            if (!pixels) {
                const auto area = sheet_block("cells", width, preview.failed() ? sheet_px(SHEET_PREVIEW_LEAST) : room);
                const kit::layout_guard below;
                sheet_label({
                  .text = preview.failed() ? "This picture can't be shown. You can still cut it by numbers." :
                    "Reading the picture...",
                  .colour = kit::colour_token::MUTED,
                  .align = kit::text_align::CENTRE
                }, area);
                return;
            }

            const auto &tokens = kit::require_kit().tokens();
            const math::vec2 whole(static_cast<f32>(pixels->x), static_cast<f32>(pixels->y));
            const f32 scale = std::min(width / whole.x, room / whole.y);
            const f32 height = std::max(std::round(whole.y * scale), tokens.px(kit::metric::CONTROL_HEIGHT));
            const auto block = kit::rect::at(kit::layout_cursor(), math::vec2(width, height));
            const math::vec2 place(
              std::round(block.min.x + (width - whole.x * scale) * 0.5f),
              std::round(block.min.y + (height - whole.y * scale) * 0.5f)
            );
            const sheet_view view = {.origin = place, .scale = scale};
            {
                kit::widget_scope scope("cells", block, {.focusable = false});
                scope.describe(
                  kit::colour_token::OVERLAY, kit::colour_token::CONTROL_LINE, kit::colour_token::CLEAR,
                  kit::type_role::BODY
                );
                paint_picture(context, scope.paint(), view, {place, view.at(pixels->x, pixels->y)});
                const auto mouse = kit::mouse_position();
                if (scope.pressed() && grid && mouse) {
                    frame = view.cell_at(*grid, *mouse).value_or(frame);
                }
            }
            const kit::layout_guard below;
            draw_badges(view);
        }

        void paint_picture(
          editor_context &context,
          const kit::painter &paint,
          const sheet_view &view,
          const kit::rect &area
        ) {
            const auto &tokens = kit::require_kit().tokens();
            const f32 line = tokens.px(kit::metric::LINE_WIDTH);
            const theme_colour &accent = tokens.colour(kit::colour_token::ACCENT);
            const theme_colour &dark = tokens.colour(kit::colour_token::CONTROL);
            const theme_colour light = mix_theme_colours(dark, tokens.colour(kit::colour_token::CONTROL_LINE), 0.65f);
            constexpr f32 TINT = 0.16f;
            theme_colour ground = tokens.colour(kit::colour_token::OVERLAY);
            ground.a = 255;
            paint.fill_colour(area, ground);
            if (!grid) {
                paint_sheet_cell(paint, area, dark, light);
            }
            for (u32 index = 0; grid && index < count; ++index) {
                const bool selected = index == frame;
                paint_sheet_cell(
                  paint,
                  view.cell(*grid, index),
                  selected ? mix_theme_colours(dark, accent, TINT) : dark,
                  selected ? mix_theme_colours(light, accent, TINT) : light
                );
            }
            paint.image(preview.texture(context), area, math::vec2(0.0f, 0.0f), math::vec2(1.0f, 1.0f));
            if (!grid) {
                paint.stroke(area, kit::colour_token::CONTROL_LINE);
                return;
            }

            const math::vec2 end = view.cell(*grid, count - 1).max;
            if (grid->unusedRight != 0) {
                paint_unused(paint, {{end.x, area.min.y}, area.max}, area.min);
            }
            if (grid->unusedBottom != 0) {
                const f32 right = grid->unusedRight != 0 ? end.x : area.max.x;
                paint_unused(paint, {{area.min.x, end.y}, {right, area.max.y}}, area.min);
            }
            paint.stroke(area, kit::colour_token::CONTROL_LINE);
            const kit::rect chosen = view.cell(*grid, frame);
            if (std::min(chosen.width(), chosen.height()) >= sheet_px(SHEET_SQUARE)) {
                for (u32 index = 0; index < count; ++index) {
                    kit::rect cell = view.cell(*grid, index);
                    if (grid->spacing == 0) {
                        // Neighbours share the line between them.
                        cell.max = {std::min(cell.max.x + line, area.max.x), std::min(cell.max.y + line, area.max.y)};
                    }
                    paint.stroke(cell, kit::colour_token::FAINT);
                }
            }
            paint.stroke(chosen, kit::colour_token::ACCENT, 0.0f, 2.0f * line);
        }

        // The numbers on the cells. None has one where the longest does not fit.
        void draw_badges(const sheet_view &view) const {
            if (!grid) {
                return;
            }
            const auto &kit = kit::require_kit();
            const f32 inset = sheet_px(5.0f);
            const auto badge_width = [&](std::string_view text) {
                const f32 wide = kit.metrics().measure(kit::type_role::BADGE, text).x + sheet_px(11.0f);
                return std::max(sheet_px(17.0f), std::ceil(wide));
            };
            const f32 height = sheet_px(16.0f);
            const kit::rect first = view.cell(*grid, 0);
            if (first.width() < badge_width(std::to_string(count)) + 2.0f * inset ||
                first.height() < height + 2.0f * inset) {
                return;
            }
            for (u32 index = 0; index < count; ++index) {
                const std::string text = std::to_string(index + 1);
                const bool selected = index == frame;
                const auto area = kit::rect::at(
                  view.cell(*grid, index).min + math::vec2(inset, inset), {badge_width(text), height}
                );
                {
                    kit::widget_scope badge("badge", area, SHEET_BLOCK);
                    badge.paint().fill(
                      area,
                      selected ? kit::colour_token::ACCENT_FILL : kit::colour_token::SUNKEN,
                      kit.tokens().px(kit::metric::RADIUS_CHECKBOX)
                    );
                }
                kit::label({
                  .text = text,
                  .role = kit::type_role::BADGE,
                  .colour = selected ? kit::colour_token::ACCENT_FILL_TEXT : kit::colour_token::BODY_TEXT,
                  .align = kit::text_align::CENTRE
                }, area);
            }
        }

        void draw_frame(f32 width) {
            const auto &kit = kit::require_kit();
            const f32 height = kit.tokens().px(kit::metric::CONTROL_HEIGHT);
            const auto area = sheet_block("frame", width, height);
            const kit::layout_guard below;
            const auto text_of = [this](u32 place) {
                return count == 0 ? std::string("No Frames") : std::format("Frame {} of {}", place, count);
            };
            // As wide as any frame needs, so that the arrows stay under the pointer. The digits differ in width.
            std::string longest = text_of(count);
            const auto digit_width = [&kit](char digit) {
                return kit.metrics().measure(kit::type_role::CONTROL, std::string_view(&digit, 1)).x;
            };
            constexpr std::string_view DIGITS = "0123456789";
            const char wide = *std::ranges::max_element(DIGITS, {}, digit_width);
            std::ranges::replace_if(longest, [](char letter) { return letter >= '0' && letter <= '9'; }, wide);
            const f32 widest = kit.metrics().measure(kit::type_role::CONTROL, longest).x;
            const f32 room = std::max(sheet_px(78.0f), std::ceil(widest));
            const f32 left = area.min.x + room + sheet_px(12.0f);
            const auto slot = [&](f32 x, f32 slotWidth) {
                return kit::rect::at({left + sheet_px(x), area.min.y}, {slotWidth, height});
            };
            const std::string place = text_of(frame + 1);
            kit::label({
              .text = place, .role = kit::type_role::CONTROL, .colour = kit::colour_token::STRONG
            }, kit::rect::at(area.min, {room, height}));

            const u32 shown = frame;
            const auto arrow = [&](std::string_view key, std::string_view icon, std::string_view words, f32 x) {
                const kit::button_props props = {.icon = icon, .name = words, .iconSize = kit::metric::ICON_SMALL};
                const bool pressed = kit::button(key, props, slot(x, height));
                (void) kit::tooltip(words);
                return pressed;
            };
            {
                const kit::disabled_scope first(count == 0 || shown == 0);
                if (arrow("previous", PREVIOUS_ICON, "Previous Frame", 0.0f)) {
                    --frame;
                }
            }
            {
                const kit::disabled_scope last(shown + 1 >= count);
                if (arrow("next", NEXT_ICON, "Next Frame", 31.0f)) {
                    ++frame;
                }
            }
            kit::label({.text = "Name"}, slot(74.0f, sheet_px(40.0f)));
            const kit::disabled_scope none(count == 0);
            const kit::id_scope which(u64{shown});      // an edit belongs to its frame
            std::string name = count == 0 ? std::string() : frame_name(shown);
            const f32 start = left + sheet_px(118.0f);
            const kit::rect field = {{start, area.min.y}, {std::max(start + 1.0f, area.max.x), area.max.y}};
            name_field("frame_name", name, false, field);
            if (count == 0 || name == frame_name(shown)) {
                return;
            }
            names.resize(std::max<usize>(names.size(), usize{shown} + 1));
            names[shown] = name == numbered_frame(shown) ? std::string() : std::move(name);
        }

        void add_clip() {
            const auto taken = [this](const std::string &name) {
                return std::ranges::find(clips, name, &clip_row::name) != clips.end();
            };
            usize next = clips.size() + 1;
            while (taken(std::format("Clip {}", next))) {
                ++next;
            }
            newClip = ++lastKey;
            clips.push_back({.key = newClip, .name = std::format("Clip {}", next), .last = std::max(count, 1u)});
            changed();
        }

        // The height of all clips below each other, and how much of it the list shows.
        [[nodiscard]] f32 clips_height() const {
            return static_cast<f32>(clips.size()) * sheet_px(SHEET_CLIP_PITCH) - sheet_px(SHEET_CLIP_GAP);
        }

        [[nodiscard]] static f32 clips_shown() {
            return SHEET_CLIPS_SHOWN * sheet_px(SHEET_CLIP_PITCH);
        }

        // A list that scrolls leaves its scrollbar room beside the clips.
        [[nodiscard]] f32 clip_width(f32 width) const {
            return clips_height() > clips_shown() ? width - sheet_px(SHEET_SCROLLBAR) : width;
        }

        // The line over the clips. True when another one is asked for.
        [[nodiscard]] bool draw_clips_head(f32 width) const {
            const auto &kit = kit::require_kit();
            const f32 height = kit.tokens().px(kit::metric::CONTROL_HEIGHT);
            const f32 below = clips.empty() ? 0.0f : sheet_px(SHEET_CAPTIONS);
            const auto area = sheet_block("clips", width, height + below);
            const kit::layout_guard next;
            const kit::button_props add = {.label = "Add Clip"};
            const f32 room = kit::measure(add, kit.metrics(), kit.tokens()).x;
            kit::label({
              .text = "Clips", .role = kit::type_role::HEADING, .colour = kit::colour_token::STRONG
            }, kit::rect::at(area.min, {std::max(1.0f, width - room - sheet_px(SHEET_GAP)), height}));
            if (!clips.empty()) {
                const math::vec2 corner(area.min.x, area.min.y + height + sheet_px(5.0f));
                const auto line = kit::rect::at(corner, {clip_width(width), sheet_px(17.0f)});
                const auto caption = [](std::string_view text, const kit::rect &place) {
                    kit::label({text, kit::type_role::CAPTION, kit::colour_token::MUTED}, place);
                };
                caption("Name", clip_name_slot(line));
                caption("First Frame", clip_slot(line, 303.0f, 211.0f));
                caption("Last Frame", clip_slot(line, 203.0f, 111.0f));
                caption("FPS", clip_slot(line, 103.0f, 34.0f));
            }
            const kit::disabled_scope full(clips.size() >= renderer::sprite_sheet::MAX_CLIPS);
            return kit::button("add_clip", add, kit::rect::at({area.max.x - room, area.min.y}, {room, height}));
        }

        void draw_clips(f32 width) {
            constexpr i64 MOST_FRAMES = renderer::sprite_sheet::MAX_FRAMES;
            constexpr i64 MOST_FPS = 120;
            const f32 height = kit::require_kit().tokens().px(kit::metric::CONTROL_HEIGHT);
            const f32 whole = clips_height();
            kit::detail::set_line_gap(0.0f);
            const kit::detail::prompt_box box(whole, clips_shown(), math::vec2(0.0f, 0.0f), 0.0f);
            if (!box.open()) {
                return;
            }
            const kit::layout_guard below;
            const auto list = kit::rect::at(box.origin(), {width, whole});
            {
                // The rows stand on the window itself, not on the darker ground of a prompt's box.
                const kit::widget_scope ground("clip_rows", list, SHEET_BLOCK);
                ground.paint().fill(list, kit::colour_token::PANEL);
            }
            std::optional<u64> gone = std::nullopt;
            f32 top = list.min.y;
            for (auto &clip : clips) {
                const kit::id_scope which(clip.key);
                const auto line = kit::rect::at({list.min.x, top}, {clip_width(width), height});
                top += sheet_px(SHEET_CLIP_PITCH);
                const bool added = clip.key == newClip;
                if (added) {
                    kit::detail::prompt_box::reveal(line);
                    newClip = 0;
                }
                name_field("clip_name", clip.name, added, clip_name_slot(line));
                number("first", clip.first, 1, MOST_FRAMES, clip_slot(line, 303.0f, 211.0f));
                number("last", clip.last, 1, MOST_FRAMES, clip_slot(line, 203.0f, 111.0f));
                number("fps", clip.fps, 1, MOST_FPS, clip_slot(line, 103.0f, 34.0f));
                if (kit::icon_button("delete", {
                      .icon = DELETE_ICON,
                      .label = "Delete Clip",
                      .iconSize = kit::metric::ICON,
                      .iconColour = kit::colour_token::MUTED
                    }, clip_slot(line, 26.0f, 0.0f))) {
                    gone = clip.key;
                }
                (void) kit::tooltip("Delete Clip");
            }
            if (gone) {
                std::erase_if(clips, [&gone](const clip_row &clip) { return clip.key == *gone; });
                changed();
            }
        }

        void draw_contents(editor_context &context) {
            add_sheet_icons();
            const f32 width = std::max(1.0f, kit::available_width());
            if (preview.read(context, picture->id, math::vec2(width, sheet_px(SHEET_PREVIEW_MOST)))) {
                checked = false;
            }
            check();
            {
                const kit::disabled_scope busy(applying);
                draw_subject(width);
                draw_numbers(width);
                draw_preview(context, width);
                if (const std::string unused = grid ? unused_text(*grid) : std::string(); !unused.empty()) {
                    kit::label({.text = unused, .colour = kit::colour_token::WARNING});
                }
                draw_frame(width);
                {
                    const f32 line = kit::require_kit().tokens().px(kit::metric::LINE_WIDTH);
                    const auto area = kit::rect::at(kit::layout_cursor(), {width, line});
                    const kit::widget_scope rule("rule", area, SHEET_BLOCK);
                    rule.paint().fill(area, kit::colour_token::LINE);
                }
                const bool another = draw_clips_head(width);
                if (!clips.empty()) {
                    draw_clips(width);
                }
                if (another) {
                    add_clip();
                }
            }
            check();
            if (applying) {
                support::hint_line(std::format("Importing {}...", picture->name));
                ++saidFor;
                return;
            }
            support::problem_line(!blocked.empty() ? blocked : !problem.empty() ? problem : failure);
        }

        static constexpr std::string_view TITLE = "Cut Sprite Sheet";
    };

    sprite_sheet_window::sprite_sheet_window() :
        mState(std::make_unique<state>()) {}

    // The picture stays with the renderer, which may be gone by now: the panel goes with its layer.
    sprite_sheet_window::~sprite_sheet_window() = default;

    void sprite_sheet_window::open(
      editor_context &context,
      const assets::asset_id &picture,
      const core::json::document &waiting
    ) {
        const auto *database = context.asset_database();
        const auto file = database != nullptr ? database->find(picture) : std::nullopt;
        const auto path = file ? database->asset_path_of(picture) : std::nullopt;
        if (!path) {
            return;
        }
        mState->preview.clear(context);
        mState = std::make_unique<state>();
        state::opened_picture &seen = mState->picture.emplace(state::opened_picture{});
        seen.project = sheet_project(context);
        seen.id = picture;
        seen.path = file->relativePath;
        seen.name = seen.path.substr(seen.path.rfind('/') + 1);
        seen.importer = file->importerId;
        if (const auto source = context.filesystem().stat(*path); source.has_value()) {
            seen.source = source.value();
        }
        if (auto meta = database->read_meta(picture); meta.has_value()) {
            seen.settings = std::move(meta.value().settings);
        }
        auto settings = seen.settings;
        (void) settings.merge_patch(waiting);
        mState->load(settings.root()["spriteSheet"]);
        mState->requested = true;
    }

    void sprite_sheet_window::draw(editor_context &context) {
        auto &data = *mState;
        if (std::exchange(data.requested, false) && data.picture) {
            kit::open_popup(KEY);
        }
        kit::modal_dialog dialog(KEY, {.minWidth = SHEET_WINDOW_WIDTH, .prompt = true});
        if (!dialog.open()) {
            if (!kit::is_popup_open(KEY)) {
                data.picture.reset();
            }
            return;
        }
        if (!data.picture || data.picture->project != sheet_project(context)) {
            data.picture.reset();
            dialog.close();
            return;
        }
        prompt question(state::TITLE);
        // Enter ends the edit of a number here. It must not import the picture on the way.
        question.set_enter_presses(false);
        question.add_widgets([&] {
            data.draw_contents(context);
            question.set_button_enabled(APPLY, data.ready());
        });
        question.add_button(APPLY, button_look::PRIMARY, [&] {
            data.apply(context);
            return false;
        }, data.ready());
        question.add_button("Cancel");
        if (question.draw(dialog)) {
            data.picture.reset();
            dialog.close();
        }
    }

    void sprite_sheet_window::update(editor_context &context, const import_cut &import) {
        auto &data = *mState;
        if (!data.picture) {
            data.preview.clear(context);
            return;
        }
        // The prompt grows by the line that names the import in one frame, and shows it whole in the next.
        if (!data.applying || data.saidFor < 2) {
            return;
        }
        data.applying = false;
        data.blocked = data.changed_meanwhile(context);
        if (!data.blocked.empty()) {
            return;
        }
        const std::string problem = import(data.picture->id, data.option());
        if (problem.empty()) {
            data.picture.reset();
        } else {
            data.failure = sheet_sentence(problem);
        }
    }

    void sprite_sheet_window::discard() noexcept {
        mState->picture.reset();
    }
}

#endif
