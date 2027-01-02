#pragma once

#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/kit/widget.h"

#include "conjure/core/api.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/math.h"
#include "conjure/core/reflect/field_info.h"
#include "conjure/core/types.h"

#include <array>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Property drawers (docs/design/04_editor.md 4.2, drawn with the widget kit: 04b_editor_widget_kit.md 3.16.3, 3.16.5):
// one kit field per reflection field kind. The inspector reads a component as JSON, hands each field's value to the
// drawer for its kind inside the property row the registry opens for it (kit::property_row: the status column, the
// label, the values) and, when the value changed, writes it back through component.set. Modules may replace the drawer
// of a kind for their own tooling; a drawer draws the value's fields with the kit alone, in the row's values slot (the
// kit's layout host while the row lives) or on the row's value lines (property_row::line).
//
// The built-in drawers: a bool is a checkbox, an integer or a float a number field (dragged, or typed with Enter or a
// click), a string a text field, a guid a field of its guid, an asset reference an asset slot showing the asset's file
// name at rest and its guid while edited (given the caller's assetName; its guid without one), an entity reference a
// reference field showing the entity's name, a vector a vector field with axis tags (a colour, by its name: a swatch; a
// UV rect, stored as its two corners: its corner and size, tagged X Y W H), a rotation an angle field of its Euler
// angles in degrees, a matrix four rows of four numbers, a transform its position, rotation and scale on three lines,
// an enumeration an enum field opening on its value (a flags enumeration a checkbox per flag, one a line), anything
// else its value in short, read only. A nested struct, a list and a JSON object are kit::property_groups, keyed by
// their JSON pointers, so a reveal (from the Persist panel's rows) opens the groups on its way to a row.
//
// A float arrives in the reflection JSON encoding (docs/design/10_core.md C15): a number, the string "inf" or "-inf"
// for an infinity, null for NaN. The built-in drawers show those as inf, -inf and nan, write them back unchanged when
// a neighbouring field or component is edited and never add one (a typed "inf" or "nan" is not written); a replacement
// drawer for a float kind receives the same values.
//
// A float field whose attributes carry a unit (core::reflect::field_unit) is shown as an angle by the built-in drawers:
// a RADIANS field in degrees, its min, max and step converted from the radians they are authored in, a DEGREES field as
// stored; both with the degree sign after the value (kit::ANGLE_UNIT). The value is written back in the stored unit,
// and only when the user changed it.
//
// The path-aware draws (draw_object, draw_json) key each row by its JSON pointer in the component ("/position",
// "/scripts/0/fields/speed") and ask their caller for the row's marks with the field's property path and pointer
// (property_marks): the inspector's pins and change dots during play (D16, 3.13), which replace the field hooks of the
// stock drawers, and the persisted mark on a pinned value. A row's pin is pressed by its status pin or by an Alt + left
// click on the row (04b 3.16.5); an Alt + left click on one component of a plain vector (a VEC2, VEC3 or VEC4 drawn by
// the built-in drawer with axis or channel tags: not a UV rect, nor a colour drawn as a swatch, while a colour with an
// infinite or NaN channel, drawn as numbers, counts; a list of two to four numbers of draw_json) reports that component
// (property_field::component), so the caller pins it alone ("transform.position.y"). A vector whose
// components are kept one by one shows the persisted mark on each such component alone
// (property_field_marks::persistedComponents).
//
// A row or group with a name in its component also has a menu for its value (property_values): Reset to default, Copy
// value and Paste value (Shift + right click and Shift + click on the row do the last two), and the forms its type has
// besides the one shown: a rotation as its angles or as its quaternion, X Y Z W. A paste is an edit like a typed one,
// of JSON the field takes; one that does not fit changes nothing. The label of a row or group whose value Reset to
// default would change takes the text colour (kit::row_marks::differs).
//
// A module's drawer (kit_drawer_desc, 04b 3.16.9) draws the values of one reflected type: given the module consumer
// (set_module_drawers), the path-aware draw shows a struct member or a list's struct element of a type an attached
// module draws as one row whose values the module's callback draws, instead of a group of its fields. Its changes are
// written back as any row's; a read-only row's never are.

namespace conjure::engine {
    struct project_description;
}

namespace conjure::editor {
    class editor_module_consumer;
    struct module_drawer_entry;
}

namespace conjure::editor::ui {

    struct inspector_values;
    struct property_edit;
    struct row_clicks;

    /// <summary>
    /// Names the entity a reference value points at: its name for a guid that names an entity of the scene, nullopt
    /// for one that names none (the reference field then shows its INVALID mark).
    /// </summary>
    using entity_name_fn = std::function<std::optional<std::string>(std::string_view guid)>;

    /// <summary>
    /// One object in the current scene. Script fields store the handle, reflected rows the GUID.
    /// </summary>
    struct object_choice {
        u64 handle = 0;
        std::string guid = {};
        std::string name = {};
        std::string_view icon = {};
        std::string parent = {};
    };

    /// <summary>
    /// The Inspector owns the open list. Resolve the handle again on delivery so reuse of a row or
    /// an entity index cannot silently retarget a link. A closed field only asks about its own value.
    /// </summary>
    struct object_source {
        std::function<std::optional<object_choice>(u64, std::string_view)> resolve = {};
        std::function<std::vector<object_choice>()> list = {};
        std::vector<object_choice> offered = {};
        std::vector<kit::list_row> rows = {};      // views into offered, stable until the next opening
        kit::popup_list_search search = {};
        std::string reveal = {};
        u32 tree = 0;
        u64 revision = 0;
        u64 scene = 0;
        u64 play = 0;
        bool edited = false;                  // a discrete link change takes its own Undo step
    };

    /// <summary>
    /// Names the asset a reference value points at: its file name for a guid the asset database knows, nullopt for one
    /// it does not (the asset slot then shows the guid).
    /// </summary>
    using asset_name_fn = std::function<std::optional<std::string>(std::string_view guid)>;

    /// <summary>
    /// What kind of asset a guid names, and whether its file is there: its type's registered name
    /// ("conjure.audio.clip"; "" for a guid the asset database does not know and for a file no importer reads) and
    /// the icon of its kind, a file's for those.
    /// </summary>
    struct asset_kind {
        std::string type = "";
        std::string_view icon = {};             // of the kit's icons, constant data
        bool missing = false;                   // no asset has the guid, or its file is gone or was replaced by one
                                                // under a guid of its own
    };

    /// <summary>
    /// Finds the kind of the asset a guid names: an asset slot shows its icon, refuses a dragged asset of another
    /// type than its field's, and warns of a missing one.
    /// </summary>
    using asset_kind_fn = std::function<asset_kind(std::string_view guid)>;

    /// <summary>
    /// An asset inside another one, a mesh of a model: its guid and the name a person knows it by.
    /// </summary>
    struct asset_part {
        std::string guid = "";
        std::string name = "";
    };

    class asset_picker;

    /// <summary>
    /// What a slot needs to take one asset out of another that holds several. The caller owns it for as long as it
    /// draws: at most one slot has a list open.
    /// </summary>
    struct asset_part_source {
        // The assets of the type registered as 'type' inside the asset 'holder', in the order to list them; valid until
        // the next call.
        std::function<std::span<const asset_part>(std::string_view holder, std::string_view type)> find = {};
        asset_picker *picker = nullptr;         // the panel's picker for every asset field, including list rows
        bool showLockedPicker = false;          // reserve the same buttons without opening a picker
        std::string listed = "";                // the asset whose parts the open list shows
        math::vec2 at = math::vec2(0.0f);       // where the list opened, in screen pixels
    };

    /// <summary>
    /// Finite limits for edits to a numeric JSON field or to each number in a list. The caller supplies the
    /// bounds in the field's own units, rounded inwards for integers and to the nearest value for floats.
    /// </summary>
    struct property_number_range {
        f64 minimum = 0.0;
        f64 maximum = 0.0;
    };

    /// <summary>
    /// The lock of a scale's row: while it is on, an edit of one number scales the others alike, so they keep their
    /// proportions. A number that is 0 has none: the others stay as they are when it is edited, and it stays 0 when
    /// another one is.
    /// </summary>
    struct proportion_lock {
        bool on = false;                                    // in this frame, set by the caller
        bool pressed = false;                               // the row's button was pressed in this draw
        u64 drag = 0;                                       // the drag (kit::drag_of_frame) the rest belongs to
        bool held = false;                                  // that drag still goes on
        bool wasOn = false;                                 // at its last write
        usize edited = 0;
        std::array<f32, 3> start = {};
    };

    /// <summary>
    /// What a drawer receives: the field description (attributes drive limits, steps and units), how the row reads, the
    /// marks its fields take and where it draws. The texts must outlive the draw.
    /// </summary>
    struct property_draw_context {
        const core::reflect::field_info *field = nullptr;   // nullptr for unreflected values
        std::string label = "";                             // the row's label as people read it ("Position")
        bool readOnly = false;
        kit::field_mark_flags marks = kit::field_mark_flags::NONE;  // the row's field marks (READ_ONLY, PERSISTED)
        kit::property_row *row = nullptr;                   // the value's row; nullptr: the fields go at the layout
                                                            // position (one under the other for several lines)
        const entity_name_fn *entityName = nullptr;         // name lookup without a scene picker
        object_source *objects = nullptr;
        bool missingObject = false;                         // a lost reflected link, exposed as null by component.get
        const asset_name_fn *assetName = nullptr;           // names an asset reference at rest; nullptr: its guid
        const asset_kind_fn *assetKind = nullptr;           // the kind of an asset; nullptr: a slot takes no drop
        asset_part_source *assetParts = nullptr;            // the meshes of a model dropped on a mesh slot; nullptr:
                                                            // the slot takes no model
        std::string_view assetType = {};                    // the registered name of the type of asset an asset
                                                            // reference takes; empty: not known, any asset
        bool takeFocus = false;                             // type into the newly added item
        std::string listLabel = "";                         // the label of the list this value is an element of
        u8 persistedComponents = 0;                         // a vector's component k shows PERSISTED when bit k is
                                                            // set (kit::vector_field_props::persisted)
        std::string_view help = {};                         // the row's tooltip: what the property does; empty: the
                                                            // field's own tooltip attribute
        std::string_view name = {};                         // the property's exact name in its component, which the
                                                            // row's context menu copies; empty: no menu
        std::string_view form = {};                         // the form a person chose for the value (VALUE_FORM_*);
                                                            // empty: its type's first one
        const core::reflect::enum_info *choices = nullptr;  // script enums store a signed number, including flags
        std::optional<property_number_range> range = std::nullopt;
        property_edit *edit = nullptr;                      // optional gesture details for a group of targets
        std::string_view numberUnit = {};                   // suffix for an unscaled numeric value, e.g. km
        proportion_lock *proportions = nullptr;             // a scale's
    };

    /// <summary>
    /// The forms of a QUAT (property_draw_context::form, property_values::form): its Euler angles in degrees, and its
    /// four numbers, X Y Z W.
    /// </summary>
    inline constexpr std::string_view VALUE_FORM_ANGLES = "angles";
    inline constexpr std::string_view VALUE_FORM_QUATERNION = "quaternion";

    /// <summary>
    /// A form a kind's value can be shown and typed in: its name in the user settings, and the menu entry that chooses
    /// it.
    /// </summary>
    struct value_form {
        std::string_view id = {};
        std::string_view item = {};
    };

    /// <summary>
    /// Draws one value with the kit. Returns true when the value changed (a commit, or each frame of a drag); 'value'
    /// then holds the new JSON.
    /// </summary>
    using draw_fn = std::function<bool(const property_draw_context &context, core::json::document &value)>;

    /// <summary>
    /// How many value lines the property row of a kind holds (kit::property_row_props::lines): four for a MAT4 (a line
    /// per row of the matrix), three for a TRANSFORM (position, rotation, scale), one per flag (a non-zero
    /// enumerator) of a flags enumeration, one otherwise.
    /// </summary>
    [[nodiscard]] CONJURE_API u32 value_lines(
      core::reflect::field_kind kind,
      const core::reflect::field_info *field
    ) noexcept;

    /// <summary>
    /// A field a path-aware draw_object or draw_json draws, as its caller's marks see it. The views are valid during
    /// the call only.
    /// </summary>
    struct property_field {
        const core::reflect::field_info *field = nullptr;   // the reflected field (an element: its list's); else null
        std::string_view path = {};                         // the property path: the base, ".name", "[index]"
        std::string_view pointer = {};                      // the JSON pointer of the value in the component
        bool container = false;                             // drawn as a group: a struct, a list, a JSON object
        std::optional<u8> component = std::nullopt;         // for a pin: the vector component an Alt + left click
                                                            // landed on (0 x, 1 y, 2 z, 3 w); nullopt: the whole
    };

    /// <summary>
    /// What a field's row shows during play: its marks (the change dot, the persisted mark of its values, its pin), the
    /// pin's and the dot's tooltips, the menu entry that pins and, for a vector kept in part, the components a pin
    /// keeps (bit k: component k shows the persisted mark alone). The texts must outlive the draw.
    /// </summary>
    struct property_field_marks {
        kit::row_marks marks = {};
        std::string_view pinLabel = {};
        std::string_view pinItem = {};          // the entry that pins in the row's menu; empty: "Pin value"
        std::string_view changeLabel = {};
        u8 persistedComponents = 0;
    };

    /// <summary>
    /// The marks of the row a path-aware draw opens for a field.
    /// </summary>
    using field_marks_fn = std::function<property_field_marks(const property_field &field)>;

    /// <summary>
    /// Called in the frame a field's pin (on its row or its group) is pressed, its row's menu pins or unpins the value,
    /// or its row is Alt + clicked: the field's 'component' names the vector component that click landed on, nullopt
    /// for the whole value.
    /// </summary>
    using field_pin_fn = std::function<void(const property_field &field)>;

    /// <summary>
    /// What a path-aware draw asks its caller about each field and tells it: the row_marks of the field's row (the
    /// inspector's pins and change dots during play, 3.13; they replace the stock drawers' field hooks) and the press
    /// of its pin. Either may be empty: no marks, no pin.
    /// </summary>
    struct property_marks {
        field_marks_fn marks = {};
        field_pin_fn pinPressed = {};
        // The half-open span of original list indices moved or removed by one structural edit.
        std::function<void(const property_field &, usize, usize)> itemsShifted = {};
    };

    /// <summary>
    /// What a path-aware draw needs of its caller to reset, paste and reformat the values it draws. What is left empty
    /// is not offered.
    /// </summary>
    struct property_values {
        // The value the drawn one starts with, in its shape: a row's default is what this holds at the row's place, and
        // a row without one there has none. nullptr: no default is known.
        const core::json::document *defaults = nullptr;
        // Whether the field takes this value, as component.set would.
        std::function<bool(const property_field &field, const core::json::value &value)> fits = {};
        // Told that the field was reset, in the draw that then reports the change.
        std::function<void(const property_field &field)> reset = {};
        // Whose values these are: a form is kept for "<formScope>.<field>", whichever entity or list element shows it.
        std::string_view formScope = {};
        std::function<std::string_view(std::string_view key)> form = {};    // the form kept; empty: none
        std::function<void(std::string_view key, std::string_view form)> chooseForm = {};
        bool disableFields = false;   // keep the value controls disabled while a row can still offer Copy
        std::string_view rotationDefault = VALUE_FORM_ANGLES;
        std::string_view colourDefault = "rgba";
        // Before fits, constrain the clipboard copy as for a typed edit. False refuses it. Reset bypasses this.
        std::function<bool(const property_field &, core::json::document &)> preparePaste = {};
        inspector_values *selection = nullptr;  // only while several objects are edited together
        std::string *priorityList = nullptr;   // Inspector request to show the order of this component
        proportion_lock *scaleLock = nullptr;  // of a transform's scale: its row then has the button
        std::span<const std::string_view> cameraFields = {};   // volume rows superseded by the camera
    };

    /// <summary>
    /// What the caller of draw_json knows about a member that its value's shape does not say.
    /// </summary>
    struct json_member_info {
        bool readOnly = false;                  // its rows show the value and take no edit
        bool list = false;                      // a list, drawn as a group with a row per element: without this a
                                                // list of two to four numbers draws as a vector of f32
        // What its value is, or each element of a list, where the shape does not say: an integer kind for a number (its
        // range, and what a real in its place reads as), F32 or F64 for one that can also be "inf" or "-inf", ASSET_REF
        // for a string that is an asset's guid. nullopt: by the shape.
        std::optional<core::reflect::field_kind> kind = std::nullopt;
        std::string_view assetType = {};        // ASSET_REF: the registered name of the type of asset it takes; empty:
                                                // not known
        std::optional<core::reflect::enum_info> choices = std::nullopt;
        std::string_view help = {};
        std::optional<property_number_range> range = std::nullopt;
        std::string_view category = {};         // adjacent members with the same heading fold together
        std::string_view elementType = {};      // the declaration that supplies the new item
        std::optional<core::json::document> newItem = std::nullopt;     // no value for a fixed-size collection
        u32 declaredType = 0;                  // identity of the field and element kinds across a script reload
    };

    /// <summary>
    /// Describes the member 'name' of the object draw_json draws (its own members, not those of an object inside it).
    /// </summary>
    using json_member_fn = std::function<json_member_info(std::string_view name)>;

    /// <summary>
    /// A list gesture belongs to one field across consecutive frames. Its snapshot is for comparison only.
    /// </summary>
    struct property_list_edit {
        std::string owner = {};
        u64 frame = 0;
        u64 revision = 0;
        u32 grip = 0;
        usize from = 0;
        usize startCount = 0;                   // nonzero only between the press and the next frame
        std::string committedList = {};         // list edited by the text field losing focus to the grip
        bool focusLast = false;
        bool choosing = false;                  // a row menu or a Shift + click owns 'from' and 'original'
        core::json::document original = {};
        std::string title = {};
        std::string icon = {};
    };

    /// <summary>
    /// Where a path-aware draw starts and what it shows around the fields.
    /// </summary>
    struct property_walk {
        std::string_view basePath = {};         // the property path of the drawn value, as component.set and
                                                // play.persist spell it: the component's registered name
        std::string_view basePointer = {};      // its JSON pointer in the component ("" for the component itself;
                                                // "/scripts/0/fields" for a script's fields)
        const property_marks *marks = nullptr;
        const entity_name_fn *entityName = nullptr;
        object_source *objects = nullptr;
        std::span<const std::string> missingObjects = {};
        const asset_name_fn *assetName = nullptr;
        const asset_kind_fn *assetKind = nullptr;   // also where assetName is not given: a slot takes a drop by it
        asset_part_source *assetParts = nullptr;    // property_draw_context::assetParts
        std::string_view valueScope = {};       // an id scope every row's values take (draw_row): the inspector's
                                                // entity guid, so an edit stays with the entity it began on
        std::string_view nameBase = {};         // the start of basePath the names the rows' menus copy leave out;
                                                // empty: all of basePath ("conjure.scene": "parent.value")
        property_list_edit *listEdit = nullptr;
        std::string_view listScope = {};        // owner of the active list across scene, Play and script changes
        const json_member_fn *member = nullptr; // draw_json: what is known of an object's members; nullptr: nothing
        const property_values *values = nullptr;    // the rows' defaults, pastes and forms; nullptr: a row's value can
                                                    // only be copied
        const engine::project_description *project = nullptr;   // optional collision layer and sound group names
    };

    /// <summary>
    /// What one property row reported: its value changed, its pin was pressed and, for an Alt + left click on one
    /// component of a plain vector (see the header comment), which component (nullopt: the whole value).
    /// </summary>
    struct property_row_reply {
        bool changed = false;
        bool pinPressed = false;
        std::optional<u8> pinComponent = std::nullopt;
    };

    class CONJURE_API property_drawer_registry {
        private:
            /// <summary>
            /// Where a path-aware draw is: the path and the pointer of the value being drawn, extended and cut back as
            /// the walk goes down and up, and what the caller gave it.
            /// </summary>
            struct CONJURE_API field_walk {
                std::string path = "";
                std::string pointer = "";
                const property_marks *marks = nullptr;
                const entity_name_fn *entityName = nullptr;
                object_source *objects = nullptr;
                std::span<const std::string> missingObjects = {};
                const asset_name_fn *assetName = nullptr;
                const asset_kind_fn *assetKind = nullptr;
                asset_part_source *assetParts = nullptr;
                kit::property_section *section = nullptr;
                std::string_view valueScope = {};
                usize nameStart = 0;                // the length of the part of 'path' the copied names leave out
                const property_values *values = nullptr;
                usize basePath = 0;                 // the lengths of the walk's base path and base pointer
                const engine::project_description *project = nullptr;
                usize basePointer = 0;
                property_list_edit *listEdit = nullptr;
                std::string_view listScope = {};
                kit::property_list_item *item = nullptr;
                const core::json::document *items = nullptr;
                usize itemIndex = 0;
                core::json::value emptyItem = {};

                /// <summary>
                /// What the menu or a Shift + click of the row did: its pin's entry was chosen, and the value to write.
                /// </summary>
                struct menu_answer {
                    bool pinChosen = false;
                    std::optional<core::json::document> value = std::nullopt;
                    bool rgbOnly = false;
                };

                /// <summary>
                /// The walk's start, as its caller described it.
                /// </summary>
                field_walk(kit::property_section &target, const property_walk &walk);

                /// <summary>
                /// The name of the value the walk is at, which its row's menu copies: the path from nameStart on, in
                /// its component when that is the whole base. Valid until the walk moves.
                /// </summary>
                [[nodiscard]] std::string_view field_name() const noexcept;

                /// <summary>
                /// Appends a member ("." + name, "/" + escaped name) and answers the lengths leave() cuts back to.
                /// </summary>
                [[nodiscard]] std::pair<usize, usize> enter_member(std::string_view name);

                /// <summary>
                /// Appends a list element ("[index]", "/index") and answers the lengths leave() cuts back to.
                /// </summary>
                [[nodiscard]] std::pair<usize, usize> enter_element(usize index);

                void leave(std::pair<usize, usize> mark) noexcept;

                /// <summary>Names the held item at the pointer as its field does.</summary>
                void describe_drag(const json_member_info &known, const core::json::value &entry) const;

                /// <summary>
                /// The field the walk is at, as its caller sees it.
                /// </summary>
                [[nodiscard]] property_field here(const core::reflect::field_info *field, bool container) const;

                /// <summary>
                /// The class default at this path, or the value Add would supply beyond its last item.
                /// </summary>
                [[nodiscard]] core::json::value reset_value() const;

                /// <summary>Keep a list menu or shortcut on the item under the original press.</summary>
                [[nodiscard]] bool owns_action(const kit::property_row &row, bool pressed) const;

                /// <summary>
                /// True when 'value', the walk's place now, differs from its default and may be edited: Reset to
                /// default would change it.
                /// </summary>
                [[nodiscard]] bool resets(const core::json::value &value, bool readOnly) const;

                /// <summary>
                /// What the form of the walk's place is kept for: its form scope and its path below the base, without
                /// list indices.
                /// </summary>
                [[nodiscard]] std::string form_key() const;

                /// <summary>
                /// Draws the menu of the row the walk is at, does what is chosen there or by a Shift + click, and
                /// answers what is left to the row: its pin and its new value. 'forms' are the ones its type has and
                /// 'form' the one it shows.
                /// </summary>
                [[nodiscard]] menu_answer answer_menu(
                  const row_clicks &clicks,
                  const property_field &field,
                  const property_field_marks &fieldMarks,
                  const core::json::value &value,
                  bool readOnly,
                  std::span<const value_form> forms = {},
                  std::string_view form = {},
                  bool hdr = false
                ) const;

                /// <summary>
                /// The marks of the field the walk is at (none without the caller's marks).
                /// </summary>
                [[nodiscard]] property_field_marks marks_of(
                  const core::reflect::field_info *field,
                  bool container
                ) const;

                /// <summary>
                /// Tells the caller the pin of the field the walk is at was pressed ('component': the vector component
                /// an Alt + left click landed on, nullopt for the whole value).
                /// </summary>
                void pin_pressed(
                  const core::reflect::field_info *field,
                  bool container,
                  std::optional<u8> component = std::nullopt
                ) const;
            };

            draw_fn mDrawers[static_cast<usize>(core::reflect::field_kind::COUNT)] = {};
            bool mReplaced[static_cast<usize>(core::reflect::field_kind::COUNT)] = {};   // set() after construction
            draw_fn mFallback = {};
            bool mInstalled = false;
            const editor_module_consumer *mModuleDrawers = nullptr;

        public:
            /// <summary>
            /// Installs the built-in drawers for every kind.
            /// </summary>
            property_drawer_registry();
            ~property_drawer_registry();

            property_drawer_registry(const property_drawer_registry &) = delete;
            property_drawer_registry &operator=(const property_drawer_registry &) = delete;

        public:
            /// <summary>
            /// Replaces the drawer of a kind (an empty function restores the built-in one). A replaced vector drawer's
            /// row pins its value whole: its components' places are its own.
            /// </summary>
            void set(core::reflect::field_kind kind, draw_fn drawer);

            /// <summary>
            /// The drawer for a kind (the fallback for COUNT: the value in short, read only).
            /// </summary>
            [[nodiscard]] const draw_fn &drawer(core::reflect::field_kind kind) const noexcept;

            /// <summary>
            /// The module consumer whose attached modules' drawers (kit_drawer_desc) draw the values of their types in
            /// draw_object; nullptr (the default) for none. The consumer must outlive every draw that follows; its
            /// entries are looked up per draw, so a module that came or went between frames is seen at once.
            /// </summary>
            void set_module_drawers(const editor_module_consumer *consumer) noexcept {
                mModuleDrawers = consumer;
            }

            /// <summary>
            /// The consumer set_module_drawers() gave; nullptr for none.
            /// </summary>
            [[nodiscard]] const editor_module_consumer *module_drawers() const noexcept {
                return mModuleDrawers;
            }

            /// <summary>
            /// Draws a value with the drawer of its kind, where 'context' says (its row, or the layout position).
            /// Returns true when it changed.
            /// </summary>
            bool draw(
              core::reflect::field_kind kind,
              const property_draw_context &context,
              core::json::document &value
            ) const;

            /// <summary>
            /// One property on the section's next line: a kit::property_row keyed 'key' (unique in the section; never
            /// starting with '#', which the kit's own scopes use) with the context's label, its help as its hint, a
            /// context menu copying its name, value_lines(kind) lines, read only as the context says and the given
            /// marks, and the drawer of 'kind' drawing the value in it, its fields' ids under 'valueScope' when it is
            /// not empty (the row's own id, its groups' open state and its pin are the same whatever the scope: an
            /// entity's fields are its own while what the rows show is shared). An Alt + left click on one component of
            /// a plain vector reports it in pinComponent. The section must be open.
            /// </summary>
            property_row_reply draw_row(
              kit::property_section &section,
              std::string_view key,
              core::reflect::field_kind kind,
              const property_draw_context &context,
              core::json::document &value,
              const property_field_marks &marks = {},
              std::string_view valueScope = {}
            ) const;

            /// <summary>
            /// Draws a whole reflected object into an open section: a row per field of the description (a Post Process
            /// Volume setting and its tick share the value's row and menu), a nested
            /// struct or a list as a group of rows, a list's elements as rows (or groups, for structs) labelled by
            /// their index; a struct (a member or an element) of a type a module draws (set_module_drawers) is one row
            /// drawn by the module's callback. Every row and group is keyed by its JSON pointer (walk.basePointer,
            /// then "/name" and "/index") and has the marks walk.marks gives it for its property path (walk.basePath,
            /// then ".name" and "[index]"); hidden fields are neither drawn nor marked. Its tooltip is the field's help
            /// (the built-in text, else the field's tooltip attribute; a list's elements show the list's), and a right
            /// click offers to copy the field's name in the component ("cameraData.nearPlane"). Returns true when any
            /// field changed; 'object' is updated in place. A float member 'object' does not hold is drawn as 0; it is
            /// NaN only where 'object' holds null.
            /// </summary>
            bool draw_object(
              const core::reflect::type_info &type,
              core::json::document &object,
              bool readOnly,
              kit::property_section &section,
              const property_walk &walk = {}
            ) const;

            /// <summary>
            /// Draws an unreflected JSON value (script fields, unknown components) into an open section: an object's
            /// members and a list's elements a row each (a bool, a number, a string or a list of two to four numbers,
            /// drawn as the kind it reads as) or a group (an object, any other list), keyed and marked as draw_object
            /// does; 'value' itself is not marked. A value that is not an object or a list is one row labelled
            /// 'label'.
            /// </summary>
            bool draw_json(
              std::string_view label,
              core::json::document &value,
              bool readOnly,
              kit::property_section &section,
              const property_walk &walk = {}
            ) const;

        private:
            void install_defaults();

            /// <summary>
            /// The drawer an attached module gives the type; nullptr without the consumer, a type or such a module.
            /// </summary>
            [[nodiscard]] const module_drawer_entry *module_drawer_of(const core::reflect::type_info *type) const;

            /// <summary>
            /// draw_row with the value drawn by 'module' (a module's drawer) when it is not null, else by the drawer of
            /// 'kind'. 'walk' is at the value, for its menu; without one the row has none.
            /// </summary>
            property_row_reply draw_row_with(
              kit::property_section &section,
              std::string_view key,
              core::reflect::field_kind kind,
              const property_draw_context &context,
              core::json::document &value,
              const property_field_marks &marks,
              std::string_view valueScope,
              const module_drawer_entry *module,
              const field_walk *walk
            ) const;

            /// <summary>
            /// The group of rows of the container the walk is at, with its marks, its pin and its menu: 'body' draws
            /// the rows while it is open and answers whether they changed 'value'. True when 'value' changed.
            /// </summary>
            bool draw_group(
              const core::reflect::field_info *field,
              kit::property_group_props props,
              core::json::document &value,
              bool readOnly,
              field_walk &walk,
              const std::function<bool()> &body,
              const json_member_info *list = nullptr
            ) const;
            bool draw_list(
              kit::property_group &group,
              const json_member_info &known,
              std::string_view label,
              core::json::document &value,
              field_walk &walk
            ) const;

            bool draw_fields(
              const core::reflect::type_info &type,
              core::json::document &object,
              bool readOnly,
              field_walk &walk
            ) const;
            bool draw_skylight_rows(
              const core::reflect::type_info &type,
              core::json::document &object,
              bool readOnly,
              field_walk &walk
            ) const;
            bool draw_volume_rows(
              const core::reflect::type_info &type,
              core::json::document &object,
              bool readOnly,
              field_walk &walk
            ) const;
            bool draw_elements(
              const core::reflect::field_info &field,
              const property_draw_context &context,
              core::json::document &list,
              field_walk &walk
            ) const;
            bool draw_json_members(
              std::string_view label,
              core::json::document &value,
              const json_member_info &known,
              field_walk &walk,
              const json_member_fn *member = nullptr
            ) const;
            bool draw_json_value(
              std::string_view label,
              core::json::document &value,
              const json_member_info &known,
              field_walk &walk,
              std::string_view listLabel = {}
            ) const;
            bool draw_leaf(
              core::reflect::field_kind kind,
              property_draw_context context,
              core::json::document &value,
              field_walk &walk,
              const core::reflect::field_info *field,
              const module_drawer_entry *module = nullptr
            ) const;
    };
}
