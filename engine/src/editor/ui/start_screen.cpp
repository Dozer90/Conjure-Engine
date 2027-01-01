#include "conjure/editor/ui/start_screen.h"

#include "editor/kit/widget_look.h"
#include "editor/kit/wordmark.h"
#include "editor/ui/display_text.h"
#include "editor/ui/example_projects.h"
#include "editor/ui/new_project_form.h"
#include "editor/ui/path_text.h"
#include "editor/ui/project_flow.h"
#include "editor/ui/project_icon.h"
#include "editor/ui/ui_common.h"
#include "editor/ui/ui_forms.h"

#include "conjure/editor/kit/kit.h"
#include "conjure/editor/log_category.h"

#include "conjure/core/error.h"
#include "conjure/core/math.h"
#include "conjure/engine/engine_version.h"
#include "conjure/engine/engine_error.h"
#include "conjure/engine/project.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <utility>

// The start screen, drawn with the widget kit alone (docs/design/04b_editor_widget_kit.md 3.16.11): a kit::screen over
// the work area whose column, centred, holds the wordmark, the tabs and the open tab's content. Its parts are placed at
// explicit rectangles, as the mockup measures them; only the sentences follow the layout.

namespace conjure::editor::ui {

    namespace {
        // The screen's sizes at 100 %, as its approved mockup has them.
        constexpr f32 COLUMN_WIDTH = 558.0f;        // the widest the column grows
        constexpr f32 SCREEN_MARGIN = 24.0f;        // from the top, and from the sides of a narrow work area
        constexpr f32 WORDMARK_TOP = 56.0f;         // below that margin
        constexpr f32 WORDMARK_WIDTH = 512.0f;
        constexpr f32 WORDMARK_BOTTOM = 38.0f;      // from the wordmark to the tabs
        // New Project fits a work area this high. In a lower one the spaces above and below the wordmark shrink, down
        // to the least, so that Create stays in view.
        constexpr f32 FULL_HEIGHT = 712.0f;
        constexpr f32 LEAST_WORDMARK_SPACE = 10.0f;
        constexpr f32 TAB_ROW_HEIGHT = 29.0f;       // the line under the tabs included
        constexpr f32 SIDE_PADDING = 24.0f;         // a tab's content from the column's sides
        constexpr f32 LIST_TOP = 12.0f;             // Recent Projects' content below the tabs
        constexpr f32 FORM_TOP = 14.0f;             // New Project's
        constexpr f32 CREATE_GAP = 14.0f;           // from the form and from a problem to Create
        constexpr f32 CREATE_EXTRA_WIDTH = 12.0f;   // Create has 16 px at each side of its label

        // The version hangs under the wordmark's last letters: its line within the wordmark drawn at full size.
        constexpr f32 VERSION_TOP = 162.0f;
        constexpr f32 VERSION_LINE = 14.0f;
        constexpr f32 VERSION_RIGHT = 2.0f;

        // A recent project's row: its icon, and beside it the name and the file at the top, the time at the bottom.
        constexpr f32 ROW_ICON = 68.0f;
        constexpr f32 ROW_PADDING = 5.0f;           // its edge included
        constexpr f32 ROW_GAP = 3.0f;
        constexpr f32 ROW_TEXT_GAP = 8.0f;
        constexpr f32 ROW_TEXT_PADDING = 3.0f;
        constexpr f32 ROW_NAME_LINE = 16.0f;
        constexpr f32 ROW_PATH_GAP = 3.0f;
        constexpr f32 ROW_SMALL_LINE = 14.0f;       // the file's and the time's
        constexpr f32 ROW_RADIUS_SHARE = 1.4f;      // of a control's radius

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
        /// A sentence from the top left corner of 'area', wrapped at its width: MUTED for one that says how things
        /// stand, ERR for one that says what went wrong. Returns where the next thing below it goes; the area's top for
        /// an empty text.
        /// </summary>
        f32 draw_sentence(std::string_view text, kit::colour_token colour, const kit::rect &area) {
            if (text.empty()) {
                return area.min.y;
            }
            kit::layout_state state = kit::save_layout_state();
            state.cursor = area.min;
            kit::restore_layout_state(state);
            support::paragraph(text, kit::type_role::BODY, colour, area.width());
            return kit::layout_cursor().y + kit::require_kit().tokens().px(kit::metric::GAP_ROW);
        }

        /// <summary>
        /// The wordmark in the middle of the column with the version under its last letters, in a work area 'height'
        /// pixels high. Returns where the tabs start.
        /// </summary>
        [[nodiscard]] f32 draw_title(kit::wordmark &title, const kit::rect &column, f32 height) {
            const kit::token_set &tokens = kit::require_kit().tokens();
            const auto px = [&tokens](f32 size) {
                return std::round(size * tokens.scale);
            };
            constexpr f32 GIVES = WORDMARK_TOP + WORDMARK_BOTTOM - 2.0f * LEAST_WORDMARK_SPACE;
            const f32 share = std::clamp((height / tokens.scale - (FULL_HEIGHT - GIVES)) / GIVES, 0.0f, 1.0f);
            const auto space = [&px, share](f32 full) {
                return px(std::lerp(LEAST_WORDMARK_SPACE, full, share));
            };
            const math::vec2 size = kit::wordmark_size(std::min(px(WORDMARK_WIDTH), column.width()));
            const math::vec2 corner(
              kit::centre_in(column.min.x, column.width(), size.x),
              column.min.y + space(WORDMARK_TOP)
            );
            const kit::rect area = kit::rect::at(corner, size);
            {
                const kit::widget_scope mark("wordmark", area, kit::detail::frame_options(kit::widget_kind::PICTURE));
                if (mark.visible()) {
                    (void) title.draw(mark.paint(), area.min, size.x);
                }
            }
            static const std::string version = std::format("v {}", engine::engine_release_version_string());
            const f32 top = area.min.y + std::round(size.x * VERSION_TOP / WORDMARK_WIDTH);
            const f32 right = area.max.x - px(VERSION_RIGHT);
            kit::label(
              {
                .text = version,
                .role = kit::type_role::MONO,
                .colour = kit::colour_token::FAINT,
                .align = kit::text_align::RIGHT
              },
              kit::rect{math::vec2(area.min.x, top), math::vec2(right, top + px(VERSION_LINE))}
            );
            return area.max.y + space(WORDMARK_BOTTOM);
        }

        /// <summary>
        /// One tab as the dock's are drawn: the open one's accent line above its title, and a divider at its right
        /// edge. True when it is pressed.
        /// </summary>
        [[nodiscard]] bool draw_tab(
          std::string_view key,
          std::string_view text,
          const kit::rect &area,
          bool open
        ) {
            kit::widget_scope item(key, area, {.kind = kit::widget_kind::BUTTON});
            kit::detail::pointer_cursor(item);
            const bool pointed = (item.look() & kit::item_state_flags::HOVERED) == kit::item_state_flags::HOVERED;
            kit::colour_token ink = pointed ? kit::colour_token::BODY_TEXT : kit::colour_token::MUTED;
            if (item.disabled()) {
                ink = kit::colour_token::DISABLED_TEXT;
            } else if (open) {
                ink = kit::colour_token::STRONG;
            }
            const kit::type_role role = open ? kit::type_role::HEADING : kit::type_role::BODY;
            const kit::colour_token overline = open && !item.disabled() ? kit::colour_token::ACCENT :
              kit::colour_token::CLEAR;
            item.describe(kit::colour_token::CLEAR, overline, ink, role);
            if (item.visible()) {
                const kit::token_set &tokens = item.tokens();
                const kit::painter paint = item.paint();
                const f32 line = tokens.px(kit::metric::LINE_WIDTH);
                const f32 padding = tokens.px(kit::metric::PAD_TAB);
                const f32 right = area.max.x - line;
                paint.fill(
                  {area.min, math::vec2(right, area.min.y + tokens.px(kit::metric::OVERLINE))},
                  overline
                );
                paint.fill({math::vec2(right, area.min.y), area.max}, kit::colour_token::LINE2);
                paint.text_in(
                  role,
                  {math::vec2(area.min.x + padding, area.min.y), math::vec2(right - padding, area.max.y)},
                  ink,
                  text
                );
                kit::detail::focus_ring(paint, item.look(), area, 0.0f);
            }
            return item.pressed();
        }

        /// <summary>
        /// What was asked of a recent project's row.
        /// </summary>
        enum class entry_action : u8 {
            NONE = 0,
            OPEN,
            SHOW,
            REMOVE
        };

        struct entry_reply {
            entry_action action = entry_action::NONE;
            kit::detail::row_reach reach = {};
        };

        /// <summary>
        /// A recent project's row in the list: whether it is the first, whether it is lit, and whether the pointer was
        /// on it in the last frame.
        /// </summary>
        struct entry_place {
            bool first = false;
            bool chosen = false;
            bool wasPointed = false;
        };

        /// <summary>
        /// The line at the bottom of a recent project's row: when it was last opened, or why it cannot just be opened.
        /// </summary>
        [[nodiscard]] std::string entry_note(const start_screen_entry &entry, i64 now) {
            if (entry.missing) {
                return "Missing";
            }
            if (entry.ambiguous) {
                return "More than one project file";
            }
            if (entry.lastOpened <= 0) {
                return {};
            }
            return std::format("Last opened {}", display::time_ago(entry.lastOpened, now));
        }

        /// <summary>
        /// A recent project's row and its context menu.
        /// </summary>
        [[nodiscard]] entry_reply draw_entry(
          editor_context &context,
          recent_icons &icons,
          const start_screen_entry &entry,
          const kit::rect &area,
          const entry_place &place,
          i64 now
        ) {
            using colour = kit::colour_token;
            const kit::kit_context &kit = kit::require_kit();
            const kit::token_set &tokens = kit.tokens();
            const auto px = [&tokens](f32 size) {
                return std::round(size * tokens.scale);
            };
            const math::vec2 inset(px(ROW_PADDING), px(ROW_PADDING));
            const kit::rect icon = kit::rect::at(area.min + inset, math::vec2(px(ROW_ICON), px(ROW_ICON)));
            const f32 left = icon.max.x + px(ROW_TEXT_GAP);
            const f32 right = std::max(left, area.max.x - inset.x);
            const auto line = [left, right](f32 top, f32 height) {
                return kit::rect{math::vec2(left, top), math::vec2(right, top + height)};
            };
            const std::string path = display::elide_path(
              entry.shownPath,
              right - left,
              kit::type_role::MONO_SMALL,
              kit.metrics()
            );
            entry_reply reply = {};
            {
                kit::widget_scope row(start_screen::RECENT_ROW_KEY, area, {.kind = kit::widget_kind::LIST_ROW});
                kit::detail::pointer_cursor(row);
                reply.reach = kit::detail::reach_row(row, place.first, place.wasPointed);
                if (row.pressed()) {
                    reply.action = entry_action::OPEN;
                }
                const bool menuOpen = kit::is_popup_open(start_screen::RECENT_MENU_KEY);
                const bool lit = !row.disabled() && (place.chosen || menuOpen);
                const bool dimmed = entry.missing || row.disabled();
                const colour fill = lit ? (row.held() ? colour::CONTROL_HELD : colour::CONTROL) : colour::CLEAR;
                const colour edge = lit ? colour::ACCENT : colour::CLEAR;
                const colour name = dimmed ? colour::DISABLED_TEXT : colour::STRONG;
                const colour quiet = dimmed ? colour::DISABLED_TEXT : colour::MUTED;
                row.describe(fill, edge, name, kit::type_role::HEADING);
                if (row.visible()) {
                    const kit::painter paint = row.paint();
                    const f32 radius = tokens.px(kit::metric::RADIUS_CONTROL) * ROW_RADIUS_SHARE;
                    paint.fill(area, fill, radius);
                    paint.stroke(area, edge, radius);
                    // Conjure's icon until the disk has said which file the project's is.
                    const auto pixels = static_cast<u32>(std::ceil(icon.width() * kit::framebuffer_scale().x));
                    draw_project_icon(paint, icon, icons.show(context, entry.fileText, pixels), dimmed);
                    const f32 top = icon.min.y + px(ROW_TEXT_PADDING);
                    const f32 pathTop = top + px(ROW_NAME_LINE) + px(ROW_PATH_GAP);
                    const f32 noteTop = icon.max.y - px(ROW_TEXT_PADDING) - px(ROW_SMALL_LINE);
                    const f32 smallLine = px(ROW_SMALL_LINE);
                    paint.text_in(kit::type_role::HEADING, line(top, px(ROW_NAME_LINE)), name, entry.name);
                    paint.text_in(kit::type_role::MONO_SMALL, line(pathTop, smallLine), quiet, path);
                    paint.text_in(kit::type_role::CAPTION, line(noteTop, smallLine), quiet, entry_note(entry, now));
                }
            }
            if (path != entry.shownPath) {
                kit::tooltip(entry.shownPath);
            }
            const kit::context_menu menu(start_screen::RECENT_MENU_KEY);
            if (reply.reach.pointed && (menu.open() || reply.action != entry_action::NONE)) {
                // What the pointer opens, the menu or a question about the project, starts with nothing chosen.
                kit::detail::hide_keyboard_focus();
            }
            if (!menu.open()) {
                return reply;
            }
            if (kit::menu_item(start_screen::MENU_OPEN_KEY, {.label = "Open", .enabled = !entry.missing})) {
                reply.action = entry_action::OPEN;
            }
            const bool shows = !entry.missing && context.file_opener() != nullptr;
            if (kit::menu_item(start_screen::MENU_SHOW_KEY, {.label = "Show in Folder", .enabled = shows})) {
                reply.action = entry_action::SHOW;
            }
            if (kit::menu_item(start_screen::MENU_REMOVE_KEY, {.label = "Remove from List"})) {
                reply.action = entry_action::REMOVE;
            }
            return reply;
        }

        /// <summary>
        /// Shows a recent project's file in the system's file manager, or its folder where the file is not known.
        /// </summary>
        [[nodiscard]] core::result<void> show_in_folder(
          const editor_context &context,
          const start_screen_entry &entry
        ) {
            const std::string &file = entry.fileText.empty() ? entry.rootText : entry.fileText;
            return context.file_opener()(support::path_from_utf8(file), true);
        }
    }

    start_screen::start_screen() :
        mFiles(std::make_unique<project_flow::recent_files>()),
        mIcons(std::make_unique<recent_icons>()),
        mWordmark(std::make_unique<kit::wordmark>()),
        mNewProject(std::make_unique<new_project_form>()),
        mExamples(std::make_unique<example_projects>()) {}

    start_screen::~start_screen() = default;

    void start_screen::draw(editor_context &context) {
        if (!support::frame_is_open()) {
            return;
        }
        take_startup_problem(context);
        sync_entries(context);
        if (!mStarted) {
            mStarted = true;
            mNewProject->reset(context);
            // Somebody without a project yet is here to make one.
            mTab = mEntries.empty() ? tab::NEW : tab::RECENT;
        }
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
        const kit::token_set &tokens = kit::require_kit().tokens();
        const auto px = [&tokens](f32 size) {
            return std::round(size * tokens.scale);
        };
        const math::vec2 width(std::max(1.0f, screen.column_width()), 0.0f);
        const kit::rect column = kit::rect::at(kit::layout_cursor(), width);
        const f32 tabsTop = draw_title(*mWordmark, column, screen.height());
        const f32 tabsBottom = tabsTop + px(TAB_ROW_HEIGHT);
        {
            const kit::disabled_scope off(busy);
            draw_tabs(context, {math::vec2(column.min.x, tabsTop), math::vec2(column.max.x, tabsBottom)}, busy);
        }

        // Open Project is available on every tab. Errors from the recent list belong to that list.
        const f32 left = column.min.x + px(SIDE_PADDING);
        const f32 right = std::max(left + 1.0f, column.max.x - px(SIDE_PADDING));
        const f32 top = tabsBottom + px(mTab == tab::NEW ? FORM_TOP : LIST_TOP);
        kit::rect content{math::vec2(left, top), math::vec2(right, top)};
        if (busy) {
            content.min.y = draw_sentence("Opening the project...", kit::colour_token::MUTED, content);
        } else {
            content.min.y = draw_sentence(mOpenProblem, kit::colour_token::ERR, content);
            if (mTab == tab::RECENT) {
                content.min.y = draw_sentence(mRecentProblem, kit::colour_token::ERR, content);
            }
        }
        const kit::disabled_scope off(busy);
        mNewProject->refresh(context);
        if (mTab == tab::RECENT) {
            draw_recent(context, content);
        } else if (mTab == tab::EXAMPLES) {
            const auto selected = mExamples->draw(context, context.examples(), *mIcons, content);
            if (!selected.empty()) {
                mNewProblem.clear();
                mNewProject->select_example(selected);
                mTab = tab::NEW;
            }
        } else {
            draw_new(context, content);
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
            entry.lastOpened = project.lastOpened;
            mEntries.push_back(std::move(entry));
        }
        mFiles->refresh(context);
        take_files();
        mIcons->ask_again();
        mListed = true;
    }

    void start_screen::follow_recent(editor_context &context, bool opens) {
        if (opens && mListed) {
            mFiles->ask(context);
        }
        sync_entries(context);
    }

    core::result<void> start_screen::open_project(editor_context &context, std::string_view folder) {
        mRecentProblem.clear();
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
        return keep_problem(
          project_flow::create_project(
            context, resolved.value(), name, mNewProject->template_id(), mNewProject->starter_items()
          ),
          mNewProblem
        );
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
        mOpenProblem.clear();
        const start_screen_entry &entry = mEntries[index];
        const auto selected = engine::project::locate(entry.root);
        // The folder may have gone, or come back, since the list was read: the next draw reads it again, so the row
        // says the same as the attempt.
        mListed = false;
        if (!selected.has_value() && selected.get_error().is(engine::engine_error::PROJECT_NOT_FOUND)) {
            return keep_problem(
              core::make_error(
                core::error_code::NOT_FOUND,
                "'{}' no longer holds a project. Remove it from the list, or put the project back and try again.",
                support::native_path_text(entry.root)
              ),
              mRecentProblem
            );
        }
        if (!selected.has_value()) {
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
              support::native_path_text(root)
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
              LOG_EDITOR, "{}",
              support::failure_text(
                "Couldn't save the recent projects list.",
                saved.get_error().message(),
                std::format("'{}' will be back next time.", support::utf8_from_path(removed))
              )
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
            start_screen_entry &entry = mEntries[index];
            entry.fileText = files[index].path;
            entry.missing = files[index].missing;
            entry.ambiguous = files[index].ambiguous;
            entry.shownPath = support::native_path_text(
              entry.fileText.empty() ? entry.root : support::path_from_utf8(entry.fileText)
            );
        }
    }

    void start_screen::draw_tabs(editor_context &context, const kit::rect &row, bool busy) {
        const kit::kit_context &kit = kit::require_kit();
        const kit::token_set &tokens = kit.tokens();
        const f32 line = tokens.px(kit::metric::LINE_WIDTH);
        {
            kit::widget_scope strip("tabs", row, kit::detail::frame_options(kit::widget_kind::CONTAINER));
            strip.describe(
              kit::colour_token::CLEAR,
              kit::colour_token::LINE2,
              kit::colour_token::CLEAR,
              kit::type_role::BODY
            );
            const kit::rect under{math::vec2(row.min.x, row.max.y - line), row.max};
            strip.paint().fill(under, kit::colour_token::LINE2);
        }
        const kit::layout_guard guard;
        struct tab_text {
            tab which = tab::RECENT;
            std::string_view key = {};
            std::string_view text = {};
        };
        constexpr std::array TABS = {
            tab_text{tab::RECENT, RECENT_TAB_KEY, "Recent Projects"},
            tab_text{tab::EXAMPLES, EXAMPLES_TAB_KEY, "Example Projects"},
            tab_text{tab::NEW, NEW_TAB_KEY, "New Project"},
        };
        const tab before = mTab;
        if (!busy && kit::window_focused() && !kit::any_popup_open()) {
            using mods = platform::key_modifier_flags;
            using key = platform::key;
            const auto current = static_cast<usize>(mTab);
            if (kit::key_chord_pressed(key::TAB, mods::CONTROL)) {
                mTab = TABS[(current + 1) % TABS.size()].which;
            } else if (kit::key_chord_pressed(key::TAB, mods::CONTROL | mods::SHIFT)) {
                mTab = TABS[(current + TABS.size() - 1) % TABS.size()].which;
            } else if (!kit::text_input_active()) {
                // Follow navigation within the strip. Never take a field's caret keys or a list's arrows.
                for (usize i = 0; i < TABS.size(); ++i) {
                    if (kit::detail::has_keyboard_focus(kit::widget_id(TABS[i].key))) {
                        if (i + 1 < TABS.size() && kit::key_chord_pressed(key::RIGHT)) {
                            mTab = TABS[i + 1].which;
                        } else if (i > 0 && kit::key_chord_pressed(key::LEFT)) {
                            mTab = TABS[i - 1].which;
                        }
                    }
                }
            }
        }
        const kit::button_props open = {.label = "Open Project...", .height = kit::control_height::TINY};
        math::vec2 size = kit::measure(open, kit.metrics(), tokens);
        size.x = std::min(size.x, std::floor(row.width() * 0.35f));
        // In a narrow window share the space before Open. text_in cuts each label at its last fitting character.
        const f32 available = std::max(0.0f, row.width() - size.x - tokens.px(kit::metric::GAP_ROW));
        const f32 limit = std::floor(available / static_cast<f32>(TABS.size()));
        f32 left = row.min.x;
        for (const tab_text &item : TABS) {
            // As wide as the title of the open tab, so nothing moves when another one opens.
            const f32 text = std::ceil(kit.metrics().measure(kit::type_role::HEADING, item.text).x);
            const f32 width = std::min(limit, text + 2.0f * tokens.px(kit::metric::PAD_TAB) + line);
            const kit::rect area{math::vec2(left, row.min.y), math::vec2(left + width, row.max.y - line)};
            if (draw_tab(item.key, item.text, area, mTab == item.which)) {
                mTab = item.which;
            }
            left += width;
        }

        if (before != mTab && mTab != tab::RECENT) {
            context.examples().refresh();
        }
        const math::vec2 corner(row.max.x - size.x, kit::centre_in(row.min.y, row.height() - line, size.y));
        const bool usable = project_flow::can_pick_project();
        bool pressed = false;
        {
            const kit::disabled_scope off(!usable);
            pressed = kit::button(OPEN_KEY, open, kit::rect::at(corner, size));
            if (!usable) {
                // The picker's own reason asks for a typed path, which this screen has no field for.
                const std::string &unavailable = kit.picker().unavailable;
                const std::string_view reason = unavailable.empty() ?
                  std::string_view("There is no file picker here.") : std::string_view(unavailable);
                if (mPickerReason != reason) {
                    mPickerReason = reason;
                    mPickerHint = std::format("{} File > Open Project... takes a typed path.", reason);
                }
                (void) kit::tooltip(mPickerHint);
            }
        }
        if (pressed && usable) {
            ask_for_project(context);
        }
    }

    void start_screen::ask_for_project(editor_context &context) {
        if (const std::optional<std::string> picked = project_flow::pick_project(context)) {
            (void) open_project(context, *picked);
        }
    }

    void start_screen::draw_recent(editor_context &context, const kit::rect &area) {
        if (mEntries.empty()) {
            constexpr std::string_view HINT =
              "No recent projects yet. Start one on the New Project tab, or open one with Open Project... above.";
            (void) draw_sentence(HINT, kit::colour_token::MUTED, area);
            return;
        }
        const kit::token_set &tokens = kit::require_kit().tokens();
        const f32 height = std::round((ROW_ICON + 2.0f * ROW_PADDING) * tokens.scale);
        const i64 now = std::chrono::duration_cast<std::chrono::seconds>(
          std::chrono::system_clock::now().time_since_epoch()
        ).count();
        entry_action action = entry_action::NONE;
        usize asked = 0;
        std::optional<usize> pointed = std::nullopt;
        std::optional<usize> focused = std::nullopt;
        mIcons->begin(context);
        f32 top = area.min.y;
        for (usize index = 0; index < mEntries.size(); ++index) {
            const kit::id_scope scope(static_cast<u64>(index));
            const kit::rect row{math::vec2(area.min.x, top), math::vec2(area.max.x, top + height)};
            const entry_place place = {
              .first = index == 0,
              .chosen = mChosen == index,
              .wasPointed = mPointed == index
            };
            const entry_reply reply = draw_entry(context, *mIcons, mEntries[index], row, place, now);
            if (reply.action != entry_action::NONE) {
                action = reply.action;
                asked = index;
            }
            if (reply.reach.pointed) {
                pointed = index;
            }
            if (reply.reach.focused) {
                focused = index;
            }
            top += height + std::round(ROW_GAP * tokens.scale);
        }
        // The row the pointer is on has taken the keyboard, maybe from one that was drawn before it.
        mChosen = pointed.has_value() ? pointed : focused;
        mPointed = pointed;
        // After the loop: removing one rebuilds the entries being drawn.
        switch (action) {
            case entry_action::OPEN:
                (void) open_recent(context, asked);
                break;
            case entry_action::SHOW:
                (void) keep_problem(show_in_folder(context, mEntries[asked]), mRecentProblem);
                mListed = false;
                break;
            case entry_action::REMOVE: {
                const std::filesystem::path root = mEntries[asked].root;
                (void) remove_recent(context, root);
                break;
            }
            case entry_action::NONE:
                break;
        }
    }

    void start_screen::draw_new(editor_context &context, const kit::rect &area) {
        const kit::kit_context &kit = kit::require_kit();
        const kit::token_set &tokens = kit.tokens();
        bool create = mNewProject->draw(area.min, area.width(), false);
        // Where the form ended: the layout goes on a row's gap below it.
        const f32 bottom = kit::layout_cursor().y - tokens.px(kit::metric::GAP_ROW);
        // 'fill' puts the label in the middle of a button wider than it needs to be.
        const kit::button_props props = {.label = "Create", .look = kit::button_look::PRIMARY, .fill = true};
        const math::vec2 natural = kit::measure(props, kit.metrics(), tokens);
        const math::vec2 size(natural.x + std::round(CREATE_EXTRA_WIDTH * tokens.scale), natural.y);
        const math::vec2 corner(area.max.x - size.x, bottom + std::round(CREATE_GAP * tokens.scale));
        create = kit::button(CREATE_KEY, props, kit::rect::at(corner, size)) || create;
        if (create) {
            (void) create_project(context, mNewProject->location(), mNewProject->name());
        }
        // Why not, beside the button: whoever sees Create sees it too, also in a window that ends right below.
        const f32 line = kit.metrics().measure(kit::type_role::BODY, std::string_view()).y;
        const f32 first = kit::centre_in(corner.y, size.y, line);
        const f32 right = std::max(area.min.x + 1.0f, corner.x - std::round(CREATE_GAP * tokens.scale));
        (void) draw_sentence(
          mNewProblem,
          kit::colour_token::ERR,
          {math::vec2(area.min.x, first), math::vec2(right, first)}
        );
    }
}
