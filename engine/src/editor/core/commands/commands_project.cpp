#include "editor/core/commands/command_support.h"

#include "conjure/editor/log_category.h"
#include "conjure/editor/project_trust.h"
#include "conjure/editor/protocol/protocol_server.h"

#include "conjure/core/clock.h"
#include "conjure/core/dynamic_library.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_error.h"
#include "conjure/engine/export.h"
#include "conjure/engine/project.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/engine/engine_context.h"
    #include "conjure/renderer/render_settings.h"
#endif

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// project.* (docs/design/04_editor.md 4.4): create, open (an engine restart between frames), save, info,
// scene listing, settings, the export pipeline, and the three commands of project trust (decision D27): trust,
// revoke_trust and trust_state. project.open opens a project only after somebody answered for it; the gate is
// editor_application::request_open_project, and what is recorded lives in project_trust.

namespace conjure::editor::support {

    namespace {
        // The game's scripts project below the project root, as script.create writes it (commands_script.cpp).
        constexpr std::string_view SCRIPTS_PROJECT = "scripts/Game.csproj";

        core::json::document describe_project(const engine::project &project) {
            const engine::project_description &description = project.description();
            core::json::document layers = core::json::document::array();
            for (const std::string &layer : description.layers) {
                layers.push_back(std::string_view(layer));
            }
            return core::json::object({
              {"name", std::string_view(description.name)},
              {"path", project.root_directory().generic_string()},
              {"version", std::string_view(description.version)},
              {"engineVersion", std::string_view(description.engineVersion)},
              {"assetsRoot", description.assetsRoot.generic_string()},
              {"startupScene", engine::detail::generic_path_text(description.startupScene)},
              {"cooked", description.cooked},
              {"layers", layers},
              {"window", core::json::object({
                 {"title", std::string_view(description.window.title)},
                 {"width", description.window.width},
                 {"height", description.window.height},
               })},
            });
        }

        /// <summary>
        /// The project in a folder, with the errors project.open answers. The engine reports PROJECT_NOT_FOUND
        /// for a missing project.json (PATH_NOT_FOUND here), for one that exists but cannot be opened and for a
        /// 'root' that is a file, not a folder: the last two are IO_ERROR like every other path that exists and
        /// cannot be used.
        /// </summary>
        [[nodiscard]] core::result<engine::project> load_project(const std::filesystem::path &root) {
            core::result<engine::project> project = engine::project::load(root);
            if (project.has_value()) {
                return project;
            }
            const bool notFound = project.get_error().is(engine::engine_error::PROJECT_NOT_FOUND);
            const std::filesystem::path file = root / std::filesystem::path(engine::PROJECT_FILE_NAME);
            std::error_code ignored = {};
            if (notFound && std::filesystem::exists(file, ignored)) {
                return unusable_path(file, "not a readable project file");
            }
            const bool isFolder = std::filesystem::is_directory(root, ignored);
            if (notFound && !isFolder && std::filesystem::exists(root, ignored)) {
                return unusable_path(root, "not a directory");
            }
            return wrap(project.get_error());
        }

        /// <summary>
        /// Who answers a trust question through a command: the transport of a protocol client, "editor" for the
        /// editor's own requests (the window, --exec, a file run by editor.exec_file).
        /// </summary>
        [[nodiscard]] std::string_view trust_origin(editor_context &context, u32 clientId) {
            const protocol_server *server = context.server();
            const client_state *client = server == nullptr ? nullptr : server->client(clientId);
            return client == nullptr ? std::string_view("editor") : to_string(client->kind);
        }

        /// <summary>
        /// {path, state, trusted}: the text the project is remembered under and what is known about it.
        /// </summary>
        [[nodiscard]] core::json::document describe_trust(std::string_view key, trust_state state) {
            return core::json::object({
              {"path", key},
              {"state", to_string(state)},
              {"trusted", state != trust_state::UNTRUSTED},
            });
        }

        core::result<command_outcome> project_create(command_invocation &invocation) {
            CONJURE_TRY_ASSIGN(const std::string_view pathText, require_string(invocation.args, "path"));
            CONJURE_TRY_ASSIGN(const std::string_view name, require_string(invocation.args, "name"));
            if (name.empty()) {
                return invalid_args("args.name: a project needs a name");
            }
            const std::filesystem::path root = std::filesystem::path(std::string(pathText));
            std::error_code ignored = {};
            if (std::filesystem::exists(root / "project.json", ignored)) {
                return invalid_args(std::format("'{}' already holds a project.json", root.generic_string()));
            }
            // Fresh only when this call made the folder, under the account that runs the editor. An empty folder
            // that was already there is not: its owner, or anyone it lets write, can add a module.json later.
            // Asking create_directories, not looking first, leaves no moment for someone to make it in between.
            const std::filesystem::path folder = root.has_filename() ? root : root.parent_path();
            std::error_code createFailure = {};
            const bool freshFolder = std::filesystem::create_directories(folder, createFailure) && !createFailure;
            std::filesystem::create_directories(root / "assets" / "scenes", ignored);
            std::filesystem::create_directories(root / "assets" / "prefabs", ignored);
            std::filesystem::create_directories(root / "scripts", ignored);
            if (!std::filesystem::is_directory(root, ignored)) {
                return io_error(std::format("cannot create '{}'", root.generic_string()));
            }
            // Built as a document so any name (quotes, backslashes, control characters) serialises correctly.
            const core::json::document description = core::json::object({
              {"schema_version", 1},
              {"name", name},
              {"assets_root", "assets"},
            });
            core::result<engine::project> project = engine::project::parse(description.to_string(), root);
            if (!project.has_value()) {
                return wrap(project.get_error());
            }
            const core::result<void> saved = project.value().save();
            if (!saved.has_value()) {
                return io_error(std::format("cannot write project.json: {}", saved.get_error().message()));
            }
            // A project the editor wrote into a folder it made holds nothing but what the editor put there, so it
            // is trusted without a question (decision D27). One created in a folder that was already there, empty
            // or not, is not: what is or will be in it is somebody else's.
            trust_state trusted = trust_state::UNTRUSTED;
            project_trust *trust = invocation.context.trust();
            if (freshFolder && trust != nullptr) {
                const core::result<trust_state> recorded = trust->trust(root, true, "created");
                if (recorded.has_value()) {
                    trusted = recorded.value();
                } else {
                    CONJURE_LOG_WARN(
                      LOG_EDITOR,
                      "project.create: the new project '{}' could not be recorded as trusted: {}",
                      root.generic_string(),
                      recorded.get_error().message()
                    );
                }
            }
            command_outcome outcome = {};
            outcome.label = std::format("Create project '{}'", name);
            outcome.result = describe_project(project.value());
            outcome.result.set("trust", to_string(trusted));
            return outcome;
        }

        core::result<command_outcome> project_open(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(const std::string_view pathText, require_string(invocation.args, "path"));
            const std::filesystem::path root = std::filesystem::path(std::string(pathText));
            CONJURE_TRY_ASSIGN(const engine::project project, load_project(root));
            if (context.host() == nullptr) {
                return not_available("project.open: this session has no process host to restart the engine");
            }
            if (!context.play().is_editing()) {
                return core::make_error(
                  protocol_error_code::WRONG_PLAY_STATE,
                  "stop playing before opening a project"
                );
            }
            // At request time: the restart that replaces the scene happens at the end of the frame. A project nobody
            // answered for is refused for that first (D27): the question is the one to answer before any other, and
            // the window asks it before the unsaved-changes prompt.
            const project_trust *trust = context.trust();
            if (trust == nullptr || trust->is_trusted(root)) {
                CONJURE_TRY(require_clean_or_discard(context, invocation.args));
            }
            const core::result<void> requested = context.host()->request_open_project(root);
            if (!requested.has_value()) {
                if (requested.get_error().is(protocol_error_code::PROJECT_NOT_TRUSTED)) {
                    // Nobody answered for the project (decision D27). The client is told what to send, and where
                    // a window is open the person at it is asked as well; a refusal is never an answer.
                    const core::result<std::string> key = project_trust::project_key(root);
                    const bool asked = context.raise_trust_prompt(root);
                    invocation.errorDetails = core::json::object({
                      {"path", key.has_value() ? std::string_view(key.value()) : std::string_view(pathText)},
                      {"state", to_string(trust_state::UNTRUSTED)},
                      {"prompt", asked},
                    });
                    CONJURE_LOG_INFO(
                      LOG_EDITOR,
                      "project.open: '{}' is not trusted; client {} was refused{}",
                      root.generic_string(),
                      invocation.clientId,
                      asked ? " and the editor window asks" : ""
                    );
                }
                return wrap(requested.get_error());
            }
            command_outcome outcome = {};
            outcome.result = describe_project(project);
            outcome.result.set("pending", true);
            return outcome;
        }

        core::result<command_outcome> project_trust_grant(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(const std::string_view pathText, require_string(invocation.args, "path"));
            project_trust *trust = context.trust();
            if (trust == nullptr) {
                return not_available("project.trust: this session keeps no project trust");
            }
            const std::filesystem::path root = std::filesystem::path(std::string(pathText));
            // A project is trusted, not a folder that may become one: the same checks as project.open.
            CONJURE_TRY(load_project(root));
            const bool remember = bool_or(invocation.args, "remember", true);
            const std::string_view origin = trust_origin(context, invocation.clientId);
            const core::result<trust_state> state = trust->trust(root, remember, origin);
            if (!state.has_value()) {
                return wrap(state.get_error());
            }
            const core::result<std::string> key = project_trust::project_key(root);
            if (!key.has_value()) {
                return wrap(key.get_error());
            }
            context.close_trust_prompt_for(root);
            CONJURE_LOG_INFO(
              LOG_EDITOR,
              "project trust: '{}' is trusted ({}), answered by client {} ({})",
              key.value(),
              to_string(state.value()),
              invocation.clientId,
              origin
            );
            command_outcome outcome = {};
            outcome.result = describe_trust(key.value(), state.value());
            outcome.result.set("remembered", state.value() == trust_state::REMEMBERED);
            return outcome;
        }

        core::result<command_outcome> project_revoke_trust(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(const std::string_view pathText, require_string(invocation.args, "path"));
            project_trust *trust = context.trust();
            if (trust == nullptr) {
                return not_available("project.revoke_trust: this session keeps no project trust");
            }
            // The folder may be gone by now, so nothing is loaded: an answer can be taken back for any path.
            const std::filesystem::path root = std::filesystem::path(std::string(pathText));
            const core::result<std::string> key = project_trust::project_key(root);
            if (!key.has_value()) {
                return wrap(key.get_error());
            }
            const core::result<bool> revoked = trust->revoke(root);
            if (!revoked.has_value()) {
                return wrap(revoked.get_error());
            }
            if (revoked.value()) {
                CONJURE_LOG_INFO(
                  LOG_EDITOR,
                  "project trust: '{}' is no longer trusted, revoked by client {} ({})",
                  key.value(),
                  invocation.clientId,
                  trust_origin(context, invocation.clientId)
                );
            }
            command_outcome outcome = {};
            outcome.result = describe_trust(key.value(), trust->state_of(root));
            outcome.result.set("revoked", revoked.value());
            return outcome;
        }

        core::result<command_outcome> project_trust_state(command_invocation &invocation) {
            editor_context &context = invocation.context;
            project_trust *trust = context.trust();
            if (trust == nullptr) {
                return not_available("project.trust_state: this session keeps no project trust");
            }
            const std::string_view pathText = string_or(invocation.args, "path", "");
            if (pathText.empty() && !context.has_project()) {
                return invalid_args("args.path: no project is open, so the request must name one");
            }
            const std::filesystem::path root =
              pathText.empty() ? context.project()->root_directory() : std::filesystem::path(std::string(pathText));
            const core::result<std::string> key = project_trust::project_key(root);
            if (!key.has_value()) {
                return wrap(key.get_error());
            }
            command_outcome outcome = {};
            outcome.result = describe_trust(key.value(), trust->state_of(root));
            return outcome;
        }

        core::result<command_outcome> project_save(command_invocation &invocation) {
            engine::project *project = invocation.context.project();
            const core::result<void> saved = project->save();
            if (!saved.has_value()) {
                return io_error(std::format("cannot write project.json: {}", saved.get_error().message()));
            }
            command_outcome outcome = {};
            outcome.label = "Save project";
            outcome.result = core::json::object({{"path", project->file_path().generic_string()}});
            return outcome;
        }

        core::result<command_outcome> project_info(command_invocation &invocation) {
            command_outcome outcome = {};
            outcome.result = describe_project(*invocation.context.project());
            return outcome;
        }

        core::result<command_outcome> project_list_scenes(command_invocation &invocation) {
            editor_context &context = invocation.context;
            std::vector<std::string> scenes = {};
            const core::result<void> enumerated = context.filesystem().enumerate(
              "assets://",
              core::vfs::enumerate_flags::RECURSIVE | core::vfs::enumerate_flags::FILES,
              [&scenes](std::string_view path, const core::vfs::file_stat &stat) {
                  (void) stat;
                  if (core::str::ends_with(path, ".scene.json")) {
                      scenes.emplace_back(path);
                  }
              }
            );
            if (!enumerated.has_value() && enumerated.get_error().generic_code() != core::error_code::NOT_FOUND) {
                return wrap(enumerated.get_error());
            }
            command_outcome outcome = {};
            outcome.result = core::json::object({{"scenes", string_array(scenes)}, {"count", scenes.size()}});
            return outcome;
        }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        /// <summary>
        /// A project's rendering.defaults as a document: null when the key is absent or null (both mean engine
        /// defaults), so the two spellings compare equal.
        /// </summary>
        [[nodiscard]] core::json::document render_defaults_of(const engine::project &project) {
            return core::json::document::from_value(project.description().renderingSection.root()["defaults"]);
        }

        /// <summary>
        /// What project.set_settings pushes to the live rendering defaults after it saved: nothing when the edit leaves
        /// rendering.defaults as it was, otherwise the settings the new value reads to as the editor reads them at
        /// startup (renderer::read_render_settings): a leaf that still holds a problem the edit was allowed to keep
        /// stays at its engine default, every valid leaf takes its value. With no problem left that is exactly what
        /// the strict renderer::render_settings_from_json gives.
        /// </summary>
        struct render_defaults_change {
            bool changed = false;
            renderer::render_settings settings = {};
        };

        /// <summary>
        /// The slash paths of a reading's problems ("rendering/defaults/ssao/radius"), sorted and without repeats.
        /// Unknown keys are never problems.
        /// </summary>
        [[nodiscard]] std::vector<std::string> problem_paths(const renderer::render_settings_reading &reading) {
            std::vector<std::string> paths = {};
            paths.reserve(reading.errors.size());
            for (const renderer::render_settings_problem &problem : reading.errors) {
                paths.push_back(problem.path);
            }
            std::sort(paths.begin(), paths.end());
            paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
            return paths;
        }

        /// <summary>
        /// The slash paths under rendering.defaults a project.set_settings merge patch sets, in the reader's path
        /// form: nothing when the patch has no "rendering"; "rendering/defaults" when "rendering", or its "defaults",
        /// is there but is not an object (null included); otherwise "rendering/defaults/&lt;group&gt;" for each member
        /// of "defaults" that is not an object (null included) and "rendering/defaults/&lt;group&gt;/&lt;key&gt;" for
        /// each member of one that is. Group and key names are taken as the patch spells them, and nothing deeper is
        /// walked: a leaf is set as a whole.
        /// </summary>
        [[nodiscard]] std::vector<std::string> touched_render_defaults(const core::json::value &patch) {
            constexpr std::string_view DEFAULTS_PATH = "rendering/defaults";
            std::vector<std::string> touched = {};
            if (!patch.contains("rendering")) {
                return touched;
            }
            const core::json::value rendering = patch["rendering"];
            if (!rendering.is_object()) {
                touched.emplace_back(DEFAULTS_PATH);
                return touched;
            }
            if (!rendering.contains("defaults")) {
                return touched;
            }
            const core::json::value defaults = rendering["defaults"];
            if (!defaults.is_object()) {
                touched.emplace_back(DEFAULTS_PATH);
                return touched;
            }
            for (const core::json::member &group : defaults.members()) {
                if (!group.item.is_object()) {
                    touched.push_back(std::format("{}/{}", DEFAULTS_PATH, group.key));
                    continue;
                }
                for (const core::json::member &leaf : group.item.members()) {
                    touched.push_back(std::format("{}/{}/{}", DEFAULTS_PATH, group.key, leaf.key));
                }
            }
            return touched;
        }

        /// <summary>
        /// True when a problem path and a touched path name the same member or one lies beneath the other
        /// ("rendering/defaults/ssao" and "rendering/defaults/ssao/radius"); a prefix counts only at a '/' boundary,
        /// so "rendering/defaults/ssao" does not overlap "rendering/defaults/ssao_extra".
        /// </summary>
        [[nodiscard]] bool paths_overlap(std::string_view problem, std::string_view touched) noexcept {
            const std::string_view shorter = problem.size() <= touched.size() ? problem : touched;
            const std::string_view longer = problem.size() <= touched.size() ? touched : problem;
            if (!longer.starts_with(shorter)) {
                return false;
            }
            return longer.size() == shorter.size() || longer[shorter.size()] == '/';
        }

        /// <summary>
        /// Checks the rendering.defaults of a parsed project.set_settings result against the project's current ones,
        /// before anything is replaced or saved (render-settings design 2.4, owner Q5 B): an edit never fails worse.
        /// Unchanged defaults are not looked at, so an edit elsewhere in the file never fails on a problem the editor
        /// loaded leniently. Changed defaults are read once with renderer::read_render_settings, and the first problem
        /// in the reader's order that the edit may not keep is INVALID_ARGS with the strict check's message
        /// ("&lt;path&gt;: &lt;reason&gt;"). A merge ('replace' false, 'patch' its patch) may keep a problem only at a
        /// path the current defaults already have a problem at, and only when no member the patch sets
        /// (touched_render_defaults) is that path, lies beneath it or holds it, so a merge never adds a problem and
        /// never leaves one in a leaf, group or defaults value it sets. A replace (the inverse an undo or an atomic
        /// editor.batch rollback applies, or any client's replace; 'patch' is not looked at) may keep a problem at a
        /// path the current defaults or editor_context::opened_render_defaults() have one at. Every accepted state's
        /// problem paths are therefore among the opened file's, so every inverse and rollback target passes. The
        /// exposure range's one cross-field problem keeps its literal path (max_ev100, or min_ev100 when only that
        /// key is given). Only called while engine_context::renderDefaults is published; a build without the
        /// renderer checks nothing.
        /// </summary>
        [[nodiscard]] core::result<render_defaults_change> check_render_defaults(
          const editor_context &context,
          const engine::project &current,
          const engine::project &parsed,
          const core::json::value &patch,
          bool replace
        ) {
            render_defaults_change change = {};
            const core::json::document next = render_defaults_of(parsed);
            const core::json::document previous = render_defaults_of(current);
            if (next == previous) {
                return change;
            }
            const renderer::render_settings_reading reading = renderer::read_render_settings(next.root());
            std::vector<std::string> allowed = problem_paths(renderer::read_render_settings(previous.root()));
            std::vector<std::string> touched = {};
            if (replace) {
                const std::vector<std::string> opened =
                  problem_paths(renderer::read_render_settings(context.opened_render_defaults().root()));
                allowed.insert(allowed.end(), opened.begin(), opened.end());
                std::sort(allowed.begin(), allowed.end());
                allowed.erase(std::unique(allowed.begin(), allowed.end()), allowed.end());
            } else {
                touched = touched_render_defaults(patch);
            }
            for (const renderer::render_settings_problem &problem : reading.errors) {
                const bool kept = std::binary_search(allowed.begin(), allowed.end(), problem.path);
                const bool edited = std::any_of(touched.begin(), touched.end(), [&problem](const std::string &path) {
                    return paths_overlap(problem.path, path);
                });
                if (kept && !edited) {
                    continue;
                }
                return core::make_error(protocol_error_code::INVALID_ARGS, "{}: {}", problem.path, problem.reason);
            }
            change.changed = true;
            change.settings = reading.settings;
            return change;
        }
#endif

        /// <summary>
        /// True when a project.set_settings request brings a legacy rendering.anti_aliasing (anything but null) that
        /// project::parse would drop because 'next', the document the request produced (the merged file, or the
        /// replacement), also holds rendering.defaults.anti_aliasing in an object rendering.defaults: the drop case of
        /// the parse's legacy move. 'settings' is the request's patch or replacement document. A legacy key that
        /// parse moves (no rendering.defaults.anti_aliasing) or keeps (a rendering.defaults that is not an object) is
        /// not reported.
        /// </summary>
        [[nodiscard]] bool legacy_anti_aliasing_would_be_dropped(
          const core::json::value &settings,
          const core::json::document &next
        ) {
            if (settings["rendering"]["anti_aliasing"].is_null()) {
                return false;
            }
            const core::json::value defaults = next.root()["rendering"]["defaults"];
            return defaults.is_object() && defaults.contains("anti_aliasing");
        }

        core::result<command_outcome> project_set_settings(command_invocation &invocation) {
            editor_context &context = invocation.context;
            engine::project *project = context.project();
            const core::json::value settings = invocation.args["settings"];
            if (!settings.is_object()) {
                return invalid_args("args.settings: expected an object of project.json members");
            }
            const bool replace = bool_or(invocation.args, "replace", false);
            core::json::document previous = project->to_json();
            core::json::document next = replace ? core::json::document::from_value(settings) : project->to_json();
            if (!replace && !next.merge_patch(settings)) {
                return internal("merging the settings failed");
            }
            // Refused rather than saved without the setting the request asked for (owner Q2 B), in every build and
            // before the parse, which would drop the key with a WARN. A replace gets no exemption: the inverse an
            // undo sends is project::to_json(), which has already moved the legacy key, so it never holds the pair.
            if (legacy_anti_aliasing_would_be_dropped(settings, next)) {
                return invalid_args(
                  "args.settings.rendering.anti_aliasing: this legacy key would be ignored because the resulting "
                  "project.json also holds rendering.defaults.anti_aliasing; set rendering.defaults.anti_aliasing "
                  "instead (msaa is msaa_sample_count there)"
                );
            }
            core::result<engine::project> parsed = engine::project::parse(next.to_string(), project->root_directory());
            if (!parsed.has_value()) {
                return core::make_error(protocol_error_code::INVALID_ARGS, parsed.get_error().message());
            }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            // Checked against the project as it still is and from the parsed project, which has already moved a
            // legacy rendering.anti_aliasing into rendering.defaults; a refusal leaves the project and its file alone.
            renderer::render_defaults *liveDefaults = context.engine_context().renderDefaults;
            render_defaults_change renderChange = {};
            if (liveDefaults != nullptr) {
                CONJURE_TRY_ASSIGN(
                  renderChange,
                  check_render_defaults(context, *project, parsed.value(), settings, replace)
                );
            }
#endif
            // Saved before it replaces the editor's copy: the save replaces project.json in one step, so any failed
            // save leaves project.json, the editor's copy and the live rendering defaults agreeing on the old settings.
            engine::project edited = std::move(parsed).value();
            const core::result<void> saved = edited.save();
            if (!saved.has_value()) {
                return io_error(std::format("cannot write project.json: {}", saved.get_error().message()));
            }
            *project = std::move(edited);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            // The next frame's extraction reads the new defaults, so the picture follows the edit and its undo.
            if (liveDefaults != nullptr && renderChange.changed) {
                liveDefaults->set(renderChange.settings);
            }
#endif
            command_outcome outcome = {};
            outcome.label = "Project settings";
            outcome.result = describe_project(*project);
            outcome.inverse = command_inverse{
              "project.set_settings",
              core::json::object({{"settings", previous}, {"replace", true}}),
            };
            return outcome;
        }

        /// <summary>
        /// The game's scripts/Game.csproj (the file script.create writes and script.compile builds), or an empty path
        /// when the project has none.
        /// </summary>
        [[nodiscard]] std::filesystem::path game_scripts_project(editor_context &context) {
            const std::filesystem::path scripts =
              context.project()->root_directory() / std::filesystem::path(SCRIPTS_PROJECT);
            std::error_code probe = {};
            if (!std::filesystem::is_regular_file(scripts, probe)) {
                return {};
            }
            return scripts;
        }

        /// <summary>
        /// The path with '/' separators as UTF-8, for messages: generic_string() would give the ANSI code page on
        /// Windows.
        /// </summary>
        [[nodiscard]] std::string display_path(const std::filesystem::path &path) {
            const std::u8string text = path.generic_u8string();
            return std::string(text.begin(), text.end());
        }

        /// <summary>
        /// Names where export step 3 takes the engine's managed code from, and the game's scripts/Game.csproj when the
        /// project has one (the file script.create writes and script.compile builds). An installed editor copies the
        /// prebuilt SDK of its install layout (owner decision OWN-INSTALL): the managed/ folder beside it,
        /// editor_context::prebuilt_managed_directory(), when it holds the manifest the build target
        /// conjure_managed_sdk_export writes; the pipeline checks the rest of that folder, the native API hash
        /// included, before it writes anything. That folder wins even when the bootstrap project exists too (an
        /// editor packaged on the machine that built it): publishing whatever revision that source holds now would
        /// skip the hash check. Only a folder without the manifest, which a build tree's bin/managed always is, lets
        /// an editor run from its build tree publish Conjure.Bootstrap from the engine source it was built from
        /// (editor_context::bootstrap_project(), follow-up FU-PDB). An editor with neither is NOT_AVAILABLE naming
        /// both: exporting anyway would ship a game whose runtime starts the .NET host and finds no managed code.
        /// </summary>
        [[nodiscard]] core::result<void> name_managed_projects(
          editor_context &context,
          engine::export_settings &settings
        ) {
            std::error_code probe = {};
            const std::filesystem::path prebuilt = context.prebuilt_managed_directory();
            const std::filesystem::path manifest =
              prebuilt / std::filesystem::path(engine::export_pipeline::MANAGED_SDK_MANIFEST_NAME);
            if (!prebuilt.empty() && std::filesystem::is_regular_file(manifest, probe)) {
                settings.prebuiltManagedDirectory = prebuilt;
                settings.scriptsProject = game_scripts_project(context);
                return core::result<void>::success();
            }
            const std::filesystem::path &bootstrap = context.bootstrap_project();
            const bool fromSource = !bootstrap.empty() && std::filesystem::is_regular_file(bootstrap, probe);
            if (fromSource) {
                settings.bootstrapProject = bootstrap;
                settings.scriptsProject = game_scripts_project(context);
                return core::result<void>::success();
            }
            constexpr std::string_view UNKNOWN_SOURCE =
              "this editor knows no Conjure.Bootstrap project (it was built without scripting, or to be installed)";
            const std::string source = bootstrap.empty()
              ? std::string(UNKNOWN_SOURCE)
              : std::format("the engine source this editor was built from has no '{}'", display_path(bootstrap));
            return not_available(std::format(
              "managed code cannot be exported: {}, and its managed directory '{}' holds no prebuilt SDK ({}, which "
              "the build target conjure_managed_sdk_export publishes into <build>/bin/managed_export for an installed "
              "editor); pass publishManaged false to export without managed code",
              source,
              display_path(prebuilt),
              engine::export_pipeline::MANAGED_SDK_MANIFEST_NAME
            ));
        }

        /// <summary>
        /// Whether 'directory' holds a player that export step 5 can copy into a game: the Distribution runtime an
        /// installed editor carries as player/ (ticket #101, cmake/ConjurePackaging.cmake). Its files are named by
        /// engine::export_pipeline::runtime_executable_name(), core::dynamic_library::decorate_name("conjure_shared"),
        /// the shaders/ folder and engine::export_pipeline::NOTICES_FILE_NAME. A folder this accepts becomes the
        /// default distribution directory, so a game exported from it is expected to start.
        /// </summary>
        [[nodiscard]] bool holds_player(const std::filesystem::path &directory) {
            std::error_code ignored = {};
            return
              std::filesystem::is_regular_file(
                directory / engine::export_pipeline::runtime_executable_name(), ignored
              ) &&
              std::filesystem::is_regular_file(
                directory / core::dynamic_library::decorate_name("conjure_shared"), ignored
              ) &&
              std::filesystem::is_directory(directory / "shaders", ignored) &&
              std::filesystem::is_regular_file(directory / engine::export_pipeline::NOTICES_FILE_NAME, ignored);
        }

        /// <summary>
        /// Where an installed editor keeps the player: the player/ folder beside the executable
        /// (cmake/ConjurePackaging.cmake). A build tree has none.
        /// </summary>
        [[nodiscard]] std::filesystem::path player_directory(const editor_context &context) {
            return context.engine().engine_directory() / "player";
        }

        /// <summary>
        /// The folder export step 5 copies the runtime from when the request names none: the installed editor's
        /// player/ folder when holds_player() accepts it, otherwise none, which exports the pack and project files
        /// only and says so.
        /// </summary>
        [[nodiscard]] std::filesystem::path default_distribution_directory(const editor_context &context) {
            std::filesystem::path player = player_directory(context);
            if (!holds_player(player)) {
                return {};
            }
            return player;
        }

        core::result<command_outcome> project_export(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(const std::string_view directoryText, require_string(invocation.args, "directory"));
            if (directoryText.empty()) {
                return invalid_args("args.directory: an output directory is required");
            }
            engine::export_settings settings = {};
            // Both folders follow the rule of every path argument: relative means relative to the project root,
            // not to wherever the editor was started (code sweep F187).
            settings.outputDirectory = project_relative_path(context, directoryText);
            const std::string_view distribution = string_or(invocation.args, "distributionDirectory", "");
            // Without a named folder an installed editor copies the player it carries (ticket #101).
            settings.distributionDirectory = distribution.empty()
              ? default_distribution_directory(context)
              : project_relative_path(context, distribution);
            settings.copyRuntime = bool_or(invocation.args, "copyRuntime", !settings.distributionDirectory.empty());
            settings.copyShaders = settings.copyRuntime;
            if (settings.copyRuntime && !distribution.empty()) {
                // The folder the runtime is copied from must be there before anything is cooked: checked here, a
                // missing one answers PATH_NOT_FOUND like every other missing path (code sweep F656) instead of
                // the pipeline's IO_ERROR for the first file it cannot copy.
                std::error_code ignored = {};
                if (!std::filesystem::is_directory(settings.distributionDirectory, ignored)) {
                    return unusable_path(settings.distributionDirectory, "not a directory");
                }
            }
            settings.buildNativeModule = bool_or(invocation.args, "buildNativeModule", false);
            // The default follows what the exported game needs, not how this editor runs its own scripts: a project
            // that enables scripting makes the runtime start the .NET host, which needs the managed directory, also
            // when the editor runs the null host (a headless editor does unless --dotnet) or no script runtime at all
            // (--no-scripting). The pipeline publishes only while scripting is enabled in this editor's
            // configuration; with --no-scripting it refuses the export of such a project, and the reply carries its
            // message, instead of shipping the game without its managed code (follow-up FU-NOSCRIPTING).
            // publishManaged false exports without managed code.
            const engine::engine_config *config = context.engine_context().config;
            const bool scriptingEnabled = config != nullptr && config->scripting.enabled;
            settings.publishManaged =
              bool_or(invocation.args, "publishManaged", context.project()->description().scripting.enabled);
            if (settings.publishManaged) {
                if (scriptingEnabled) {
                    CONJURE_TRY(name_managed_projects(context, settings));
                } else {
                    // Only so that the pipeline's refusal names the scripts that would be missing.
                    settings.scriptsProject = game_scripts_project(context);
                }
            }
            settings.dotnetExecutable = context.dotnet_executable();

            const async_reply reply = invocation.reply;
            const u32 clientId = invocation.clientId;
            event_broadcaster &events = context.events();
            const core::stopwatch watch = {};
            engine::export_pipeline pipeline(context.engine_context());
            core::result<engine::export_report> report = pipeline.run(
              settings,
              [&events, clientId](std::string_view step, f32 fraction) {
                  events.emit(
                    editor_event::PROGRESS,
                    core::json::object({
                      {"operation", "project.export"},
                      {"fraction", fraction},
                      {"message", step},
                      {"clientId", clientId},
                    })
                  );
              }
            );
            if (!report.has_value()) {
                reply.fail(classify_error(report.get_error()), report.get_error().message());
                return command_outcome{};
            }
            core::json::document steps = core::json::document::array();
            for (const std::string &step : report.value().steps) {
                steps.push_back(std::string_view(step));
            }
            core::json::document warnings = core::json::document::array();
            for (const std::string &warning : report.value().warnings) {
                warnings.push_back(std::string_view(warning));
            }
            // A plain export is the pack and the project files only: say so, or the folder looks runnable.
            if (settings.distributionDirectory.empty() && !invocation.args.contains("copyRuntime")) {
                warnings.push_back(
                  std::format(
                    "no distribution directory given and no player in '{}'; the runtime executable, library and "
                    "shaders were not copied (pass distributionDirectory, or --distribution with --export)",
                    display_path(player_directory(context))
                  )
                );
            }
            core::json::document result = core::json::object({
              {"directory", settings.outputDirectory.generic_string()},
              {"bytes", report.value().packBytes},
              {"durationMs", watch.elapsed_seconds() * 1000.0},
              {"assetCount", report.value().assetCount},
              {"steps", steps},
              {"warnings", warnings},
            });
            // The runtime executable the pipeline actually copied (its name carries the platform suffix), or
            // null when the runtime was not copied: a path that does not exist would mislead a client.
            result.set_null("runtimePath");
            for (const std::string &copied : report.value().copiedFiles) {
                const bool topLevel = copied.find('/') == std::string::npos;
                if (topLevel && core::vfs::path_utils::stem(copied) == "conjure_runtime") {
                    result.set("runtimePath", (settings.outputDirectory / copied).generic_string());
                    break;
                }
            }
            reply.succeed(std::move(result));
            return command_outcome{};
        }
    }

    void register_project_commands(command_registry &registry) {
        add_command(
          registry,
          make_command(
            "project.create",
            "Creates a project directory with project.json, assets/ and scripts/. A project created in a folder "
            "that did not exist is trusted (result.trust); one created in an existing folder, even an empty one, "
            "is not, see project.trust.",
            R"({"type":"object","properties":{"path":{"type":"string"},"name":{"type":"string"}},)"
            R"("required":["path","name"]})",
            ANY_OBJECT_SCHEMA.data(),
            command_flags::MUTATES | command_flags::NO_UNDO | command_flags::NOT_IN_BATCH,
            &project_create
          )
        );
        add_command(
          registry,
          make_command(
            "project.open",
            "Opens a project: the engine restarts over it at the next frame boundary. Opening runs the project's "
            "scripts and native modules, so a project nobody answered for on this machine is refused with "
            "PROJECT_NOT_TRUSTED (details {path, state, prompt}); send project.trust first. A scene with unsaved "
            "changes is refused unless discard is true, which drops them.",
            R"({"type":"object","properties":{"path":{"type":"string"},"discard":{"type":"boolean"}},)"
            R"("required":["path"]})",
            ANY_OBJECT_SCHEMA.data(),
            command_flags::NOT_IN_BATCH,
            &project_open
          )
        );
        add_command(
          registry,
          make_command(
            "project.trust",
            "Answers yes for a project: its scripts and native modules may run with the rights of the user who "
            "runs the editor, and project.open then opens it. project.open never answers by itself. With remember "
            "(the default) the answer is kept in the per-user trust store of this machine, outside the project; "
            "otherwise, or when there is no store or it cannot be written, it holds until the editor exits (state "
            "says which). The path must hold a project.",
            R"({"type":"object","properties":{"path":{"type":"string"},"remember":{"type":"boolean"}},)"
            R"("required":["path"]})",
            R"({"type":"object","properties":{"path":{"type":"string"},)"
            R"("state":{"type":"string","enum":["session","remembered"]},"trusted":{"type":"boolean"},)"
            R"("remembered":{"type":"boolean"}}})",
            command_flags::NOT_IN_BATCH,
            &project_trust_grant
          )
        );
        add_command(
          registry,
          make_command(
            "project.revoke_trust",
            "Takes the answer for a project back, for the session and in the trust store. The folder need not "
            "exist any more. A project that is open stays open; it is asked about the next time it is opened.",
            R"({"type":"object","properties":{"path":{"type":"string"}},"required":["path"]})",
            R"({"type":"object","properties":{"path":{"type":"string"},)"
            R"("state":{"type":"string","enum":["untrusted","session","remembered"]},"trusted":{"type":"boolean"},)"
            R"("revoked":{"type":"boolean"}}})",
            command_flags::NOT_IN_BATCH,
            &project_revoke_trust
          )
        );
        add_command(
          registry,
          make_command(
            "project.trust_state",
            "Whether a project is trusted: untrusted, session (until the editor exits) or remembered (in the "
            "trust store). Without path, or with an empty one, the open project. Changes nothing and asks nobody.",
            R"({"type":"object","properties":{"path":{"type":"string"}}})",
            R"({"type":"object","properties":{"path":{"type":"string"},)"
            R"("state":{"type":"string","enum":["untrusted","session","remembered"]},"trusted":{"type":"boolean"}}})",
            command_flags::READ_ONLY,
            &project_trust_state
          )
        );
        add_command(
          registry,
          make_command(
            "project.save",
            "Writes project.json.",
            R"({"type":"object"})",
            R"({"type":"object","properties":{"path":{"type":"string"}}})",
            command_flags::MUTATES | command_flags::NO_UNDO | command_flags::REQUIRES_PROJECT,
            &project_save
          )
        );
        add_command(
          registry,
          make_command(
            "project.info",
            "The open project's description.",
            R"({"type":"object"})",
            ANY_OBJECT_SCHEMA.data(),
            command_flags::REQUIRES_PROJECT | command_flags::READ_ONLY,
            &project_info
          )
        );
        add_command(
          registry,
          make_command(
            "project.list_scenes",
            "Every .scene.json under assets://.",
            R"({"type":"object"})",
            R"({"type":"object","properties":{"scenes":{"type":"array"},"count":{"type":"integer"}}})",
            command_flags::REQUIRES_PROJECT | command_flags::READ_ONLY,
            &project_list_scenes
          )
        );
        add_command(
          registry,
          make_command(
            "project.set_settings",
            "Merges members into project.json (startup_scene, window, time, ...) as a JSON merge patch and saves it; "
            "replace puts the whole document in place of the file's. A null leaf removes the key; under "
            "rendering.defaults that means the engine default. With the renderer, a changed rendering.defaults never "
            "fails worse: INVALID_ARGS naming the slash path, nothing saved, when a merge adds a problem at a new path "
            "or leaves one in a leaf it sets, or when a replace (an undo) holds a problem the rendering.defaults the "
            "project was opened with did not; problems already in the file stay until fixed, their leaves at the "
            "engine default. The result applies live from the next frame; a build without the renderer saves "
            "rendering.defaults unchecked. The legacy "
            "rendering.anti_aliasing (msaa) is moved into rendering.defaults.anti_aliasing (msaa_sample_count), and is "
            "INVALID_ARGS when the resulting document also holds rendering.defaults.anti_aliasing.",
            R"({"type":"object","properties":{"settings":{"type":"object","additionalProperties":true},)"
            R"("replace":{"type":"boolean"}},"required":["settings"]})",
            ANY_OBJECT_SCHEMA.data(),
            command_flags::MUTATES | command_flags::REQUIRES_PROJECT | command_flags::ON_DISK,
            &project_set_settings
          )
        );
        add_command(
          registry,
          make_command(
            "project.export",
            "Runs the export pipeline into a directory (progress events while it runs); runtimePath names the copied "
            "runtime executable, null when the runtime was not copied. An export is always a Distribution export: "
            "distributionDirectory names the Distribution build whose runtime is copied; without it an installed "
            "editor copies the player/ folder beside it. Relative directories are relative to the project root. "
            "publishManaged (default: the project enables scripting) copies the "
            "prebuilt SDK of the editor's managed/ folder when that folder holds its manifest (an installed editor), "
            "otherwise publishes Conjure.Bootstrap from the engine source the editor was built from, and builds "
            "scripts/Game.csproj when present. "
            "Publishing and building need a .NET SDK: without a usable one the export fails naming the version "
            "global.json asks for and Microsoft's download page. An editor with neither the source nor the prebuilt "
            "SDK answers NOT_AVAILABLE, and an editor run with --no-scripting refuses a project that enables "
            "scripting.",
            R"({"type":"object","properties":{"directory":{"type":"string"},)"
            R"("distributionDirectory":{"type":"string"},"copyRuntime":{"type":"boolean"},)"
            R"("buildNativeModule":{"type":"boolean"},"publishManaged":{"type":"boolean"}},"required":["directory"]})",
            R"({"type":"object","properties":{"directory":{"type":"string"},"runtimePath":{"type":["string","null"]},)"
            R"("bytes":{"type":"integer"},"durationMs":{"type":"number"},"assetCount":{"type":"integer"},)"
            R"("steps":{"type":"array"},"warnings":{"type":"array"}},"additionalProperties":true})",
            command_flags::ASYNC | command_flags::REQUIRES_PROJECT,
            &project_export
          )
        );
    }
}
