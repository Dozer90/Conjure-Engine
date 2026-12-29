#include "editor/core/commands/command_support.h"
#include "editor/core/path_text.h"

#include "conjure/editor/editor_module_consumer.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/scene_assets.h"

#include "conjure/assets/asset_extension_desc.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/file_lock.h"
#include "conjure/core/hash.h"
#include "conjure/core/native_path.h"
#include "conjure/core/process.h"
#include "conjure/core/string_utils.h"
#include "conjure/engine/export.h"
#include "conjure/engine/project.h"
#include "conjure/modules/module_manager.h"
#include "conjure/modules/module_manifest.h"
#include "conjure/modules/module_registration_set.h"
#include "conjure/modules/module_registry.h"
#include "conjure/modules/module_types.h"
#include "conjure/modules/module_version.h"
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_runtime.h"
#endif

#include <algorithm>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// module.* (docs/design/04_editor.md 4.4, 07_modules.md R14/R15): list and discover read the registry; load,
// unload and reload only enqueue module_manager requests that the engine applies at the next frame start, and a
// frame task reports the outcome through the module.state event. module.build runs the project's CMake preset
// through core::process without blocking the frame, then requests a reload.

namespace conjure::editor::support {

    namespace {
        /// <summary>
        /// module.build always runs the cmake found on the PATH; the program is never a client argument.
        /// </summary>
        constexpr std::string_view CMAKE_EXECUTABLE = "cmake";

        /// <summary>
        /// A default-constructed core::error is "no error".
        /// </summary>
        [[nodiscard]] bool has_error(const core::error &error) noexcept {
            return error.code() != 0 || error.category() != 0 || !error.message().empty();
        }

        core::result<modules::module_manager *> require_modules(editor_context &context) {
            modules::module_manager *manager = context.modules();
            if (manager == nullptr) {
                return not_available("the module manager is not running");
            }
            return manager;
        }

        core::json::document describe_module(
          editor_context &context,
          const modules::module_registry &registry,
          modules::module_id id
        ) {
            const modules::module_manifest &manifest = registry.manifest(id);
            core::json::document dependencies = core::json::document::array();
            for (const modules::module_dependency &dependency : manifest.dependencies) {
                dependencies.push_back(core::json::object({
                  {"name", std::string_view(dependency.name)},
                  {"version", modules::to_string(dependency.version)},
                  {"optional", dependency.optional},
                }));
            }
            // Only a module the editor's consumer has attached owns editor records. One that is not loaded has none,
            // and neither has one that stayed loaded although the consumer refused it as it joined; counting by name
            // would credit such a module with another owner's commands (the built-ins belong to "editor").
            const editor_module_consumer &consumer = context.module_consumer();
            const std::span<const modules::module_id> attached = consumer.attached();
            usize commands = 0;
            core::json::document panels = core::json::document::array();
            usize icons = 0;
            usize drawers = 0;
            if (std::find(attached.begin(), attached.end(), id) != attached.end()) {
                for (const command_descriptor *descriptor : context.registry().descriptors()) {
                    if (descriptor->owner == manifest.name) {
                        ++commands;
                    }
                }
                // The editor UI records it applied (04b_editor_widget_kit.md 3.16.9): each panel with its record and
                // the stock ImGui items its last drawn frame submitted, which a COMPAT panel shows and a kit one should
                // not.
                for (const module_panel_entry &entry : consumer.panels()) {
                    if (entry.module != id) {
                        continue;
                    }
                    panels.push_back(core::json::object({
                      {"name", std::string_view(entry.name)},
                      {"title", std::string_view(entry.title)},
                      {"record", to_string(entry.record)},
                      {"stockItems", entry.stockItems},
                    }));
                }
                for (const module_icon_entry &entry : consumer.icons()) {
                    icons += entry.module == id ? 1u : 0u;
                }
                for (const module_drawer_entry &entry : consumer.drawers()) {
                    drawers += entry.module == id ? 1u : 0u;
                }
            }
            const core::error &lastError = registry.last_error(id);
            return core::json::object({
              {"name", std::string_view(manifest.name)},
              {"displayName", std::string_view(manifest.displayName)},
              {"version", modules::to_string(manifest.version)},
              {"kind", modules::to_string(manifest.kind)},
              {"state", modules::to_string(registry.state(id))},
              {"lastError", has_error(lastError) ? lastError.message() : std::string("")},
              {"root", shown_path(registry.root_directory(id))},
              {"binary", shown_path(registry.binary_path(id))},
              {"hasBinary", !manifest.binary.empty()},
              {"editorOnly", manifest.editorOnly},
              {"loadCount", registry.load_count(id)},
              {"dependencies", dependencies},
              {"commands", commands},
              {"panels", panels},
              {"icons", icons},
              {"drawers", drawers},
            });
        }

        [[nodiscard]] modules::module_id find_module(
          const modules::module_registry &registry, std::string_view name
        ) {
            return registry.find(core::string_id::from_hash(core::hash::fnv1a64(name)));
        }

        core::result<modules::module_id> resolve_module(
          command_invocation &invocation,
          const modules::module_registry &registry,
          std::string_view name
        ) {
            const auto id = find_module(registry, name);
            if (id.is_valid()) {
                return id;
            }
            core::json::document candidates = core::json::document::array();
            for (const modules::module_id other : registry.all()) {
                candidates.push_back(std::string_view(registry.manifest(other).name));
            }
            invocation.errorDetails = core::json::object({{"candidates", candidates}});
            return invalid_args(std::format("no module named '{}'", name));
        }

        /// <summary>
        /// Emits module.state once the manager applied the pending requests, and has the scene ask for the assets again
        /// whose types the module defines.
        /// </summary>
        class module_state_task final : public frame_task {
            private:
                std::string mName = "";
                std::string mOperation = "";
                u32 mClientId = 0;

            public:
                module_state_task(std::string name, std::string operation, u32 clientId) :
                    mName(std::move(name)),
                    mOperation(std::move(operation)),
                    mClientId(clientId) {}

                ~module_state_task() override = default;

            public:
                bool tick(editor_context &context) override {
                    modules::module_manager *manager = context.modules();
                    if (manager == nullptr) {
                        return true;
                    }
                    if (manager->pending_count() > 0) {
                        return false;
                    }
                    context.assets_of_scene().ask_again();
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
                    if (auto *scripts = context.scripting(); scripts != nullptr && scripts->ask_again.is_bound()) {
                        scripts->ask_again();
                    }
#endif
                    const modules::module_registry &registry = manager->registry();
                    const auto id = find_module(registry, mName);
                    core::json::document data = core::json::object({
                      {"name", std::string_view(mName)},
                      {"operation", std::string_view(mOperation)},
                      {"clientId", mClientId},
                    });
                    if (id.is_valid()) {
                        data.set("state", modules::to_string(registry.state(id)));
                        const core::error &lastError = registry.last_error(id);
                        data.set("lastError", has_error(lastError) ? lastError.message() : std::string(""));
                        data.set(
                          "ok", registry.state(
                            id
                          ) != modules::module_state::FAILED && registry.state(id) != modules::module_state::FAULTED
                        );
                    } else {
                        data.set("state", "unknown");
                        data.set("ok", false);
                    }
                    context.events().emit(editor_event::MODULE_STATE, data);
                    return true;
                }
        };

        /// <summary>
        /// The asset types of the module and of the loaded modules that depend on it, which leave with it.
        /// </summary>
        [[nodiscard]] std::vector<assets::asset_type_id> asset_types_of(
          const modules::module_registry &registry,
          modules::module_id id
        ) {
            std::vector<modules::module_id> leaving = {id};
            std::vector<assets::asset_type_id> types = {};
            for (usize index = 0; index < leaving.size(); ++index) {
                const modules::module_registration_set &set = registry.registrations(leaving[index]);
                using type_desc = assets::asset_type_extension_desc;
                for (const type_desc *desc : modules::extensions_of<type_desc>(set)) {
                    if (desc->name != nullptr) {
                        types.push_back(assets::make_asset_type_id(std::string_view(desc->name)));
                    }
                }
                for (const modules::module_id other : registry.dependents(leaving[index])) {
                    if (std::ranges::find(leaving, other) == leaving.end()) {
                        leaving.push_back(other);
                    }
                }
            }
            return types;
        }

        /// <summary>
        /// Stops play, keeping the values pinned during play (D16), saves a dirty scene before a module leaves (R14)
        /// and, with 'takesAssets', unloads the assets of the module's own types that edits brought into the scene: the
        /// module cannot leave while one is loaded. module_state_task asks for them again. Without it they stay, so an
        /// unload that is to refuse a module in use still finds it in use.
        /// </summary>
        core::result<void> prepare_for_detach(
          editor_context &context,
          const modules::module_manager &manager,
          modules::module_id id,
          bool takesAssets
        ) {
            if (!context.play().is_editing()) {
                CONJURE_TRY(context.play().stop(play_stop_mode::APPLY_PINS));
            }
            if (context.has_scene() && context.scene_dirty() && !context.scene_path().empty()) {
                command_request save = {};
                save.name = "scene.save";
                const core::result<core::json::document> saved = context.dispatcher().execute(save);
                if (!saved.has_value()) {
                    CONJURE_LOG_WARN(
                      LOG_EDITOR,
                      "module operation: the scene could not be saved first: {}",
                      saved.get_error().message()
                    );
                }
            }
            if (!takesAssets) {
                return core::result<void>::success();
            }
            const std::vector<assets::asset_type_id> types = asset_types_of(manager.registry(), id);
            std::vector<assets::asset_id> taken = context.assets_of_scene().let_go_of(types);
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            if (auto *scripts = context.scripting(); scripts != nullptr && scripts->let_go_of.is_bound()) {
                scripts->let_go_of(types, taken);
            }
#endif
            if (assets::asset_manager *loaded = context.assets(); loaded != nullptr && !types.empty()) {
                bool loading = false;
                for (const assets::asset_id &asset : taken) {
                    loading = loaded->cancel_load(asset) || loading;
                }
                if (loading) {
                    loaded->flush();   // the job that reads one runs the module's code until it is done
                }
                (void) loaded->collect();
            }
            return core::result<void>::success();
        }

        core::result<command_outcome> module_list(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(modules::module_manager *manager, require_modules(context));
            const modules::module_registry &registry = manager->registry();
            core::json::document list = core::json::document::array();
            for (const modules::module_id id : registry.all()) {
                list.push_back(describe_module(context, registry, id));
            }
            core::json::document order = core::json::document::array();
            for (const modules::module_id id : registry.load_order()) {
                order.push_back(std::string_view(registry.manifest(id).name));
            }
            command_outcome outcome = {};
            outcome.result = core::json::object({
              {"modules", list},
              {"loadOrder", order},
              {"pending", manager->pending_count()},
              {"count", list.root().size()},
            });
            return outcome;
        }

        core::result<command_outcome> module_discover(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(modules::module_manager *manager, require_modules(context));
            CONJURE_TRY_ASSIGN(const std::string_view directoryText, require_string(invocation.args, "directory"));
            std::filesystem::path directory = project_relative_path(context, directoryText);
            if (directory.empty() && context.project() != nullptr) {
                // An empty directory has always named the project root for this command; the shared rule leaves
                // an empty text alone, so it is spelled out here.
                directory = context.project()->root_directory() / directory;
            }
            std::error_code ignored = {};
            if (!std::filesystem::is_directory(core::native_path(directory), ignored)) {
                return unusable_path(directory, "not a directory");
            }
            const core::result<modules::discover_report> found = manager->discover(directory);
            const modules::discover_report report = found.has_value() ? found.value() : modules::discover_report{};
            // The reasons in one text, for a client that only shows it; 'rejected' gives them one by one.
            std::string warning = found.has_value() ? std::string() : found.get_error().message();
            core::json::document rejected = core::json::document::array();
            for (const modules::discover_rejection &rejection : report.rejected) {
                rejected.push_back(core::json::object({
                  {"manifest", shown_path(rejection.manifest)},
                  {"code", rejection.reason.code_name()},
                  {"message", rejection.reason.message()},
                }));
                if (!warning.empty()) {
                    warning.append("; ");
                }
                warning.append(rejection.reason.message());
            }
            core::json::document result = core::json::object({
              {"directory", shown_path(directory)},
              {"added", report.added},
              {"rejected", rejected},
            });
            if (!warning.empty()) {
                result.set("warning", warning);
            }
            command_outcome outcome = {};
            outcome.result = std::move(result);
            return outcome;
        }

        core::result<command_outcome> module_load(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(modules::module_manager *manager, require_modules(context));
            CONJURE_TRY_ASSIGN(const std::string_view name, require_string(invocation.args, "name"));
            CONJURE_TRY_ASSIGN(const modules::module_id id, resolve_module(invocation, manager->registry(), name));
            const modules::module_state state = manager->registry().state(id);
            bool requested = false;
            if (state == modules::module_state::LOADED) {
                requested = false;
            } else if (state == modules::module_state::SKIPPED) {
                return not_available(std::format("module '{}' excludes this platform", name));
            } else if (state == modules::module_state::FAULTED) {
                return core::make_error(
                  protocol_error_code::INTERNAL,
                  std::format("module '{}' is faulted; restart the editor", name)
                );
            } else {
                manager->request_load(id);
                requested = true;
                context.add_frame_task(std::make_unique<module_state_task>(
                  std::string(name),
                  "load",
                  invocation.clientId
                ));
            }
            command_outcome outcome = {};
            outcome.label = std::format("Load module '{}'", name);
            outcome.result = describe_module(context, manager->registry(), id);
            outcome.result.set("requested", requested);
            return outcome;
        }

        core::result<command_outcome> module_unload(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(modules::module_manager *manager, require_modules(context));
            CONJURE_TRY_ASSIGN(const std::string_view name, require_string(invocation.args, "name"));
            CONJURE_TRY_ASSIGN(const modules::module_id id, resolve_module(invocation, manager->registry(), name));
            const std::string_view policyText = string_or(invocation.args, "policy", "refuse_if_in_use");
            modules::unload_policy policy = modules::unload_policy::REFUSE_IF_IN_USE;
            if (policyText == "remove_instances") {
                policy = modules::unload_policy::REMOVE_INSTANCES;
            } else if (policyText != "refuse_if_in_use") {
                return invalid_args("args.policy: expected \"refuse_if_in_use\" or \"remove_instances\"");
            }
            if (manager->registry().manifest(id).kind == modules::module_kind::ENGINE) {
                return invalid_args(std::format("'{}' is an engine module and cannot be unloaded", name));
            }
            if (manager->registry().state(id) != modules::module_state::LOADED) {
                return invalid_args(std::format(
                  "module '{}' is not loaded ({})",
                  name,
                  modules::to_string(manager->registry().state(id))
                ));
            }
            CONJURE_TRY(prepare_for_detach(context, *manager, id, policy == modules::unload_policy::REMOVE_INSTANCES));
            manager->request_unload(id, policy);
            context.add_frame_task(std::make_unique<module_state_task>(
              std::string(name),
              "unload",
              invocation.clientId
            ));
            command_outcome outcome = {};
            outcome.label = std::format("Unload module '{}'", name);
            outcome.result = describe_module(context, manager->registry(), id);
            outcome.result.set("requested", true);
            outcome.result.set("policy", policyText);
            return outcome;
        }

        core::result<command_outcome> module_reload(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(modules::module_manager *manager, require_modules(context));
            CONJURE_TRY_ASSIGN(const std::string_view name, require_string(invocation.args, "name"));
            CONJURE_TRY_ASSIGN(const modules::module_id id, resolve_module(invocation, manager->registry(), name));
            const std::string_view scopeText = string_or(invocation.args, "scope", "full");
            modules::reload_scope scope = modules::reload_scope::FULL;
            if (scopeText == "managed_only") {
                scope = modules::reload_scope::MANAGED_ONLY;
            } else if (scopeText != "full") {
                return invalid_args("args.scope: expected \"full\" or \"managed_only\"");
            }
            if (manager->registry().manifest(id).kind == modules::module_kind::ENGINE) {
                return invalid_args(std::format("'{}' is an engine module and cannot be reloaded", name));
            }
            if (manager->registry().state(id) != modules::module_state::LOADED) {
                return invalid_args(std::format(
                  "module '{}' is not loaded ({})",
                  name,
                  modules::to_string(manager->registry().state(id))
                ));
            }
            // A managed_only reload leaves the module's asset types where they are.
            CONJURE_TRY(prepare_for_detach(context, *manager, id, scope == modules::reload_scope::FULL));
            manager->request_reload(id, scope);
            context.add_frame_task(std::make_unique<module_state_task>(
              std::string(name),
              "reload",
              invocation.clientId
            ));
            command_outcome outcome = {};
            outcome.label = std::format("Reload module '{}'", name);
            outcome.result = describe_module(context, manager->registry(), id);
            outcome.result.set("requested", true);
            outcome.result.set("scope", scopeText);
            return outcome;
        }

        std::string_view cmake_config_name(modules::build_config config) {
            switch (config) {
                case modules::build_config::DEBUG:
                    return "Debug";
                case modules::build_config::DISTRIBUTION:
                    return "Distribution";
                case modules::build_config::DEVELOPMENT:
                    break;
            }
            return "Development";
        }

        /// <summary>
        /// Polls the running CMake build; on exit parses the diagnostics, answers and requests the reload.
        /// </summary>
        class module_build_task final : public frame_task {
            private:
                core::file_lock mLock = {};         // before the process, which ends first when the task is dropped
                core::process mProcess = {};
                async_reply mReply = {};
                std::string mModuleName = "";
                std::string mOutput = "";
                u32 mClientId = 0;
                bool mReloadAfter = true;

            public:
                module_build_task(
                  core::file_lock lock,
                  core::process process,
                  async_reply reply,
                  std::string moduleName,
                  u32 clientId,
                  bool reloadAfter
                ) :
                    mLock(std::move(lock)),
                    mProcess(std::move(process)),
                    mReply(reply),
                    mModuleName(std::move(moduleName)),
                    mClientId(clientId),
                    mReloadAfter(reloadAfter) {}

                ~module_build_task() override {
                    if (mReply.is_valid()) {
                        mReply.fail(protocol_error_code::CANCELLED, "module.build was dropped before it finished");
                    }
                }

            public:
                bool tick(editor_context &context) override {
                    mProcess.read_output(mOutput);
                    mProcess.read_error(mOutput);
                    if (mProcess.is_running()) {
                        return false;
                    }
                    core::result<core::process_result> finished = mProcess.wait();
                    mLock.release();        // whoever gets the answer may build or export at once
                    if (!finished.has_value()) {
                        mReply.fail(protocol_error_code::INTERNAL, finished.get_error().message());
                        return true;
                    }
                    mOutput += finished.value().standardOutput;
                    mOutput += finished.value().standardError;
                    core::json::document diagnostics = core::json::document::array();
                    u32 errors = 0;
                    u32 warnings = 0;
                    for (const std::string_view line : core::str::split_lines(mOutput)) {
                        // Only lines in the MSVC, GCC/Clang or CMake diagnostic formats count; a path or a
                        // message that merely contains the word "error" does not.
                        const std::optional<tool_diagnostic> diagnostic = parse_tool_diagnostic(line);
                        if (!diagnostic.has_value()) {
                            continue;
                        }
                        errors += diagnostic->isError ? 1u : 0u;
                        warnings += diagnostic->isError ? 0u : 1u;
                        if (diagnostics.root().size() < 500) {
                            diagnostics.push_back(core::json::object({
                              {"severity", diagnostic->isError ? "error" : "warning"},
                              {"file", std::string_view(diagnostic->file)},
                              {"line", diagnostic->line},
                              {"column", diagnostic->column},
                              {"code", std::string_view(diagnostic->code)},
                              {"message", std::string_view(diagnostic->message)},
                            }));
                        }
                    }
                    const bool succeeded = finished.value().exitCode == 0 && !finished.value().timedOut;
                    core::json::document result = core::json::object({
                      {"succeeded", succeeded},
                      {"exitCode", finished.value().exitCode},
                      {"timedOut", finished.value().timedOut},
                      {"durationMs", finished.value().elapsedSeconds * 1000.0},
                      {"errors", errors},
                      {"warnings", warnings},
                      {"diagnostics", diagnostics},
                      {"module", std::string_view(mModuleName)},
                      {"reloadRequested", false},
                    });
                    if (succeeded && mReloadAfter && context.modules() != nullptr) {
                        const auto id = find_module(context.modules()->registry(), mModuleName);
                        if (id.is_valid() && context.modules()->registry().state(id) == modules::module_state::LOADED) {
                            const core::result<void> prepared =
                              prepare_for_detach(context, *context.modules(), id, true);
                            if (prepared.has_value()) {
                                context.modules()->request_reload(id, modules::reload_scope::FULL);
                                context.add_frame_task(std::make_unique<module_state_task>(
                                  mModuleName,
                                  "reload",
                                  mClientId
                                ));
                                result.set("reloadRequested", true);
                            }
                        } else if (id.is_valid()) {
                            context.modules()->request_load(id);
                            context.add_frame_task(std::make_unique<module_state_task>(mModuleName, "load", mClientId));
                            result.set("reloadRequested", true);
                        }
                    }
                    context.events().emit(editor_event::MODULE_STATE, core::json::object({
                      {"name", std::string_view(mModuleName)},
                      {"operation", "build"},
                      {"ok", succeeded},
                      {"clientId", mClientId},
                    }));
                    if (succeeded) {
                        mReply.succeed(std::move(result));
                    } else {
                        const auto advice = engine::addon_toolchain_advice(mOutput);
                        const auto reason = advice.empty() ?
                          std::format("the build exited with code {}", finished.value().exitCode) : std::string(advice);
                        mReply.fail(protocol_error_code::COMPILE_FAILED, reason, result);
                    }
                    return true;
                }
        };

        core::result<command_outcome> module_build(command_invocation &invocation) {
            editor_context &context = invocation.context;
            if (!context.has_project()) {
                return core::make_error(protocol_error_code::PROJECT_NOT_OPEN, "module.build needs a project");
            }
            const engine::project project = with_extensions_on_disk(*context.project());
            std::string name = std::string(string_or(invocation.args, "name", ""));
            std::filesystem::path moduleRoot = project.root_directory();
            if (!name.empty()) {
                CONJURE_TRY_ASSIGN(modules::module_manager *manager, require_modules(context));
                CONJURE_TRY_ASSIGN(const modules::module_id id, resolve_module(invocation, manager->registry(), name));
                const std::filesystem::path &root = manager->registry().root_directory(id);
                if (!root.empty()) {
                    moduleRoot = root;
                }
            } else {
                // The add-on at the project root.
                const std::filesystem::path manifestPath = project.root_directory() / std::filesystem::path(
                  modules::MODULE_MANIFEST_FILE_NAME
                );
                const core::result<modules::module_manifest> manifest = modules::load_module_manifest(manifestPath);
                if (!manifest.has_value()) {
                    return not_available(
                      "the project's folder has no C++ add-on to build: its module.json is missing or can't be read"
                    );
                }
                name = manifest.value().name;
                if (manifest.value().binary.empty()) {
                    return not_available(std::format("module '{}' declares no native binary", name));
                }
            }
            std::string tooDeep = engine::deep_build_folder_message(project.root_directory());
            if (!tooDeep.empty()) {
                return not_available(std::move(tooDeep));
            }
            // Everything handed to the child comes from the project (preset) or passes a conservative character
            // set, so no value can be read by cmake as an option of its own ("--target x" smuggled into a
            // configuration name). The checks are about well-formed arguments, not about confining the client:
            // an authorised client has the reach of the user who runs the editor (04_editor.md D24), and a
            // project may build whatever its CMake files say.
            const std::string_view configuration = string_or(
              invocation.args,
              "config",
              cmake_config_name(modules::host_build_config())
            );
            if (!is_safe_tool_argument(configuration)) {
                return invalid_args("args.config: expected a configuration name (letters, digits, '_', '-', '.')");
            }
            const std::string_view target = string_or(invocation.args, "target", "");
            if (!target.empty() && !is_safe_tool_argument(target)) {
                return invalid_args("args.target: expected a target name (letters, digits, '_', '-', '.')");
            }
            auto built = engine::addon_build_arguments(project, name, moduleRoot, configuration);
            if (!built.has_value()) {
                return not_available(built.get_error().message());
            }
            std::vector<std::string> arguments = std::move(built).value();
            if (!target.empty()) {
                arguments.emplace_back("--target");
                arguments.emplace_back(target);
            }
            core::process_desc desc = {};
            desc.executable = std::string(CMAKE_EXECUTABLE);
            desc.arguments = std::move(arguments);
            desc.workingDirectory = project.root_directory();
            desc.timeoutSeconds = std::max(1.0, context.dispatcher().async_timeout_seconds() * 0.9);
            core::result<core::file_lock> lock = engine::lock_addon_builds(project);
            if (!lock.has_value()) {
                const bool isHeld = lock.get_error().generic_code() == core::error_code::INVALID_STATE;
                return core::make_error(
                  isHeld ? protocol_error_code::BUSY : protocol_error_code::IO_ERROR,
                  lock.get_error().message()
                );
            }
            core::result<core::process> started = core::process::start(desc);
            if (!started.has_value()) {
                return not_available(std::format("cmake could not be started: {}", started.get_error().message()));
            }
            context.events().emit(editor_event::PROGRESS, core::json::object({
              {"operation", "module.build"},
              {"fraction", 0.0},
              {"message", std::format("building {}", name)},
              {"clientId", invocation.clientId},
            }));
            context.add_frame_task(std::make_unique<module_build_task>(
              std::move(lock).value(),
              std::move(started).value(),
              invocation.reply,
              name,
              invocation.clientId,
              bool_or(invocation.args, "reload", true)
            ));
            return command_outcome{};
        }
    }

    void register_module_commands(command_registry &registry) {
        const std::string moduleSchema = ANY_OBJECT_SCHEMA.data();
        add_command(
          registry,
          make_command(
            "module.list",
            "List Modules",
            "Every registered module with its state, version, last error, dependencies, command count and editor UI "
            "records (panels with their record and stock ImGui items, icon and drawer counts).",
            std::string(EMPTY_SCHEMA),
            R"({"type":"object","properties":{"modules":{"type":"array"},"loadOrder":{"type":"array"},)"
            R"("pending":{"type":"integer"},"count":{"type":"integer"}}})",
            command_flags::READ_ONLY,
            &module_list
          )
        );
        add_command(
          registry,
          make_command(
            "module.discover",
            "Discover Modules",
            "Registers every <directory>/*/module.json (relative to the project root when not absolute).",
            R"({"type":"object","properties":{"directory":{"type":"string"}},"required":["directory"]})",
            R"({"type":"object","properties":{"directory":{"type":"string"},"added":{"type":"integer"},)"
            R"("rejected":{"type":"array"},"warning":{"type":"string"}}})",
            command_flags::NONE,
            &module_discover
          )
        );
        add_command(
          registry,
          make_command(
            "module.load",
            "Load Module",
            "Enqueues a load; the engine applies it at the next frame start and module.state reports the outcome.",
            R"({"type":"object","properties":{"name":{"type":"string"}},"required":["name"]})",
            moduleSchema,
            command_flags::MUTATES | command_flags::NO_UNDO | command_flags::NOT_IN_BATCH |
              command_flags::EDITING_ONLY | command_flags::RUNS_PROJECT_CODE,
            &module_load
          )
        );
        add_command(
          registry,
          make_command(
            "module.unload",
            "Unload Module",
            "Enqueues an unload (play stops and a dirty scene is saved first); refused while the module is in use "
            "unless "
            "policy is remove_instances.",
            R"({"type":"object","properties":{"name":{"type":"string"},"policy":{"type":"string",)"
            R"("enum":["refuse_if_in_use","remove_instances"]}},"required":["name"]})",
            moduleSchema,
            command_flags::MUTATES | command_flags::NO_UNDO | command_flags::NOT_IN_BATCH,
            &module_unload
          )
        );
        add_command(
          registry,
          make_command(
            "module.reload",
            "Reload Module",
            "Enqueues a reload of the module and its dependents (play stops and a dirty scene is saved first).",
            R"({"type":"object","properties":{"name":{"type":"string"},"scope":{"type":"string","enum":["full",)"
            R"("managed_only"]}},"required":["name"]})",
            moduleSchema,
            command_flags::MUTATES | command_flags::NO_UNDO | command_flags::NOT_IN_BATCH |
              command_flags::RUNS_PROJECT_CODE,
            &module_reload
          )
        );
        add_command(
          registry,
          make_command(
            "module.build",
            "Build Module",
            "Runs the project's CMake build (extensions.build preset, or <module>/build) for the editor's "
            "configuration with the cmake on the PATH, then reloads the module.",
            R"({"type":"object","properties":{"name":{"type":"string"},"config":{"type":"string"},)"
            R"("target":{"type":"string"},"reload":{"type":"boolean"}}})",
            R"({"type":"object","properties":{"succeeded":{"type":"boolean"},"diagnostics":{"type":"array"},)"
            R"("exitCode":{"type":"integer"}},"additionalProperties":true})",
            command_flags::ASYNC | command_flags::REQUIRES_PROJECT | command_flags::EDITING_ONLY |
              command_flags::RUNS_PROJECT_CODE,
            &module_build
          )
        );
    }
}
