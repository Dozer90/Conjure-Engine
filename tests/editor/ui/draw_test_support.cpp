#include "conjure/testing/doctest.h"

#include "ui/draw_test_support.h"
#include "kit/support/kit_test_support.h"
#include "ui/font_test_support.h"

#include "editor/kit/text/font_loader.h"
#include "editor/kit/typography.h"
#include "editor/ui/ui_common.h"

#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace conjure;

namespace {
    // What a test copied; ui_kit installs the clipboard that reads and writes it.
    std::string sClipboard = {};

    /// <summary>
    /// Pieces of a line merged where their spans down touch or overlap, top to bottom.
    /// </summary>
    [[nodiscard]] std::vector<editor::kit::rect> merged_runs(std::vector<editor::kit::rect> pieces) {
        std::sort(pieces.begin(), pieces.end(), [](const editor::kit::rect &a, const editor::kit::rect &b) {
            return a.min.y < b.min.y;
        });
        std::vector<editor::kit::rect> runs = {};
        for (const editor::kit::rect &piece : pieces) {
            if (!runs.empty() && piece.min.y <= runs.back().max.y) {
                editor::kit::rect &run = runs.back();
                run.min.x = std::min(run.min.x, piece.min.x);
                run.max.x = std::max(run.max.x, piece.max.x);
                run.max.y = std::max(run.max.y, piece.max.y);
                continue;
            }
            runs.push_back(piece);
        }
        return runs;
    }
}

namespace editor_test {

    ImU32 packed_colour(const editor::theme_colour &colour) noexcept {
        return IM_COL32(colour.r, colour.g, colour.b, colour.a);
    }

    ImVec4 style_colour_of(const editor::theme_colour &colour) noexcept {
        return ImVec4(
          static_cast<f32>(colour.r) / 255.0f,
          static_cast<f32>(colour.g) / 255.0f,
          static_cast<f32>(colour.b) / 255.0f,
          static_cast<f32>(colour.a) / 255.0f
        );
    }

    ImFont *mono_font() noexcept {
        if (ImGui::GetCurrentContext() == nullptr) {
            return nullptr;
        }
        const ImFontAtlas *atlas = ImGui::GetIO().Fonts;
        if (atlas == nullptr || !atlas->IsBuilt()) {
            return nullptr;
        }
        for (ImFont *font : atlas->Fonts) {
            // ImFontConfig::Name is a fixed char array; the loader writes the tag at its start.
            if (font != nullptr && font->Sources != nullptr &&
                std::string_view(font->Sources->Name).starts_with(editor::kit::text::MONO_FONT_TAG)) {
                return font;
            }
        }
        return nullptr;
    }

    ImGuiWindow *find_window_containing(std::string_view part) {
        for (ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
            if (std::string_view(window->Name).find(part) != std::string_view::npos) {
                return window;
            }
        }
        return nullptr;
    }

    usize count_vertices(const ImGuiWindow *window, const editor::theme_colour &colour) {
        if (window == nullptr || window->DrawList == nullptr) {
            return 0;
        }
        const ImU32 packed = packed_colour(colour);
        usize count = 0;
        for (const ImDrawVert &vertex : window->DrawList->VtxBuffer) {
            count += vertex.col == packed ? 1 : 0;
        }
        return count;
    }

    editor::kit::rect drawn_in(
      const ImGuiWindow *window,
      const editor::theme_colour &colour,
      const editor::kit::rect &area
    ) {
        editor::kit::rect found = {};
        if (window == nullptr || window->DrawList == nullptr) {
            return found;
        }
        const ImU32 packed = packed_colour(colour);
        bool any = false;
        for (const ImDrawVert &vertex : window->DrawList->VtxBuffer) {
            const math::vec2 at(vertex.pos.x, vertex.pos.y);
            const bool inside = at.x >= area.min.x && at.x <= area.max.x && at.y >= area.min.y && at.y <= area.max.y;
            if (vertex.col != packed || !inside) {
                continue;
            }
            found.min = any ? math::vec2(std::min(found.min.x, at.x), std::min(found.min.y, at.y)) : at;
            found.max = any ? math::vec2(std::max(found.max.x, at.x), std::max(found.max.y, at.y)) : at;
            any = true;
        }
        return found;
    }

    editor::kit::colour_token title_sign(std::string_view dialog) {
        const editor::kit::kit_context &kit = CONJURE_REQUIRE_NOT_NULL(editor::kit::current());
        const editor::kit::rect title = CONJURE_REQUIRE_NOT_NULL(kit.record().find(dialog)).bounds;
        const ImGuiWindow &window = CONJURE_REQUIRE_NOT_NULL(ImGui::GetTopMostPopupModal());
        for (const auto colour : {editor::kit::colour_token::WARNING, editor::kit::colour_token::ERR}) {
            if (!drawn_in(&window, kit.tokens().colour(colour), title).empty()) {
                return colour;
            }
        }
        return editor::kit::colour_token::CLEAR;
    }

    std::vector<editor::kit::rect> drawn_runs(
      const ImDrawList &drawList,
      const editor::theme_colour &colour,
      f32 left,
      f32 right
    ) {
        const ImU32 packed = packed_colour(colour);
        std::vector<editor::kit::rect> pieces = {};
        for (const ImDrawCmd &command : drawList.CmdBuffer) {
            if (command.UserCallback != nullptr) {
                continue;
            }
            const ImVec4 &clip = command.ClipRect;
            for (u32 index = 0; index + 2 < command.ElemCount; index += 3) {
                std::array<ImVec2, 3> corners = {};
                bool coloured = true;
                for (u32 corner = 0; corner < 3; ++corner) {
                    const int at = static_cast<int>(command.IdxOffset + index + corner);
                    const int vertexAt = static_cast<int>(command.VtxOffset + drawList.IdxBuffer[at]);
                    const ImDrawVert &vertex = drawList.VtxBuffer[vertexAt];
                    coloured = coloured && vertex.col == packed;
                    corners[corner] = vertex.pos;
                }
                if (!coloured) {
                    continue;
                }
                const f32 minX = std::min({corners[0].x, corners[1].x, corners[2].x});
                const f32 maxX = std::max({corners[0].x, corners[1].x, corners[2].x});
                if (minX < left || maxX > right || !(maxX > minX)) {
                    continue;
                }
                // What the clip rectangle lets through (a triangle outside it draws nothing).
                const f32 top = std::max(std::min({corners[0].y, corners[1].y, corners[2].y}), clip.y);
                const f32 bottom = std::min(std::max({corners[0].y, corners[1].y, corners[2].y}), clip.w);
                if (!(bottom > top) || maxX <= clip.x || minX >= clip.z) {
                    continue;
                }
                pieces.push_back(editor::kit::rect{math::vec2(minX, top), math::vec2(maxX, bottom)});
            }
        }
        return merged_runs(std::move(pieces));
    }

    std::vector<editor::kit::rect> drawn_runs(
      std::string_view part,
      const editor::theme_colour &colour,
      f32 left,
      f32 right
    ) {
        std::vector<editor::kit::rect> pieces = {};
        const ImGuiContext *context = ImGui::GetCurrentContext();
        if (context == nullptr) {
            return pieces;
        }
        for (const ImGuiWindow *window : context->Windows) {
            if (!window->Active || window->DrawList == nullptr || std::string_view(window->Name).find(part) ==
                std::string_view::npos) {
                continue;
            }
            const std::vector<editor::kit::rect> found = drawn_runs(*window->DrawList, colour, left, right);
            pieces.insert(pieces.end(), found.begin(), found.end());
        }
        return merged_runs(std::move(pieces));
    }

    usize count_text_vertices(const ImGuiWindow *window, const editor::theme_colour &colour) {
        if (window == nullptr || window->DrawList == nullptr) {
            return 0;
        }
        const ImU32 packed = packed_colour(colour);
        const ImVec2 white = ImGui::GetIO().Fonts->TexUvWhitePixel;
        usize count = 0;
        for (const ImDrawVert &vertex : window->DrawList->VtxBuffer) {
            const bool shape = vertex.uv.x == white.x && vertex.uv.y == white.y;
            count += vertex.col == packed && !shape ? 1 : 0;
        }
        for (const ImGuiWindow *child : window->DC.ChildWindows) {
            count += count_text_vertices(child, colour);
        }
        return count;
    }

    std::vector<f32> glyph_widths(const ImGuiWindow *window, const editor::theme_colour &colour) {
        std::vector<f32> widths = {};
        if (window == nullptr || window->DrawList == nullptr) {
            return widths;
        }
        const ImU32 packed = packed_colour(colour);
        const ImVector<ImDrawVert> &vertices = window->DrawList->VtxBuffer;
        for (int index = 0; index + 3 < vertices.Size; ++index) {
            const bool quad = vertices[index].col == packed && vertices[index + 1].col == packed &&
              vertices[index + 2].col == packed && vertices[index + 3].col == packed;
            if (!quad || vertices[index].pos.y != vertices[index + 1].pos.y) {
                continue;
            }
            widths.push_back(vertices[index + 1].pos.x - vertices[index].pos.x);
            index += 3;
        }
        return widths;
    }

    void load_test_fonts(const std::filesystem::path &folder) {
        for (const std::string_view weight : {"Regular", "Medium", "SemiBold"}) {
            write_test_font(folder / ("Inter-" + std::string(weight) + ".ttf"));
        }
        write_test_font(folder / "FiraCode-Regular.ttf", WIDE_BOX_WIDTH, WIDE_ADVANCE);
        const editor::theme *midnight = editor::find_builtin_theme("Midnight");
        REQUIRE(midnight != nullptr);
        const std::array<std::filesystem::path, 1> folders = {folder};
        // The atlas outlives the typography that baked it; the panels read its first two fonts.
        editor::kit::typography type = {};
        CONJURE_REQUIRE_OK(type.try_rebuild(*midnight, 1.0f, folders));
        REQUIRE(type.report().monoTagged);
        REQUIRE(mono_font() != nullptr);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // ui_kit and kit_frame

    ui_kit::ui_kit() :
        mKit(),
        mCurrent(mKit) {
        const editor::theme *midnight = editor::find_builtin_theme("Midnight");
        REQUIRE(midnight != nullptr);
        // The canary on the stock-widget colours, globally and in the canary scopes, as in a Debug editor (3.16.7):
        // whatever the build, a stock widget drawn outside a legacy module panel shows and is counted.
        mKit.set_stock_style(editor::kit::stock_style::CANARY);
        mKit.apply_theme(*midnight);
        mKit.set_canary_enabled(true);
        mKit.set_metrics(&mMetrics);
        // A test starts with an empty clipboard of its own: it neither reads the computer's nor overwrites it.
        sClipboard.clear();
        if (ImGui::GetCurrentContext() != nullptr) {
            ImGuiPlatformIO &platform = ImGui::GetPlatformIO();
            platform.Platform_SetClipboardTextFn = [](ImGuiContext *, const char *text) {
                sClipboard = text != nullptr ? text : "";
            };
            platform.Platform_GetClipboardTextFn = [](ImGuiContext *) {
                return sClipboard.c_str();
            };
        }
    }

    ui_kit::~ui_kit() = default;

    void ui_kit::load_fonts(const std::filesystem::path &folder) {
        for (const std::string_view weight : {"Regular", "Medium", "SemiBold"}) {
            write_test_font(folder / ("Inter-" + std::string(weight) + ".ttf"));
        }
        write_test_font(folder / "FiraCode-Regular.ttf", WIDE_BOX_WIDTH, WIDE_ADVANCE);
        const std::optional<editor::theme> &applied = mKit.applied_theme();
        REQUIRE(applied.has_value());
        const std::array<std::filesystem::path, 1> folders = {folder};
        CONJURE_REQUIRE_OK(mKit.type().try_rebuild(*applied, mKit.ui_scale(), folders));
        REQUIRE(mKit.type().built());
        mKit.set_metrics(nullptr);
    }

    namespace {

        /// <summary>
        /// The first two widgets id_conflict() reports; two nullptr when there are none. It allocates nothing in a
        /// steady frame: no string is made here (an empty one allocates with MSVC's debug iterators), and the list's
        /// memory is kept.
        /// </summary>
        [[nodiscard]] std::pair<const editor::kit::record_item *, const editor::kit::record_item *> find_id_conflict(
          const editor::kit::frame_record &record
        ) {
            using editor::kit::item_state_flags;
            using editor::kit::widget_kind;
            static std::vector<const editor::kit::record_item *> sShown = {};
            sShown.clear();
            for (const editor::kit::record_item &item : record.items()) {
                const bool field = item.kind == widget_kind::TEXT_FIELD || item.kind == widget_kind::SEARCH_FIELD ||
                  item.kind == widget_kind::NUMBER_FIELD;
                if (item.id != 0 && item.has(item_state_flags::VISIBLE) &&
                    (field || item.has(item_state_flags::INTERACTIVE))) {
                    sShown.push_back(&item);
                }
            }
            std::ranges::sort(sShown, {}, [](const editor::kit::record_item *item) { return item->id; });
            for (usize index = 0; index < sShown.size(); ++index) {
                const editor::kit::rect &first = sShown[index]->bounds;
                // Every later one of its id: the two apart may have one between them that touches both.
                for (usize other = index + 1; other < sShown.size(); ++other) {
                    if (sShown[other]->id != sShown[index]->id) {
                        break;
                    }
                    const editor::kit::rect &second = sShown[other]->bounds;
                    const bool apart = first.max.x <= second.min.x || second.max.x <= first.min.x ||
                      first.max.y <= second.min.y || second.max.y <= first.min.y;
                    if (apart) {
                        return {sShown[index], sShown[other]};
                    }
                }
            }
            return {nullptr, nullptr};
        }
    }

    std::string id_conflict(const editor::kit::frame_record &record) {
        const auto [first, second] = find_id_conflict(record);
        if (first == nullptr || second == nullptr) {
            return {};
        }
        return std::format(
          "two widgets have the id {:#x}: {} '{}' and {} '{}'",
          first->id,
          editor::kit::to_string(first->kind),
          record.text_of(*first),
          editor::kit::to_string(second->kind),
          record.text_of(*second)
        );
    }

    kit_frame::kit_frame(const editor::editor_context &context) :
        mKit(editor::kit::current()) {
        if (mKit == nullptr) {
            return;
        }
        const editor::theme &shown = editor::ui::support::shown_theme(context);
        if (!mKit->applied_theme().has_value() || *mKit->applied_theme() != shown) {
            mKit->apply_theme(shown, mKit->ui_scale());
        }
        kit_test::fail_on_imgui_errors();
        mKit->begin_frame();
    }

    kit_frame::~kit_frame() {
        if (mKit != nullptr) {
            (void) mKit->end_frame();
            // The text is made for a conflict alone: a steady frame allocates nothing.
            if (find_id_conflict(mKit->record()).first != nullptr) {
                FAIL_CHECK(id_conflict(mKit->record()));
            }
        }
    }
}
