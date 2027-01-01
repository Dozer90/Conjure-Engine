#pragma once

#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/popups.h"

#include "conjure/core/api.h"
#include "conjure/core/types.h"

#include <concepts>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace conjure::editor::ui {
    /*-----------------------------------------------------------------------*/
    // Icons

    /// <summary>
    /// An icon of the kit's registry and its colour: beside a prompt's title, or in front of a name.
    /// </summary>
    struct prompt_icon {
        std::string_view name = {};             // a name that outlives the prompt; empty: none
        kit::colour_token colour = kit::colour_token::MUTED;
    };

    namespace icons {
        inline constexpr prompt_icon NONE = {};
        inline constexpr prompt_icon IMPORTANT = {"asset.problem", kit::colour_token::WARNING};
        inline constexpr prompt_icon FAILED = {"asset.problem", kit::colour_token::ERR};
        inline constexpr prompt_icon FOLDER = {"asset.folder"};
        inline constexpr prompt_icon SCRIPT = {"tile.script"};
        inline constexpr prompt_icon SCENE = {"tile.scene"};

        /// <summary>
        /// The icon the Assets panel shows for a file with this name, told by its ending. A name without one is a
        /// folder.
        /// </summary>
        [[nodiscard]] CONJURE_API prompt_icon of_asset(std::string_view path) noexcept;
    }

    /*-----------------------------------------------------------------------*/
    // Text

    /// <summary>
    /// One line of text for a prompt, put together from pieces: plain words, words that stand out, and references to
    /// assets, each an icon and the file's name. Any text converts to one.
    /// </summary>
    class CONJURE_API string_builder final {
        public:
            struct piece {
                std::string text = {};
                std::string path = {};          // a reference's place from the assets folder on, "assets/a/b.png"
                prompt_icon icon = {};
                kit::colour_token colour = kit::colour_token::BODY_TEXT;
                bool strong = false;
                bool reference = false;
            };

        private:
            std::vector<piece> mPieces = {};

        public:
            string_builder();
            template <std::convertible_to<std::string_view> Text>
            string_builder(const Text &text) : string_builder() {
                append(text);
            }

        public:
            string_builder &append(std::string_view text);

            /// <summary>
            /// Words that stand out from the rest of the line.
            /// </summary>
            string_builder &append_strong(std::string_view text);

            /// <summary>
            /// A quiet note, such as the line numbers after a script's name.
            /// </summary>
            string_builder &append_note(std::string_view text);
            string_builder &append_warning(std::string_view text);
            string_builder &append_problem(std::string_view text);

            /// <summary>
            /// A file or folder of the project's assets, by its path ("assets://a/b.png", "a/b.png"): its icon and its
            /// name. The name is never split between lines. Resting the pointer on it shows the path, a click shows the
            /// file in the Assets panel. A path outside the assets is plain text instead (append_strong).
            /// </summary>
            string_builder &append_asset_ref(std::string_view path);
            string_builder &append_asset_ref(std::string_view path, prompt_icon icon);

            /// <summary>
            /// The same for a file that can lie outside the assets, by its path from the project's folder
            /// ("scripts/Swing.cs", "assets/a/b.png") or its asset path. The Assets panel doesn't show one outside, so
            /// that one has its tooltip and no link.
            /// </summary>
            string_builder &append_file_ref(std::string_view path);

            /// <summary>
            /// The name of something that is no file of the project: an entity, a theme, a file still to import.
            /// </summary>
            string_builder &append_name(std::string_view name, prompt_icon icon);

            [[nodiscard]] const std::vector<piece> &pieces() const noexcept {
                return mPieces;
            }

            [[nodiscard]] bool empty() const noexcept {
                return mPieces.empty();
            }

            /// <summary>
            /// The line as plain text.
            /// </summary>
            [[nodiscard]] std::string text() const;
    };

    /*-----------------------------------------------------------------------*/
    // The prompt

    /// <summary>
    /// How a prompt's button looks and what the keyboard may do with it. Enter presses the PRIMARY one. A DESTRUCTIVE
    /// one is red and only a click presses it. Escape presses the last PLAIN one, or without one the PRIMARY one.
    /// </summary>
    enum class button_look : u8 {
        PLAIN = 0,
        PRIMARY,
        DESTRUCTIVE
    };

    /// <summary>
    /// What a button does. It returns whether the prompt closes.
    /// </summary>
    using prompt_action = std::function<bool()>;

    /// <summary>
    /// One choice of a prompt's dropdown.
    /// </summary>
    struct prompt_option {
        std::string text = {};
        prompt_icon icon = {};
        bool enabled = true;
        bool destructive = false;               // red once it is chosen
        std::string detail = {};                // e.g. why a choice is unavailable
    };

    /// <summary>
    /// How a content box places what is added to it: in this many columns, filled from left to right (a subtitle takes
    /// a whole row), with its text at the left, in the middle or at the right of a column. A box with more than
    /// 'visibleRows' lines scrolls.
    /// </summary>
    struct content_box {
        usize columns = 1;
        kit::text_align align = kit::text_align::LEFT;
        usize visibleRows = 8;
    };

    enum class step_state : u8 {
        WAITING = 0,
        RUNNING,
        DONE,
        FAILED
    };

    /// <summary>An optional button below a log entry that has a remedy.</summary>
    struct prompt_log_action {
        std::string label = {};
        std::function<void()> pressed = {};
    };

    /// <summary>
    /// One step of something that takes a while (prompt::add_step).
    /// </summary>
    struct prompt_step {
        std::string name = {};
        step_state state = step_state::WAITING;
        // What the step has said so far, which the caller keeps until the prompt is drawn. An entry stays on one line,
        // however long it is. What follows a line break in it is broken between words to fit, and keeps the spaces it
        // starts with. All of an entry that begins with a line break is.
        std::span<const string_builder> log = {};
        // A number for each entry of a log that loses its old ones, counted from the first it ever had. With them the
        // lines a person reads stay where they are. The caller keeps these too.
        std::span<const usize> numbers = {};
        f32 logHeight = 0.0f;                   // of the log's box, in pixels (prompt::log_height); 0: the usual one
        bool open = false;                      // the log shows
        usize done = 0;                         // of 'total': how far round the ring of a running step goes
        usize total = 0;                        // 0 when nobody knows how much there is
        std::vector<prompt_log_action> actions = {};    // empty, or indexed like log
    };

    /// <summary>
    /// One plain prompt for every question and message of the editor: a title with an optional icon, lines of text,
    /// boxes of content, fields and buttons, in the order they are added.
    ///
    /// Give it to editor_workspace::show() to ask once. A caller whose question changes while it is up (a list that
    /// grows, a button that waits for a choice) makes it again every frame and draws it itself: kit::open_popup(key),
    /// then draw(key) in every frame. Then its callbacks change the caller's own values. A list that can get long
    /// belongs in a prompt of its own that the caller keeps (add_content).
    /// </summary>
    class CONJURE_API prompt final {
        public:
            static constexpr usize MAX_ASSET_LINES = 500;

        private:
            enum class line_kind : u8 {
                WORDS = 0,
                SUBTITLE,
                DROPDOWN,
                CHECKBOX,
                TEXT_FIELD,
                CELL,
                PROGRESS,
                STEP,
                WIDGETS,
                BOX,
                CONTENT
            };

            /// <summary>
            /// Where the lines of a box are, from the top of its content. It stays with the box, so a prompt that is
            /// kept measures its texts once.
            /// </summary>
            struct placement {
                std::vector<kit::rect> lines = {};
                std::vector<f32> labels = {};   // the room for the labels of each column
                f32 height = 0.0f;
                f32 width = 0.0f;               // it was made for these
                f32 scale = 0.0f;
                u64 fonts = 0;
                const kit::text_metrics *metrics = nullptr;
            };

            struct line {
                line_kind kind = line_kind::WORDS;
                bool labelled = false;
                bool checked = false;
                string_builder label = {};
                string_builder text = {};
                std::string value = {};         // a field's text, or what an empty dropdown or field shows
                std::string hint = {};
                std::vector<prompt_option> options = {};
                std::optional<usize> selected = {};
                std::function<void(usize)> chosen = {};
                std::function<void(bool)> toggled = {};
                std::function<void(std::string_view)> edited = {};
                std::function<void(const kit::rect &)> cell = {};
                std::function<void()> widgets = {};
                usize done = 0;
                usize total = 0;
                content_box box = {};
                usize count = 0;                // the lines after a box that belong to it
                placement placed = {};          // a box's
                std::shared_ptr<prompt> content = {};
                step_state state = step_state::WAITING;
                usize number = 0;               // a step's
                std::span<const string_builder> log = {};
                std::span<const usize> numbers = {};
                std::vector<prompt_log_action> actions = {};
                f32 logHeight = 0.0f;
            };

            struct button {
                std::string label = {};
                button_look look = button_look::PLAIN;
                bool enabled = true;
                prompt_action action = {};
            };

            struct drawing;

            std::string mTitle = {};
            prompt_icon mIcon = {};
            f32 mWidth = kit::DIALOG_MIN_WIDTH;
            bool mEnterPresses = true;
            std::vector<line> mLines = {};
            std::vector<button> mButtons = {};
            std::optional<usize> mBox = {};     // the box that is open

        public:
            prompt();
            explicit prompt(std::string_view title, prompt_icon icon = icons::NONE);

        public:
            /// <summary>
            /// A short name for what the prompt is about: "Delete Files", "File Recovery".
            /// </summary>
            void set_title(std::string_view title);

            void set_title_icon(prompt_icon icon);

            /// <summary>
            /// The prompt's width at 100 %. It never gets narrower than its buttons.
            /// </summary>
            void set_width(f32 width) noexcept;

            /// <summary>
            /// False: Enter presses only the button that leaves everything as it is, for a step a person has to take on
            /// purpose.
            /// </summary>
            void set_enter_presses(bool presses) noexcept;

            /// <summary>
            /// A line of text, wrapped between words. Lines that start with a reference stand close together, as a
            /// list.
            /// </summary>
            void add_text_line(string_builder text);

            /// <summary>
            /// What went wrong, in the error colour. Nothing for an empty text.
            /// </summary>
            void add_problem(std::string_view text);

            /// <summary>
            /// A small heading above the lines that follow.
            /// </summary>
            void add_subtitle(std::string_view text);

            /// <summary>
            /// A label and its text: "Last Saved", "02:00 pm on December 28th 2026". The texts of neighbours line up.
            /// </summary>
            void add_label_line(std::string_view label, string_builder text);

            /// <summary>
            /// One line for each path, as string_builder::append_file_ref() shows it. After 'most' a last line says how
            /// many more there are. A list the person decides on takes them all, in a prompt that is kept
            /// (add_content).
            /// </summary>
            void add_asset_lines(const std::vector<std::string> &paths, usize most = MAX_ASSET_LINES);

            /// <summary>
            /// The same for files that are not in the project, such as those of an import: names without a link.
            /// </summary>
            void add_name_lines(const std::vector<std::string> &names, usize most = MAX_ASSET_LINES);

            /// <summary>
            /// A dropdown after its label. 'placeholder' shows until something is chosen. A label that is a reference
            /// keeps the room and the dropdown goes to the right.
            /// </summary>
            void add_dropdown(
              string_builder label,
              std::vector<prompt_option> options,
              std::optional<usize> selected,
              std::function<void(usize)> chosen,
              std::string_view placeholder = "Choose..."
            );

            /// <summary>
            /// A checkbox. 'help' shows when the pointer rests on it.
            /// </summary>
            void add_checkbox(
              std::string_view label,
              bool checked,
              std::function<void(bool)> toggled,
              std::string_view help = {}
            );

            void add_text_field(
              std::string_view label,
              std::string_view value,
              std::function<void(std::string_view)> edited,
              std::string_view placeholder = {}
            );

            /// <summary>
            /// A label and a cell the caller draws with the widget kit, such as an asset picker.
            /// </summary>
            void add_cell(string_builder label, std::function<void(const kit::rect &)> draw);

            /// <summary>
            /// A progress bar with "3 of 8" below it, or a moving one while the total is not known (0).
            /// </summary>
            void add_progress(usize done = 0, usize total = 0);

            /// <summary>
            /// The next of a list of steps: its number, which has a ring while the step runs and becomes a check or an
            /// X, its name, and at the right what shows or hides its log in a box below it. 'toggled' is told whether
            /// the log opens. Without it an open log can't be closed.
            /// </summary>
            void add_step(prompt_step step, std::function<void(bool)> toggled);

            /// <summary>
            /// How tall the box of a log is, in pixels, when this many steps have to fit into 'room': the usual height,
            /// or what is left of it, but three lines of text at least.
            /// </summary>
            [[nodiscard]] static f32 log_height(usize steps, f32 room);

            /// <summary>
            /// How tall this many steps are, in pixels, while the log of one of them is open in a box of this height.
            /// </summary>
            [[nodiscard]] static f32 steps_height(usize steps, f32 logHeight);

            /// <summary>
            /// Widgets the caller draws at the layout cursor. Not inside a content box. When they are the rows of a
            /// 'form', the checkboxes and label lines of the prompt start where its fields do.
            /// </summary>
            void add_widgets(std::function<void()> draw, bool form = false);

            /// <summary>
            /// Everything added until end_content_box() goes into one darker box. Boxes do not nest.
            /// </summary>
            void begin_content_box(content_box box = {});
            void end_content_box();

            /// <summary>
            /// The lines of another prompt, without its title and buttons. A caller that makes its question again in
            /// every frame keeps this one while a long list in it stays the same: the list is put together and measured
            /// once, and only its lines in view are drawn. Not inside a content box.
            /// </summary>
            void add_content(std::shared_ptr<prompt> content);

            /// <summary>
            /// A button. They stand at the right in the order they are added. An action that returns nothing closes the
            /// prompt, one that returns false keeps it open. A prompt takes four buttons at most: a fourth one needs a
            /// PRIMARY one and a DESTRUCTIVE one beside it. The last PLAIN one is the way out, which Escape presses.
            /// </summary>
            template <std::invocable Action>
            void add_button(std::string_view label, button_look look, Action &&action, bool enabled = true) {
                if constexpr (std::is_void_v<std::invoke_result_t<Action>>) {
                    append_button(label, look, enabled, [run = std::forward<Action>(action)]() mutable {
                        run();
                        return true;
                    });
                } else {
                    append_button(label, look, enabled, prompt_action(std::forward<Action>(action)));
                }
            }

            /// <summary>
            /// A button that only closes the prompt.
            /// </summary>
            void add_button(std::string_view label, button_look look = button_look::PLAIN);

            /// <summary>
            /// Turns the button with this label on or off. A field may call it while it is drawn: the buttons come
            /// after it in the same frame.
            /// </summary>
            void set_button_enabled(std::string_view label, bool enabled) noexcept;

            [[nodiscard]] const std::string &title() const noexcept {
                return mTitle;
            }

            /// <summary>
            /// Draws the prompt while the popup of this key is open, and closes the popup after a button that says so.
            /// </summary>
            void draw(std::string_view key);

            /// <summary>
            /// Draws the lines alone in the caller's window, without the title and the buttons.
            /// </summary>
            void draw_lines();

            /// <summary>
            /// Draws the prompt into a dialog the caller has open. True: a button was pressed that closes it, which
            /// is the caller's to do.
            /// </summary>
            [[nodiscard]] bool draw(kit::modal_dialog &dialog);

            /// <summary>
            /// Closes the popup of this key: what it asked about is gone.
            /// </summary>
            static void close(std::string_view key);

        private:
            void append_button(std::string_view label, button_look look, bool enabled, prompt_action action);
            line &append_line(line_kind kind);
            template <typename Append>
            void append_names(const std::vector<std::string> &names, usize most, Append &&append);
    };

    /*-----------------------------------------------------------------------*/
    // Ready-made prompts

    /// <summary>
    /// What a ready-made prompt is about, for its words.
    /// </summary>
    enum class prompt_subject : u8 {
        FILE = 0,
        FOLDER,
        ASSET,
        SCENE,
        SCRIPT,
        ENTITY,
        THEME,
        LAYOUT
    };

    /// <summary>
    /// The prompts the editor asks again and again. Each returns a finished prompt: show it as it is, or add lines
    /// first.
    /// </summary>
    namespace prompts {
        struct deletion {
            prompt_subject subject = prompt_subject::FILE;
            std::vector<std::string> names = {};
            bool permanent = false;             // Undo can't bring them back
            prompt_action confirm = {};
        };

        struct moving {
            prompt_subject subject = prompt_subject::FILE;
            std::vector<std::string> names = {};
            std::string folder = {};
            prompt_action confirm = {};
        };

        struct recovered_file {
            std::string path = {};              // a scene that was never saved has only its name here
            std::string time = {};
            std::string size = {};              // and the difference from the saved file; empty: not shown
        };

        struct recovery {
            std::vector<recovered_file> files = {};
            prompt_action keep = {};
            prompt_action discard = {};
            prompt_action saveAs = {};
            prompt_action later = {};
            std::string problem = {};           // why the last answer could not be carried out
            bool allowSaveAs = true;
        };

        struct broken_reference {
            std::string missing = {};
            std::shared_ptr<prompt> users = {};     // a line for each file that uses it, kept by the caller
            prompt_action replace = {};         // empty: no such button
            prompt_action remove = {};          // empty: no such button
            bool anyway = false;                // 'remove' leaves dead links behind, and says so
        };

        [[nodiscard]] CONJURE_API prompt delete_prompt(deletion request);
        [[nodiscard]] CONJURE_API prompt move_prompt(moving request);
        [[nodiscard]] CONJURE_API prompt recovery_prompt(recovery request);
        [[nodiscard]] CONJURE_API prompt broken_reference_prompt(broken_reference request);

        /// <summary>
        /// A message with one button that closes it.
        /// </summary>
        [[nodiscard]] CONJURE_API prompt message_prompt(
          std::string_view title,
          string_builder text,
          prompt_icon icon = icons::NONE
        );
    }
}
