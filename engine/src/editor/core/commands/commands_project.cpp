#include "editor/core/commands/command_support.h"
#include "editor/core/commands/script_files.h"
#include "editor/core/commands/starting_objects.h"
#include "editor/core/component_access.h"
#include "editor/core/example_store.h"
#include "editor/core/export_log.h"
#include "editor/core/export_note.h"
#include "editor/core/project_lists.h"
#include "editor/core/script_move.h"
#include "editor/core/starter_content.h"

#include "conjure/editor/log_category.h"
#include "conjure/editor/project_trust.h"
#include "conjure/editor/protocol/protocol_server.h"

#include "conjure/assets/asset_meta.h"
#include "core/foundation/local_time.h"
#include "conjure/core/clock.h"
#include "conjure/core/file_lock.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/math/transform.h"
#include "conjure/core/native_path.h"
#include "conjure/core/string_id.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/ecs/world.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/engine_error.h"
#include "conjure/engine/export.h"
#include "conjure/engine/project.h"
#include "conjure/engine/project_scripts.h"
#include "conjure/platform/window.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scene/scene_serializer.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/render_settings.h"
#endif

#include <algorithm>
#include <cstddef>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <optional>
#include <set>
#include <span>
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

    core::result<std::filesystem::path> timecoded_export_directory(
      const std::filesystem::path &folder,
      std::string_view stem,
      const std::tm &local
    ) {
        const std::string base = std::format(
          "{}_{:04}{:02}{:02}-{:02}{:02}{:02}",
          stem,
          local.tm_year + 1900,
          local.tm_mon + 1,
          local.tm_mday,
          local.tm_hour,
          local.tm_min,
          local.tm_sec
        );
        for (u32 copy = 1; copy <= 1000; ++copy) {
            const auto leaf = copy == 1 ? base : std::format("{}_{}", base, copy);
            const auto candidate = folder / std::u8string(leaf.begin(), leaf.end());
            const auto entry = core::vfs::native_kind_of(candidate);
            if (!entry.has_value()) {
                if (entry.get_error().is(core::error_code::NOT_FOUND)) {
                    return candidate;
                }
                return wrap(entry.get_error());
            }
        }
        return io_error("No free export folder for this second. Try again.");
    }

    namespace {
        core::json::document describe_project(const engine::project &project) {
            const engine::project_description &description = project.description();
            core::json::document layers = core::json::document::array();
            for (const std::string &layer : description.layers) {
                layers.push_back(std::string_view(layer));
            }
            return core::json::object({
              {"name", std::string_view(description.name)},
              {"path", shown_path(project.root_directory())},
              {"projectFile", shown_path(project.file_path())},
              {"version", std::string_view(description.version)},
              {"engineVersion", std::string_view(description.engineVersion)},
              {"assetsRoot", shown_path(description.assetsRoot)},
              {"startupScene", engine::detail::generic_path_text(description.startupScene)},
              {"icon", std::string_view(description.icon)},
              {"cooked", description.cooked},
              {"layers", layers},
              {"window", core::json::object({
                 {"title", std::string_view(description.window.title)},
                 {"width", description.window.width},
                 {"height", description.window.height},
               })},
            });
        }

        [[nodiscard]] std::filesystem::path project_argument(std::string_view path) {
            return std::filesystem::path(std::u8string(path.begin(), path.end()));
        }

        [[nodiscard]] core::result<engine::project> load_project(const std::filesystem::path &path) {
            auto selected = engine::project::load(path, engine::project_parse_warnings::QUIET);
            if (selected.has_value()) {
                return selected;
            }
            const auto &error = selected.get_error();
            if (error.is(engine::engine_error::PROJECT_NOT_FOUND)) {
                return path_not_found(std::string(error.message()));
            }
            if (!error.is_category<engine::engine_error>()) {
                return io_error(std::string(error.message()));
            }
            return wrap(error);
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

        constexpr std::string_view MAIN_SCENE = "scenes/main.scene.json";

        core::result<std::string> build_starting_scene(editor_context &context, bool simple) {
            // Build in a separate world. New can be on the start screen or over an unsaved project.
            ecs::world world(context.components());
            scene::scene scene(world, nullptr);
            scene.set_name("Main");
            if (simple) {
                CONJURE_TRY_ASSIGN(const auto parts, shape_components(context, "plane"));
                CONJURE_TRY_ASSIGN(const auto ground, scene.create_entity(core::string_id("Ground")));
                for (const auto &part : parts.root().members()) {
                    CONJURE_TRY_ASSIGN(const auto id, access::resolve_component_type(context.components(), part.key));
                    CONJURE_TRY(access::add_component(scene, ground, id, part.item));
                }

                CONJURE_TRY_ASSIGN(
                  const auto sky,
                  starting_asset(context, "engine://skies/day.hdr", "conjure.renderer.environment")
                );
                CONJURE_TRY_ASSIGN(const auto environment, scene.create_entity(core::string_id("Environment")));
                CONJURE_TRY_ASSIGN(
                  const auto envId,
                  access::resolve_component_type(context.components(), "environment")
                );
                const auto lighting = core::json::object({{"environment", sky.to_string()}});
                CONJURE_TRY(access::add_component(scene, environment, envId, lighting.root()));

                CONJURE_TRY_ASSIGN(const auto sun, scene.create_entity(core::string_id("Sun")));
                CONJURE_TRY_ASSIGN(const auto lightId, access::resolve_component_type(context.components(), "light"));
                const auto daylight = core::json::object({{"lightData", core::json::object({
                  {"type", "DIRECTIONAL"},
                  {"intensity", 3.0f},
                  {"castsShadows", true},
                })}});
                CONJURE_TRY(access::add_component(scene, sun, lightId, daylight.root()));
                // A light shines down its own Y axis. This turn brings it from behind the scene on the right, and
                // the entity stands where the light comes from, so its mark isn't inside the ground.
                math::transform above = {};
                above.rotation = glm::normalize(math::quat(0.82f, -0.35f, -0.42f, -0.18f));
                above.position = above.rotation * math::vec3(0.0f, 5.0f, 0.0f);
                CONJURE_TRY(scene.set_local_transform(sun, above));

                CONJURE_TRY_ASSIGN(const auto camera, scene.create_entity(core::string_id("Camera")));
                CONJURE_TRY_ASSIGN(const auto cameraId, access::resolve_component_type(context.components(), "camera"));
                const auto mainCamera = core::json::object({{"isMain", true}});
                CONJURE_TRY(access::add_component(scene, camera, cameraId, mainCamera.root()));
                // Brighten daylight by one stop and limit adaptation so night stays dark.
                CONJURE_TRY_ASSIGN(
                  const auto lookId,
                  access::resolve_component_type(context.components(), "post_process")
                );
                const auto brighter = core::json::object({
                  {"overridePostProcess", true},
                  {"postProcess", core::json::object({{"exposureCompensation", 1.0f}, {"minEv100", -3.0f}})},
                });
                CONJURE_TRY(access::add_component(scene, camera, lookId, brighter.root()));
                const auto pose = math::transform::look_at(
                  math::vec3(0.0f, 3.0f, 6.0f), math::vec3(0.0f), math::vec3(0.0f, 1.0f, 0.0f)
                );
                CONJURE_TRY(scene.set_local_transform(camera, pose));
            }
            // Written as a scene of today, so that the first step in it already names the parts of its copies.
            scene::scene_text fresh = {};
            fresh.file.kind = scene::prefab_file_kind::SCENE;
            fresh.file.version = scene::NESTED_FORMAT_VERSION;
            fresh.file.name = std::string(scene.name());
            CONJURE_TRY_ASSIGN(
              scene::written_scene written,
              scene::write_scene_text(scene, fresh, scene::published_prefabs(nullptr))
            );
            return std::move(written.text);
        }

        /// <summary>
        /// Whether the entry at 'path', of the kind 'kind', can hold a project. A link to a folder stands for that
        /// folder, as it does when a project is opened.
        /// </summary>
        [[nodiscard]] bool holds_projects(const std::filesystem::path &path, core::vfs::native_entry_kind kind) {
            using core::vfs::native_entry_kind;
            std::error_code ignored = {};
            return kind == native_entry_kind::DIRECTORY ||
              (kind == native_entry_kind::LINK && std::filesystem::is_directory(core::native_path(path), ignored));
        }

        [[nodiscard]] core::result<void> check_creation_folder(const std::filesystem::path &root) {
            const auto kind = core::vfs::native_kind_of(root);
            if (!kind.has_value()) {
                if (kind.get_error().generic_code() == core::error_code::NOT_FOUND) {
                    return core::status::success();
                }
                return io_error(std::string(kind.get_error().message()));
            }
            if (!holds_projects(root, kind.value())) {
                return io_error(std::format("Not a project folder: '{}'", shown_path(root)));
            }
            const auto entries = core::vfs::list_native_directory(root);
            if (!entries.has_value()) {
                return io_error(std::string(entries.get_error().message()));
            }
            for (const auto &entry : entries.value()) {
                const auto name = shown_path(entry.path.filename());
                if (name == engine::PROJECT_FILE_NAME || core::str::iends_with(name, engine::PROJECT_EXTENSION)) {
                    return invalid_args(std::format("'{}' already holds '{}'", shown_path(root), name));
                }
            }
            return core::status::success();
        }

        /// <summary>
        /// What project.create makes before it writes the project's files. A creation that fails takes it away again
        /// as long as it is still empty, so that the same name can be tried once more. What was there before stays.
        /// </summary>
        class new_project_folders {
            private:
                std::filesystem::path mRoot = {};
                std::vector<std::filesystem::path> mMade = {};      // below mRoot, parents first
                core::file_lock mLock = {};
                bool mFreshState = false;                           // .conjure came with the lock
                bool mKept = false;

            public:
                explicit new_project_folders(std::filesystem::path root);
                ~new_project_folders();

                new_project_folders(const new_project_folders &) = delete;
                new_project_folders &operator=(const new_project_folders &) = delete;

            public:
                /// <summary>
                /// Keeps other editors from writing a project in the folder. Before make(), so that nobody else uses
                /// what this call makes.
                /// </summary>
                [[nodiscard]] core::result<void> lock();

                /// <summary>
                /// Makes the folder 'relative' below the root, unless it is there.
                /// </summary>
                [[nodiscard]] core::result<void> make(const std::filesystem::path &relative);

                /// <summary>
                /// The project is written: everything stays.
                /// </summary>
                void keep() noexcept;
        };

        new_project_folders::new_project_folders(std::filesystem::path root) : mRoot(std::move(root)) {}

        new_project_folders::~new_project_folders() {
            if (mKept) {
                return;
            }
            // A folder that holds something by now refuses to go, and stays.
            constexpr auto ENTRY = core::vfs::native_cleanup::ENTRY;
            for (auto made = mMade.rbegin(); made != mMade.rend(); ++made) {
                (void) core::vfs::remove_native_entry_below(mRoot, *made, ENTRY);
            }
            if (mFreshState) {
                if (mLock.held()) {
                    (void) mLock.release_and_remove();
                }
                (void) core::vfs::remove_native_entry_below(mRoot, ".conjure", ENTRY);
            }
        }

        core::result<void> new_project_folders::lock() {
            const auto state = core::vfs::native_kind_of(mRoot / ".conjure");
            mFreshState = !state.has_value() && state.get_error().generic_code() == core::error_code::NOT_FOUND;
            CONJURE_TRY_ASSIGN(mLock, lock_project_settings(mRoot));
            return core::status::success();
        }

        core::result<void> new_project_folders::make(const std::filesystem::path &relative) {
            const auto made = core::vfs::create_native_directory(mRoot / relative);
            if (made.has_value()) {
                mMade.push_back(relative);
                return core::status::success();
            }
            const auto present = core::vfs::native_kind_of(mRoot / relative);
            if (present.has_value() && present.value() == core::vfs::native_entry_kind::DIRECTORY) {
                return core::status::success();
            }
            return made.get_error();
        }

        void new_project_folders::keep() noexcept {
            mKept = true;
        }

        // The files become visible only by a rename that replaces nothing: a neighbour created after preflight wins.
        // A drive without such a rename (NFS, some shares) looks at the name once more and then renames, which STORE
        // allows and COMMIT does not. No project could be created there otherwise.
        [[nodiscard]] core::result<core::vfs::native_file_identity> publish_new(
          const std::filesystem::path &root,
          const std::filesystem::path &relative,
          std::string_view text
        ) {
            namespace vfs = core::vfs;
            const std::filesystem::path stage = ".create-" + core::uuid::generate().to_string();
            const auto draft = stage / "new";
            CONJURE_TRY(vfs::create_native_directory(root / stage));
            std::optional<vfs::native_file_identity> draftId = {};
            const auto publish = [&]() -> core::result<vfs::native_file_identity> {
                CONJURE_TRY(vfs::write_native_file_atomic(root / draft, std::as_bytes(std::span(text))));
                CONJURE_TRY_ASSIGN(const auto id, vfs::identify_native_file(root / draft));
                draftId = id;
                if (!relative.has_parent_path()) {
                    // Another project could have appeared while the scene was being written.
                    CONJURE_TRY(check_creation_folder(root));
                }
                CONJURE_TRY(vfs::move_native_entry_below(root, draft, relative, vfs::native_move::STORE));
                return id;
            };
            auto outcome = publish();
            if (!outcome.has_value() && draftId.has_value()) {
                const auto current = vfs::identify_native_file(root / draft);
                const auto content = read_file_if_there(root / draft);
                if (current.has_value() && current.value().same_file_and_time(*draftId) &&
                    current.value().changeTime == draftId->changeTime &&
                    content.has_value() && content.value() == text) {
                    (void) vfs::remove_native_entry_below(root, draft, vfs::native_cleanup::ENTRY);
                }
            }
            const auto cleanup = vfs::remove_native_entry_below(root, stage, vfs::native_cleanup::ENTRY);
            if (!cleanup.has_value()) {
                CONJURE_LOG_WARN(LOG_EDITOR, "Check '{}': {}", shown_path(root / stage), cleanup.get_error().message());
            }
            return outcome;
        }

        [[nodiscard]] core::result<void> undo_new_source(
          const std::filesystem::path &root,
          const std::filesystem::path &relative,
          const core::vfs::native_file_identity &id,
          std::string_view text
        ) {
            const auto path = root / relative;
            CONJURE_TRY_ASSIGN(const auto current, core::vfs::identify_native_file(path));
            CONJURE_TRY_ASSIGN(const auto content, read_file_if_there(path));
            if (!current.same_file_and_time(id) || content != text) {
                return io_error("The new file changed outside Conjure and was kept.");
            }
            return core::vfs::remove_native_entry_below(root, relative, core::vfs::native_cleanup::ENTRY);
        }
    }

    core::result<bool> new_project_path::create(const std::filesystem::path &root) {
        // Look for the nearest existing parent. A name is ours only if create_directory itself says so,
        // even when another editor made the same path after this walk.
        std::vector<std::filesystem::path> pending = {root};
        for (auto next = root.parent_path(); !next.empty() && next != next.root_path(); next = next.parent_path()) {
            const auto present = core::vfs::native_kind_of(next);
            if (present.has_value() || present.get_error().generic_code() != core::error_code::NOT_FOUND) {
                break;
            }
            pending.push_back(next);
        }
        bool fresh = false;
        for (auto path = pending.rbegin(); path != pending.rend(); ++path) {
            std::error_code error = {};
            fresh = std::filesystem::create_directory(core::native_path(*path), error);
            if (error) {
                return io_error(std::format(
                  "cannot create '{}': {}", shown_path(*path), core::system_error_message(error)
                ));
            }
            if (fresh) {
                CONJURE_TRY_ASSIGN(const auto id, core::vfs::identify_native_directory(*path));
                mMade.push_back({*path, id});
            }
        }
        return fresh;
    }

    new_project_path::~new_project_path() {
        namespace vfs = core::vfs;
        for (auto made = mMade.rbegin(); made != mMade.rend(); ++made) {
            const auto &path = made->path;
            const auto kind = vfs::native_kind_of(path);
            if (!kind.has_value() || kind.value() != vfs::native_entry_kind::DIRECTORY) {
                continue;
            }
            const auto id = vfs::identify_native_directory(path);
            if (id.has_value() && id->volume == made->identity.volume && id->file == made->identity.file) {
                // ENTRY refuses a directory that has gained any files. Never descend into it.
                (void) vfs::remove_native_entry_below(path.parent_path(), path.filename(), vfs::native_cleanup::ENTRY);
            }
        }
    }

    core::result<void> publish_created_project(
      const std::filesystem::path &root,
      starter::sources files,
      const std::filesystem::path &project,
      std::string_view description
    ) {
        // All templates share the same rules. Leave an occupied name alone, even a dangling link.
        constexpr auto IGNORE_FILE = ".gitignore";
        const auto ignore = core::vfs::native_kind_of(root / IGNORE_FILE);
        if (!ignore.has_value()) {
            if (!ignore.get_error().is(core::error_code::NOT_FOUND)) {
                return io_error(std::string(ignore.get_error().message()));
            }
            files.emplace(
              IGNORE_FILE,
              "# Ignore local editor files and build output.\n"
              "/.conjure/\n/.vs/\n/bin/\n/obj/\n"
            );
        }

        // Only this prefix of the ordered set belongs to us. A later failure unwinds it in reverse, checking
        // each identity and its bytes in case somebody already began editing their new project.
        std::vector<core::vfs::native_file_identity> owned = {};
        auto next = files.begin();
        std::string failure = {};
        while (next != files.end()) {
            const auto written = publish_new(root, path_from(next->first), next->second);
            if (!written.has_value()) {
                failure = std::format("cannot write {}: {}", next->first, written.get_error().message());
                break;
            }
            owned.push_back(written.value());
            ++next;
        }
        if (failure.empty()) {
            const auto saved = publish_new(root, project, description);
            if (saved.has_value()) {
                return core::status::success();
            }
            failure = std::format("cannot write {}: {}", shown_path(project), saved.get_error().message());
        }
        while (!owned.empty()) {
            --next;
            const auto removed = undo_new_source(root, path_from(next->first), owned.back(), next->second);
            if (!removed.has_value()) {
                failure += std::format(". Cannot remove {}: {}", next->first, removed.get_error().message());
            }
            owned.pop_back();
        }
        return io_error(std::move(failure));
    }

    namespace {
        /// <summary>
        /// project.create's template, or what a script from before it had a name says in 'scene'. An invalid value
        /// when neither is given.
        /// </summary>
        [[nodiscard]] core::result<core::json::value> chosen_template(const core::json::value &args) {
            const core::json::value named = args["template"];
            const core::json::value scene = args["scene"];
            if (!named.is_valid()) {
                return scene;
            }
            if (scene.is_valid() && scene.as_string() != named.as_string()) {
                return invalid_args("args.scene: it names another template than args.template, leave it out");
            }
            return named;
        }

        core::result<command_outcome> project_create(command_invocation &invocation) {
            CONJURE_TRY_ASSIGN(const std::string_view pathText, require_string(invocation.args, "path"));
            CONJURE_TRY_ASSIGN(const std::string_view name, require_string(invocation.args, "name"));
            if (name.empty()) {
                return invalid_args("args.name: a project needs a name");
            }
            std::error_code resolveError = {};
            const auto requested = std::filesystem::absolute(project_argument(pathText), resolveError);
            if (pathText.empty() || resolveError) {
                return invalid_args("args.path: choose a folder or a .cnjr file");
            }
            const auto kind = core::vfs::native_kind_of(requested);
            if (!kind.has_value() && kind.get_error().generic_code() != core::error_code::NOT_FOUND) {
                return io_error(std::string(kind.get_error().message()));
            }
            const auto requestedLeaf = shown_path(requested.filename());
            const bool asFile = core::str::iends_with(requestedLeaf, engine::PROJECT_EXTENSION) &&
              (!kind.has_value() || !holds_projects(requested, kind.value()));
            const auto leaf = asFile ? requestedLeaf : engine::project_file_name(name);
            if (leaf.size() <= engine::PROJECT_EXTENSION.size() || leaf.size() > 255 ||
                !core::vfs::path_utils::is_portable_name(leaf)) {
                return invalid_args(std::format("Choose a valid filename before .cnjr instead of '{}'.", leaf));
            }
            const auto root = asFile ? requested.parent_path() : requested;
            const auto fileName = std::filesystem::path(std::u8string(leaf.begin(), leaf.end()));
            const auto projectEntry = core::vfs::native_kind_of(root / "project.json");
            if (projectEntry.has_value()) {
                return invalid_args(std::format("'{}' already holds a project.json", shown_path(root)));
            }
            if (projectEntry.get_error().generic_code() != core::error_code::NOT_FOUND) {
                return io_error(std::string(projectEntry.get_error().message()));
            }
            CONJURE_TRY(check_creation_folder(root));
            CONJURE_TRY_ASSIGN(const auto choice, chosen_template(invocation.args));
            const bool simple = choice.as_string() == "simple";
            const auto assetsRoot = root / "assets";
            const auto selected = invocation.args["starter"];
            starter::choices picked = {};
            if (selected.is_valid()) {
                if (!selected.is_array()) {
                    return invalid_args("args.starter: expected an array of starter item IDs");
                }
                for (const auto id : selected) {
                    if (!id.is_string() || id.as_string().empty()) {
                        return invalid_args("args.starter: each ID must be a nonempty string");
                    }
                    picked.emplace(id.as_string());
                }
            }
            const bool game = choice.is_valid() && !simple && choice.as_string() != "empty";
            std::vector<examples::lease> held = {};
            std::string mainScene(MAIN_SCENE);
            const bool copy = game || !picked.empty();
            starter::sources files = {};
            core::json::document description = core::json::object({{"schema_version", 1}, {"assets_root", "assets"}});
            if (copy) {
                if (!invocation.context.play().is_editing()) {
                    return core::make_error(protocol_error_code::WRONG_PLAY_STATE, "Stop Play before copying assets.");
                }
                const auto id = game ? choice.as_string() : std::string_view();
                CONJURE_TRY_ASSIGN(const auto available, examples::for_creation(invocation.context, id, picked, held));
                const auto *entry = game ? available.find(id) : nullptr;
                if (game && (!entry || !entry->pack.empty())) {
                    return invalid_args(
                      "args.template: expected simple, empty, game-2d, first-person, or an installed example"
                    );
                }
                CONJURE_TRY_ASSIGN(files, starter::prepare(invocation.context, available, id, picked));
                if (entry) {
                    if (!entry->mainScene.empty()) {
                        mainScene = entry->mainScene;
                    }
                    const auto projectFile = files.extract(entry->name + ".cnjr");
                    if (projectFile.empty()) {
                        return io_error("Cannot find the starter project.");
                    }
                    CONJURE_TRY_ASSIGN(description, core::json::document::parse(projectFile.mapped()));
                    if (description.root()["assets_root"].as_string() != "assets" ||
                        description.root()["startup_scene"].as_string() != mainScene) {
                        return io_error(std::format("The starter project needs assets/{}.", mainScene));
                    }
                }
                CONJURE_TRY(starter::check_target(root, files));
            }
            description.set("name", name);
            if (choice.is_valid() && !game) {
                if (simple && !NEEDS_SHAPES.empty()) {
                    return invalid_args(std::format("Simple scene unavailable. {}", NEEDS_SHAPES));
                }
                const auto mainFile = assetsRoot / MAIN_SCENE;
                // A dangling link still owns the name that the atomic scene write would replace.
                const auto mainEntry = core::vfs::native_kind_of(mainFile);
                if (mainEntry.has_value()) {
                    return invalid_args(std::format("'{}' already exists", shown_path(mainFile)));
                }
                if (mainEntry.get_error().generic_code() != core::error_code::NOT_FOUND) {
                    return io_error(std::string(mainEntry.get_error().message()));
                }
                // New refuses a nonempty folder. Leave the name free to retry if installed content is missing.
                auto built = build_starting_scene(invocation.context, simple);
                if (!built.has_value()) {
                    return io_error(std::format(
                      "cannot prepare assets/{}: {}", MAIN_SCENE, built.get_error().message()
                    ));
                }
                files.emplace(std::format("assets/{}", MAIN_SCENE), std::move(built.value()));
                description.set("startup_scene", MAIN_SCENE);
            }
            // Fresh only when this call made the folder, under the account that runs the editor. An empty folder
            // that was already there is not: its owner, or anyone it lets write, can add a module.json later.
            const std::filesystem::path folder = root.has_filename() ? root : root.parent_path();
            new_project_path created;
            CONJURE_TRY_ASSIGN(const bool freshFolder, created.create(folder));
            new_project_folders folders(folder);
            CONJURE_TRY(folders.lock());
            if (copy) {
                CONJURE_TRY(check_creation_folder(root));
                CONJURE_TRY(starter::check_target(root, files));
            }
            const std::filesystem::path assets = "assets";
            for (const auto &directory : {assets, assets / "scenes", assets / "prefabs",
                                         engine::default_scripts_folder(assets)}) {
                const auto made = folders.make(directory);
                if (!made.has_value()) {
                    const auto target = choice.is_valid() ? assetsRoot / path_from(mainScene) : root / fileName;
                    return io_error(std::format(
                      "Cannot write '{}'. Could not create '{}': {}", shown_path(target), shown_path(root / directory),
                      made.get_error().message()
                    ));
                }
            }
            if (copy) {
                std::set<std::filesystem::path> made = {};
                for (const auto &file : files) {
                    std::filesystem::path parent = {};
                    for (const auto &part : path_from(file.first).parent_path()) {
                        parent /= part;
                        if (made.insert(parent).second) {
                            CONJURE_TRY(folders.make(parent));
                        }
                    }
                }
            }
            core::result<engine::project> project = engine::project::parse(description.to_string(), root);
            if (!project.has_value()) {
                return wrap(project.get_error());
            }
            CONJURE_TRY(publish_created_project(
              root, std::move(files), fileName, project.value().to_json().to_string(true)
            ));
            folders.keep();
            created.keep();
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
                      shown_path(root),
                      recorded.get_error().message()
                    );
                }
            }
            command_outcome outcome = {};
            outcome.label = std::format("Create project '{}'", name);
            outcome.result = describe_project(project.value());
            outcome.result.set("projectFile", shown_path(root / fileName));
            outcome.result.set("trust", to_string(trusted));
            return outcome;
        }

        core::result<command_outcome> project_open(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(const std::string_view pathText, require_string(invocation.args, "path"));
            CONJURE_TRY_ASSIGN(const auto project, load_project(project_argument(pathText)));
            const auto &root = project.root_directory();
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
            // In Safe Mode nothing of the project runs, so nobody has to answer and no answer is recorded.
            const bool safeMode = bool_or(invocation.args, "safeMode", false);
            const project_trust *trust = context.trust();
            if (safeMode || trust == nullptr || trust->is_trusted(root)) {
                CONJURE_TRY(require_applied_imports_or_discard(invocation));
                CONJURE_TRY(require_clean_or_discard(invocation));
            }
            const core::result<void> requested = context.host()->request_open_project(
              project.file_path(),
              safeMode ? project_open_mode::SAFE_MODE : project_open_mode::TRUSTED
            );
            if (!requested.has_value()) {
                if (requested.get_error().is(protocol_error_code::PROJECT_NOT_TRUSTED)) {
                    // Nobody answered for the project (decision D27). The client is told what to send, and where
                    // a window is open the person at it is asked as well; a refusal is never an answer.
                    const core::result<std::string> key = project_trust::project_key(root);
                    const bool asked = context.raise_trust_prompt(project.file_path());
                    invocation.errorDetails = core::json::object({
                      {"path", key.has_value() ? std::string_view(key.value()) : std::string_view(pathText)},
                      {"state", to_string(trust_state::UNTRUSTED)},
                      {"prompt", asked},
                    });
                    CONJURE_LOG_INFO(
                      LOG_EDITOR,
                      "project.open: '{}' is not trusted; client {} was refused{}",
                      shown_path(root),
                      invocation.clientId,
                      asked ? " and the editor window asks" : ""
                    );
                }
                return wrap(requested.get_error());
            }
            command_outcome outcome = {};
            outcome.result = describe_project(project);
            outcome.result.set("pending", true);
            outcome.result.set("safeMode", safeMode);
            return outcome;
        }

        core::result<command_outcome> project_close(command_invocation &invocation) {
            editor_context &context = invocation.context;
            if (context.host() == nullptr) {
                return not_available("project.close: this session has no process host to restart the engine");
            }
            if (!context.play().is_editing()) {
                return core::make_error(
                  protocol_error_code::WRONG_PLAY_STATE,
                  "stop playing before closing the project"
                );
            }
            // At request time, as for project.open: the restart that drops them happens at the end of the frame.
            CONJURE_TRY(require_applied_imports_or_discard(invocation));
            CONJURE_TRY(require_clean_or_discard(invocation));
            CONJURE_TRY(context.host()->request_close_project());
            command_outcome outcome = {};
            outcome.result = core::json::object({{"pending", true}});
            return outcome;
        }

        core::result<command_outcome> project_trust_grant(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(const std::string_view pathText, require_string(invocation.args, "path"));
            project_trust *trust = context.trust();
            if (trust == nullptr) {
                return not_available("project.trust: this session keeps no project trust");
            }
            CONJURE_TRY_ASSIGN(const auto selected, load_project(project_argument(pathText)));
            const auto &root = selected.root_directory();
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
            const std::filesystem::path root = project_argument(pathText);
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
              pathText.empty() ? context.project()->root_directory() : project_argument(pathText);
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
            CONJURE_TRY_ASSIGN(const auto file, read_project_settings(*project, {}, true));
            const core::result<void> saved = file.settings.write_file(project->file_path(), true);
            if (!saved.has_value()) {
                return io_error(std::format("cannot write {}: {}", project->file_name(), saved.get_error().message()));
            }
            command_outcome outcome = {};
            outcome.label = "Save project";
            outcome.result = core::json::object({{"path", shown_path(project->file_path())}});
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
                  // A scene the editor rescued into .conjure, where the assets folder is the project folder, is none
                  // of the project's (asset_database::is_editor_path).
                  if (core::str::ends_with(path, ".scene.json") &&
                      !core::str::istarts_with(path, "assets://.conjure/")) {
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
        /// path the current defaults or editor_context::opened_render_defaults() have one at. A problem already
        /// present in the disk version can survive an unrelated edit or a history merge too. The
        /// exposure range's one cross-field problem keeps its literal path (max_ev100, or min_ev100 when only that
        /// key is given). Only called while engine_context::renderDefaults is published; a build without the
        /// renderer checks nothing.
        /// </summary>
        [[nodiscard]] core::result<render_defaults_change> check_render_defaults(
          const editor_context &context,
          const engine::project &current,
          const engine::project &onDisk,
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
            const auto diskDefaults = render_defaults_of(onDisk);
            if (diskDefaults != previous) {
                const auto existing = problem_paths(renderer::read_render_settings(diskDefaults.root()));
                allowed.insert(allowed.end(), existing.begin(), existing.end());
            }
            std::vector<std::string> touched = {};
            if (replace) {
                const std::vector<std::string> opened =
                  problem_paths(renderer::read_render_settings(context.opened_render_defaults().root()));
                allowed.insert(allowed.end(), opened.begin(), opened.end());
            } else {
                touched = touched_render_defaults(patch);
            }
            std::sort(allowed.begin(), allowed.end());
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

        /// <summary>
        /// The name of the type the asset was imported as when that is known and is not the scene type; empty for a
        /// scene and for an asset whose type is not known yet (never imported, or of a type no module registered).
        /// </summary>
        [[nodiscard]] std::string type_name_unless_scene(editor_context &context, const assets::asset_id &id) {
            const assets::asset_database *database = context.asset_database();
            if (database == nullptr) {
                return {};
            }
            const std::optional<assets::asset_record> record = database->find(id);
            if (!record.has_value()) {
                return {};
            }
            const assets::asset_type_desc *type = database->types().find(record->type);
            if (type == nullptr || type->name == scene::SCENE_ASSET_TYPE_NAME) {
                return {};
            }
            return type->name;
        }

        /// <summary>
        /// Emits warning STARTUP_SCENE_UNKNOWN when the project's startup scene is another asset than 'previous'
        /// and names none the editor knows, or one it knows that is no scene. The change is kept, because the scene
        /// may be about to be created, but never silently: unless a scene is there by then, the next start of the
        /// project has no scene to load. The same words are logged at WARN, so the Console shows them to whoever
        /// typed the path into the Project Settings window: the event alone reaches protocol clients only.
        /// </summary>
        void warn_about_unknown_startup_scene(editor_context &context, const std::filesystem::path &previous) {
            const std::filesystem::path &scene = context.project()->description().startupScene;
            if (scene.empty() || context.assets() == nullptr) {
                return;
            }
            // Compared as the asset paths the engine resolves, not as spelt: saving respells a path
            // ("assets://scenes/./main.scene.json" loses its dot), and the same scene named another way is no change.
            const std::string assetPath = engine::detail::startup_scene_asset_path(scene);
            if (engine::detail::startup_scene_asset_path(previous) == assetPath) {
                return;
            }
            // The lookup application::load_startup_scene makes at the next start, asked of the assets the editor
            // knows now; an asset it finds must then load as a scene.
            std::string message = {};
            const std::optional<assets::asset_id> known = context.assets()->find(assetPath);
            if (known.has_value()) {
                const std::string typeName = type_name_unless_scene(context, *known);
                if (typeName.empty()) {
                    return;
                }
                message = std::format(
                  "the startup scene '{}' is an asset of type '{}', not a scene: the game refuses to start with it "
                  "and the editor opens an empty scene",
                  assetPath,
                  typeName
                );
            } else {
                message = std::format(
                  "the startup scene '{}' is no asset the editor knows: unless it exists at the next start, the game "
                  "refuses to start and the editor opens an empty scene",
                  assetPath
                );
            }
            CONJURE_LOG_WARN(LOG_EDITOR, "{}", message);
            context.events().emit(
              editor_event::WARNING,
              core::json::object({
                {"code", "STARTUP_SCENE_UNKNOWN"},
                {"message", message},
                {"path", assetPath},
              })
            );
        }

        /// <summary>
        /// Refuses the settings of a merge that a start with a window would refuse, or that would leave the game
        /// without sound (project::startup_problems()): INVALID_ARGS with the first problem of a check that 'current'
        /// passes. A check that 'current' fails already refuses nothing: it names one problem and may hide others, so
        /// such a project can be mended a setting at a time, in any order.
        /// </summary>
        [[nodiscard]] core::result<void> check_startup_settings(
          const engine::project &current,
          const engine::project &parsed
        ) {
            const std::vector<engine::startup_problem> problems = parsed.startup_problems();
            if (problems.empty()) {
                return core::result<void>::success();
            }
            const std::vector<engine::startup_problem> earlier = current.startup_problems();
            for (const engine::startup_problem &problem : problems) {
                const bool failedBefore =
                  std::any_of(earlier.begin(), earlier.end(), [&problem](const engine::startup_problem &known) {
                      return known.check == problem.check;
                  });
                if (!failedBefore) {
                    return core::make_error(protocol_error_code::INVALID_ARGS, "{}", problem.message);
                }
            }
            return core::result<void>::success();
        }

        // Publish in memory only after the atomic replacement. The optional text is the exact file for Undo.
        core::result<void> write_project_settings(
          engine::project &current,
          engine::project edited,
          const core::json::document &written,
          const core::json::value &text = {}
        ) {
            if (text.is_string()) {
                CONJURE_TRY(core::vfs::write_native_file_atomic(
                  edited.file_path(), std::as_bytes(std::span(text.as_string()))
                ));
            } else {
                CONJURE_TRY(written.write_file(edited.file_path(), true));
            }
            current = std::move(edited);
            return core::result<void>::success();
        }

        core::result<command_outcome> project_set_settings(command_invocation &invocation) {
            // Every refusal in this handler precedes publication. The final write is atomic.
            tell_history(invocation, true);
            editor_context &context = invocation.context;
            engine::project *project = context.project();
            const core::json::value settings = invocation.args["settings"];
            if (!settings.is_object()) {
                return invalid_args("args.settings: expected an object of project members");
            }
            const bool replace = bool_or(invocation.args, "replace", false);
            // The exact text to write, sent by the undo of a change: it must say what
            // the settings say, which a replace alone gives in full.
            const core::json::value textArg = invocation.args["text"];
            if (!textArg.is_null() && (!textArg.is_string() || !replace)) {
                return invalid_args("args.text: expected a string, sent with replace true");
            }
            // A file with a foreign "icon" opens without it, but nothing new may add one. A replace puts back what was
            // there.
            if (const core::json::value icon = settings["icon"]; !replace && !icon.is_null()) {
                const core::result<std::string> picture = engine::project::read_icon(icon);
                if (!picture.has_value()) {
                    return invalid_args(std::format("args.settings.{}", picture.get_error().message()));
                }
                // The start screen reads the picture without the project's assets being open.
                if (picture.value().find('#') != std::string::npos) {
                    return invalid_args(std::format(
                      "args.settings.icon: '{}' is a part of another asset, which the start screen can't show. Name a "
                      "picture file",
                      picture.value()
                    ));
                }
            }
            auto checked = read_project_settings(*project, settings, replace, invocation.takingBack);
            if (!checked.has_value()) {
                return checked.get_error();
            }
            auto file = std::move(checked).value();
            auto next = replace ? core::json::document::from_value(settings) : file.settings;
            if (!replace && !next.merge_patch(settings)) {
                return internal("merging the settings failed");
            }
            // Refused rather than saved without the setting the request asked for (owner Q2 B), in every build and
            // before the parse, which would drop the key with a WARN. An undo uses the original file only when
            // it has no legacy key. Otherwise project::to_json() has already moved the legacy key.
            if (legacy_anti_aliasing_would_be_dropped(settings, next)) {
                return invalid_args(
                  "args.settings.rendering.anti_aliasing: this legacy key would be ignored because the resulting "
                  "project also holds rendering.defaults.anti_aliasing; set rendering.defaults.anti_aliasing "
                  "instead (msaa is msaa_sample_count there)"
                );
            }
            // A request with text puts project.json's earlier bytes back (an undo). Opening the project logged that
            // file's warnings (an unknown top-level key), so these parses are quiet and do not repeat them. A client
            // that sends its own text with a key the opened file did not have gets no WARN for it either (the key is
            // still kept in extensions, and the next open reports it); telling the two apart would mean keeping the
            // opened file's keys, which is not worth it for a WARN.
            const engine::project_parse_warnings warnings =
              textArg.is_string() ? engine::project_parse_warnings::QUIET : engine::project_parse_warnings::LOG;
            core::result<engine::project> parsed =
              project->reparse(next.to_string(), warnings);
            if (!parsed.has_value()) {
                return core::make_error(protocol_error_code::INVALID_ARGS, parsed.get_error().message());
            }
            if (textArg.is_string()) {
                const core::result<core::json::document> raw = core::json::document::parse(textArg.as_string());
                if (!raw.has_value()) {
                    return invalid_args(std::format("args.text: {}", raw.get_error().message()));
                }
                if (raw.value().root()["rendering"].contains("anti_aliasing")) {
                    return invalid_args("args.text: expected project JSON without the legacy rendering.anti_aliasing");
                }
                core::result<engine::project> fromText =
                  project->reparse(textArg.as_string(), warnings);
                if (!fromText.has_value()) {
                    return invalid_args(std::format("args.text: {}", fromText.get_error().message()));
                }
                if (fromText.value().description().time != parsed.value().description().time ||
                    fromText.value().to_json() != parsed.value().to_json()) {
                    return invalid_args("args.text: says something other than args.settings");
                }
                // The exact text is written verbatim. A typed project can silently drop members it
                // does not recognize, so also check what each document preserves on disk.
                if (raw.value() != next) {
                    const auto requested = project_settings_for_comparison(parsed.value(), next.root());
                    const auto exact = project_settings_for_comparison(fromText.value(), raw.value().root());
                    if (requested != exact) {
                        return invalid_args(std::format(
                          "args.text differs from args.settings. '{}' was not saved to {}.",
                          project_setting_label(exact.root(), requested.root()), project->file_name()
                        ));
                    }
                }
                // The in-memory copy and the exact file should agree, including any original path spellings.
                parsed = std::move(fromText);
            }
            const auto &before = project->description();
            const auto &after = parsed.value().description();
            const bool objectNamesChanged = before.layers != after.layers;
            const bool listsChanged = objectNamesChanged || before.audio.groups != after.audio.groups
              || before.extensions.root()["physics_layers"] != after.extensions.root()["physics_layers"];
            if (listsChanged && !invocation.takingBack) {
                if (!context.play().is_editing()) {
                    return core::make_error(
                      protocol_error_code::WRONG_PLAY_STATE,
                      "Stop Play before changing Object Layers, Collision Layers, or Sound Groups."
                    );
                }
                CONJURE_TRY(project_lists::read(after));
            }
            // Refused now, under the row that was edited, instead of at the next opening, when only an edit of the file
            // mends it. Never a replace: an undo or a batch rollback must be able to put back what was there.
            if (!replace) {
                CONJURE_TRY(check_startup_settings(file.loaded, parsed.value()));
            }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            // Checked against the project as it still is and from the parsed project, which has already moved a
            // legacy rendering.anti_aliasing into rendering.defaults; a refusal leaves the project and its file alone.
            renderer::render_defaults *liveDefaults = context.engine_context().renderDefaults;
            render_defaults_change renderChange = {};
            if (liveDefaults != nullptr) {
                CONJURE_TRY_ASSIGN(
                  renderChange,
                  check_render_defaults(context, *project, file.loaded, parsed.value(), settings, replace)
                );
            }
#endif
            // Saved before it replaces the editor's copy: the save replaces project.json in one step, so any failed
            // save leaves project.json, the editor's copy and the live rendering defaults agreeing on the old settings.
            engine::project edited = std::move(parsed).value();
            const auto written = project_settings_for_write(edited, next.root());
            const std::filesystem::path previousStartupScene = project->description().startupScene;
            const auto saved = write_project_settings(*project, std::move(edited), written, textArg);
            if (!saved.has_value()) {
                const auto label = replace ? project_setting_label(written.root(), file.settings.root()) :
                  project_setting_label(settings);
                return io_error(std::format(
                  "Cannot write {}. '{}' was not saved. {}", project->file_name(), label, saved.get_error().message()
                ));
            }
            if (objectNamesChanged) {
                auto &table = context.scene_manager().layers();
                const auto &names = project->description().layers;
                for (u8 slot = 0; slot < scene::layer_table::LAYER_COUNT; ++slot) {
                    const auto id = slot < names.size() && !names[slot].empty()
                      ? core::string_id::intern(names[slot]) : core::string_id::null();
                    table.set_name(slot, id);
                }
            }
            warn_about_unknown_startup_scene(context, previousStartupScene);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            // The next frame's extraction reads the new defaults, so the picture follows the edit and its undo.
            if (liveDefaults != nullptr && renderChange.changed) {
                liveDefaults->set(renderChange.settings);
            }
#endif
            command_outcome outcome = {};
            outcome.label = "Project Settings";
            outcome.result = describe_project(*project);
            outcome.inverse = command_inverse{"project.set_settings", std::move(file.inverse)};
            // Both directions need the actual endpoints. A patch alone cannot say which keys changed or
            // distinguish them from another program's edit after a previous undo.
            const auto text = textArg.is_string() ? std::string(textArg.as_string()) : written.to_string(true);
            guard_native_file(*outcome.inverse, project->file_path(), text, file.text);
            outcome.replay = command_request{
              "project.set_settings", textArg.is_string() ? core::json::document::from_value(invocation.args) :
                core::json::object({{"settings", written}, {"replace", true}})
            };
            return outcome;
        }

        /*-----------------------------------------------------------------------*/
        // project.move_scripts


        [[nodiscard]] script_move_folders move_folders_of(const script_project &project) {
            return {.root = project.root, .assets = project.assets, .assetsFolder = project.assetsFolder};
        }

        /// <summary>
        /// project.json with the assembly of the old scripts folder named where builds put it now; nullopt when it
        /// names none there. Edited as a document, so the keys this editor does not know stay.
        /// </summary>
        [[nodiscard]] core::result<std::optional<script_move_file>> move_assembly_setting(
          const script_project &project,
          bool replay
        ) {
            constexpr std::string_view OLD_OUTPUT = "scripts/bin/";
            const auto &opened = project.project->description().scripting.gameAssembly;
            const std::string assembly = shown_path(opened.lexically_normal());
            if (replay && !assembly.starts_with(OLD_OUTPUT)) {
                return std::optional<script_move_file>();
            }
            const std::string &fileName = project.project->file_name();
            const auto unreadable = [&]() {
                return io_error(std::format(
                  "Nothing was moved. Cannot read {} to check the script assembly.", fileName
                ));
            };
            const auto kind = core::vfs::native_kind_of(project.project->file_path());
            if (!kind.has_value() || kind.value() != core::vfs::native_entry_kind::REGULAR_FILE) {
                return unreadable();
            }
            const auto read = read_file_if_there(project.project->file_path());
            if (!read.has_value() || !read.value().has_value()) {
                return unreadable();
            }
            const std::string &text = *read.value();
            if (!replay) {
                // Redo checks the recorded files and hashes. The first move has only the opened assembly.
                const auto disk = project.project->reparse(text);
                if (!disk.has_value()) {
                    return unreadable();
                }
                if (disk.value().description().scripting.gameAssembly != opened) {
                    return invalid_args(std::format(
                      "Nothing was moved. The script assembly in {} changed outside Conjure.", fileName
                    ));
                }
                if (!assembly.starts_with(OLD_OUTPUT)) {
                    return std::optional<script_move_file>();
                }
            }
            core::result<core::json::document> settings = core::json::document::parse(text);
            if (!settings.has_value()) {
                return io_error(std::format("cannot read {}: {}", fileName, settings.get_error().message()));
            }
            const std::filesystem::path artifacts =
              engine::script_artifacts_folder(project.root).lexically_relative(project.root);
            const std::string moved =
              std::format("{}/bin/{}", shown_path(artifacts), assembly.substr(OLD_OUTPUT.size()));
            if (!settings.value().set_pointer("/scripting/assembly", std::string_view(moved))) {
                return internal(fileName + "'s \"scripting\" is not an object");
            }
            script_move_file file = {
              .from = fileName,
              .to = fileName,
              .oldText = text,
              .newText = settings.value().to_string(true),
            };
            file.hash = core::hash::fnv1a64(std::as_bytes(std::span(*file.newText)));
            return std::optional(std::move(file));
        }

        /// <summary>
        /// Gives the editor the settings project.json has after a move or its undo.
        /// </summary>
        void follow_project_settings(const script_project &project, std::span<const script_move_file> files) {
            if (std::ranges::find(files, project.project->file_name(), &script_move_file::to) == files.end()) {
                return;
            }
            const core::result<std::optional<std::string>> text = read_file_if_there(project.project->file_path());
            auto parsed = project.project->reparse(text.has_value() ? text.value().value_or("") : std::string());
            if (parsed.has_value()) {
                *project.project = std::move(parsed).value();
            } else {
                CONJURE_LOG_WARN(
                  LOG_EDITOR,
                  "Open the project again: the changed {} could not be read ({})",
                  project.project->file_name(),
                  parsed.get_error().message()
                );
            }
        }

        /// <summary>
        /// The asset path of a file of a move; empty outside the assets.
        /// </summary>
        [[nodiscard]] std::string asset_path_of(const script_project &project, std::string_view file) {
            const std::string prefix = project.assetsFolder + "/";
            return file.starts_with(prefix) ? assets::make_asset_path("assets", file.substr(prefix.size())) : "";
        }

        /// <summary>
        /// Brings the records and .meta files in line with files that moved from 'from' to 'to'. A file gets the .meta
        /// text 'metas' has for its asset path, so one that comes back is the asset it was. Answers the texts of the
        /// .meta files that are there afterwards and of those that went, by asset path.
        /// </summary>
        [[nodiscard]] core::json::document follow_moved_files(
          editor_context &context,
          const script_project &project,
          std::span<const script_move_file> files,
          bool isUndo,
          const core::json::value &metas
        ) {
            core::json::document kept = core::json::document::object();
            // The snapshot holds every record of the project: written once, not once for each file.
            project.database->hold_snapshot();
            const auto keep = [&](const std::string &assetPath, const std::filesystem::path &meta) {
                const core::result<std::optional<std::string>> text = read_file_if_there(meta);
                if (text.has_value() && text.value().has_value()) {
                    kept.set(assetPath, std::string_view(*text.value()));
                }
            };
            for (const script_move_file &file : files) {
                const std::string left = asset_path_of(project, isUndo ? file.to : file.from);
                const std::string arrived = asset_path_of(project, isUndo ? file.from : file.to);
                const auto meta_of = [&](const std::string &relative) {
                    return project.root / path_from(assets::meta_path_of(relative));
                };
                if (!left.empty()) {
                    keep(left, meta_of(isUndo ? file.to : file.from));
                    follow_source_change(context, *project.database, left);
                }
                if (!arrived.empty()) {
                    const std::filesystem::path meta = meta_of(isUndo ? file.from : file.to);
                    const core::json::value text = metas[arrived];
                    std::error_code ignored = {};
                    if (text.is_string() && !std::filesystem::exists(core::native_path(meta), ignored)) {
                        // Without it the file gets a new one.
                        static_cast<void>(core::vfs::write_native_file_atomic(
                          meta, std::as_bytes(std::span(text.as_string()))
                        ));
                    }
                    follow_source_change(context, *project.database, arrived);
                    keep(arrived, meta);
                }
            }
            const core::result<void> saved = project.database->release_snapshot();
            if (!saved.has_value()) {
                CONJURE_LOG_WARN(LOG_EDITOR, "{}", saved.get_error().message());
            }
            return kept;
        }

        /// <summary>
        /// The files of a move for the one that repeats it: check_same_move() asks for their places and hashes.
        /// </summary>
        [[nodiscard]] core::json::document moved_files_to_json(std::span<const script_move_file> files) {
            core::json::document list = core::json::document::array();
            for (const script_move_file &file : files) {
                list.push_back(core::json::object({
                  {"from", std::string_view(file.from)},
                  {"to", std::string_view(file.to)},
                  {"hash", std::string_view(std::format("{:016x}", file.hash))},
                }));
            }
            return list;
        }

        [[nodiscard]] core::json::document move_record_to_json(
          const script_move_record &record,
          const core::json::document &metas
        ) {
            core::json::document files = core::json::document::array();
            for (const script_move_file &file : record.files) {
                core::json::document item = core::json::object({
                  {"from", std::string_view(file.from)},
                  {"to", std::string_view(file.to)},
                  {"hash", std::string_view(std::format("{:016x}", file.hash))},
                });
                if (file.oldText.has_value()) {
                    item.set("oldText", std::string_view(*file.oldText));
                }
                if (file.replaced.has_value()) {
                    item.set("replaced", std::string_view(*file.replaced));
                }
                if (file.wasThere) {
                    item.set("wasThere", true);
                }
                files.push_back(item);
            }
            core::json::document folders = core::json::document::array();
            for (const std::string &folder : record.madeFolders) {
                folders.push_back(std::string_view(folder));
            }
            return core::json::object({{"files", files}, {"folders", folders}, {"metas", metas}});
        }

        /// <summary>
        /// A path of a record: below the project's folder, by its spelling.
        /// </summary>
        [[nodiscard]] bool is_project_path(std::string_view text) {
            const std::filesystem::path path = path_from(text);
            return !text.empty() && path.is_relative() && !path.has_root_path() &&
              std::ranges::none_of(path, [](const std::filesystem::path &name) {
                  return name == std::filesystem::path("..");
              });
        }

        /// <summary>
        /// Reads "files" and "folders" of 'back', or of the arguments that repeat a move.
        /// </summary>
        [[nodiscard]] core::result<script_move_record> move_record_from_json(const core::json::value &back) {
            script_move_record record = {};
            const auto text_of = [](const core::json::value &value) {
                return value.is_string() ? std::optional(std::string(value.as_string())) : std::nullopt;
            };
            for (const core::json::value item : back["files"]) {
                const std::optional<u64> hash = core::str::parse_integer<u64>(item["hash"].as_string(), 16);
                script_move_file file = {
                  .from = std::string(item["from"].as_string()),
                  .to = std::string(item["to"].as_string()),
                  .hash = hash.value_or(0),
                  .oldText = text_of(item["oldText"]),
                  .replaced = text_of(item["replaced"]),
                  .wasThere = item["wasThere"].as_bool(false),
                };
                if (!hash.has_value() || !is_project_path(file.from) || !is_project_path(file.to)) {
                    return invalid_args("args: files takes {from, to, hash} with paths in the project folder");
                }
                record.files.push_back(std::move(file));
            }
            for (const core::json::value folder : back["folders"]) {
                if (!is_project_path(folder.as_string())) {
                    return invalid_args("args.back.folders: expected paths in the project folder");
                }
                record.madeFolders.emplace_back(folder.as_string());
            }
            return record;
        }

        [[nodiscard]] core::json::document moved_files_result(std::span<const script_move_file> files, bool isUndo) {
            core::json::document moved = core::json::document::array();
            for (const script_move_file &file : files) {
                if (file.from != file.to) {
                    moved.push_back(core::json::object({
                      {"from", std::string_view(isUndo ? file.to : file.from)},
                      {"to", std::string_view(isUndo ? file.from : file.to)},
                    }));
                }
            }
            return core::json::object({{"moved", moved}});
        }

        /// <summary>
        /// project.move_scripts {back}: the undo of a move.
        /// </summary>
        core::result<command_outcome> move_scripts_back(
          command_invocation &invocation,
          const script_project &project,
          const core::json::value &back
        ) {
            CONJURE_TRY_ASSIGN(const script_move_record record, move_record_from_json(back));
            const script_move_folders folders = move_folders_of(project);
            std::vector<std::string> notes = {};
            const std::vector<script_move_file> files = take_back_script_move(folders, record, notes);
            if (files.empty()) {
                tell_history(invocation, true);
                return io_error(notes.empty() ? "there is nothing to move back" : core::str::join(notes, " "));
            }
            const core::json::document metas =
              follow_moved_files(invocation.context, project, files, true, back["metas"]);
            follow_project_settings(project, files);
            remove_made_folders(folders, record);
            core::json::document shown = core::json::document::array();
            for (const std::string &note : notes) {
                CONJURE_LOG_WARN(LOG_EDITOR, "{}", note);
                shown.push_back(std::string_view(note));
            }
            command_outcome outcome = {};
            outcome.label = "Move the scripts back";
            outcome.result = moved_files_result(files, true);
            outcome.result.set("notes", shown);
            outcome.inverse = command_inverse{
              "project.move_scripts",
              core::json::object({{"metas", metas}, {"files", moved_files_to_json(files)}})
            };
            return outcome;
        }

        core::result<command_outcome> project_move_scripts(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(const script_project project, require_script_project(context));
            if (context.script_compile_pending()) {
                tell_history(invocation, true);
                // Undo and Redo say themselves what to do.
                return core::make_error(
                  protocol_error_code::BUSY,
                  std::format(
                    "The scripts are being compiled.{}",
                    invocation.takingBack ? "" : " Try again when that is done."
                  )
                );
            }
            // A move can also rewrite the assembly path in project.json, including on the way back.
            CONJURE_TRY_ASSIGN(const auto lock, lock_project_settings(project.root));
            if (const core::json::value back = invocation.args["back"]; back.is_object()) {
                return move_scripts_back(invocation, project, back);
            }
            const script_move_folders folders = move_folders_of(project);
            script_move_conflict conflict = {};
            core::result<script_move_plan> planned = plan_script_move(folders, &conflict);
            if (!planned.has_value()) {
                if (invocation.clientId == 0 && context.script_move_prompt() != nullptr && !conflict.to.empty()) {
                    invocation.errorDetails.set("from", conflict.from);
                    invocation.errorDetails.set("to", conflict.to);
                }
                tell_history(invocation, true);
                const bool isRefusal = planned.get_error().generic_code() == core::error_code::INVALID_ARGUMENT;
                std::string message(planned.get_error().message());
                return isRefusal ? invalid_args(std::move(message)) : io_error(std::move(message));
            }
            script_move_plan plan = std::move(planned).value();
            if (plan.files.empty()) {
                tell_history(invocation, true);
                std::string message = "This project has no scripts to move.";
                for (const script_move_note &note : plan.notes) {
                    message += " " + note.text;
                }
                return core::make_error(protocol_error_code::PATH_NOT_FOUND, std::move(message));
            }
            core::result<std::optional<script_move_file>> settings =
              move_assembly_setting(project, invocation.takingBack);
            if (!settings.has_value()) {
                tell_history(invocation, true);
                return settings.get_error();
            }
            if (settings.value().has_value()) {
                plan.files.insert(plan.files.begin(), std::move(*settings.value()));
            }
            if (invocation.args["files"].is_array()) {
                CONJURE_TRY_ASSIGN(const script_move_record earlier, move_record_from_json(invocation.args));
                const core::result<void> same = check_same_move(folders, plan, earlier.files);
                if (!same.has_value()) {
                    tell_history(invocation, true);
                    return invalid_args(std::string(same.get_error().message()));
                }
            }
            bool unchanged = false;
            const core::result<script_move_record> carried = carry_out_script_move(folders, plan, unchanged);
            if (!carried.has_value()) {
                tell_history(invocation, unchanged);
                return io_error(std::string(carried.get_error().message()));
            }
            const script_move_record &record = carried.value();
            const core::json::document metas =
              follow_moved_files(context, project, record.files, false, invocation.args["metas"]);
            follow_project_settings(project, record.files);
            context.dismiss_script_move_prompt();

            const std::string moved = plan.scripts == 0
              ? std::string("Game.csproj")
              : std::format("{} script{}", plan.scripts, plan.scripts == 1 ? "" : "s");
            CONJURE_LOG_INFO(
              LOG_EDITOR,
              "Moved {} to {}.",
              moved,
              plan.scripts == 0 ? std::string("the project folder") : std::format("{}/scripts", project.assetsFolder)
            );
            core::json::document notes = core::json::document::array();
            for (const script_move_note &note : plan.notes) {
                if (note.needsLook) {
                    CONJURE_LOG_WARN(LOG_EDITOR, "{}", note.text);
                } else {
                    CONJURE_LOG_INFO(LOG_EDITOR, "{}", note.text);
                }
                notes.push_back(std::string_view(note.text));
            }
            command_outcome outcome = {};
            outcome.label = std::format("Move {}", moved);
            outcome.result = moved_files_result(record.files, false);
            outcome.result.set("scripts", plan.scripts);
            outcome.result.set("notes", notes);
            outcome.inverse = command_inverse{
              "project.move_scripts",
              core::json::object({{"back", move_record_to_json(record, metas)}})
            };
            outcome.replay = command_request{
              "project.move_scripts",
              core::json::object({{"metas", metas}, {"files", moved_files_to_json(record.files)}})
            };
            return outcome;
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
        /// Names where export step 3 takes the engine's managed code from. The export finds the game's scripts itself.
        /// An installed editor copies the prebuilt SDK of its install layout (owner decision OWN-INSTALL): the managed/
        /// folder beside it, editor_context::prebuilt_managed_directory(), when it holds the manifest the build target
        /// conjure_managed_sdk_export writes; the pipeline checks the rest of that folder, the native API hash
        /// included, before it writes anything. That folder wins even when the bootstrap project exists too (an editor
        /// packaged on the machine that built it): publishing whatever revision that source holds now would skip the
        /// hash check. Only a folder without the manifest, which a build tree's bin/managed always is, lets an editor
        /// run from its build tree publish Conjure.Bootstrap from the engine source it was built from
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
            if (!prebuilt.empty() && std::filesystem::is_regular_file(core::native_path(manifest), probe)) {
                settings.prebuiltManagedDirectory = prebuilt;
                return core::result<void>::success();
            }
            const std::filesystem::path &bootstrap = context.bootstrap_project();
            const bool fromSource =
              !bootstrap.empty() && std::filesystem::is_regular_file(core::native_path(bootstrap), probe);
            if (fromSource) {
                settings.bootstrapProject = bootstrap;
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
        /// Whether the asset folder the services were opened with and the one the project names now are one folder:
        /// the same spelling once a trailing separator is dropped ("assets/" is "assets"), or, for any other spelling,
        /// the same folder on disk (another letter case on a volume that ignores it, a link to it). equivalent()
        /// fails when either folder is missing, and then only the spelling decides.
        /// </summary>
        [[nodiscard]] bool same_assets_folder(
          const std::filesystem::path &opened,
          const std::filesystem::path &current
        ) {
            const auto withoutTrailingSeparator = [](const std::filesystem::path &folder) {
                return !folder.has_filename() && folder.has_relative_path() ? folder.parent_path() : folder;
            };
            if (withoutTrailingSeparator(opened) == withoutTrailingSeparator(current)) {
                return true;
            }
            std::error_code error = {};
            const bool sameOnDisk =
              std::filesystem::equivalent(core::native_path(opened), core::native_path(current), error);
            return sameOnDisk && !error;
        }

        /// <summary>
        /// Tells the clients how far a project.export is: one progress event for each step, and one more whenever the
        /// export starts to wait for the person. While imports the start put off are left, no step begins that comes
        /// after the build of the C++ add-ons: IMPORT_EXPORT_STEP is told in its place, and the step itself once they
        /// are done. The export's log file gets all of it.
        /// </summary>
        class export_progress {
            private:
                editor_context *mContext = nullptr;
                export_status mStatus = {};
                export_log mLog;
                std::string mHeldStep = "";         // told once the imports are done; empty: nothing waits for them
                f32 mHeldFraction = 0.0f;
                u32 mClientId = 0;

            public:
                /// <summary>
                /// 'context' outlives this: it owns the frame task that exports. 'steps' are those with work.
                /// </summary>
                export_progress(
                  editor_context &context,
                  u32 clientId,
                  std::vector<std::string_view> steps,
                  bool buildsModule,
                  bool checksStartup
                ) :
                    mContext(&context),
                    mLog(std::move(steps)),
                    mClientId(clientId) {
                    mStatus.buildsModule = buildsModule;
                    mStatus.checksStartup = checksStartup;
                    mStatus.number = context.last_export_status().number + 1;
                }

            public:
                /// <summary>
                /// The export was not refused: makes its log file.
                /// </summary>
                void open_log(std::string_view details) {
                    mLog.open(mContext->project()->root_directory(), details);
                    publish();
                }

                /// <summary>
                /// The export worked.
                /// </summary>
                void finish(std::vector<export_warning> warnings, std::string_view result) {
                    // Most are there already. The level of the log may have hidden the others from the file.
                    for (const auto &warning : warnings) {
                        mLog.write(core::log_level::WARN, warning.text);
                    }
                    mLog.end(core::log_level::INFO, result);
                    mStatus.warnings = std::move(warnings);
                    publish();
                }

                /// <summary>
                /// The export ended without a game.
                /// </summary>
                void stop(bool isCancelled, std::string_view reason) {
                    const auto level = isCancelled ? core::log_level::INFO : core::log_level::ERR;
                    const std::string_view how = isCancelled ? "stopped" : "failed";
                    mLog.stop_step(level, how);
                    mLog.end(level, std::format("Export {}: {}", how, reason));
                    mStatus.stopped = isCancelled;
                    publish();
                }

                /// <summary>
                /// A line that the level of the log hides, for the log file and the window.
                /// </summary>
                void write_hidden(core::log_level level, std::string_view line) {
                    mLog.write(level, line);
                    mContext->tell_export_line(mStatus.number, level, line);
                }

                void tell_step(std::string_view step, f32 fraction) {
                    // The add-ons take nothing from the assets. The pack, which comes next, takes every one.
                    const bool buildsAddons = mStatus.buildsModule && step == engine::export_pipeline::STEP_NAMES[0];
                    if (!buildsAddons && mContext->imports().running()) {
                        mHeldStep = step;
                        mHeldFraction = fraction;
                        step = IMPORT_EXPORT_STEP;
                    }
                    mStatus.step = step;
                    mStatus.waitingFor.clear();
                    mStatus.fraction = fraction;
                    mLog.begin_step(step);
                    emit();
                }

                /// <summary>
                /// True while a step waits for the imports, until go_on().
                /// </summary>
                [[nodiscard]] bool waits_for_imports() const noexcept {
                    return !mHeldStep.empty();
                }

                /// <summary>
                /// The imports are done: tells the step that waited for them.
                /// </summary>
                void go_on() {
                    const std::string step = std::exchange(mHeldStep, std::string());
                    tell_step(step, mHeldFraction);
                }

                void tell_piece(engine::export_piece piece) {
                    mContext->set_export_piece(mStatus.number, piece);
                }

                /// <summary>
                /// 'text' is export_run::waiting_for(); told once, not in every frame that waits.
                /// </summary>
                void tell_waiting(std::string_view text) {
                    if (text != mStatus.waitingFor) {
                        mStatus.waitingFor = text;
                        emit();
                    }
                }

            private:
                /// <summary>
                /// Kept for a panel that begins to look in the middle.
                /// </summary>
                void publish() {
                    mStatus.logFile = mLog.file();
                    mStatus.logProblem = mLog.problem();
                    mContext->set_export_status(mStatus);
                }

                void emit() {
                    publish();
                    core::json::document data = core::json::object({
                      {"operation", "project.export"},
                      {"fraction", mStatus.fraction},
                      {"message", std::string_view(mStatus.step)},
                      {"clientId", mClientId},
                    });
                    if (!mStatus.waitingFor.empty()) {
                        data.set("waitingFor", std::string_view(mStatus.waitingFor));
                    }
                    mContext->events().emit(editor_event::PROGRESS, std::move(data));
                }
        };

        [[nodiscard]] core::json::document startup_result(const engine::export_startup_check &check) {
            auto result = core::json::object({
              {"status", check.status},
              {"durationMs", check.durationMs},
              {"frames", check.frames},
              {"scene", check.scene},
              {"scripts", check.scripts},
              {"cause", check.cause}
            });
            result.set_null("exitCode");
            if (check.exitCode.has_value()) {
                result.set("exitCode", *check.exitCode);
            }
            return result;
        }

        /// <summary>
        /// Answers a project.export that was refused or failed. The refusal to replace an exported game names it, for
        /// the question a person is asked.
        /// </summary>
        void fail_export(
          const async_reply &reply,
          const core::error &failure,
          const std::filesystem::path &folder,
          const engine::export_startup_check *check = nullptr
        ) {
            const bool isRefused = failure.generic_code() == core::error_code::ALREADY_EXISTS;
            auto details = core::json::document::object();
            if (isRefused) {
                details.set("exportedGame", display_path(folder));
            }
            if (check != nullptr && check->status != "disabled") {
                details.set("startupCheck", startup_result(*check));
            }
            reply.fail(
              classify_error(failure),
              isRefused
                ? std::format(
                    "'{}' holds an exported game: pass overwrite: true (with --export: --overwrite) to replace it",
                    display_path(folder)
                  )
                : failure.message(),
              std::move(details)
            );
        }

        // A plain export is the pack and the project files only: say so, or the folder looks runnable.
        constexpr std::string_view MISSING_PLAYER_TEXT =
          "This editor came without a player, so the exported folder has no program that starts the game. Export with "
          "an installed Conjure editor to get one.";

        /// <summary>
        /// What an export_task answers, and to whom.
        /// </summary>
        struct export_request {
            std::filesystem::path folder = {};
            std::string missingPlayer = "";             // the folder without a player, for the warning; empty: none
            async_reply reply = {};
            u32 clientId = 0;
            std::unique_ptr<export_note> note{};        // removed only after the export let go of the folder
            core::stopwatch watch = {};
        };

        /// <summary>
        /// Runs a project.export over the frames of the editor, one piece of work in each, and answers it. The export
        /// is cancelled when its flag says so (project.cancel_export) and when the engine it works on shuts down. It
        /// goes on when whoever asked for it has gone: a script may send it and leave. The Console then has the result.
        /// </summary>
        class export_task final : public frame_task {
            private:
                static constexpr std::string_view DROPPED = "project.export was dropped before it finished";

                export_request mRequest = {};
                export_frame_budget mBudget = {};
                core::steady_clock mTime = {};
                std::unique_ptr<engine::export_run> mRun{};     // null once the request was answered
                std::shared_ptr<export_progress> mProgress = nullptr;
                std::shared_ptr<bool> mCancel = nullptr;        // editor_context::export_cancel_flag() while this lives

            public:
                export_task(
                  std::unique_ptr<engine::export_run> run,
                  export_request request,
                  std::shared_ptr<export_progress> progress,
                  std::shared_ptr<bool> cancel
                ) :
                    mRequest(std::move(request)),
                    mRun(std::move(run)),
                    mProgress(std::move(progress)),
                    mCancel(std::move(cancel)) {}

                ~export_task() override {
                    drop(DROPPED);
                }

            public:
                bool tick(editor_context &context) override {
                    if (mRun == nullptr) {
                        return true;
                    }
                    const bool isAnswered = mRequest.reply.is_valid();
                    if (mProgress->waits_for_imports()) {
                        // The run has checked its folder, and has built the C++ add-ons if there are any.
                        if (*mCancel) {
                            drop("project.export was cancelled while it waited for the imports");
                            return true;
                        }
                        if (context.imports().running()) {
                            return false;
                        }
                        mProgress->go_on();
                    }
                    if (*mCancel) {
                        mRun->cancel_frame();
                    } else if (context.is_headless()) {
                        mRun->advance(wait_for(context));
                    } else {
                        const auto *input = context.input();
                        const auto *window = context.engine_context().window;
                        const bool drag = context.is_dragging() || (input && input->snapshot().mouseButtonsDown != 0);
                        mBudget.begin(mTime, input ? input->stats().eventsApplied : 0, drag,
                          window && window->is_focused());
                        mRun->advance_frame(wait_for(context), [this] { return mBudget.more(mTime); });
                    }
                    if (!mRun->finished()) {
                        mProgress->tell_waiting(mRun->waiting_for());
                        mProgress->tell_piece(*mCancel ? engine::export_piece{"Stopping export"} : mRun->piece());
                        return false;
                    }
                    const auto check = mRun->startup_check();
                    const core::result<engine::export_report> report = mRun->take_result();
                    mRun.reset();
                    if (report.has_value() && isAnswered) {
                        // The report includes the repairs known at begin. Keep any later one from the note below.
                        context.restored_exports()->clear();
                    }
                    mRequest.note.reset();
                    if (report.has_value()) {
                        succeed(report.value());
                    } else {
                        const core::error &failure = report.get_error();
                        if (*mCancel) {
                            log_stopped();
                        } else if (!isAnswered) {
                            // Nobody gets the answer; the pipeline itself logs an export that worked.
                            CONJURE_LOG_ERROR(
                              LOG_EDITOR,
                              "the export into '{}' did not finish: {}",
                              display_path(mRequest.folder),
                              failure.message()
                            );
                        }
                        const bool isStopped = *mCancel || failure.generic_code() == core::error_code::CANCELLED;
                        mProgress->stop(isStopped, failure.message());
                        fail_export(mRequest.reply, failure, mRequest.folder, &check);
                    }
                    return true;
                }

                void release_engine(editor_context &context) override {
                    (void) context;
                    drop(DROPPED);
                }

            private:
                /// <summary>
                /// How the next piece of the export waits, for a tool or for a file in use. Nothing is drawn or
                /// answered in a headless --exec or --export run while it exports: it sleeps until a tool has ended.
                /// A file in use is waited for only while somebody could close the program that uses it, the person at
                /// the window or a client that reads waitingFor and can still cancel (for a file that editor.exec_file
                /// runs, the client that asked for the file); with neither, the export waits a moment and then fails.
                /// </summary>
                [[nodiscard]] engine::export_wait wait_for(editor_context &context) const {
                    if (context.is_unattended() && context.is_headless()) {
                        return engine::export_wait::BLOCK;
                    }
                    const protocol_server *server = context.server();
                    const u32 asker = context.issuer_of(mRequest.clientId);
                    const bool hasClient = mRequest.reply.is_valid() &&
                      (server == nullptr || !server->input_ended(asker));
                    const bool isWatched = !context.is_unattended() && (hasClient || !context.is_headless());
                    return mRun->waiting_for().empty() || isWatched ? engine::export_wait::POLL
                                                                    : engine::export_wait::BLOCK;
                }

                void log_stopped() const {
                    CONJURE_LOG_INFO(
                      LOG_EDITOR,
                      "the export into '{}' was stopped before it finished",
                      display_path(mRequest.folder)
                    );
                }

                /// <summary>
                /// Ends an export that has not finished, with the folder as it was before; 'reason' is the answer's
                /// text.
                /// </summary>
                void drop(std::string_view reason) {
                    if (mRun == nullptr) {
                        return;
                    }
                    mRun->cancel();
                    auto details = core::json::document::object();
                    if (mRun->startup_check().status == "cancelled") {
                        details.set("startupCheck", startup_result(mRun->startup_check()));
                    }
                    mRun.reset();
                    mRequest.note.reset();
                    log_stopped();
                    mProgress->stop(true, reason);
                    mRequest.reply.fail(protocol_error_code::CANCELLED, std::string(reason), std::move(details));
                }

                void succeed(const engine::export_report &report) const {
                    core::json::document steps = core::json::document::array();
                    for (const std::string &step : report.steps) {
                        steps.push_back(std::string_view(step));
                    }
                    std::vector<export_warning> named = {};
                    core::json::document warnings = core::json::document::array();
                    for (usize i = 0; i < report.warnings.size(); ++i) {
                        named.push_back({.step = report.warningSteps[i], .text = report.warnings[i]});
                        if (const auto hint = report.fileHints.find(i); hint != report.fileHints.end()) {
                            named.back().files = hint->second;
                        }
                        warnings.push_back(std::string_view(report.warnings[i]));
                    }
                    if (!mRequest.missingPlayer.empty()) {
                        named.push_back({
                          .step = std::string(engine::export_pipeline::STEP_NAMES[4]),
                          .text = std::string(MISSING_PLAYER_TEXT)
                        });
                        // The reader of the answer can pass the arguments.
                        warnings.push_back(std::string_view(std::format(
                          "no distribution directory given and no player in '{}'; the runtime executable, library and "
                          "shaders were not copied (pass distributionDirectory, or --distribution with --export)",
                          mRequest.missingPlayer
                        )));
                    }
                    core::json::document result = core::json::object({
                      {"directory", display_path(mRequest.folder)},
                      {"bytes", report.packBytes},
                      {"durationMs", mRequest.watch.elapsed_seconds() * 1000.0},
                      {"assetCount", report.assetCount},
                      {"startupCheck", startup_result(report.startupCheck)},
                      {"steps", steps},
                      {"warnings", warnings},
                    });
                    // The runtime executable the pipeline actually copied (its name carries the platform suffix), or
                    // null when the runtime was not copied: a path that does not exist would mislead a client.
                    result.set_null("runtimePath");
                    if (!report.runtimeFile.empty()) {
                        const std::u8string file(report.runtimeFile.begin(), report.runtimeFile.end());
                        const auto path = (mRequest.folder / file).generic_u8string();
                        result.set("runtimePath", std::string(path.begin(), path.end()));
                    }
                    mProgress->finish(
                      std::move(named),
                      std::format(
                        "Export finished: {} asset(s), {} byte(s) in {:.1f} s",
                        report.assetCount,
                        report.packBytes,
                        mRequest.watch.elapsed_seconds()
                      )
                    );
                    mRequest.reply.succeed(std::move(result));
                }
        };

        /// <summary>
        /// What the log file of an export says about it, a line each.
        /// </summary>
        [[nodiscard]] std::string export_details(
          const engine::project &game,
          const engine::export_settings &settings,
          bool buildsAddons
        ) {
            const auto &description = game.description();
            const auto answer = [](bool value) { return value ? "yes" : "no"; };
            return std::format(
              "Project: {} ({})\n"
              "Destination: {}\n"
              "Graphics: {}\n"
              "Build C++ Add-On: {}\n"
              "Build Scripts: {} ({})\n"
              "Script Debug Symbols: {}\n"
              "Player: {}\n"
              "Check Game Startup: {}\n"
              "Append Current Timecode: {}\n"
              "Replace an Earlier Export: {}\n",
              game.game_name(),
              display_path(game.root_directory()),
              display_path(settings.outputDirectory),
              engine::to_string(description.rendering.backend),
              answer(buildsAddons),
              answer(settings.publishManaged && description.scripting.enabled),
              engine::to_string(description.scripting.exportMode),
              answer(description.scripting.exportDebugSymbols),
              settings.copyRuntime ? display_path(settings.distributionDirectory) : "not copied",
              answer(settings.checkStartup && settings.copyRuntime),
              answer(settings.requireNewDirectory),
              answer(settings.replaceEarlierExport)
            );
        }

        core::result<command_outcome> project_export(command_invocation &invocation) {
            editor_context &context = invocation.context;
            if (context.export_cancel_flag() != nullptr) {
                return core::make_error(
                  protocol_error_code::BUSY,
                  "an export is still running: wait for it, or stop it with project.cancel_export"
                );
            }
            CONJURE_TRY_ASSIGN(const std::string_view directoryText, require_string(invocation.args, "directory"));
            if (directoryText.empty()) {
                return invalid_args("args.directory: an output directory is required");
            }
            engine::export_settings settings = {};
            const engine::project *opened = context.engine_context().project;
            // The asset database and the module manager were opened from the startup settings and serve those
            // until the project is reopened: the request is fine, the editor cannot carry it out yet.
            if (opened != nullptr &&
                !same_assets_folder(opened->assets_directory(), context.project()->assets_directory())) {
                return not_available("assets_root changed: reopen the project before exporting from the new folder");
            }
            if (opened != nullptr && opened->description().modules != context.project()->description().modules) {
                return not_available("modules changed: reopen the project before exporting the new module set");
            }
            // Both folders follow the rule of every path argument: relative means relative to the project root,
            // not to wherever the editor was started (code sweep F187).
            settings.outputDirectory = project_relative_path(context, project_argument(directoryText));
            engine::project game = with_extensions_on_disk(*context.project());
            const auto name = core::str::trim(string_or(invocation.args, "name", ""));
            if (!name.empty()) {
                game.description().name = name;
            }
            if (invocation.args.contains("graphicsBackend")) {
                const auto backend = engine::parse_rhi_backend_choice(invocation.args["graphicsBackend"].as_string());
                if (!backend.has_value()) {
                    return invalid_args("args.graphicsBackend: expected auto, d3d12, vulkan, or null");
                }
                game.description().rendering.backend = backend.value();
            }
            settings.requireNewDirectory = bool_or(invocation.args, "appendTimecode", false);
            if (settings.requireNewDirectory) {
                std::tm local = {};
                if (!core::detail::local_time_of(std::time(nullptr), local)) {
                    return io_error("Could not read the local time for the export folder.");
                }
                CONJURE_TRY_ASSIGN(
                  settings.outputDirectory,
                  timecoded_export_directory(settings.outputDirectory, engine::game_file_stem(game.game_name()), local)
                );
            } else if (!name.empty()) {
                settings.outputDirectory /= project_argument(engine::game_file_stem(name));
            }
            settings.replaceEarlierExport =
              !settings.requireNewDirectory && bool_or(invocation.args, "overwrite", false);
            const std::string_view distribution = string_or(invocation.args, "distributionDirectory", "");
            const bool runtimeRefused =
              invocation.args.contains("copyRuntime") && !bool_or(invocation.args, "copyRuntime", true);
            if (!distribution.empty()) {
                settings.distributionDirectory = project_relative_path(context, distribution);
            } else if (!runtimeRefused) {
                // Without a named folder an installed editor copies the player it carries (ticket #101); a player/
                // folder that lacks a file fails here, before anything is cooked, instead of exporting a game that
                // cannot start.
                CONJURE_TRY_ASSIGN(
                  settings.distributionDirectory,
                  default_distribution_directory(player_directory(context))
                );
            }
            settings.copyRuntime = bool_or(invocation.args, "copyRuntime", !settings.distributionDirectory.empty());
            settings.checkStartup = bool_or(invocation.args, "checkStartup", true);
            settings.review = context.export_review_for(invocation.clientId);
            settings.restoredFolders = context.restored_exports();
            settings.copyShaders = settings.copyRuntime;
            if (settings.copyRuntime && !distribution.empty()) {
                // The folder the runtime is copied from must be there before anything is cooked: checked here, a
                // missing one answers PATH_NOT_FOUND like every other missing path (code sweep F656) instead of
                // the pipeline's IO_ERROR for the first file it cannot copy.
                std::error_code ignored = {};
                if (!std::filesystem::is_directory(core::native_path(settings.distributionDirectory), ignored)) {
                    return unusable_path(settings.distributionDirectory, "not a directory");
                }
            }
            settings.buildNativeModule = bool_or(invocation.args, "buildNativeModule", true);
            // The default follows what the exported game needs, not how this editor runs its own scripts: a project
            // that enables scripting makes the runtime start the .NET host, which needs the managed directory, also
            // when the editor runs the null host (a headless editor does unless --dotnet) or no script runtime at all
            // (--no-scripting). The pipeline publishes only while scripting is enabled in this editor's
            // configuration; with --no-scripting it refuses the export of such a project, and the reply carries its
            // message, instead of shipping the game without its managed code (follow-up FU-NOSCRIPTING).
            // publishManaged false exports without managed code.
            const engine::engine_config *config = context.engine_context().config;
            if (config == nullptr) {
                return internal("export needs the engine configuration");
            }
            settings.publishManaged =
              bool_or(invocation.args, "publishManaged", context.project()->description().scripting.enabled);
            if (settings.publishManaged && config->scripting.enabled) {
                CONJURE_TRY(name_managed_projects(context, settings));
            }
            settings.dotnetExecutable = context.dotnet_executable();

            // project.set_settings and ui.create update the editor's project: the export takes that one, not the one
            // its services opened. begin() copies the project and the configuration, so both may change meanwhile.
            engine::engine_context exportContext = context.engine_context();
            exportContext.project = &game;
            // The publish steps read these switches from the configuration. Preserve the running host's availability
            // (including --no-scripting), even if the project now requests scripting.
            engine::engine_config exportConfig = *config;
            exportConfig.scripting.exportMode = exportContext.project->description().scripting.exportMode;
            exportConfig.scripting.exportDebugSymbols =
              exportContext.project->description().scripting.exportDebugSymbols;
            exportContext.config = &exportConfig;

            export_request request = {};
            request.folder = settings.outputDirectory;
            if (settings.distributionDirectory.empty() && !invocation.args.contains("copyRuntime")) {
                request.missingPlayer = display_path(player_directory(context));
            }
            request.reply = invocation.reply;
            request.clientId = invocation.clientId;
            request.note = std::make_unique<export_note>(
              context.project()->root_directory(), settings.outputDirectory, settings.restoredFolders
            );
            auto steps = engine::export_pipeline::steps_with_work(game, context.modules(), settings.buildNativeModule);
            const bool buildsAddons = steps.front() == engine::export_pipeline::STEP_NAMES[0];
            if (!settings.publishManaged) {
                std::erase(steps, engine::export_pipeline::STEP_NAMES[2]);
            }
            const std::shared_ptr<export_progress> progress = std::make_shared<export_progress>(
              context,
              invocation.clientId,
              std::move(steps),
              buildsAddons,
              settings.checkStartup && settings.copyRuntime
            );
            settings.hiddenLine = [progress](core::log_level level, std::string_view line) {
                progress->write_hidden(level, line);
            };
            engine::export_pipeline pipeline(exportContext);
            core::result<std::unique_ptr<engine::export_run>> started = pipeline.begin(
              settings,
              [progress](std::string_view step, f32 fraction) {
                  progress->tell_step(step, fraction);
              }
            );
            if (!started.has_value()) {
                fail_export(invocation.reply, started.get_error(), settings.outputDirectory);
                return command_outcome{};
            }
            progress->open_log(export_details(game, settings, buildsAddons));
            if (!request.missingPlayer.empty()) {
                CONJURE_LOG_WARN(LOG_EDITOR, "export: {}", MISSING_PLAYER_TEXT);
            }
            const std::shared_ptr<bool> cancel = std::make_shared<bool>(false);
            // An agent can ask to overwrite an empty destination. Only promise the previous game
            // survives cancellation if one was there when this export started.
            std::error_code ignored = {};
            const auto previous = settings.outputDirectory / engine::PROJECT_FILE_NAME;
            context.set_export_cancel_flag(
              cancel,
              settings.replaceEarlierExport && std::filesystem::is_regular_file(core::native_path(previous), ignored)
            );
            // An export takes as long as it takes: its task answers in every case.
            invocation.reply.exempt_from_timeout();
            context.add_frame_task(
              std::make_unique<export_task>(std::move(started).value(), std::move(request), progress, cancel)
            );
            return command_outcome{};
        }

        core::result<command_outcome> project_cancel_export(command_invocation &invocation) {
            // The client's own export may not have begun: it waits for the imports the start put off.
            const bool wasHeld = invocation.context.cancel_held_export(invocation.clientId);
            const std::shared_ptr<bool> cancel = wasHeld ? nullptr : invocation.context.export_cancel_flag();
            if (cancel != nullptr) {
                *cancel = true;
            }
            command_outcome outcome = {};
            outcome.result = core::json::object({{"cancelling", wasHeld || cancel != nullptr}});
            return outcome;
        }
    }

    void set_first_startup_scene(editor_context &context, std::string_view path) {
        engine::project *project = context.project();
        if (project == nullptr || !project->description().startupScene.empty()) {
            return;
        }
        constexpr std::string_view ASSETS = "assets://";
        constexpr std::string_view PROJECT = "project://";
        std::filesystem::path relative = {};
        if (path.starts_with(ASSETS)) {
            relative = path_from(path.substr(ASSETS.size()));
        } else if (path.starts_with(PROJECT)) {
            // The same asset can also be reached through the project's folder.
            const auto file = project->root_directory() / path_from(path.substr(PROJECT.size()));
            relative = file.lexically_normal().lexically_relative(project->assets_directory());
        }
        if (relative.empty() || relative == "." || *relative.begin() == "..") {
            return;
        }
        // Goes into project.json as it is on the disk now, like project.set_settings: what was changed there outside
        // Conjure stays, and a startup scene someone else chose meanwhile is not replaced.
        const auto patch = core::json::object({{"startup_scene", shown_path(relative)}});
        const auto save = [&]() -> core::result<void> {
            CONJURE_TRY_ASSIGN(auto file, read_project_settings(*project, patch.root(), false));
            auto &next = file.settings;
            if (!next.merge_patch(patch.root())) {
                return internal("merging the settings failed");
            }
            CONJURE_TRY_ASSIGN(auto edited, project->reparse(next.to_string()));
            const auto written = project_settings_for_write(edited, next.root());
            return write_project_settings(*project, std::move(edited), written);
        };
        const auto saved = save();
        if (!saved.has_value()) {
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "Scene saved. Could not set startup_scene in {}. {} The next save will try again.",
              project->file_name(),
              saved.get_error().message()
            );
            return;
        }
        CONJURE_LOG_INFO(LOG_EDITOR, "Set '{}' as the project's startup scene.", shown_path(relative));
    }

    void register_project_commands(command_registry &registry) {
        add_command(
          registry,
          make_command(
            "project.create",
            "Create Project",
            "Pass a folder to derive a .cnjr filename from the project name, or a .cnjr path to choose the file. "
            "Writes without opening. Set template to simple, empty, game-2d, first-person, or an installed "
            "example ID such as grid-sweeper for a main scene. "
            "Omit template for no scene. Pass starter item IDs such as materials.stone or sounds.jump in the "
            "starter array to copy those items and their dependencies. "
            "scene is the older name of template. A project created in a folder that did not exist is trusted "
            "(result.trust); one created in an existing folder, even an empty one, is not, see project.trust.",
            R"({"type":"object","properties":{"path":{"type":"string"},"name":{"type":"string"},)"
            R"("template":{"type":"string"},)"
            R"("starter":{"type":"array","items":{"type":"string"}},)"
            R"("scene":{"type":"string","enum":["simple","empty","game-2d","first-person"]}},)"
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
            "Open Project",
            "Opens a .cnjr file or its folder at the next frame boundary. Opening runs the project's "
            "scripts and native modules, so a project nobody answered for on this machine is refused with "
            "PROJECT_NOT_TRUSTED (details {path, state, prompt}); send project.trust first. With safeMode: true it "
            "opens in Safe Mode instead, trusted or not: none of its scripts, native modules, and builds runs, and "
            "no answer is recorded. Unsaved scene changes "
            "or unapplied import settings in Properties require discard: true, which drops them.",
            R"({"type":"object","properties":{"path":{"type":"string"},"discard":{"type":"boolean"},)"
            R"("safeMode":{"type":"boolean"}},"required":["path"]})",
            ANY_OBJECT_SCHEMA.data(),
            command_flags::NOT_IN_BATCH,
            &project_open
          )
        );
        add_command(
          registry,
          make_command(
            "project.close",
            "Close Project",
            "Closes the open project at the next frame boundary: the engine restarts without one, and the window shows "
            "the start screen. Unsaved scene changes or unapplied import settings in Properties require discard: true, "
            "which drops them.",
            R"({"type":"object","properties":{"discard":{"type":"boolean"}}})",
            R"({"type":"object","properties":{"pending":{"type":"boolean"}}})",
            command_flags::NOT_IN_BATCH | command_flags::REQUIRES_PROJECT,
            &project_close
          )
        );
        add_command(
          registry,
          make_command(
            "project.trust",
            "Trust Project",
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
            "Revoke Project Trust",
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
            "Check Project Trust",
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
            "Save Project",
            "Writes the open project file.",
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
            "Get Project Details",
            "The open project's description, with path for its folder, projectFile for its file, and icon for its "
            "picture's asset path (empty: Conjure's own).",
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
            "List Scenes",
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
            "Change Project Settings",
            "Merges members into the project (startup_scene, icon, window, time, ...) as a JSON merge patch and saves "
            "it; replace puts the whole document in place of the file's. A null leaf removes the key; under "
            "rendering.defaults that means the engine default. With the renderer, a changed rendering.defaults never "
            "fails worse: INVALID_ARGS naming the slash path, nothing saved, when a merge adds a problem at a new path "
            "or leaves one in a leaf it sets, or when a replace (an undo) holds a problem the rendering.defaults the "
            "project was opened with did not; problems already in the file stay until fixed, their leaves at the "
            "engine default. The result applies live from the next frame; a build without the renderer saves "
            "rendering.defaults unchecked. The legacy "
            "rendering.anti_aliasing (msaa) is moved into rendering.defaults.anti_aliasing (msaa_sample_count), and is "
            "INVALID_ARGS when the resulting document also holds rendering.defaults.anti_aliasing. text (with replace) "
            "must describe the same settings without the legacy key, else INVALID_ARGS. Undo gives "
            "the file its exact earlier bytes back while nothing else changed it. After an edit made outside the "
            "editor, undo and redo change only this command's settings and keep the rest; a setting that was changed "
            "outside as well stays as it is, with a warning in the Console. A startup_scene changed to a path that is "
            "no known asset, or to an asset that is no scene, is saved and emits warning "
            "{code: \"STARTUP_SCENE_UNKNOWN\"}. icon is the asset path of the project's picture; empty or null is "
            "Conjure's own.",
            R"({"type":"object","properties":{"settings":{"type":"object","additionalProperties":true},)"
            R"("replace":{"type":"boolean"},"text":{"type":"string"}},"required":["settings"]})",
            ANY_OBJECT_SCHEMA.data(),
            command_flags::MUTATES | command_flags::REQUIRES_PROJECT | command_flags::ON_DISK,
            &project_set_settings
          )
        );
        add_command(
          registry,
          make_command(
            "project.move_scripts",
            "Move Scripts",
            "Moves the C# scripts of a project made by an earlier editor from scripts/ to assets/scripts and its "
            "Game.csproj, with the NuGet and Directory.Build files beside it, to the project folder. Also moves a "
            "Game.csproj out of assets/scripts. Game.csproj keeps everything but the lines the editor wrote. Nothing "
            "is moved, INVALID_ARGS naming the files, when another file is at a target, or when Game.csproj has its "
            "own Compile lines. notes says what stays and what to check. One undo step takes the move back, except "
            "for files that changed since, and one redo step repeats it as long as the files are the same. back, "
            "files and metas are what undo and redo send. PATH_NOT_FOUND when there is nothing to move; BUSY while "
            "script.compile runs.",
            R"({"type":"object","properties":{"back":{"type":"object","additionalProperties":true},)"
            R"("files":{"type":"array"},"metas":{"type":"object","additionalProperties":true}}})",
            ANY_OBJECT_SCHEMA.data(),
            command_flags::MUTATES | command_flags::REQUIRES_PROJECT | command_flags::ON_DISK,
            &project_move_scripts
          )
        );
        add_command(
          registry,
          make_command(
            "project.export",
            "Export Project",
            "Exports the current project settings into a directory, with progress events. After changes to assets_root "
            "or modules, reopen to reload those services first (NOT_AVAILABLE). runtimePath names the copied "
            "runtime executable, null when the runtime was not copied. An export is always a Distribution export: "
            "distributionDirectory names the Distribution build whose runtime is copied; without it an installed "
            "editor copies the player/ folder beside it, and answers PATH_NOT_FOUND naming the first missing file when "
            "that folder is incomplete (unless copyRuntime is false). Relative directories are relative to the "
            "project root. A nonblank name changes only the exported game and adds its safe filename as a subfolder. "
            "appendTimecode uses a fresh subfolder with the game name and local time, even with overwrite. "
            "graphicsBackend overrides the exported game's graphics choice only. "
            "A directory that holds an exported game is refused (INVALID_ARGS, details.exportedGame names it) unless "
            "overwrite is true: ask the person first. A Conjure project's directory is always refused. The earlier "
            "game stays whole until the new one is complete, and after an export that fails; "
            "one that still runs refuses the export (IO_ERROR naming the file in use), and one started meanwhile is "
            "waited for: the progress event's waitingFor then says what the person has to close (with --exec or "
            "--export, which nobody watches, it fails after a moment). "
            "Before replacing any files, checkStartup (default true) runs the copied game without a window for 60 "
            "frames. This runs trusted project code. Failure or 30 seconds without progress leaves the previous game "
            "in place. Read startupCheck in the result or error details. Set checkStartup false to skip this run. "
            "The export runs over many frames and answers when it ends, without an overall limit; a second one "
            "answers BUSY. project.cancel_export stops it: CANCELLED, with the directory as it was before. An "
            "editor.quit or project.open sent meanwhile waits until it has ended. It goes on when its client leaves, "
            "and the log then has the result. "
            "The game's C++ add-ons (the project's own modules with a binary and sources) are built in Distribution "
            "first, with the cmake on the PATH: the extensions.build preset, or each module's build/ folder. IO_ERROR "
            "says what to set up when there is neither or CMake makes no Distribution build. buildNativeModule false "
            "copies the last Distribution build instead, with a warning. "
            "publishManaged (default: the project enables scripting) copies the "
            "prebuilt SDK of the editor's managed/ folder when that folder holds its manifest (an installed editor), "
            "otherwise publishes Conjure.Bootstrap from the engine source the editor was built from, and builds "
            "the scripts in the project's assets, writing a missing Game.csproj first; scripts still lying in the "
            "project's scripts folder refuse the export. "
            "Publishing and building need a .NET SDK: without a usable one the export fails naming the version "
            "global.json asks for and Microsoft's download page. An editor with neither the source nor the prebuilt "
            "SDK answers NOT_AVAILABLE, and an editor run with --no-scripting refuses a project that enables "
            "scripting.",
            R"({"type":"object","properties":{"directory":{"type":"string"},)"
            R"("distributionDirectory":{"type":"string"},"copyRuntime":{"type":"boolean"},)"
            R"("buildNativeModule":{"type":"boolean"},"publishManaged":{"type":"boolean"},)"
            R"("name":{"type":"string"},"appendTimecode":{"type":"boolean"},"graphicsBackend":{"type":"string"},)"
            R"("checkStartup":{"type":"boolean"},"overwrite":{"type":"boolean"}},"required":["directory"]})",
            R"({"type":"object","properties":{"directory":{"type":"string"},"runtimePath":{"type":["string","null"]},)"
            R"("bytes":{"type":"integer"},"durationMs":{"type":"number"},"assetCount":{"type":"integer"},)"
            R"("startupCheck":{"type":"object","properties":{"status":{"type":"string"},)"
            R"("durationMs":{"type":"number"},"frames":{"type":"integer"},"scene":{"type":"string"},)"
            R"("scripts":{"type":"string"},)"
            R"("exitCode":{"type":["integer","null"]},"cause":{"type":"string"}}},)"
            R"("steps":{"type":"array"},"warnings":{"type":"array"}},"additionalProperties":true})",
            command_flags::ASYNC | command_flags::REQUIRES_PROJECT | command_flags::RUNS_PROJECT_CODE,
            &project_export
          )
        );
        add_command(
          registry,
          make_command(
            "project.cancel_export",
            "Cancel Export",
            "Stops the running project.export, whoever started it: that request answers CANCELLED, and its directory "
            "is as it was before the export. cancelling is false when no export runs.",
            EMPTY_SCHEMA.data(),
            R"({"type":"object","properties":{"cancelling":{"type":"boolean"}},"required":["cancelling"]})",
            command_flags::REQUIRES_PROJECT,
            &project_cancel_export
          )
        );
    }
}
