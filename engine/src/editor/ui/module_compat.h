#pragma once

#include "editor/kit/item_probe.h"

#include "conjure/core/types.h"

// The ImGui-facing part of module panels (docs/design/04b_editor_widget_kit.md 3.16.9): the stock-item counter around
// every module panel's draw, the COMPAT stock colours around a legacy panel's draw and the raw ImGui context a legacy
// panel_desc callback receives. Its source is the one module file the kit-only rule allows to reach ImGui (listed under
// kit_only_exceptions in tools/style_exceptions.json); this header includes none, so the panels that use it stay
// covered. Main thread, inside an ImGui frame.

namespace conjure::editor::ui {

    /// <summary>
    /// Counts the stock ImGui items submitted while it lives: labelled items ImGui registers outside a kit widget,
    /// windows excluded (the kit's stock-item counter, 3.16.7 item 4), so a module panel's count can be reported per
    /// module (module.list). It installs itself as the kit's item probe and turns ImGui's item hooks on for its
    /// lifetime, forwarding every item to the probe installed before (a test's counter sees the module's items too),
    /// and restores both when it ends. Without an ImGui context it counts nothing. Cannot be copied or moved.
    /// </summary>
    class module_draw_scope final : public kit::detail::item_probe {
        private:
            kit::detail::item_probe *mPrevious = nullptr;
            u32 mStockItems = 0;
            bool mHooked = false;               // it turned the current context's item hooks on
            bool mHooksBefore = false;          // whether they were on before

        public:
            module_draw_scope();
            ~module_draw_scope() override;

            module_draw_scope(const module_draw_scope &) = delete;
            module_draw_scope &operator=(const module_draw_scope &) = delete;
            module_draw_scope(module_draw_scope &&) = delete;
            module_draw_scope &operator=(module_draw_scope &&) = delete;

        public:
            void on_item(const kit::detail::item_event &event) override;

            /// <summary>
            /// The stock items counted so far.
            /// </summary>
            [[nodiscard]] u32 stock_items() const noexcept {
                return mStockItems;
            }
    };

    /// <summary>
    /// Pushes the COMPAT look (kit::stock_style::COMPAT, the stock widget colours taking the nearest kit look) on every
    /// STOCK_WIDGET colour for its lifetime, whatever the global style or an enclosing canary scope gives them, so a
    /// legacy module panel's stock widgets never show the canary. The fonts are already the kit's: the typography bakes
    /// the UI font first, which makes it ImGui's default. Nothing without a current kit context. Cannot be copied or
    /// moved.
    /// </summary>
    class compat_style_scope final {
        private:
            u32 mPushed = 0;

        public:
            compat_style_scope();
            ~compat_style_scope();

            compat_style_scope(const compat_style_scope &) = delete;
            compat_style_scope &operator=(const compat_style_scope &) = delete;
            compat_style_scope(compat_style_scope &&) = delete;
            compat_style_scope &operator=(compat_style_scope &&) = delete;

        public:
            /// <summary>
            /// How many colours it pushed (0 without a kit context).
            /// </summary>
            [[nodiscard]] u32 pushed() const noexcept {
                return mPushed;
            }
    };

    /// <summary>
    /// The current ImGui context (ImGui::GetCurrentContext), as the legacy panel_desc callback receives it; nullptr
    /// without one.
    /// </summary>
    [[nodiscard]] void *current_imgui_context() noexcept;
}
