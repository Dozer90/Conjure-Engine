#include "conjure/testing/doctest.h"

#include "ui/draw_test_support.h"
#include "ui/font_test_support.h"

#include "editor/kit/text/font_loader.h"
#include "editor/kit/typography.h"
#include "editor/ui/ui_common.h"

#include <imgui_internal.h>

#include <array>
#include <optional>
#include <string>
#include <string_view>

using namespace conjure;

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

    kit_frame::kit_frame(const editor::editor_context &context) :
        mKit(editor::kit::current()) {
        if (mKit == nullptr) {
            return;
        }
        const editor::theme &shown = editor::ui::support::shown_theme(context);
        if (!mKit->applied_theme().has_value() || *mKit->applied_theme() != shown) {
            mKit->apply_theme(shown, mKit->ui_scale());
        }
        mKit->begin_frame();
    }

    kit_frame::~kit_frame() {
        if (mKit != nullptr) {
            (void) mKit->end_frame();
        }
    }
}
