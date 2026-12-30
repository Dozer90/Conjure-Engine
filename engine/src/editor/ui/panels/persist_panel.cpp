#include "conjure/editor/ui/panels/persist_panel.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/component_access.h"
#include "editor/ui/display_text.h"
#include "editor/ui/ui_common.h"
#include "editor/ui/ui_forms.h"

#include "conjure/editor/kit/kit.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/selection_set.h"

#include "conjure/core/json/document.h"
#include "conjure/core/reflect/field_info.h"
#include "conjure/core/reflect/type_info.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_snapshot.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/native_api.h"
    #include "conjure/scripting/script_class_registry.h"
    #include "conjure/scripting/script_component.h"
    #include "conjure/scripting/script_fields.h"
    #include "conjure/scripting/script_runtime.h"
#endif

#include <array>
#include <charconv>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        constexpr std::string_view PERSIST_PANEL_STRIP_KEY = "tools";

        // What the panel says. Stop reads the pinned values as they are then; play.start clears the pins.
        constexpr std::string_view PLAYING_INFO =
          "Read at Stop and applied to the scene as one undoable edit. Cleared when play starts.";
        constexpr std::string_view NOTHING_PINNED =
          "Nothing pinned. In the Inspector, click the pin at the left of a value (or Alt+click the value), on a "
          "component's header or beside the entity's name.";
        constexpr std::string_view EDITING_HINT =
          "Pins are chosen while playing: in the Inspector, click the pin at the left of a value (or Alt+click the "
          "value), on a component's header or beside the entity's name. When play stops, the pinned values "
          "as they are at that moment go back into the edited scene as one undo step; "
          "everything else returns to how it was before play.";
        constexpr std::string_view UNPIN_HINT = "Unpin: Stop puts it back as it was before play";
        constexpr std::string_view DESTROYED_NOTE = "destroyed in play: skipped at Stop";
        constexpr std::string_view CREATED_NOTE = "created in play: kept whole";
        constexpr std::string_view ADDED_NOTE = "added in play: kept whole";
        constexpr std::string_view NOTE_GAP = "  ";
        // Between a value before play and now (U+2192, which the code font bakes).
        constexpr std::string_view BEFORE_ARROW = " \xE2\x86\x92 ";

        // The pins' table (3.16.3, the template 150 170 1fr 150 26; Entity, Value and Changed by drag wider or
        // narrower, #327) and the skipped pins' table of the last stop (Entity and Value drag the same way).
        constexpr usize ENTITY_COLUMN = 0;
        constexpr usize TARGET_COLUMN = 1;
        constexpr usize EDIT_COLUMN = 2;
        constexpr usize REASON_COLUMN = 2;
        constexpr usize CHANGED_BY_COLUMN = 3;
        constexpr usize UNPIN_COLUMN = 4;
        constexpr std::array<kit::table_column, 5> PIN_COLUMNS = {{
            {.header = "Entity", .track = {kit::slot_kind::FIXED, 150.0f}, .resizable = true},
            {.header = "Value", .track = {kit::slot_kind::FIXED, 170.0f}, .resizable = true},
            {.header = "Edit, before to now", .track = {kit::slot_kind::FILL, 0.0f, 1.0f}},
            {.header = "Changed by", .track = {kit::slot_kind::FIXED, 150.0f}, .resizable = true},
            {.header = "", .track = {kit::slot_kind::FIXED, 26.0f}},
        }};
        constexpr std::array<kit::table_column, 3> SKIPPED_COLUMNS = {{
            {.header = "Entity", .track = {kit::slot_kind::FIXED, 150.0f}, .resizable = true},
            {.header = "Value", .track = {kit::slot_kind::FIXED, 170.0f}, .resizable = true},
            {.header = "Reason", .track = {kit::slot_kind::FILL, 0.0f, 1.0f}},
        }};

        /*-------------------------------------------------------------------*/
        // What a value holds

        /// <summary>
        /// How to summarise a component's JSON value (display::value_form). For a field the inspector draws
        /// as a single, show the shortest f32 text. Both 0.2 and the widened 0.20000000298023224 from an
        /// older file or client display as 0.2.
        /// </summary>
        enum class place_kind : u8 {
            PLAIN,              // numbers in their JSON form, here and below
            SINGLE,             // f32, here and below: an F32, vector, quaternion, matrix or transform field
            COLOUR,             // a colour of f32 channels: a VEC3 or VEC4 field whose name says colour, a COLOR field
            ENUMERATION,        // an enumerator's name
            REFERENCE,          // an entity or a guid
            LOOSE,              // JSON without a description: a list of two to four numbers is a vector of f32
            STRUCT,             // a reflected struct: its members by field name
            STRUCT_ARRAY,       // a reflected array of structs: each element a struct
            SCRIPT_COMPONENT,   // the script component: its "scripts" list
            SCRIPT_ENTRIES,     // that list: each entry described by its class
            SCRIPT_ENTRY,       // one entry of a class the runtime knows: its "fields"
            SCRIPT_FIELDS       // the fields of that class, by name
        };

        struct value_place {
            place_kind kind = place_kind::PLAIN;
            const core::reflect::type_info *type = nullptr;     // STRUCT, STRUCT_ARRAY
            u64 classHash = 0;                                  // SCRIPT_ENTRY, SCRIPT_FIELDS
        };

        [[nodiscard]] bool holds_single(core::reflect::field_kind kind) noexcept {
            switch (kind) {
                case core::reflect::field_kind::F32:
                case core::reflect::field_kind::VEC2:
                case core::reflect::field_kind::VEC3:
                case core::reflect::field_kind::VEC4:
                case core::reflect::field_kind::QUAT:
                case core::reflect::field_kind::MAT4:
                case core::reflect::field_kind::TRANSFORM:
                    return true;
                default:
                    return false;
            }
        }

        [[nodiscard]] value_place place_of_field(const core::reflect::field_info &field) noexcept {
            const core::reflect::field_kind kind = field.value_kind();
            const bool vector = kind == core::reflect::field_kind::VEC3 || kind == core::reflect::field_kind::VEC4;
            if (vector && !field.is_array() && display::names_colour(field.name)) {
                return value_place{place_kind::COLOUR};
            }
            if (holds_single(kind)) {
                return value_place{place_kind::SINGLE};
            }
            if (kind == core::reflect::field_kind::ENUM) {
                return value_place{place_kind::ENUMERATION};
            }
            if (kind == core::reflect::field_kind::UUID || kind == core::reflect::field_kind::ENTITY) {
                return value_place{place_kind::REFERENCE};
            }
            if (kind != core::reflect::field_kind::STRUCT || field.structType == nullptr) {
                return value_place{place_kind::PLAIN};
            }
            return value_place{field.is_array() ? place_kind::STRUCT_ARRAY : place_kind::STRUCT, field.structType};
        }

        /// <summary>
        /// True for a list of two to four numbers, which the inspector draws as a vector of f32 when no description
        /// says what it is.
        /// </summary>
        [[nodiscard]] bool loose_vector(const core::json::value &value) noexcept {
            if (!value.is_array() || value.size() < 2 || value.size() > 4) {
                return false;
            }
            for (const core::json::value item : value) {
                if (!item.is_number()) {
                    return false;
                }
            }
            return true;
        }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        [[nodiscard]] const scripting::script_class_info *script_class(editor_context &context, u64 classHash) {
            const scripting::script_runtime *runtime = context.scripting();
            return runtime == nullptr ? nullptr : runtime->classes().find(classHash);
        }

        [[nodiscard]] bool script_single(scripting::script_field_kind kind) noexcept {
            switch (kind) {
                case scripting::script_field_kind::FLOAT:
                case scripting::script_field_kind::VEC2:
                case scripting::script_field_kind::VEC3:
                case scripting::script_field_kind::VEC4:
                case scripting::script_field_kind::QUAT:
                case scripting::script_field_kind::COLOR:
                    return true;
                default:
                    return false;
            }
        }

        /// <summary>
        /// A field of a script class: a colour for a COLOR field, f32 for a FLOAT, vector or quaternion field (or a
        /// list of them, colours included), an enumerator for an ENUM field and a reference for an ENTITY field. A
        /// class or field the runtime does not know is JSON without a description.
        /// </summary>
        [[nodiscard]] value_place script_field_place(editor_context &context, u64 classHash, std::string_view name) {
            const scripting::script_class_info *type = script_class(context, classHash);
            const scripting::script_field_info *field = type != nullptr ? type->find_field(name) : nullptr;
            if (field == nullptr) {
                return value_place{place_kind::LOOSE};
            }
            const bool list = field->kind == scripting::script_field_kind::LIST;
            const scripting::script_field_kind kind = list ? field->elementKind : field->kind;
            if (kind == scripting::script_field_kind::COLOR && !list) {
                return value_place{place_kind::COLOUR};
            }
            if (script_single(kind)) {
                return value_place{place_kind::SINGLE};
            }
            if (kind == scripting::script_field_kind::ENUM) {
                return value_place{place_kind::ENUMERATION};
            }
            if (kind == scripting::script_field_kind::ENTITY) {
                return value_place{place_kind::REFERENCE};
            }
            return value_place{place_kind::PLAIN};
        }
#endif

        /// <summary>
        /// The value play started with at the member 'name' of 'place', whose edited form holds 'own' there (invalid:
        /// none): the class default for a script's field (SCRIPT_FIELDS) that holds none or one that does not fit;
        /// 'own' for any other place, a class the runtime does not know, or a field it does not have.
        /// </summary>
        [[nodiscard]] core::json::value value_before(
          editor_context &context,
          const value_place &place,
          std::string_view name,
          const core::json::value &own
        ) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            if (place.kind != place_kind::SCRIPT_FIELDS) {
                return own;
            }
            const scripting::script_class_info *type = script_class(context, place.classHash);
            const scripting::script_field_info *field = type != nullptr ? type->find_field(name) : nullptr;
            return field != nullptr ? scripting::field_value(*field, own) : own;
#else
            (void) context;
            (void) place;
            (void) name;
            return own;
#endif
        }

        /// <summary>
        /// Where the root of a component's JSON is: its reflected description, the script component's entries, or
        /// JSON without a description.
        /// </summary>
        [[nodiscard]] value_place component_place(editor_context &context, ecs::component_id id) {
            const ecs::component_info &info = context.components().info(id);
            if (info.reflection != nullptr) {
                return value_place{place_kind::STRUCT, info.reflection};
            }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            if (info.name.view() == scripting::SCRIPT_COMPONENT_NAME) {
                return value_place{place_kind::SCRIPT_COMPONENT};
            }
#endif
            return value_place{place_kind::LOOSE};
        }

        /// <summary>
        /// The place of the member or element 'token' ('child') of 'parent', which is at 'place'.
        /// </summary>
        [[nodiscard]] value_place step_into(
          editor_context &context,
          const value_place &place,
          const core::json::value &parent,
          std::string_view token,
          const core::json::value &child
        ) {
            switch (place.kind) {
                case place_kind::PLAIN:
                case place_kind::SINGLE:
                case place_kind::ENUMERATION:
                case place_kind::REFERENCE:
                    return place;
                case place_kind::COLOUR:
                    // One channel of a colour is a number held in an f32.
                    return value_place{place_kind::SINGLE};
                case place_kind::LOOSE:
                    return value_place{loose_vector(parent) ? place_kind::SINGLE : place_kind::LOOSE};
                case place_kind::STRUCT: {
                    const core::reflect::field_info *field =
                      parent.is_object() ? place.type->find_field(token) : nullptr;
                    return field != nullptr ? place_of_field(*field) : value_place{place_kind::PLAIN};
                }
                case place_kind::STRUCT_ARRAY:
                    return value_place{place_kind::STRUCT, place.type};
                case place_kind::SCRIPT_COMPONENT:
                    return value_place{token == "scripts" ? place_kind::SCRIPT_ENTRIES : place_kind::PLAIN};
                case place_kind::SCRIPT_ENTRIES:
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
                    if (child["hash"].is_integer() && script_class(context, child["hash"].as_u64()) != nullptr) {
                        return value_place{place_kind::SCRIPT_ENTRY, nullptr, child["hash"].as_u64()};
                    }
#endif
                    return value_place{place_kind::LOOSE};
                case place_kind::SCRIPT_ENTRY:
                    if (token == "fields") {
                        return value_place{place_kind::SCRIPT_FIELDS, nullptr, place.classHash};
                    }
                    return value_place{place_kind::PLAIN};
                case place_kind::SCRIPT_FIELDS:
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
                    return script_field_place(context, place.classHash, token);
#else
                    return value_place{place_kind::LOOSE};
#endif
            }
            (void) context;
            (void) child;
            return value_place{place_kind::PLAIN};
        }

        /// <summary>
        /// The short text form of a value at 'place' (display::value_text): JSON without a description holds a vector
        /// of f32 where it is a list of two to four numbers, as the inspector draws it.
        /// </summary>
        [[nodiscard]] display::value_form form_of(const value_place &place, const core::json::value &value) noexcept {
            switch (place.kind) {
                case place_kind::SINGLE:
                    return display::value_form::SINGLE;
                case place_kind::COLOUR:
                    return display::value_form::COLOUR;
                case place_kind::ENUMERATION:
                    return display::value_form::ENUMERATION;
                case place_kind::REFERENCE:
                    return display::value_form::REFERENCE;
                case place_kind::LOOSE:
                    return loose_vector(value) ? display::value_form::SINGLE : display::value_form::PLAIN;
                default:
                    return display::value_form::PLAIN;
            }
        }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        /// <summary>
        /// The title of the script at 'index' of a pin's script component (display::script_title of its class), read
        /// from the entity as it is now; nullopt when the entity, the component or that script is gone, or its class
        /// is unknown.
        /// </summary>
        [[nodiscard]] std::optional<std::string> script_class_title(
          editor_context &context,
          const persist_entry &entry,
          usize index
        ) {
            if (!context.has_scene()) {
                return std::nullopt;
            }
            const scene::scene &scene = context.scene();
            const ecs::entity entity = scene.find_guid(entry.entity);
            const ecs::component_id id = context.components().find(core::string_id(entry.component));
            if (entity.is_null() || !id.is_valid() || !scene.world().has_raw(entity, id)) {
                return std::nullopt;
            }
            const core::result<core::json::document> scripts = access::read_component(scene, entity, id);
            if (!scripts.has_value()) {
                return std::nullopt;
            }
            const scripting::script_class_info *type =
              script_class(context, scripts.value().root()["scripts"][index]["hash"].as_u64());
            if (type == nullptr) {
                return std::nullopt;
            }
            return display::script_title(type->fullName);
        }
#endif

        /// <summary>
        /// The entity's name, or its guid when it is gone or has none.
        /// </summary>
        [[nodiscard]] std::string entity_label(const scene::scene &scene, const core::uuid &guid) {
            std::string label = {};
            persist_panel::append_entity_label(label, &scene, guid);
            return label;
        }
    }

    persist_panel::persist_panel() :
        editor_panel("Persist") {}

    persist_panel::~persist_panel() = default;

    void persist_panel::decorate(editor_context &context, kit::panel_shell &shell) {
        shell.set_flush(!context.play().is_editing());
        const usize pins = context.play().persisted().size();
        if (pins == 0) {
            return;
        }
        // A fixed buffer: the badge is published every frame and allocates nothing.
        std::array<char, 24> digits = {};
        const std::to_chars_result written = std::to_chars(digits.data(), digits.data() + digits.size(), pins);
        shell.set_badge(std::string_view(digits.data(), static_cast<usize>(written.ptr - digits.data())));
    }

    void persist_panel::draw_contents(editor_context &context, kit::panel_shell &shell) {
        mRowsDrawn = 0;
        mSkipsDrawn = 0;
        if (context.play().is_editing()) {
            draw_editing(context, shell);
            return;
        }
        draw_playing(context, shell);
    }

    std::optional<persist_entry> persist_panel::take_go_to_request() noexcept {
        return std::exchange(mGoTo, std::nullopt);
    }

    std::string_view persist_panel::component_label(std::string_view registered) noexcept {
        return display::component_name(registered);
    }

    std::string_view persist_panel::field_label(const persist_entry &entry) noexcept {
        if (entry.scope != persist_scope::FIELD) {
            return {};
        }
        // The stored path is the registered name, then the field's segments, each after a dot.
        std::string_view path = entry.path;
        if (path.starts_with(entry.component)) {
            path.remove_prefix(entry.component.size());
        }
        if (!path.empty() && path.front() == '.') {
            path.remove_prefix(1);
        }
        return path;
    }

    void persist_panel::append_entity_label(std::string &text, const scene::scene *scene, const core::uuid &guid) {
        const ecs::entity entity = scene != nullptr ? scene->find_guid(guid) : ecs::entity{};
        const std::string_view name = entity.is_null() ? std::string_view() : scene->name_of(entity).view();
        if (name.empty()) {
            // Its guid's first group, as every surface words an entity without a name (display_text.h).
            text += display::short_guid(guid.to_string());
            return;
        }
        text += name;
    }

    std::string persist_panel::value_summary(editor_context &context, const persist_entry &entry, usize maxLength) {
        if (entry.scope == persist_scope::ENTITY || !context.has_scene()) {
            return {};
        }
        const scene::scene &scene = context.scene();
        const ecs::entity entity = scene.find_guid(entry.entity);
        const ecs::component_id id = context.components().find(core::string_id(entry.component));
        if (entity.is_null() || !id.is_valid() || !scene.world().has_raw(entity, id)) {
            return {};
        }
        core::result<core::json::document> component = access::read_component(scene, entity, id);
        if (!component.has_value()) {
            return {};
        }
        // A running script's started and created flags are the runtime's state, which Stop does not keep.
        editor::support::strip_script_runtime_state(entry.component, component.value());
        return summary_at(context, id, component.value(), entry, false, maxLength);
    }

    std::string persist_panel::before_summary(editor_context &context, const persist_entry &entry, usize maxLength) {
        if (entry.scope != persist_scope::FIELD || !context.has_scene() || entry.play_only_script()) {
            return {};
        }
        const ecs::component_id id = context.components().find(core::string_id(entry.component));
        if (!id.is_valid()) {
            return {};
        }
        core::result<core::json::document> component =
          context.play().snapshot_component_json(entry.entity, entry.component);
        if (!component.has_value()) {
            return {};
        }
        editor::support::strip_script_runtime_state(entry.component, component.value());
        // The edited form holds a script's fields set while editing only: one it leaves out held its class default.
        return summary_at(context, id, component.value(), entry.at_start(), true, maxLength);
    }

    std::string_view persist_panel::changed_by_text(edit_origin origin) noexcept {
        switch (origin) {
            case edit_origin::NONE:
                return {};
            case edit_origin::EDITOR:
                return "editor";
            case edit_origin::INSPECTOR:
                return "inspector";
            case edit_origin::GIZMO:
                return "gizmo drag";
            case edit_origin::CLIENT:
                return "AI client";
            case edit_origin::GAME:
                return "game";
        }
        return {};
    }

    std::string persist_panel::summary_at(
      editor_context &context,
      ecs::component_id id,
      const core::json::document &component,
      const persist_entry &entry,
      bool classDefaults,
      usize maxLength
    ) {
        core::json::value value = component.root();
        value_place place = component_place(context, id);
        // A FIELD pin's pointer from the component's root, token by token ("~1" is '/', "~0" is '~').
        const std::string_view pointer = entry.scope == persist_scope::FIELD ? std::string_view(entry.pointer) : "";
        usize start = 0;
        while (start < pointer.size()) {
            const usize end = pointer.find('/', start + 1);
            const std::string_view raw =
              pointer.substr(start + 1, end == std::string_view::npos ? std::string_view::npos : end - start - 1);
            std::string token = "";
            for (usize position = 0; position < raw.size(); ++position) {
                if (raw[position] == '~' && position + 1 < raw.size()) {
                    token += raw[position + 1] == '1' ? '/' : '~';
                    ++position;
                } else {
                    token += raw[position];
                }
            }
            core::json::value child = {};
            if (value.is_array()) {
                usize index = 0;
                const std::from_chars_result parsed = std::from_chars(token.data(), token.data() + token.size(), index);
                if (parsed.ec == std::errc() && parsed.ptr == token.data() + token.size()) {
                    child = value[index];
                }
            } else {
                child = value[token];
            }
            if (classDefaults) {
                child = value_before(context, place, token, child);
            }
            if (!child.is_valid()) {
                return {};
            }
            place = step_into(context, place, value, token, child);
            value = child;
            if (end == std::string_view::npos) {
                break;
            }
            start = end;
        }
        return display::value_text(value, form_of(place, value), maxLength);
    }

    std::string persist_panel::target_title(editor_context &context, const persist_entry &entry) {
        if (entry.scope == persist_scope::ENTITY) {
            return {};
        }
        std::string component = display::component_title(entry.component);
        std::string_view field = field_label(entry);
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        // A script's field ("scripts[i].fields.<name>") under its class's own name, the section the inspector gives
        // each script, while the entity holds that script; "Script" once it is gone.
        constexpr std::string_view SCRIPTS = "scripts[";
        constexpr std::string_view FIELDS = "].fields.";
        const usize close = field.starts_with(SCRIPTS) ? field.find(FIELDS) : std::string_view::npos;
        if (entry.component == scripting::SCRIPT_COMPONENT_NAME && close != std::string_view::npos) {
            const std::string_view digits = field.substr(SCRIPTS.size(), close - SCRIPTS.size());
            usize index = 0;
            const std::from_chars_result parsed = std::from_chars(digits.data(), digits.data() + digits.size(), index);
            const bool whole = parsed.ptr == digits.data() + digits.size();
            const bool indexed = !digits.empty() && parsed.ec == std::errc() && whole;
            if (indexed) {
                component = script_class_title(context, entry, index).value_or("Script");
                field = field.substr(close + FIELDS.size());
            }
        }
#else
        (void) context;
#endif
        const std::string fieldTitle = display::path_title(field);
        if (!fieldTitle.empty()) {
            component += " > ";
            component += fieldTitle;
        }
        return component;
    }

    std::string persist_panel::target_text(editor_context &context, const persist_entry &entry) {
        if (entry.scope != persist_scope::ENTITY) {
            return target_title(context, entry);
        }
        return std::string(entry.children ? WHOLE_ENTITY_WITH_CHILDREN : WHOLE_ENTITY);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Drawing

    void persist_panel::draw_playing(editor_context &context, kit::panel_shell &shell) {
        play_controller &play = context.play();
        const usize count = play.persisted().size();
        bool unpinAll = false;
        {
            // The tool row (3.16.3): what Stop does with the pins, and Unpin all at the end.
            kit::toolbar_strip strip(PERSIST_PANEL_STRIP_KEY, kit::strip_size::TOOL);
            const kit::rect info = strip.spacer();
            kit::label({.text = PLAYING_INFO, .colour = kit::colour_token::MUTED}, info);
            const kit::disabled_scope none(count == 0);
            unpinAll = kit::button(UNPIN_ALL_KEY, {.label = UNPIN_ALL_LABEL, .height = kit::control_height::TINY});
        }
        if (unpinAll) {
            persist_unpin_request request = {};
            request.all = true;
            const core::result<usize> removed = play.unpin(request);
            if (!removed.has_value()) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR, "{}",
                  support::failure_text("Couldn't remove all pins.", removed.get_error().message())
                );
            }
        }
        if (!shell.begin_content()) {
            return;
        }
        if (play.persisted().empty()) {
            const kit::empty_state_props empty = {.icon = "persist.pin.outline", .text = NOTHING_PINNED};
            (void) kit::empty_state(EMPTY_KEY, empty);
            return;
        }

        // Copies of the pin an Unpin names and of the one a row goes to: the list and the selection must not change
        // while the rows are drawn. The table is selectable (editor UX round 2, item 16): a row's press or activation
        // goes to its pin, the unpin in it keeps its own click.
        std::optional<persist_entry> unpinned = std::nullopt;
        std::optional<persist_entry> chosen = std::nullopt;
        const std::span<const persist_entry> entries = play.persisted().entries();
        kit::table_view table(
          TABLE_KEY,
          {.columns = PIN_COLUMNS, .rows = entries.size(), .selectable = true, .persistScope = "table:persist"}
        );
        while (table.step()) {
            for (usize index = table.first(); index < table.last(); ++index) {
                const persist_entry &entry = entries[index];
                const pin_action action = draw_pin(context, table, entry, index);
                if (action == pin_action::UNPIN && !unpinned.has_value()) {
                    unpinned = entry;
                } else if (action == pin_action::GO_TO && !chosen.has_value()) {
                    chosen = entry;
                }
                ++mRowsDrawn;
            }
        }
        if (chosen.has_value()) {
            go_to_pin(context, *chosen);
        }
        if (!unpinned.has_value()) {
            return;
        }
        persist_unpin_request request = {};
        request.entity = unpinned->entity;
        if (unpinned->scope == persist_scope::COMPONENT) {
            request.component = unpinned->component;
        } else if (unpinned->scope == persist_scope::FIELD) {
            request.path = unpinned->path;
        }
        const core::result<usize> removed = play.unpin(request);
        if (!removed.has_value()) {
            CONJURE_LOG_WARN(
              LOG_EDITOR, "{}",
              support::failure_text("Couldn't unpin this item.", removed.get_error().message())
            );
        }
    }

    persist_panel::pin_action persist_panel::draw_pin(
      editor_context &context,
      kit::table_view &table,
      const persist_entry &entry,
      usize index
    ) {
        const scene::scene &scene = context.scene();
        const scene::scene_snapshot *snapshot = context.play().snapshot();
        const bool alive = !scene.find_guid(entry.entity).is_null();
        const bool inSnapshot = snapshot != nullptr && snapshot->contains(entry.entity);

        // The rows of the entity the Inspector shows draw selected (editor UX round 2, item 16).
        const kit::table_row_props look = {.selected = alive && entry.entity == context.selection().primary()};
        // A command can remove a pin between pressing and releasing Unpin. The next
        // row then occupies the same index, but must not inherit the press.
        const kit::id_scope listVersion(context.play().persisted().version());
        const kit::table_row row(table, index, look);
        // The entity by its name; one destroyed in play by its short guid, dimmed as a tree row is (3.16.12's one dim
        // rule: High contrast's faint is too near its text to read as dimmed).
        const kit::colour_token entityColour = alive ? kit::colour_token::BODY_TEXT : kit::colour_token::DIMMED_TEXT;
        row.text(ENTITY_COLUMN, entity_label(scene, entry.entity), kit::type_role::BODY, entityColour);
        // What it keeps, in the inspector's names (3.16.12).
        row.text(TARGET_COLUMN, target_text(context, entry));
        // The edit (3.16.3): the value before play in faint, an arrow, the value as it is now in persist; then what
        // Stop does otherwise than apply it: skip it, or keep more than was asked. A value without a place before play
        // (an entity or a component new in play, whose note says so) shows as it is now.
        std::string value = alive ? value_summary(context, entry) : std::string();
        std::string before = alive && !value.empty() ? before_summary(context, entry) : std::string();
        if (alive) {
            const auto enabled = context.play().pin_enabled(entry, false);
            const auto original = context.play().pin_enabled(entry, true);
            if (enabled && original && *enabled != *original) {
                before = *original ? "Enabled" : "Off";
                value = *enabled ? "Enabled" : "Off";
            }
        }
        std::string_view note = {};
        kit::colour_token noteColour = kit::colour_token::MUTED;
        if (!alive) {
            note = DESTROYED_NOTE;
            noteColour = kit::colour_token::WARNING;
        } else if (!inSnapshot) {
            note = CREATED_NOTE;
        } else if (entry.scope == persist_scope::COMPONENT && snapshot != nullptr) {
            const ecs::component_id id = context.components().find(core::string_id(entry.component));
            if (id.is_valid() && !snapshot->has_component(entry.entity, id)) {
                note = ADDED_NOTE;
            }
        }
        std::array<kit::text_run, 5> runs = {};
        usize runCount = 0;
        if (!before.empty()) {
            runs[runCount] = {before, kit::colour_token::FAINT};
            ++runCount;
            runs[runCount] = {BEFORE_ARROW, kit::colour_token::BODY_TEXT};
            ++runCount;
        }
        if (!value.empty()) {
            runs[runCount] = {value, kit::colour_token::PERSIST};
            ++runCount;
        }
        if (!note.empty()) {
            if (runCount > 0) {
                runs[runCount] = {NOTE_GAP, kit::colour_token::MUTED};
                ++runCount;
            }
            runs[runCount] = {note, noteColour};
            ++runCount;
        }
        row.runs(EDIT_COLUMN, std::span<const kit::text_run>(runs.data(), runCount), kit::type_role::LOG);
        // Who changed it last in play: a command's origin, or the game (play_edit_log.h); empty while nothing did.
        row.text(CHANGED_BY_COLUMN, changed_by_text(context.play().changed_by(entry)));

        // The persist-toned unpin of the mockup (a pin toggle with action.remove), centred in its column.
        const kit::rect cell = row.cell(UNPIN_COLUMN);
        const f32 size = kit::require_kit().tokens().px(kit::metric::PIN);
        const math::vec2 corner(
          kit::centre_in(cell.min.x, cell.width(), size),
          kit::centre_in(cell.min.y, cell.height(), size)
        );
        // Drawn over the row, it takes the pointer there: its click unpins and never presses the row.
        const kit::pin_toggle_props unpin = {.label = UNPIN_LABEL, .icon = "action.remove", .on = true};
        const bool pressed = kit::pin_toggle(UNPIN_KEY, unpin, kit::rect::at(corner, math::vec2(size, size)));
        (void) kit::tooltip(UNPIN_HINT);
        if (pressed) {
            return pin_action::UNPIN;
        }
        return row.pressed() || row.activated() ? pin_action::GO_TO : pin_action::NONE;
    }

    void persist_panel::go_to_pin(editor_context &context, const persist_entry &entry) {
        // A pin on an entity destroyed in play has nothing to select: selection.set would be refused (a WARN), so its
        // row goes nowhere and the selection stays as it was.
        if (!context.has_scene() || context.scene().find_guid(entry.entity).is_null()) {
            return;
        }
        core::json::document entities = core::json::document::array();
        entities.push_back(entry.entity.to_string());
        const core::result<core::json::document> selected = support::run_command(
          context,
          "selection.set",
          core::json::object({{"entities", std::move(entities)}})
        );
        if (!selected.has_value()) {
            return;
        }
        // The workspace brings the Inspector forward and sends it to the pin (3.16.11, phase 3).
        mGoTo = entry;
    }

    void persist_panel::draw_editing(editor_context &context, kit::panel_shell &shell) {
        if (!shell.begin_content()) {
            return;
        }
        support::hint_line(EDITING_HINT);
        const persist_report &report = context.play().last_persist_report();
        if (report.applied == 0 && report.skipped.empty()) {
            return;
        }
        const std::string applied = report.undoLabel.empty() ?
          std::format("Last stop: {} pinned applied.", report.applied) :
          std::format("Last stop: {} pinned applied (undo: \"{}\").", report.applied, report.undoLabel);
        support::paragraph(applied, kit::type_role::BODY, kit::colour_token::PERSIST);
        if (report.skipped.empty()) {
            return;
        }
        const std::string skipped = std::format("{} skipped:", report.skipped.size());
        support::paragraph(skipped, kit::type_role::BODY, kit::colour_token::WARNING);

        // The report keeps the reason code. The row gives the explanation, with the full message on hover.
        const scene::scene *scene = context.has_scene() ? &context.scene() : nullptr;
        kit::table_view table(
          SKIPPED_KEY,
          {.columns = SKIPPED_COLUMNS, .rows = report.skipped.size(), .persistScope = "table:persist_skipped"}
        );
        while (table.step()) {
            for (usize index = table.first(); index < table.last(); ++index) {
                const persist_skip &skip = report.skipped[index];
                persist_entry entry = {};
                entry.entity = skip.entity;
                entry.component = skip.component;
                entry.path = skip.path;
                entry.scope = !skip.path.empty() ? persist_scope::FIELD :
                  (!skip.component.empty() ? persist_scope::COMPONENT : persist_scope::ENTITY);
                std::string label = {};
                append_entity_label(label, scene, skip.entity);

                const kit::table_row row(table, index);
                row.text(ENTITY_COLUMN, label);
                row.text(TARGET_COLUMN, target_text(context, entry));
                const auto reason = support::failure_text({}, skip.message.empty() ?
                  std::string_view("Couldn't keep this pin.") : std::string_view(skip.message));
                const std::array<kit::text_run, 1> runs = {{
                    {reason, kit::colour_token::WARNING},
                }};
                row.runs(REASON_COLUMN, runs);
                row.hint(REASON_COLUMN, skip.message);
                ++mSkipsDrawn;
            }
        }
    }
}
