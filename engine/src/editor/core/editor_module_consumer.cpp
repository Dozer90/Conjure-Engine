#include "conjure/editor/editor_module_consumer.h"

#include "conjure/editor/command_desc.h"
#include "conjure/editor/editor_command.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/play_controller.h"

#include "conjure/modules/module_context.h"
#include "conjure/modules/module_error.h"
#include "conjure/modules/module_registry.h"

#include <algorithm>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace conjure::editor {

    namespace {
        // The owner of the built-in commands (support::add_command) and panels (editor_workspace): a module of that
        // name would take them with it when it unloads.
        constexpr std::string_view BUILTIN_OWNER = "editor";

        [[nodiscard]] std::string_view text_or(const char *text, std::string_view fallback) noexcept {
            return text == nullptr ? fallback : std::string_view(text);
        }

        [[nodiscard]] core::error registration_conflict(std::string message) {
            return core::make_error(modules::module_error::REGISTRATION_CONFLICT, std::move(message));
        }

        /// <summary>
        /// The registry name of a module panel: "<module>.<name>" for a kit panel, "<module>.<title>" for a legacy one.
        /// </summary>
        [[nodiscard]] std::string panel_name(std::string_view owner, std::string_view name) {
            std::string joined = {};
            joined.reserve(owner.size() + 1 + name.size());
            joined.append(owner);
            joined.push_back('.');
            joined.append(name);
            return joined;
        }

        /// <summary>
        /// The owner of the record of another module than 'moduleName' that 'matches', or "" when none does. A reload
        /// validates the new binary while the old one is still attached: its own records are no conflict.
        /// </summary>
        template <typename EntryType, typename MatchType>
        [[nodiscard]] std::string_view other_owner(
          std::span<const EntryType> attached,
          std::string_view moduleName,
          MatchType &&matches
        ) {
            for (const EntryType &entry : attached) {
                if (entry.owner != moduleName && matches(entry)) {
                    return entry.owner;
                }
            }
            return {};
        }

        /// <summary>
        /// True when a kit panel's name holds what its registry name may not: a line break (the layout file writes one
        /// "<name>=1" line per panel), '=' (which ends the name there) or "##" (from which ImGui takes a window's id).
        /// </summary>
        [[nodiscard]] bool unfit_panel_name(std::string_view name) noexcept {
            return name.find_first_of("\r\n=") != std::string_view::npos || name.find("##") != std::string_view::npos;
        }

        /// <summary>
        /// The UI records of a registration set: the legacy panels' titles, and the kit panels, icons and drawers each
        /// well formed and named once; no panel whose registry name, no icon whose name, and no drawer whose type the
        /// other attached modules' records ('attachedPanels', 'attachedIcons', 'attachedDrawers', whose own entries a
        /// reload skips) already have, so neither a panel nor an icon depends on which module attached first.
        /// validate() checks every record before attach() copies any.
        /// </summary>
        [[nodiscard]] core::result<void> validate_ui_records(
          std::string_view moduleName,
          const modules::module_registration_set &set,
          std::span<const module_panel_entry> attachedPanels,
          std::span<const module_icon_entry> attachedIcons,
          std::span<const module_drawer_entry> attachedDrawers
        ) {
            std::vector<std::string> panelNames = {};
            // A registry name another module's panel has: the second would replace the first in the Window menu, and
            // both would share one open state in the layout file (module names may hold '.', so "<module>.<name>" of
            // two modules can meet).
            const auto check_registry_name = [&](const std::string &registryName) -> core::result<void> {
                const std::string_view owner = other_owner(
                  attachedPanels,
                  moduleName,
                  [&registryName](const module_panel_entry &entry) {
                      return entry.name == registryName;
                  }
                );
                if (!owner.empty()) {
                    return registration_conflict(std::format(
                      "editor: module '{}' registers the panel '{}', which module '{}' registers",
                      moduleName,
                      registryName,
                      owner
                    ));
                }
                return core::result<void>::success();
            };
            for (const panel_desc *desc : modules::extensions_of<panel_desc>(set)) {
                const std::string_view title = text_or(desc->title, "");
                if (title.empty()) {
                    return registration_conflict(
                      std::format("editor: module '{}' registers a panel without a title", moduleName)
                    );
                }
                std::string registryName = panel_name(moduleName, title);
                CONJURE_TRY(check_registry_name(registryName));
                panelNames.push_back(std::move(registryName));
            }
            for (const kit_panel_desc *desc : modules::extensions_of<kit_panel_desc>(set)) {
                const std::string_view name = text_or(desc->name, "");
                if (name.empty() || text_or(desc->title, "").empty() || desc->draw == nullptr) {
                    return registration_conflict(std::format(
                      "editor: module '{}' registers a kit panel without a name, a title or a draw function",
                      moduleName
                    ));
                }
                if (unfit_panel_name(name)) {
                    return registration_conflict(std::format(
                      "editor: module '{}' registers a kit panel whose name holds a line break, '=' or '##'",
                      moduleName
                    ));
                }
                std::string registryName = panel_name(moduleName, name);
                if (std::find(panelNames.begin(), panelNames.end(), registryName) != panelNames.end()) {
                    return registration_conflict(
                      std::format("editor: module '{}' registers two panels named '{}'", moduleName, registryName)
                    );
                }
                CONJURE_TRY(check_registry_name(registryName));
                panelNames.push_back(std::move(registryName));
            }
            std::vector<std::string_view> iconNames = {};
            for (const kit_icon_desc *desc : modules::extensions_of<kit_icon_desc>(set)) {
                const std::string_view name = text_or(desc->name, "");
                if (name.empty() || text_or(desc->svg, "").empty()) {
                    return registration_conflict(
                      std::format("editor: module '{}' registers a kit icon without a name or an SVG", moduleName)
                    );
                }
                if (std::find(iconNames.begin(), iconNames.end(), name) != iconNames.end()) {
                    return registration_conflict(
                      std::format("editor: module '{}' registers the kit icon '{}' twice", moduleName, name)
                    );
                }
                // An icon another module registers: which one the kit's registry kept would depend on the order the
                // modules attached in, and a reload would turn it over.
                const std::string_view owner = other_owner(attachedIcons, moduleName, [name](
                  const module_icon_entry &entry
                ) {
                    return entry.name == name;
                });
                if (!owner.empty()) {
                    return registration_conflict(std::format(
                      "editor: module '{}' registers the kit icon '{}', which module '{}' registers",
                      moduleName,
                      name,
                      owner
                    ));
                }
                iconNames.push_back(name);
            }
            std::vector<std::string_view> typeNames = {};
            for (const kit_drawer_desc *desc : modules::extensions_of<kit_drawer_desc>(set)) {
                const std::string_view typeName = text_or(desc->typeName, "");
                if (typeName.empty() || desc->draw == nullptr) {
                    return registration_conflict(std::format(
                      "editor: module '{}' registers a kit drawer without a type name or a draw function",
                      moduleName
                    ));
                }
                if (std::find(typeNames.begin(), typeNames.end(), typeName) != typeNames.end()) {
                    return registration_conflict(
                      std::format("editor: module '{}' registers two kit drawers for '{}'", moduleName, typeName)
                    );
                }
                const std::string_view owner = other_owner(attachedDrawers, moduleName, [typeName](
                  const module_drawer_entry &entry
                ) {
                    return entry.typeName == typeName;
                });
                if (!owner.empty()) {
                    return registration_conflict(std::format(
                      "editor: module '{}' registers a kit drawer for '{}', which module '{}' draws",
                      moduleName,
                      typeName,
                      owner
                    ));
                }
                typeNames.push_back(typeName);
            }
            return core::result<void>::success();
        }

        [[nodiscard]] command_descriptor make_descriptor(const command_desc &desc, std::string_view owner) {
            command_descriptor descriptor = {};
            descriptor.name = std::string(text_or(desc.name, ""));
            descriptor.summary = std::string(text_or(desc.summary, ""));
            descriptor.argsSchema = std::string(text_or(desc.argsSchema, "{}"));
            descriptor.resultSchema = std::string(text_or(desc.resultSchema, "{}"));
            // ON_DISK promises an inverse to keep while playing; a module command has none (below). SYNC_IN_BATCH
            // promises an answer through the async reply, which the record's handler never gives.
            descriptor.flags = desc.flags & ~(command_flags::ON_DISK | command_flags::SYNC_IN_BATCH);
            if (has_flag(desc.flags, command_flags::MUTATES)) {
                // The record's handler returns a result document only: it can never supply an inverse, so a
                // module mutation bumps the revision but is not undoable. And a command that says it mutates
                // is not one for inspect-only clients, whatever else it says (the registry refuses the pair).
                descriptor.flags |= command_flags::NO_UNDO;
                descriptor.flags &= ~command_flags::READ_ONLY;
            }
            descriptor.owner = std::string(owner);
            const command_handler_fn handler = desc.handler;
            void *userData = desc.userData;
            // NO_UNDO keeps the dispatcher from marking the scene dirty, so the record does it for a scene edit: a
            // mutation that needs a scene and does not say it only changes files (the module's own ON_DISK, which
            // the descriptor drops) (code sweep F473).
            const bool editsScene = has_flag(desc.flags, command_flags::MUTATES) &&
              has_flag(desc.flags, command_flags::REQUIRES_SCENE) && !has_flag(desc.flags, command_flags::ON_DISK);
            descriptor.handler = [handler, userData, editsScene](
              command_invocation &invocation
            ) -> core::result<command_outcome> {
                if (handler == nullptr) {
                    return core::make_error(protocol_error_code::NOT_AVAILABLE, "the module command has no handler");
                }
                core::result<core::json::document> result = handler(invocation.args, userData);
                if (!result.has_value()) {
                    return core::error(result.get_error());
                }
                if (editsScene) {
                    if (!invocation.context.undo().frozen()) {
                        invocation.context.undo().forget_save_point();
                    }
                    invocation.context.set_scene_dirty(true);
                }
                command_outcome outcome = {};
                outcome.result = std::move(result).value();
                if (!outcome.result.root().is_object()) {
                    outcome.result = core::json::document::object();
                }
                return outcome;
            };
            return descriptor;
        }
    }

    editor_module_consumer::editor_module_consumer(command_registry &registry, const play_controller *play) :
        mRegistry(&registry),
        mPlay(play) {}

    editor_module_consumer::~editor_module_consumer() = default;

    core::string_id editor_module_consumer::name() const noexcept {
        return core::string_id("editor");
    }

    core::result<void> editor_module_consumer::validate(
      modules::module_id id,
      const modules::module_registration_set &set,
      const modules::module_registry &registry
    ) {
        const std::string_view moduleName = registry.manifest(id).name;
        if (moduleName == BUILTIN_OWNER) {
            return core::make_error(
              modules::module_error::REGISTRATION_CONFLICT,
              "editor: the module name 'editor' is reserved for the editor's built-in commands and panels"
            );
        }
        const core::small_vector<const command_desc *, 8> commands = modules::extensions_of<command_desc>(set);
        for (const command_desc *desc : commands) {
            const std::string_view commandName = text_or(desc->name, "");
            if (commandName.empty()) {
                return core::make_error(
                  modules::module_error::REGISTRATION_CONFLICT,
                  std::format("editor: module '{}' registers a command without a name", moduleName)
                );
            }
            if (mRegistry->find(commandName) != nullptr) {
                return core::make_error(
                  modules::module_error::REGISTRATION_CONFLICT,
                  std::format("editor: command '{}' of module '{}' is already registered", commandName, moduleName)
                );
            }
            const core::result<compiled_schema> args = compiled_schema::compile(text_or(desc->argsSchema, "{}"));
            if (!args.has_value()) {
                return core::make_error(
                  modules::module_error::REGISTRATION_CONFLICT,
                  std::format("editor: command '{}': {}", commandName, args.get_error().message())
                );
            }
            const core::result<compiled_schema> result = compiled_schema::compile(text_or(desc->resultSchema, "{}"));
            if (!result.has_value()) {
                return core::make_error(
                  modules::module_error::REGISTRATION_CONFLICT,
                  std::format("editor: command '{}': result {}", commandName, result.get_error().message())
                );
            }
        }
        return validate_ui_records(moduleName, set, mPanels, mIcons, mDrawers);
    }

    void editor_module_consumer::attach(
      modules::module_id id,
      modules::module_context &context,
      const modules::module_registration_set &set
    ) {
        const std::string owner = context.manifest().name;
        for (const command_desc *desc : modules::extensions_of<command_desc>(set)) {
            const core::result<void> added = mRegistry->add(make_descriptor(*desc, owner));
            if (!added.has_value()) {
                CONJURE_LOG_WARN(LOG_EDITOR, "module '{}': {}", owner, added.get_error().message());
            }
        }
        const usize recordsBefore = mPanels.size() + mIcons.size() + mDrawers.size();
        // Copied: the texts into strings of the entry and the copies' text pointers cleared, so nothing reads the
        // module's memory but its callbacks, which it keeps valid until it detaches.
        usize legacyPanels = 0;
        for (const panel_desc *desc : modules::extensions_of<panel_desc>(set)) {
            module_panel_entry entry = {};
            entry.owner = owner;
            entry.title = std::string(text_or(desc->title, ""));
            entry.name = panel_name(owner, entry.title);
            entry.record = module_panel_record::LEGACY;
            entry.legacy = *desc;
            entry.legacy.title = nullptr;
            entry.module = id;
            mPanels.push_back(std::move(entry));
            ++legacyPanels;
        }
        for (const kit_panel_desc *desc : modules::extensions_of<kit_panel_desc>(set)) {
            module_panel_entry entry = {};
            entry.owner = owner;
            entry.name = panel_name(owner, text_or(desc->name, ""));
            entry.title = std::string(text_or(desc->title, ""));
            entry.icon = std::string(text_or(desc->icon, ""));
            entry.record = module_panel_record::KIT;
            entry.kit = *desc;
            entry.kit.name = nullptr;
            entry.kit.title = nullptr;
            entry.kit.icon = nullptr;
            entry.module = id;
            mPanels.push_back(std::move(entry));
        }
        for (const kit_icon_desc *desc : modules::extensions_of<kit_icon_desc>(set)) {
            module_icon_entry entry = {};
            entry.owner = owner;
            entry.name = std::string(text_or(desc->name, ""));
            entry.svg = std::string(text_or(desc->svg, ""));
            entry.module = id;
            mIcons.push_back(std::move(entry));
        }
        for (const kit_drawer_desc *desc : modules::extensions_of<kit_drawer_desc>(set)) {
            module_drawer_entry entry = {};
            entry.owner = owner;
            entry.typeName = std::string(text_or(desc->typeName, ""));
            entry.draw = desc->draw;
            entry.userData = desc->userData;
            entry.module = id;
            mDrawers.push_back(std::move(entry));
        }
        if (legacyPanels > 0) {
            CONJURE_LOG_INFO(
              LOG_EDITOR,
              "module '{}': {} panel(s) use the deprecated editor.panel record and draw with stock ImGui in the COMPAT "
              "style; register editor.kit_panel and draw with the widget kit instead",
              owner,
              legacyPanels
            );
        }
        mAttached.push_back(id);
        mModuleNames.push_back(owner);
        if (mPanels.size() + mIcons.size() + mDrawers.size() != recordsBefore) {
            mOnRecordsChanged.emit();
        }
    }

    core::result<void> editor_module_consumer::can_detach(modules::module_id id, modules::unload_policy policy) {
        (void) policy;
        if (mPlay != nullptr && !mPlay->is_editing()) {
            return core::make_error(
              modules::module_error::UNLOAD_BLOCKED,
              std::format("editor: module {} cannot unload while the editor plays", modules::to_string(id))
            );
        }
        return core::result<void>::success();
    }

    void editor_module_consumer::detach(modules::module_id id, modules::reload_context *reload) {
        (void) reload;
        const auto position = std::find(mAttached.begin(), mAttached.end(), id);
        if (position == mAttached.end()) {
            return;
        }
        const usize index = static_cast<usize>(position - mAttached.begin());
        const std::string owner = mModuleNames[index];
        // validate() refuses the reserved name; the check here keeps the built-ins even if that ever changes.
        if (owner != BUILTIN_OWNER) {
            mRegistry->remove_owned_by(owner);
        }
        const usize recordsBefore = mPanels.size() + mIcons.size() + mDrawers.size();
        std::erase_if(mPanels, [id](const module_panel_entry &entry) {
            return entry.module == id;
        });
        std::erase_if(mIcons, [id](const module_icon_entry &entry) {
            return entry.module == id;
        });
        std::erase_if(mDrawers, [id](const module_drawer_entry &entry) {
            return entry.module == id;
        });
        mAttached.erase(position);
        mModuleNames.erase(mModuleNames.begin() + static_cast<isize>(index));
        if (mPanels.size() + mIcons.size() + mDrawers.size() != recordsBefore) {
            mOnRecordsChanged.emit();
        }
    }

    void editor_module_consumer::restore(modules::module_id id, const modules::reload_context &reload) {
        // Commands and UI records are stateless: attach() re-created them already.
        (void) id;
        (void) reload;
    }

    u32 editor_module_consumer::live_use_count(modules::module_id id) const {
        (void) id;
        return 0;
    }

    const module_drawer_entry *editor_module_consumer::find_drawer(std::string_view typeName) const noexcept {
        for (const module_drawer_entry &entry : mDrawers) {
            if (entry.typeName == typeName) {
                return &entry;
            }
        }
        return nullptr;
    }

    void editor_module_consumer::note_stock_items(std::string_view name, u32 count) noexcept {
        for (module_panel_entry &entry : mPanels) {
            if (entry.name == name) {
                entry.stockItems = count;
                return;
            }
        }
    }

    std::string_view to_string(module_panel_record record) noexcept {
        switch (record) {
            case module_panel_record::KIT:
                return "kit";
            case module_panel_record::LEGACY:
                return "legacy";
        }
        return {};
    }
}
