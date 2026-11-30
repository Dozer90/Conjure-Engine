#include "editor/ui/module_compat.h"

#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/tokens.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace conjure::editor::ui {

    /*===========================================================================*/
    /*===========================================================================*/
    // module_draw_scope

    module_draw_scope::module_draw_scope() :
        mPrevious(kit::detail::install_item_probe(this)) {
        ImGuiContext *context = ImGui::GetCurrentContext();
        if (context == nullptr) {
            return;
        }
        // ImGui calls the item hooks only while the flag is set: a frame without a counter pays one flag test per item.
        mHooksBefore = context->TestEngineHookItems;
        context->TestEngineHookItems = true;
        mHooked = true;
    }

    module_draw_scope::~module_draw_scope() {
        (void) kit::detail::install_item_probe(mPrevious);
        ImGuiContext *context = ImGui::GetCurrentContext();
        if (mHooked && context != nullptr) {
            context->TestEngineHookItems = mHooksBefore;
        }
    }

    void module_draw_scope::on_item(const kit::detail::item_event &event) {
        if (event.info && !event.insideKit && !event.window) {
            ++mStockItems;
        }
        if (mPrevious != nullptr) {
            mPrevious->on_item(event);
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // compat_style_scope

    compat_style_scope::compat_style_scope() {
        const kit::kit_context *kit = kit::current();
        if (kit == nullptr || ImGui::GetCurrentContext() == nullptr) {
            return;
        }
        for (const kit::stock_colour &entry : kit::stock_colours()) {
            if (entry.group != kit::stock_group::STOCK_WIDGET) {
                continue;
            }
            const theme_colour colour = kit::resolve_stock_colour(entry, kit->tokens(), kit::stock_style::COMPAT);
            const ImVec4 value(
              static_cast<f32>(colour.r) / 255.0f,
              static_cast<f32>(colour.g) / 255.0f,
              static_cast<f32>(colour.b) / 255.0f,
              static_cast<f32>(colour.a) / 255.0f
            );
            ImGui::PushStyleColor(entry.index, value);
            ++mPushed;
        }
    }

    compat_style_scope::~compat_style_scope() {
        if (mPushed > 0) {
            ImGui::PopStyleColor(static_cast<int>(mPushed));
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The raw context

    void *current_imgui_context() noexcept {
        return ImGui::GetCurrentContext();
    }
}
