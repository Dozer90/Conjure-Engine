#include "conjure/editor/ui/editor_panel.h"

#include "editor/ui/asset_picker.h"
#include "editor/ui/module_compat.h"
#include "editor/ui/ui_common.h"

#include "conjure/editor/kit/kit_context.h"

#include <algorithm>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        /// <summary>
        /// A panel a module provides (3.16.9), drawn inside the panel shell like every other: a kit panel's callback
        /// receives the shell and draws with the kit, inside a stock_canary_scope, so a stock widget it submits shows
        /// the canary; a legacy panel's callback receives the raw ImGui context and draws in COMPAT. Either way the
        /// stock items the module submits are counted around its draw and noted in the context's module consumer.
        /// </summary>
        class module_panel final : public editor_panel {
            private:
                module_panel_entry mEntry = {};

            public:
                explicit module_panel(const module_panel_entry &entry) :
                    editor_panel(entry.title, entry.open_by_default()),
                    mEntry(entry) {}

                ~module_panel() override = default;

            public:
                void draw_contents(editor_context &context, kit::panel_shell &shell) override {
                    u32 stockItems = 0;
                    {
                        const module_draw_scope scope;
                        if (mEntry.record == module_panel_record::KIT) {
                            const kit::stock_canary_scope canary;
                            mEntry.kit.draw(&shell, mEntry.kit.userData);
                        } else {
                            const compat_style_scope compat;
                            mEntry.legacy.draw(current_imgui_context(), mEntry.legacy.userData);
                        }
                        stockItems = scope.stock_items();
                    }
                    context.module_consumer().note_stock_items(mEntry.name, stockItems);
                }

                [[nodiscard]] std::string_view icon() const noexcept override {
                    return mEntry.icon;
                }
        };

        /// <summary>
        /// True when the entry can draw: its record's callback, and the title its window and the Window menu show.
        /// </summary>
        [[nodiscard]] bool drawable(const module_panel_entry &entry) noexcept {
            if (entry.title.empty() || entry.name.empty()) {
                return false;
            }
            if (entry.record == module_panel_record::KIT) {
                return entry.kit.draw != nullptr;
            }
            return entry.legacy.draw != nullptr;
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // editor_panel

    editor_panel::editor_panel(std::string title, bool open) :
        mChrome(title),
        mOpen(open) {}

    editor_panel::~editor_panel() = default;

    void editor_panel::set_registry_name(std::string_view name) {
        // A copy: the chrome's own title is replaced by the same text.
        const std::string title(mChrome.title());
        mChrome.set_identity(title, name);
    }

    void editor_panel::draw(editor_context &context) {
        if (!mOpen || !support::frame_is_open()) {
            return;
        }
        kit::panel_shell shell(mChrome);
        shell.set_icon(icon());
        decorate(context, shell);
        if (shell.begin()) {
            draw_contents(context, shell);
        } else {
            skip_contents(context, shell);
        }
        if (shell.close_requested()) {
            mOpen = false;
        }
        if (mLocalPicker) {
            (void) mLocalPicker->end();
        }
    }

    asset_picker &editor_panel::asset_fields(editor_context &context) {
        if (!mSharedPicker && !mLocalPicker) {
            mLocalPicker = std::make_unique<asset_picker>();
        }
        auto &picker = mSharedPicker ? *mSharedPicker : *mLocalPicker;
        picker.begin(context);
        return picker;
    }

    void editor_panel::skip_contents(editor_context &context, const kit::panel_shell &shell) {
        (void) context;
        (void) shell;
    }

    std::string_view editor_panel::icon() const noexcept {
        return {};
    }

    void editor_panel::decorate(editor_context &context, kit::panel_shell &shell) {
        (void) context;
        (void) shell;
    }

    void editor_panel::update(editor_context &context) {
        (void) context;
    }

    std::string editor_panel::window_name_for(std::string_view title, std::string_view registryName) {
        if (registryName.empty()) {
            return std::string(title);
        }
        std::string name = {};
        name.reserve(title.size() + 3 + registryName.size());
        name.append(title);
        name.append("###");
        name.append(registryName);
        return name;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // panel_registry

    panel_registry::panel_registry() = default;
    panel_registry::~panel_registry() = default;

    void panel_registry::add(panel_descriptor descriptor) {
        if (descriptor.name.empty() || !descriptor.create) {
            return;
        }
        const auto existing = std::find_if(mDescriptors.begin(), mDescriptors.end(), [&descriptor](
          const panel_descriptor &entry
        ) {
            return entry.name == descriptor.name;
        });
        if (existing != mDescriptors.end()) {
            *existing = std::move(descriptor);
            return;
        }
        mDescriptors.push_back(std::move(descriptor));
    }

    void panel_registry::add_module_panel(const module_panel_entry &entry) {
        if (!drawable(entry)) {
            return;
        }
        panel_descriptor descriptor = {};
        descriptor.name = entry.name;
        descriptor.title = entry.title;
        descriptor.owner = entry.owner;
        descriptor.openByDefault = entry.open_by_default();
        descriptor.create = [entry]() -> std::unique_ptr<editor_panel> {
            return std::make_unique<module_panel>(entry);
        };
        add(std::move(descriptor));
    }

    usize panel_registry::remove_owned_by(std::string_view owner) {
        const usize before = mDescriptors.size();
        std::erase_if(mDescriptors, [owner](const panel_descriptor &entry) {
            return entry.owner == owner;
        });
        return before - mDescriptors.size();
    }

    bool panel_registry::remove(std::string_view name) {
        const usize before = mDescriptors.size();
        std::erase_if(mDescriptors, [name](const panel_descriptor &entry) {
            return entry.name == name;
        });
        return mDescriptors.size() != before;
    }

    const panel_descriptor *panel_registry::find(std::string_view name) const noexcept {
        for (const panel_descriptor &entry : mDescriptors) {
            if (entry.name == name) {
                return &entry;
            }
        }
        return nullptr;
    }
}
