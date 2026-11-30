#include "editor/kit/item_probe.h"

#include <imgui.h>
#include <imgui_internal.h>

// ImGui's four test-engine hooks (imgui_internal.h, IMGUI_ENABLE_TEST_ENGINE) and the probe they forward to
// (docs/design/04b_editor_widget_kit.md 3.16.7; phase 0 memo, section 3). ImGui calls the item hooks only while the
// context's TestEngineHookItems is set, so a frame without a probe pays one flag test per item.

namespace conjure::editor::kit::detail {

    namespace {
        item_probe *sProbe = nullptr;
        u32 sKitDepth = 0;

        void forward(ImGuiContext *context, ImGuiID id, const char *label, bool info) {
            if (sProbe == nullptr) {
                return;
            }
            item_event event = {};
            event.context = context;
            event.id = id;
            event.label = label;
            event.info = info;
            event.insideKit = sKitDepth > 0;
            event.window = context != nullptr && id != 0 && context->WindowsById.GetVoidPtr(id) != nullptr;
            sProbe->on_item(event);
        }
    }

    item_probe::~item_probe() = default;

    item_probe *install_item_probe(item_probe *probe) noexcept {
        item_probe *previous = sProbe;
        sProbe = probe;
        return previous;
    }

    item_probe *installed_item_probe() noexcept {
        return sProbe;
    }

    void enter_kit_submission() noexcept {
        ++sKitDepth;
    }

    void leave_kit_submission() noexcept {
        if (sKitDepth > 0) {
            --sKitDepth;
        }
    }

    u32 kit_submission_depth() noexcept {
        return sKitDepth;
    }
}

void ImGuiTestEngineHook_ItemAdd(ImGuiContext *ctx, ImGuiID id, const ImRect &bb, const ImGuiLastItemData *itemData) {
    (void) bb;
    (void) itemData;
    conjure::editor::kit::detail::forward(ctx, id, nullptr, false);
}

void ImGuiTestEngineHook_ItemInfo(ImGuiContext *ctx, ImGuiID id, const char *label, ImGuiItemStatusFlags flags) {
    (void) flags;
    conjure::editor::kit::detail::forward(ctx, id, label, true);
}

void ImGuiTestEngineHook_Log(ImGuiContext *ctx, const char *fmt, ...) {
    (void) ctx;
    (void) fmt;
}

const char *ImGuiTestEngine_FindItemDebugLabel(ImGuiContext *ctx, ImGuiID id) {
    (void) ctx;
    (void) id;
    return nullptr;
}
