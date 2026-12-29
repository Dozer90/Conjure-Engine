#include "editor/ui/project_flow.h"

#include "editor/core/commands/starting_objects.h"
#include "editor/core/project_rename.h"
#include "editor/ui/ui_common.h"

#include "conjure/editor/editor_error.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/project_trust.h"
#include "conjure/editor/user_settings.h"

#include "conjure/core/error.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/native_path.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/engine/engine_error.h"
#include "conjure/engine/project.h"
#include "conjure/platform/user_directories.h"

#include <chrono>
#include <condition_variable>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

namespace conjure::editor::ui::project_flow {

    namespace {
        // How long a frame waits for the disk: a new list of recent projects for its files, a new project's form for a
        // folder to offer. A drive that is there answers within it, so nothing changes under the pointer.
        constexpr std::chrono::milliseconds PATIENCE(500);

        [[nodiscard]] recent_file find_file(const std::filesystem::path &root) {
            const auto selected = engine::project::locate(root);
            if (selected.has_value()) {
                return {.path = support::utf8_from_path(selected.value())};
            }
            return {
              .missing = selected.get_error().is(engine::engine_error::PROJECT_NOT_FOUND),
              .ambiguous = selected.get_error().is(engine::engine_error::PROJECT_INVALID)
            };
        }

        /// <summary>
        /// Whether 'folder' is there. A job looks, and one on a drive that doesn't answer in time counts as gone.
        /// </summary>
        [[nodiscard]] bool folder_answers(const editor_context &context, const std::filesystem::path &folder) {
            if (!folder.is_absolute()) {
                return false;
            }
            struct reply {
                std::mutex mutex = {};
                std::condition_variable answered = {};
                std::optional<bool> there = std::nullopt;
            };
            // Shared with the job, which may still wait for the drive when nobody waits for it anymore.
            const auto shared = std::make_shared<reply>();
            const auto look = [shared, folder]() {
                std::error_code ignored = {};
                const bool there = std::filesystem::is_directory(core::native_path(folder), ignored);
                {
                    const std::scoped_lock lock(shared->mutex);
                    shared->there = there;
                }
                shared->answered.notify_one();
            };
            core::jobs::job_system *jobs = context.engine_context().jobs;
            if (jobs == nullptr) {
                look();
            } else {
                // LOW, as the recent projects' files are looked up.
                (void) jobs->schedule(look, core::jobs::job_priority::LOW);
            }
            std::unique_lock lock(shared->mutex);
            (void) shared->answered.wait_for(lock, PATIENCE, [&shared]() {
                return shared->there.has_value();
            });
            return shared->there.value_or(false);
        }

        /// <summary>
        /// True while the window asks about the project in 'folder' (the same project_trust::project_key).
        /// </summary>
        [[nodiscard]] bool trust_prompt_names(const editor_context &context, const std::filesystem::path &folder) {
            const std::optional<std::filesystem::path> &asked = context.trust_prompt();
            if (!asked.has_value()) {
                return false;
            }
            const core::result<std::string> askedKey = project_trust::project_key(*asked);
            const core::result<std::string> folderKey = project_trust::project_key(folder);
            return askedKey.has_value() && folderKey.has_value() && askedKey.value() == folderKey.value();
        }

        /// <summary>
        /// Makes 'location' the folder the next new project starts with. The project is there whether or not the
        /// settings can be written, so a failure is only logged.
        /// </summary>
        void remember_location(editor_context &context, const std::filesystem::path &location) {
            context.user_settings().newProjectLocation = location;
            if (context.user_config_directory().empty()) {
                return;
            }
            // Read-modify-write of the shared file: what another editor changed meanwhile stays.
            const auto saved = update_user_settings(
              context.user_config_directory(),
              [&location](editor_user_settings &settings) {
                  settings.newProjectLocation = location;
              }
            );
            if (!saved.has_value()) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR, "{}",
                  support::failure_text(
                    std::format(
                      "Couldn't save '{}' as the location for new projects.", support::utf8_from_path(location)
                    ),
                    saved.get_error().message(),
                    support::SESSION_CHOICE
                  )
                );
            }
        }
    }

    core::result<std::filesystem::path> resolve_project_folder(std::string_view text) {
        const std::string_view trimmed = support::trim_path_text(text);
        if (trimmed.empty()) {
            return core::make_error(
              core::error_code::INVALID_ARGUMENT,
              "Enter a .cnjr file or the folder that holds it."
            );
        }
        std::filesystem::path folder = support::path_from_utf8(trimmed).lexically_normal();
        if (!folder.is_absolute()) {
            return core::make_error(
              core::error_code::INVALID_ARGUMENT,
              "Enter the full path of the file or folder, starting from the drive or the root folder."
            );
        }
        std::error_code ignored = {};
        // A trailing separator leaves an empty file name behind; the project's own root never has one.
        if (folder.has_relative_path() && folder.filename().empty()) {
            folder = folder.parent_path();
        }
        const std::string shown = support::native_path_text(folder);
        if (!std::filesystem::exists(core::native_path(folder), ignored)) {
            return core::make_error(core::error_code::NOT_FOUND, "'{}' does not exist.", shown);
        }
        const auto selected = engine::project::locate(folder);
        if (selected.has_value()) {
            return selected.value();
        }
        if (selected.get_error().is(engine::engine_error::PROJECT_NOT_FOUND)) {
            return core::make_error(
              core::error_code::NOT_FOUND, "'{}' holds no .cnjr file. Choose the project's own folder.", shown
            );
        }
        if (std::filesystem::is_regular_file(core::native_path(folder), ignored) &&
            !core::str::iends_with(shown, engine::PROJECT_EXTENSION) &&
            folder.filename() != engine::PROJECT_FILE_NAME) {
            return core::make_error(
              core::error_code::INVALID_ARGUMENT, "'{}' is a file. Choose a .cnjr project file.", shown
            );
        }
        return selected.get_error();
    }

    core::result<std::filesystem::path> resolve_new_project(std::string_view parentFolder, std::string_view name) {
        const std::string_view projectName = core::str::trim(name);
        if (projectName.empty()) {
            return core::make_error(core::error_code::INVALID_ARGUMENT, "Enter a name for the project.");
        }
        if (!core::vfs::path_utils::is_portable_name(projectName)) {
            return core::make_error(
              core::error_code::INVALID_ARGUMENT,
              "'{}' cannot be a folder name. Leave out / \\ : * ? \" < > | and control characters, do not end it with "
              "a dot or a space, and avoid device names such as CON or NUL.",
              projectName
            );
        }
        const std::string_view trimmedParent = support::trim_path_text(parentFolder);
        if (trimmedParent.empty()) {
            return core::make_error(core::error_code::INVALID_ARGUMENT, "Enter the folder to create the project in.");
        }
        const std::filesystem::path parent = support::path_from_utf8(trimmedParent).lexically_normal();
        if (!parent.is_absolute()) {
            return core::make_error(
              core::error_code::INVALID_ARGUMENT,
              "Enter the full path of the folder to create the project in, starting from the drive or the root folder."
            );
        }
        std::error_code ignored = {};
        const std::string shownParent = support::native_path_text(parent);
        if (!std::filesystem::exists(core::native_path(parent), ignored)) {
            return core::make_error(core::error_code::NOT_FOUND, "The folder '{}' does not exist.", shownParent);
        }
        if (!std::filesystem::is_directory(core::native_path(parent), ignored)) {
            return core::make_error(core::error_code::INVALID_ARGUMENT, "'{}' is a file, not a folder.", shownParent);
        }
        const std::filesystem::path folder = parent / support::path_from_utf8(projectName);
        const std::string shown = support::native_path_text(folder);
        if (!std::filesystem::exists(core::native_path(folder), ignored)) {
            return folder;
        }
        if (engine::project::locate(folder).has_value()) {
            return core::make_error(
              core::error_code::ALREADY_EXISTS,
              "'{}' already holds a project. Open it instead, or choose another name.",
              shown
            );
        }
        if (!std::filesystem::is_directory(core::native_path(folder), ignored)) {
            return core::make_error(
              core::error_code::ALREADY_EXISTS,
              "A file called '{}' is in the way. Choose another name.",
              shown
            );
        }
        if (!std::filesystem::is_empty(core::native_path(folder), ignored)) {
            return core::make_error(
              core::error_code::ALREADY_EXISTS,
              "'{}' already exists and is not empty. Choose another name.",
              shown
            );
        }
        return folder;
    }

    core::result<void> open_project(
      editor_context &context,
      const std::filesystem::path &folder,
      project_open_mode mode
    ) {
        CONJURE_TRY_ASSIGN(const auto selected, engine::project::locate(folder));
        CONJURE_TRY_ASSIGN(const auto rename, project_rename::inspect(selected));
        if (rename) {
            return context.offer_project_rename(rename);
        }
        // discard: every caller has settled the open scene first (code sweep F103). The workspace asks through its
        // unsaved-changes prompt before it gets here, and the start screen has no scene open.
        core::json::document args = core::json::object({
          {"path", support::utf8_from_path(selected)}, {"discard", true},
        });
        if (mode == project_open_mode::SAFE_MODE) {
            args.set("safeMode", true);
        }
        const core::result<core::json::document> opened = support::run_command(
          context,
          "project.open",
          std::move(args)
        );
        if (opened.has_value()) {
            return core::result<void>::success();
        }
        // A project nobody answered for (D27) while the window asks about it: the question is what the user acts on,
        // and Trust and open completes the open, so the refusal is no failure to report beside it.
        if (opened.get_error().is(protocol_error_code::PROJECT_NOT_TRUSTED) && trust_prompt_names(context, selected)) {
            return core::result<void>::success();
        }
        return opened.get_error();
    }

    std::string_view template_id(project_template start) noexcept {
        switch (start) {
            case project_template::GAME_2D: return "game-2d";
            case project_template::FIRST_PERSON: return "first-person";
            case project_template::SIMPLE: return editor::support::NEEDS_SHAPES.empty() ? "simple" : "empty";
            case project_template::EMPTY: return "empty";
        }
        return "empty";
    }

    core::result<void> create_project(
      editor_context &context,
      const std::filesystem::path &folder,
      std::string_view name,
      project_template start,
      std::span<const std::string> starterItems
    ) {
        auto args = core::json::object({
          {"path", support::utf8_from_path(folder / "")},
          {"name", core::str::trim(name)},
          {"template", template_id(start)},
        });
        if (!starterItems.empty()) {
            auto selected = core::json::document::array();
            for (const auto &id : starterItems) {
                selected.push_back(std::string_view(id));
            }
            args.set("starter", selected);
        }
        const auto created = support::run_command(context, "project.create", args);
        if (!created.has_value()) {
            return created.get_error();
        }
        remember_location(context, folder.parent_path());
        return open_project(context, support::path_from_utf8(created.value().root()["projectFile"].as_string()));
    }

    struct recent_files::pass {
        std::vector<recent_file> found = {};    // the answers so far, in the projects' order, guarded by mutex
        std::mutex mutex = {};
        std::condition_variable answered = {};
        usize asked = 0;                        // main thread only
        usize taken = 0;                        // main thread only
    };

    recent_files::recent_files() = default;

    recent_files::~recent_files() = default;

    void recent_files::ask(editor_context &context) {
        take();
        const std::vector<recent_project> &recent = context.user_settings().recentProjects;
        if (mProjects != recent) {
            // A lookup may still run for the old list. Nobody reads its answer.
            mPass.reset();
            mProjects = recent;
            mFiles.assign(recent.size(), {});
            mChanged = true;
        }
        if (mPass != nullptr && mPass->taken < mPass->asked) {
            // A drive that doesn't answer keeps one worker, however often the list opens.
            return;
        }
        // From the first one again, also when the list closed before the last answer: what it has may be old by now.
        mPass = std::make_shared<pass>();
        ask_next(context);
    }

    void recent_files::ask_next(editor_context &context) {
        if (mPass == nullptr || mPass->taken < mPass->asked) {
            return;
        }
        if (mPass->asked == mProjects.size()) {
            mPass.reset();
            return;
        }
        // One project a job, and the next one only from a frame that still draws the list. The engine waits for every
        // job when it stops, so opening a project or quitting waits for one drive that is away, not for all of them.
        const auto look = [shared = mPass, root = mProjects[mPass->asked].root]() {
            recent_file file = find_file(root);
            {
                const std::scoped_lock lock(shared->mutex);
                shared->found.push_back(std::move(file));
            }
            shared->answered.notify_one();
        };
        ++mPass->asked;
        core::jobs::job_system *jobs = context.engine_context().jobs;
        if (jobs == nullptr) {
            look();
            return;
        }
        // LOW: a wait on the main thread never takes it, so it can't hold a frame back that way.
        (void) jobs->schedule(look, core::jobs::job_priority::LOW);
    }

    void recent_files::refresh(editor_context &context) {
        ask(context);
        const auto deadline = std::chrono::steady_clock::now() + PATIENCE;
        while (mPass != nullptr) {
            {
                std::unique_lock lock(mPass->mutex);
                const bool answered = mPass->answered.wait_until(lock, deadline, [this]() {
                    return mPass->found.size() == mPass->asked;
                });
                if (!answered) {
                    return;
                }
            }
            take();
            ask_next(context);
        }
    }

    bool recent_files::update(editor_context &context) {
        take();
        ask_next(context);
        return std::exchange(mChanged, false);
    }

    void recent_files::take() {
        if (mPass == nullptr) {
            return;
        }
        const std::scoped_lock lock(mPass->mutex);
        for (; mPass->taken < mPass->found.size(); ++mPass->taken) {
            recent_file &file = mPass->found[mPass->taken];
            mChanged = mChanged || file != mFiles[mPass->taken];
            mFiles[mPass->taken] = std::move(file);
        }
    }

    std::filesystem::path default_location(const editor_context &context) {
        const editor_user_settings &settings = context.user_settings();
        const std::filesystem::path &last = settings.newProjectLocation;
        if (folder_answers(context, last)) {
            return last;
        }
        if (context.project() != nullptr) {
            // A project is open from there, so nobody has to ask the disk. The jobs may be busy with its imports.
            return context.project()->root_directory().parent_path();
        }
        if (!settings.recentProjects.empty()) {
            // The last new project is often the one opened last too. A drive that is away is asked about it once.
            const std::filesystem::path beside = settings.recentProjects.front().root.parent_path();
            if (beside != last && folder_answers(context, beside)) {
                return beside;
            }
        }
        const core::result<std::filesystem::path> own = platform::user_documents_directory();
        return own.has_value() && folder_answers(context, own.value()) ? own.value() : std::filesystem::path();
    }

    bool can_pick_project() {
        const kit::path_picker &picker = kit::require_kit().picker();
        return picker.pick != nullptr && picker.unavailable.empty();
    }

    std::optional<std::string> pick_project(const editor_context &context) {
        if (!can_pick_project()) {
            return std::nullopt;
        }
        const std::string folder = support::native_path_text(default_location(context));
        return kit::require_kit().picker().pick({
          .kind = kit::path_kind::OPEN_FILE,
          .filterName = "Conjure Project",
          .extensions = "cnjr",
          .folder = folder,
        });
    }
}
