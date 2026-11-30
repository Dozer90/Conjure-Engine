#pragma once

#include "conjure/core/types.h"

// The stock-item counter's plumbing (docs/design/04b_editor_widget_kit.md 3.16.7, item 4). ImGui is built with
// IMGUI_ENABLE_TEST_ENGINE, and the kit defines its four test-engine hooks (imgui_test_hooks.cpp). They forward every
// item ImGui registers to the installed probe, with whether a kit widget submitted it and whether its id is a window's
// (ImGui registers windows through the same hooks). Nothing is forwarded, and ImGui does not call the item hooks at
// all, unless a probe is installed and the context's TestEngineHookItems is set: kit_probe_scope in the kit's test
// support does both. Main thread only.

struct ImGuiContext;

namespace conjure::editor::kit::detail {

    /// <summary>
    /// One item ImGui reported.
    /// </summary>
    struct item_event {
        ImGuiContext *context = nullptr;
        u32 id = 0;
        const char *label = nullptr;    // ItemInfo's label; nullptr for ItemAdd
        bool info = false;              // ItemInfo: a labelled stock widget that was not clipped; false: ItemAdd
        bool insideKit = false;         // submitted while a kit widget was registering its item
        bool window = false;            // the id is a window's
    };

    /// <summary>
    /// What receives the events.
    /// </summary>
    class item_probe {
        public:
            virtual ~item_probe();

        public:
            virtual void on_item(const item_event &event) = 0;
    };

    /// <summary>
    /// Installs a probe (nullptr: none) and returns the one installed before.
    /// </summary>
    item_probe *install_item_probe(item_probe *probe) noexcept;

    [[nodiscard]] item_probe *installed_item_probe() noexcept;

    /// <summary>
    /// Brackets the kit's own item registration (widget_scope), so the probe can tell kit items from stock ones.
    /// </summary>
    void enter_kit_submission() noexcept;
    void leave_kit_submission() noexcept;

    [[nodiscard]] u32 kit_submission_depth() noexcept;
}
