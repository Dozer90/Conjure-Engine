#include "conjure/editor/ui/start_screen.h"

#include "editor/ui/display_text.h"
#include "editor/ui/path_text.h"
#include "editor/ui/project_flow.h"
#include "editor/ui/ui_common.h"
#include "editor/ui/ui_forms.h"

#include "conjure/editor/kit/kit.h"
#include "conjure/editor/log_category.h"

#include "conjure/core/error.h"
#include "conjure/core/string_utils.h"
#include "conjure/engine/engine_version.h"
#include "conjure/engine/engine_error.h"
#include "conjure/engine/project.h"

#include <algorithm>
#include <format>
#include <optional>
#include <string>
#include <utility>

// The start screen, drawn with the widget kit alone (docs/design/04b_editor_widget_kit.md 3.16.11): a kit::screen over
// the work area whose column, centred, holds the version, Open, New and the recent projects.

namespace conjure::editor::ui {

    namespace {
        /// <summary>
        /// The widest the screen's column grows, at 100 % UI scale; a narrower work area gives it what it has.
        /// </summary>
        constexpr f32 COLUMN_WIDTH = 560.0f;

        /// <summary>
        /// The column's margin from the work area's top and from its sides when it is narrow, at 100 % UI scale.
        /// </summary>
        constexpr f32 SCREEN_MARGIN = 24.0f;

        /// <summary>
        /// Keeps the sentence of a failure for the screen and hands the failure on.
        /// </summary>
        [[nodiscard]] core::result<void> keep_problem(core::result<void> outcome, std::string &problem) {
            if (outcome.has_value()) {
                problem.clear();
            } else {
                problem = outcome.get_error().message();
            }
            return outcome;
        }

        /// <summary>
        /// A label at the layout cursor no wider than the width left on the line, so a long path ends in an
        /// ellipsis instead of widening the screen.
        /// </summary>
        void line_label(const kit::label_props &props) {
            const kit::kit_context &kit = kit::require_kit();
            const math::vec2 natural = kit::measure(props, kit.metrics(), kit.tokens());
            const math::vec2 size(std::min(natural.x, std::max(0.0f, kit::available_width())), natural.y);
            kit::label(props, kit::rect::at(kit::layout_cursor(), size));
        }

        /// <summary>
        /// A section's heading (HEADING, strong) under a line2 rule that sets it apart from the section before.
        /// </summary>
        void section_heading(std::string_view text) {
            kit::separator({.direction = kit::separator_direction::HORIZONTAL});
            kit::label({.text = text, .role = kit::type_role::HEADING, .colour = kit::colour_token::STRONG});
        }
    }

    start_screen::start_screen() :
        mFiles(std::make_unique<project_flow::recent_files>()) {}

    start_screen::~start_screen() = default;

    void start_screen::draw(editor_context &context) {
        if (!support::frame_is_open()) {
            return;
        }
        take_startup_problem(context);
        sync_entries(context);
        // Drawn with the kit alone: without a current kit context there is nothing to draw it with.
        if (kit::current() == nullptr) {
            return;
        }
        const kit::screen screen(WINDOW_NAME, {.columnWidth = COLUMN_WIDTH, .margin = SCREEN_MARGIN});
        if (!screen.visible()) {
            return;
        }
        // A stock widget here would show the canary (3.16.7): the screen is drawn with the kit alone.
        const kit::stock_canary_scope canary;
        // Once project.open was accepted the engine restarts at the end of the frame: nothing more to start.
        const bool busy = context.host() != nullptr && context.host()->has_pending_project_open();
        const std::string version = std::format("Conjure {}", engine::engine_release_version_string());
        kit::label({.text = version, .role = kit::type_role::TITLE, .colour = kit::colour_token::STRONG});
        support::hint_line(busy ? "Opening the project..." : "Open a project to start, or make a new one.");
        draw_open(context, busy);
        draw_new(context, busy);
        {
            const kit::disabled_scope off(busy);
            draw_recent(context);
        }
    }

    void start_screen::refresh(editor_context &context) {
        const std::vector<recent_project> &recent = context.user_settings().recentProjects;
        mListedFrom = recent;
        mEntries.clear();
        mEntries.reserve(recent.size());
        for (const recent_project &project : recent) {
            start_screen_entry entry = {};
            entry.root = project.root;
            entry.name = project.name.empty() ? support::utf8_from_path(project.root.filename()) : project.name;
            entry.rootText = support::utf8_from_path(project.root);
            mEntries.push_back(std::move(entry));
        }
        mFiles->refresh(context);
        take_files();
        mListed = true;
    }

    void start_screen::follow_recent(editor_context &context, bool opens) {
        if (opens && mListed) {
            mFiles->ask(context);
        }
        sync_entries(context);
    }

    core::result<void> start_screen::open_project(editor_context &context, std::string_view folder) {
        core::result<std::filesystem::path> resolved = project_flow::resolve_project_folder(folder);
        if (!resolved.has_value()) {
            return keep_problem(resolved.get_error(), mOpenProblem);
        }
        return keep_problem(project_flow::open_project(context, resolved.value()), mOpenProblem);
    }

    core::result<void> start_screen::create_project(
      editor_context &context,
      std::string_view parentFolder,
      std::string_view name
    ) {
        core::result<std::filesystem::path> resolved = project_flow::resolve_new_project(parentFolder, name);
        if (!resolved.has_value()) {
            return keep_problem(resolved.get_error(), mNewProblem);
        }
        const auto start = mEmptyScene ? project_flow::project_template::EMPTY : project_flow::project_template::SIMPLE;
        return keep_problem(project_flow::create_project(context, resolved.value(), name, start), mNewProblem);
    }

    core::result<void> start_screen::open_recent(editor_context &context, usize index) {
        if (index >= mEntries.size()) {
            return core::make_error(
              core::error_code::OUT_OF_RANGE,
              "recent project {} of {}",
              index,
              mEntries.size()
            );
        }
        const start_screen_entry &entry = mEntries[index];
        const auto selected = engine::project::locate(entry.root);
        if (!selected.has_value() && selected.get_error().is(engine::engine_error::PROJECT_NOT_FOUND)) {
            return keep_problem(
              core::make_error(
                core::error_code::NOT_FOUND,
                "'{}' no longer holds a project. Remove it from the list, or put the project back and try again.",
                entry.rootText
              ),
              mRecentProblem
            );
        }
        if (!selected.has_value()) {
            mOpenPath = entry.rootText;
            return keep_problem(selected.get_error(), mRecentProblem);
        }
        return keep_problem(project_flow::open_project(context, selected.value()), mRecentProblem);
    }

    core::result<void> start_screen::remove_recent(editor_context &context, const std::filesystem::path &root) {
        std::vector<recent_project> &recent = context.user_settings().recentProjects;
        const auto listed = std::find_if(recent.begin(), recent.end(), [&root](const recent_project &entry) {
            return same_recent_root(entry.root, root);
        });
        if (listed == recent.end()) {
            return core::make_error(
              core::error_code::NOT_FOUND,
              "'{}' is not in the recent projects",
              support::utf8_from_path(root)
            );
        }
        const std::filesystem::path removed = listed->root;
        recent.erase(listed);
        mListed = false;
        if (context.user_config_directory().empty()) {
            mRecentProblem.clear();
            return core::result<void>::success();
        }
        // Read-modify-write of the shared file: the projects another editor recorded meanwhile stay listed.
        core::result<editor_user_settings> saved = update_user_settings(
          context.user_config_directory(),
          [&removed](editor_user_settings &settings) {
              std::erase_if(settings.recentProjects, [&removed](const recent_project &entry) {
                  return same_recent_root(entry.root, removed);
              });
          }
        );
        if (!saved.has_value()) {
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "recent projects: '{}' left this session's list only ({})",
              support::utf8_from_path(removed),
              saved.get_error().to_string()
            );
            mRecentProblem = std::format(
              "The list could not be saved, so the project comes back next time: {}",
              saved.get_error().message()
            );
            return saved.get_error();
        }
        recent = std::move(saved).value().recentProjects;
        mRecentProblem.clear();
        return core::result<void>::success();
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Private methods

    void start_screen::take_startup_problem(editor_context &context) {
        // An attempt that asks about renaming an old project has no outcome yet. The rename runs after the frame of the
        // answer, and when it fails only the host says why, so its problem is taken again once the question is gone.
        if (context.rename_prompt()) {
            mStartupProblemTaken = false;
            return;
        }
        // Otherwise once: an Open attempt afterwards replaces the sentence with its own outcome.
        if (mStartupProblemTaken) {
            return;
        }
        mStartupProblemTaken = true;
        if (context.host() != nullptr && !context.host()->startup_problem().empty()) {
            mOpenProblem = context.host()->startup_problem();
        }
    }

    void start_screen::sync_entries(editor_context &context) {
        // Compared, not copied, every frame: at most MAX_RECENT_PROJECTS entries, and no allocation.
        if (!mListed || mListedFrom != context.user_settings().recentProjects) {
            refresh(context);
        } else if (mFiles->update(context)) {
            take_files();
        }
    }

    void start_screen::take_files() {
        const auto files = mFiles->files();
        for (usize index = 0; index < std::min(files.size(), mEntries.size()); ++index) {
            mEntries[index].fileText = files[index].path;
            mEntries[index].missing = files[index].missing;
            mEntries[index].ambiguous = files[index].ambiguous;
        }
    }

    void start_screen::draw_recent(editor_context &context) {
        section_heading("Recent projects");
        if (mEntries.empty()) {
            support::hint_line("No recent projects yet: every project you open is listed here.");
        }
        const kit::kit_context &kit = kit::require_kit();
        const f32 gap = kit.tokens().px(kit::metric::GAP_ROW);
        std::optional<usize> removeIndex = std::nullopt;
        for (usize index = 0; index < mEntries.size(); ++index) {
            const start_screen_entry &entry = mEntries[index];
            const kit::id_scope scope(static_cast<u64>(index));
            // The name, and beside it whether the folder still holds the project: a long name gives way (an
            // ellipsis) to the note, which explains the disabled Open, so both stay in the column.
            const kit::label_props name = {.text = entry.name, .colour = kit::colour_token::STRONG};
            const kit::label_props missing = {
              .text = entry.ambiguous ? "(choose file)" : "(missing)", .colour = kit::colour_token::FAINT,
            };
            const bool note = entry.missing || entry.ambiguous;
            const math::vec2 missingSize = kit::measure(missing, kit.metrics(), kit.tokens());
            const f32 noteWidth = note ? missingSize.x + gap : 0.0f;
            const math::vec2 nameNatural = kit::measure(name, kit.metrics(), kit.tokens());
            const f32 room = std::max(0.0f, kit::available_width() - noteWidth);
            const math::vec2 nameSize(std::min(nameNatural.x, room), nameNatural.y);
            const math::vec2 origin = kit::layout_cursor();
            kit::label(name, kit::rect::at(origin, nameSize));
            if (note) {
                kit::label(missing, kit::rect::at(math::vec2(origin.x + nameSize.x + gap, origin.y), missingSize));
            }
            // The folder in the column's width with its end kept, the folders that tell two projects apart; its start
            // gives way to an ellipsis (3.16.12).
            const std::string shown = display::elide_path(
              entry.fileText.empty() ? entry.rootText : entry.fileText,
              std::max(0.0f, kit::available_width()),
              kit::type_role::MONO_SMALL,
              kit.metrics()
            );
            line_label({.text = shown, .role = kit::type_role::MONO_SMALL, .colour = kit::colour_token::MUTED});
            // Open and Remove side by side.
            const kit::button_props open = {.label = "Open", .height = kit::control_height::SMALL};
            const kit::button_props remove = {.label = "Remove", .height = kit::control_height::SMALL};
            const math::vec2 openSize = kit::measure(open, kit.metrics(), kit.tokens());
            const math::vec2 removeSize = kit::measure(remove, kit.metrics(), kit.tokens());
            const math::vec2 row = kit::layout_cursor();
            {
                const kit::disabled_scope gone(entry.missing);
                if (kit::button(RECENT_OPEN_KEY, open, kit::rect::at(row, openSize))) {
                    (void) open_recent(context, index);
                }
            }
            const kit::rect removeArea = kit::rect::at(math::vec2(row.x + openSize.x + gap, row.y), removeSize);
            if (kit::button(RECENT_REMOVE_KEY, remove, removeArea)) {
                removeIndex = index;
            }
        }
        // After the loop: removing rebuilds the entries being drawn.
        if (removeIndex.has_value()) {
            const std::filesystem::path root = mEntries[*removeIndex].root;
            (void) remove_recent(context, root);
        }
        support::problem_line(mRecentProblem);
    }

    void start_screen::draw_open(editor_context &context, bool busy) {
        section_heading("Open a project");
        support::hint_line("Choose a .cnjr file, or enter its folder.");
        {
            const kit::disabled_scope off(busy);
            const kit::path_field_props path = {
              .kind = kit::path_kind::OPEN_FILE,
              .filterName = "Conjure Project",
              .extensions = "cnjr",
              .placeholder = "full path of the project file",
              .height = kit::field_height::REGULAR,
            };
            // Enter in the field opens, as the button does; a file chosen with "..." only fills it.
            const bool submitted = kit::path_field(OPEN_PATH_KEY, mOpenPath, path).submitted;
            if (kit::button(OPEN_KEY, {.label = "Open"}) || submitted) {
                (void) open_project(context, mOpenPath);
            }
        }
        support::problem_line(mOpenProblem);
    }

    void start_screen::draw_new(editor_context &context, bool busy) {
        section_heading("New project");
        {
            const kit::disabled_scope off(busy);
            (void) support::labelled_field(NEW_NAME_KEY, "Name", mNewName, "My Game");
            // Enter in the Folder field, the last one, creates, as the button does.
            kit::label({.text = "Folder", .role = kit::type_role::BODY, .colour = kit::colour_token::MUTED});
            const kit::path_field_props folder = {
              .kind = kit::path_kind::PICK_FOLDER,
              .placeholder = "full path of the folder to create it in",
              .height = kit::field_height::REGULAR,
            };
            const bool submitted = kit::path_field(NEW_FOLDER_KEY, mNewFolder, folder).submitted;
            support::hint_line("The project gets a folder of its own, named after it, inside that folder.");
            if (!core::str::trim(mNewName).empty()) {
                support::hint_line(engine::project_file_name(core::str::trim(mNewName)));
            }
            project_flow::choose_scene(mEmptyScene);
            if (kit::button(CREATE_KEY, {.label = "Create"}) || submitted) {
                (void) create_project(context, mNewFolder, mNewName);
            }
        }
        support::problem_line(mNewProblem);
    }
}
