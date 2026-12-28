#pragma once

#include "document.h"
#include "json_reader.h"
#include "program.h"

#include "conjure/core/types.h"

#include <array>
#include <format>
#include <functional>
#include <initializer_list>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

// The forms of schema 1 that documents may hold before the runtime runs them (docs/design/19_ui_system.md 18.8):
// popups, hover, text fields, drags, drag and drop, repeats with their virtual and tree options, column sets and world
// anchors, with their events and actions (stored_forms.cpp); and reactions, timers, states, prompts, focus, navigation,
// profiles, nested widgets, switchers and the actions of all these (stored_behaviour.cpp). Each is read strictly and
// reported with its own code when it is wrong; one that is right goes to parsed_document::later, so the document is
// refused with UI_NOT_YET_SUPPORTED until its wave.

namespace conjure::ui::detail {

    /// <summary>
    /// The members stored_form_reader reads on the root, and on a node of any type.
    /// </summary>
    inline constexpr std::array<std::string_view, 20> STORED_ROOT_MEMBERS = {
      "world", "members", "navigation", "overlayLayer", "blocksInput", "closeOnBack", "exit", "defaultFocus", "prompts",
      "back", "script", "spawns", "reactions", "visualStates", "timers", "profiles", "profileTransition", "focusable",
      "onReplaced", "clock"
    };
    inline constexpr std::array<std::string_view, 18> STORED_NODE_MEMBERS = {
      "popup", "open", "hover", "drag", "raise", "dragSource", "dropTarget", "worldAnchor", "occlusion", "cells",
      "states", "nav", "a11y", "hitTest", "showForInput", "prompts", "holdRepeat", "richText"
    };

    /// <summary>
    /// The members it reads on a label, a button, a container and a nested widget (a node with "use"). A panel and a
    /// container take "focusScope" as well.
    /// </summary>
    inline constexpr std::array<std::string_view, 2> STORED_LABEL_MEMBERS = {"testValues", "marquee"};
    inline constexpr std::array<std::string_view, 1> STORED_BUTTON_MEMBERS = {"focusable"};
    inline constexpr std::array<std::string_view, 2> STORED_CONTAINER_MEMBERS = {"toggleGroup", "wrap"};
    inline constexpr std::array<std::string_view, 3> STORED_USE_MEMBERS = {"use", "set", "bind"};

    /// <summary>
    /// The actions that no form is written down for yet.
    /// </summary>
    inline constexpr std::array<std::string_view, 5> ACTIONS_LATER = {
      "animate", "play_sound", "override", "restore", "unbind"
    };

    /// <summary>
    /// What a member of a form holds, for a form read by its table. read_field checks each. A NAME may become a C#
    /// name and an IDENTIFIER does not. A *_VALUE is a value form (10.2), VALUES an object of numbers, texts and
    /// flags, LITERALS one of values of any kind, LABEL a LOCALISED_TEXT or a member's name, OTHER is the caller's.
    /// </summary>
    enum class form_type : u8 {
        OTHER,
        FLAG,
        WHOLE,
        NUMBER,
        CHOICE,
        STRING,
        NAME,
        IDENTIFIER,
        ASSET,
        ID,
        NODE,
        NODE_OR_NULL,
        FOCUS_NODE,
        EVENT,
        ACTION_NAME,
        BOOL_VALUE,
        INT_VALUE,
        FLOAT_VALUE,
        VALUES,
        LITERALS,
        LABEL,
        ACTIONS,
        LIST,
        OBJECT
    };

    /// <summary>
    /// One member of a form. 'low' and 'high' bound a literal number, 'code' reports one outside them; 'choices' are a
    /// CHOICE's names.
    /// </summary>
    struct form_field {
        std::string_view name = {};
        form_type type = form_type::OTHER;
        bool needed = false;
        std::span<const std::string_view> choices = {};
        f64 low = std::numeric_limits<f64>::lowest();
        f64 high = std::numeric_limits<f64>::max();
        std::string_view code = "UI_SCHEMA";
    };

    /// <summary>
    /// The id and the name of a member below EXPOSED; 0 and "" after a problem with it was reported.
    /// </summary>
    struct declared_member {
        u32 id = 0;
        std::string name = {};
    };

    /// <summary>
    /// Reads "id" and "name" among a member's own by the rules of the contract's members.
    /// </summary>
    using member_declarer = std::function<
      declared_member(std::span<const json_member> members, const std::string &pointer, u32 line)
    >;

    /// <summary>
    /// Reads `aspect` or `maxAspect` among 'members', which are the root's ('pointer' "") or a profile's, into the
    /// lowest and the highest ratio of width to height; 0 stays where there is no bound.
    /// </summary>
    void read_aspect_frame(
      json_reader &reader,
      std::span<const json_member> members,
      const std::string &pointer,
      f32 &low,
      f32 &high
    );

    /// <summary>
    /// The members a `text_input` node adds.
    /// </summary>
    inline constexpr std::array<std::string_view, 14> TEXT_INPUT_MEMBERS = {
      "text", "placeholder", "multiline", "maxLength", "filter", "mask", "readOnly", "selectOnFocus", "beginEdit",
      "commit", "numeric", "value", "font", "size"
    };

    /// <summary>
    /// Reads the stored forms of one document. The document reader calls begin(), declare_members() after the contract,
    /// then read_node() for every node once it is in the program and before its children, read_root() and resolve()
    /// after the last node, and then reads the events and actions of the routes and calls resolve() for them.
    /// </summary>
    class stored_form_reader {
        private:
            // A function's body, which is read once every node is.
            struct function_body {
                json_member member = {};
                std::string pointer = {};
                bool overriding = false;        // written in a document that extends the function's own
            };

            json_reader &mReader;
            parsed_document &mOut;
            std::string mKind = "SCREEN";
            std::unordered_set<std::string_view> mSpawns = {};      // the paths "spawns" lists
            bool mScripted = false;                                 // the document has a "script"
            std::unordered_set<u32> mReactive = {};                 // the ids of the properties and events
            bool mOverriding = false;                               // reading the body of an override
            std::vector<function_body> mBodies = {};
            usize mActions = 0;
            std::vector<node_facts> &mFacts;                        // the document's
            std::vector<std::function<void()>> mReferences = {};    // the checks that need every node

        public:
            stored_form_reader(json_reader &reader, parsed_document &out);

            stored_form_reader(const stored_form_reader &) = delete;
            stored_form_reader &operator=(const stored_form_reader &) = delete;

        public:
            /// <summary>
            /// The document ('root') and its kind.
            /// </summary>
            void begin(yyjson_val *root, std::string_view kind);

            /// <summary>
            /// Reads the root's `members`, those below EXPOSED: 'declare' reads the id and the name of each.
            /// </summary>
            void declare_members(const json_member &member, const member_declarer &declare);

            /// <summary>
            /// Reads the root's `world`.
            /// </summary>
            void read_world(const json_member &member);

            /// <summary>
            /// Reads the root's other forms, once every node is in the program.
            /// </summary>
            void read_root(std::span<const json_member> members);

            /// <summary>
            /// Reads the forms among the members of program node 'index'. 'templateOf' is the repeat whose inline
            /// template the node is in, or PROGRAM_NONE.
            /// </summary>
            void read_node(
              std::span<const json_member> members,
              const std::string &pointer,
              u32 line,
              u16 index,
              u16 templateOf,
              bool textInput
            );

            /// <summary>
            /// Runs the checks of the forms that name other nodes.
            /// </summary>
            void resolve();

            /// <summary>
            /// True for the event of a stored form: reported when the node does not raise it, set aside otherwise.
            /// </summary>
            [[nodiscard]] bool read_event(std::string_view event, u16 node, const std::string &pointer, u32 line);

            /// <summary>
            /// Compiles a supported action or sets a stored one aside. Returns false for unknown actions.
            /// </summary>
            [[nodiscard]] bool read_action(
              std::string_view name,
              yyjson_val *action,
              const std::string &pointer,
              u32 line,
              program_route &route
            );

            void report_unread_action(std::string_view name, const std::string &pointer, u32 line);

            /// <summary>
            /// Reads what a route on an input action may say beside it: the node that has to hold the focus, and the
            /// prompt that shows for it.
            /// </summary>
            void read_trigger(std::span<const json_member> members, const std::string &pointer);

            /// <summary>
            /// True for a node of a repeat's inline template, which is drawn once for each row.
            /// </summary>
            [[nodiscard]] bool is_row_node(u16 node) const noexcept;

            /// <summary>
            /// True for a text field or a nested widget, whose type the program does not hold yet.
            /// </summary>
            [[nodiscard]] bool is_untyped(u16 node) const noexcept;

            /// <summary>
            /// True for an event of the contract or of the root's `members`.
            /// </summary>
            [[nodiscard]] bool is_event(std::string_view name) const;

            /// <summary>
            /// True after reporting a toggle that belongs to the toggle group of node 'parent' and holds another group.
            /// </summary>
            [[nodiscard]] bool read_group_member(
              yyjson_val *toggle,
              const std::string &pointer,
              u32 line,
              u16 parent
            );

            /// <summary>
            /// Reads what a `switcher` or a `scale_box` has beside its children.
            /// </summary>
            void read_chooser(
              std::string_view type,
              std::span<const json_member> members,
              const std::string &pointer,
              u32 line
            );

            /// <summary>
            /// The input action a route or a drag source names ("CONTEXT"); false after reporting what is no name. The
            /// project's action map says which there are, and a game adds its own.
            /// </summary>
            [[nodiscard]] bool read_action_name(const json_member &member, const std::string &pointer);

            /// <summary>
            /// Sets a form aside that is right and that the runtime does not run yet.
            /// </summary>
            void refuse(std::string pointer, u32 line, std::string_view what);

        private:
            std::vector<json_member> read_fields(
              yyjson_val *value,
              const std::string &pointer,
              u32 line,
              std::string_view where,
              std::span<const form_field> fields,
              bool action = false
            );
            void read_field(const json_member &member, const std::string &pointer, const form_field &field);

            // Calls read(item, pointer, line) for each item of an array.
            template <typename Read>
            void read_items(
              const json_member &member,
              const std::string &pointer,
              Read read,
              usize most = std::numeric_limits<usize>::max()
            );
            void read_node_reference(
              const json_member &member,
              const std::string &pointer,
              std::string_view code,
              bool focus
            );
            void read_label(const json_member &member, const std::string &pointer, bool named);
            void read_unique_id(yyjson_val *id, const std::string &pointer, u32 line, std::unordered_set<u32> &ids);
            void read_bodies();

            // Adds a member below EXPOSED at the level it says, after reporting a level it cannot have (7.7). 'sound'
            // is false after another problem with it, which is told first.
            void add_own_member(
              own_member member,
              std::span<const json_member> members,
              const std::string &pointer,
              u32 line,
              bool sound
            );

            // True after reporting that the document 'name' is written in may not name the member (deny_access).
            [[nodiscard]] bool denied(std::string_view name, std::string pointer, u32 line);
            void read_reaction(yyjson_val *item, const std::string &pointer, u32 line);
            void read_reaction_event(
              std::span<const json_member> members,
              const std::string &pointer,
              u32 line
            );
            void check_prompt_label(
              const json_member *action,
              std::span<const json_member> prompt,
              const std::string &pointer,
              u32 line
            );
            void read_prompts(const json_member &member, const std::string &pointer);
            void read_profiles(const json_member &member);
            void read_action_list(const json_member &member, const std::string &pointer);
            [[nodiscard]] bool check_action(
              std::string_view name,
              yyjson_val *action,
              const std::string &pointer,
              u32 line
            );
            [[nodiscard]] bool read_behaviour_action(
              std::string_view name,
              yyjson_val *action,
              const std::string &pointer,
              u32 line
            );
            void read_set(std::span<const json_member> members, const std::string &pointer, u32 line);
            void read_spawn(std::span<const json_member> members, const std::string &pointer, u32 line);
            void read_exposed(const json_member &member, const std::string &pointer, bool widget);
            void check_spawned(const json_member &member, const std::string &pointer);
            void read_bind_map(const json_member &member, const std::string &pointer);
            void read_node_behaviour(
              std::span<const json_member> members,
              const std::string &pointer,
              u32 line,
              u16 index
            );
            void read_states(const json_member &member, const std::string &pointer, program_node &node);
            void read_show_for_input(const json_member &member, const std::string &pointer, bool box);

            void warn(std::string_view code, std::string pointer, u32 line, std::string message);
            void need(
              std::span<const json_member> members,
              std::initializer_list<std::string_view> names,
              const std::string &pointer,
              u32 line,
              std::string_view where
            );
            [[nodiscard]] std::vector<json_member> object_members(
              const json_member &member,
              const std::string &pointer,
              std::span<const std::string_view> known,
              std::string_view where,
              bool &valid
            );
            [[nodiscard]] std::optional<f64> read_form(
              yyjson_val *value,
              const std::string &pointer,
              u32 line,
              program_kind kind
            );
            [[nodiscard]] std::optional<f64> read_form(
              std::span<const json_member> members,
              std::string_view name,
              const std::string &pointer,
              program_kind kind
            );
            void read_values(const json_member &member, const std::string &pointer, bool literals);

            // Reports each key an object holds twice, which a reader by name would lose.
            void check_keys(yyjson_val *object, const std::string &pointer, u32 line);
            void read_flag(std::span<const json_member> members, std::string_view name, const std::string &pointer);
            [[nodiscard]] std::optional<u8> read_name_of(
              std::span<const json_member> members,
              std::string_view name,
              const std::string &pointer,
              std::span<const std::string_view> names
            );
            void read_numbers(const json_member &member, const std::string &pointer, usize count);
            [[nodiscard]] std::optional<f32> read_length(
              std::span<const json_member> members,
              std::string_view name,
              const std::string &pointer
            );
            [[nodiscard]] std::optional<u32> read_node_id(yyjson_val *value, const std::string &pointer, u32 line);
            [[nodiscard]] bool is_inside(u16 node, u16 ancestor) const noexcept;
            [[nodiscard]] const program_record *find_record(u16 index) const noexcept;

            // Whether a node raises an element event; nothing for an event of no stored form.
            [[nodiscard]] std::optional<bool> raises(u16 node, std::string_view event) const noexcept;

            void read_popup(const json_member &member, const std::string &pointer, u16 index);
            void read_popup_anchor(const json_member &member, const std::string &pointer, u16 popup, bool hoverOpens);
            void read_popup_row(
              yyjson_val *value,
              const std::string &pointer,
              u32 line,
              u16 popup,
              bool anchor,
              bool hoverOpens
            );
            void read_hover(const json_member &member, const std::string &pointer);
            void read_text_input(std::span<const json_member> members, const std::string &pointer, u32 line);
            void read_numeric(const json_member &member, const std::string &pointer, std::optional<u8> filter);
            void read_drag(const json_member &member, const std::string &pointer, u16 index);
            void read_value_drag(
              std::span<const json_member> members,
              const std::string &pointer,
              u32 line,
              u16 index
            );
            void read_move_drag(
              std::span<const json_member> members,
              const std::string &pointer,
              u32 line,
              u16 index
            );
            void read_drag_source(const json_member &member, const std::string &pointer);
            void read_drag_preview(const json_member &member, const std::string &pointer);
            void read_drop_target(const json_member &member, const std::string &pointer);
            void read_repeat(const json_member &member, const std::string &pointer, u16 index, bool children);
            void read_virtual(const json_member &member, const std::string &pointer, u16 index, bool children);
            void read_tree(
              const json_member &member,
              const std::string &pointer,
              u16 index,
              const program_record *record,
              std::string_view key
            );
            void read_columns(const json_member &member, const std::string &pointer);
            void read_column(yyjson_val *value, const std::string &pointer, u32 line);
            void read_columns_source(
              std::span<const json_member> members,
              const std::string &pointer,
              u32 line
            );
            void read_world_anchor(const json_member &member, const std::string &pointer);
    };

    template <typename Read>
    void stored_form_reader::read_items(
      const json_member &member,
      const std::string &pointer,
      Read read,
      usize most
    ) {
        const u32 line = mReader.line_of(member.key, 1);
        const usize count = yyjson_arr_size(member.value);
        if (!yyjson_is_arr(member.value) || count > most) {
            const std::string problem = yyjson_is_arr(member.value)
              ? std::format("\"{}\" holds at most {} entries", member.name, most)
              : std::format("\"{}\" must be an array", member.name);
            mReader.fail("UI_SCHEMA", pointer, line, problem);
            return;
        }
        usize index = 0;
        yyjson_arr_iter iterator = yyjson_arr_iter_with(member.value);
        while (yyjson_val *item = yyjson_arr_iter_next(&iterator)) {
            read(item, std::format("{}/{}", pointer, index++), line);
        }
    }
}
