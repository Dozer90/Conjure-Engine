#include "conjure/testing/doctest.h"

#include "kit/support/kit_test_support.h"

#include "conjure/editor/kit/views.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <string_view>

using namespace conjure;
using namespace conjure::editor;

namespace kit_test {

    const theme &builtin(std::string_view name) {
        const theme *found = find_builtin_theme(name);
        REQUIRE(found != nullptr);
        return *found;
    }

    void fail_on_imgui_errors() {
        ImGuiContext *context = ImGui::GetCurrentContext();
        REQUIRE(context != nullptr);
        context->ErrorCallback = [](ImGuiContext *, void *, const char *message) { FAIL_CHECK(message); };
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // kit_test_frame

    kit_test_frame::kit_test_frame(math::vec2 displaySize) :
        mScope(displaySize),
        mKit(),
        mCurrent(mKit) {
        mKit.apply_theme(builtin("Midnight"));
    }

    kit_test_frame::~kit_test_frame() = default;

    ImGuiWindow *kit_test_frame::open_frame() {
        mScope.begin_frame();
        fail_on_imgui_errors();
        mKit.begin_frame();
        const math::vec2 size = mScope.display_size();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(size.x, size.y));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        constexpr ImGuiWindowFlags FLAGS = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
          ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus;
        (void) ImGui::Begin("Kit", nullptr, FLAGS);
        return ImGui::GetCurrentWindowRead();
    }

    void kit_test_frame::close_frame() {
        ImGui::End();
        ImGui::PopStyleVar(3);
        mCanary = mKit.end_frame();
        mScope.end_frame();
    }

    void kit_test_frame::set_mouse(const math::vec2 &position, bool leftDown) {
        mScope.set_mouse(position, leftDown);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // kit_probe_scope

    kit_probe_scope::kit_probe_scope() :
        mPrevious(editor::kit::detail::install_item_probe(this)) {
        ImGuiContext *context = ImGui::GetCurrentContext();
        REQUIRE(context != nullptr);
        mHooksBefore = context->TestEngineHookItems;
        context->TestEngineHookItems = true;
    }

    kit_probe_scope::~kit_probe_scope() {
        (void) editor::kit::detail::install_item_probe(mPrevious);
        ImGuiContext *context = ImGui::GetCurrentContext();
        if (context != nullptr) {
            context->TestEngineHookItems = mHooksBefore;
        }
    }

    void kit_probe_scope::on_item(const editor::kit::detail::item_event &event) {
        if (event.window) {
            ++mWindowEvents;
            return;
        }
        if (!event.info) {
            ++mItemAdds;
            if (event.insideKit) {
                ++mKitItems;
            }
            return;
        }
        if (event.insideKit) {
            return;
        }
        ++mStockItems;
        mStockLabels.emplace_back(event.label != nullptr ? event.label : "");
    }

    void kit_probe_scope::reset() noexcept {
        mStockLabels.clear();
        mStockItems = 0;
        mKitItems = 0;
        mItemAdds = 0;
        mWindowEvents = 0;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Draw probes

    usize count_vertices(const ImDrawList &drawList, const theme_colour &colour) {
        const ImU32 packed = IM_COL32(colour.r, colour.g, colour.b, colour.a);
        usize count = 0;
        for (const ImDrawVert &vertex : drawList.VtxBuffer) {
            if (vertex.col == packed) {
                ++count;
            }
        }
        return count;
    }

    editor::kit::rect vertex_bounds(const ImDrawList &drawList, const theme_colour &colour) {
        const ImU32 packed = IM_COL32(colour.r, colour.g, colour.b, colour.a);
        f32 minX = std::numeric_limits<f32>::max();
        f32 minY = std::numeric_limits<f32>::max();
        f32 maxX = std::numeric_limits<f32>::lowest();
        f32 maxY = std::numeric_limits<f32>::lowest();
        bool any = false;
        for (const ImDrawVert &vertex : drawList.VtxBuffer) {
            if (vertex.col != packed) {
                continue;
            }
            any = true;
            minX = std::min(minX, vertex.pos.x);
            minY = std::min(minY, vertex.pos.y);
            maxX = std::max(maxX, vertex.pos.x);
            maxY = std::max(maxY, vertex.pos.y);
        }
        if (!any) {
            return {};
        }
        return editor::kit::rect{math::vec2(minX, minY), math::vec2(maxX, maxY)};
    }

    editor::kit::rect vertex_bounds_from(const ImDrawList &drawList, usize first) {
        f32 minX = std::numeric_limits<f32>::max();
        f32 minY = std::numeric_limits<f32>::max();
        f32 maxX = std::numeric_limits<f32>::lowest();
        f32 maxY = std::numeric_limits<f32>::lowest();
        bool any = false;
        for (usize index = first; index < static_cast<usize>(drawList.VtxBuffer.Size); ++index) {
            const ImDrawVert &vertex = drawList.VtxBuffer[static_cast<int>(index)];
            any = true;
            minX = std::min(minX, vertex.pos.x);
            minY = std::min(minY, vertex.pos.y);
            maxX = std::max(maxX, vertex.pos.x);
            maxY = std::max(maxY, vertex.pos.y);
        }
        if (!any) {
            return {};
        }
        return editor::kit::rect{math::vec2(minX, minY), math::vec2(maxX, maxY)};
    }

    bool near(const editor::kit::rect &actual, const editor::kit::rect &expected, f32 tolerance) noexcept {
        const auto close = [tolerance](f32 left, f32 right) noexcept {
            return std::abs(left - right) <= tolerance + EDGE_ROUNDING;
        };
        return close(actual.min.x, expected.min.x) && close(actual.min.y, expected.min.y) &&
          close(actual.max.x, expected.max.x) && close(actual.max.y, expected.max.y);
    }

    testing::soft_raster rasterise_last_frame(kit_test_frame &frame) {
        ImFontAtlas &atlas = *ImGui::GetIO().Fonts;
        unsigned char *pixels = nullptr;
        int width = 0;
        int height = 0;
        atlas.GetTexDataAsRGBA32(&pixels, &width, &height);
        const math::vec2 display = frame.scope().display_size();
        testing::soft_raster raster(static_cast<u32>(display.x), static_cast<u32>(display.y));
        raster.add_texture(testing::raster_texture{
          static_cast<u64>(atlas.TexID),
          static_cast<u32>(width),
          static_cast<u32>(height),
          pixels
        });
        raster.clear(core::rgba8{0, 0, 0, 255});
        const ImDrawData *drawData = ImGui::GetDrawData();
        REQUIRE(drawData != nullptr);
        (void) raster.draw(*drawData);
        return raster;
    }

    const ImDrawList &window_draw_list(const ImGuiWindow *window) {
        REQUIRE(window != nullptr);
        REQUIRE(window->DrawList != nullptr);
        return *window->DrawList;
    }

    void carry_tile(std::string_view payload) {
        constexpr ImGuiDragDropFlags FLAGS = ImGuiDragDropFlags_SourceExtern |
          ImGuiDragDropFlags_SourceNoPreviewTooltip;
        REQUIRE(ImGui::GetIO().MouseDown[ImGuiMouseButton_Left]);
        REQUIRE(ImGui::BeginDragDropSource(FLAGS));
        const std::string type(kit::GRID_DRAG_PAYLOAD);
        (void) ImGui::SetDragDropPayload(type.c_str(), payload.data(), payload.size());
        ImGui::EndDragDropSource();
    }

    void type_text(const char *text) {
        ImGui::GetIO().AddInputCharactersUTF8(text);
    }

    void key(ImGuiKey which, bool down) {
        ImGui::GetIO().AddKeyEvent(which, down);
    }

    usize canary_vertices() {
        const auto count = [](const ImDrawList *drawList) {
            usize found = 0;
            if (drawList == nullptr) {
                return found;
            }
            const theme_colour canary = editor::kit::CANARY_COLOUR;
            for (const ImDrawVert &vertex : drawList->VtxBuffer) {
                const u32 alpha = (vertex.col >> IM_COL32_A_SHIFT) & 0xFFu;
                const ImU32 rgb = vertex.col & IM_COL32(255, 255, 255, 0);
                const bool magenta = rgb == IM_COL32(canary.r, canary.g, canary.b, 0);
                if (magenta && alpha != 0 && alpha != 255) {
                    ++found;
                }
            }
            return found;
        };
        const ImGuiContext *context = ImGui::GetCurrentContext();
        REQUIRE(context != nullptr);
        usize total = 0;
        for (const ImGuiWindow *window : context->Windows) {
            if (window->WasActive || window->Active) {
                total += count(window->DrawList);
            }
        }
        for (const ImGuiViewportP *viewport : context->Viewports) {
            total += count(viewport->BgFgDrawLists[0]);
            total += count(viewport->BgFgDrawLists[1]);
        }
        return total;
    }
}
