#include "conjure/editor/ui/panels/inspector_panel.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/component_access.h"
#include "editor/core/property_help.h"
#include "editor/kit/edit_session.h"
#include "editor/kit/tile_drop.h"
#include "editor/kit/widget_look.h"
#include "editor/ui/asset_picker.h"
#include "editor/ui/clip_kinds.h"
#include "editor/ui/component_values.h"
#include "editor/ui/copy_changes_window.h"
#include "editor/ui/copy_name_menu.h"
#include "editor/ui/display_text.h"
#include "editor/ui/scale_lock.h"
#include "editor/ui/script_attachment.h"
#include "editor/ui/skylight_rows.h"
#include "editor/ui/sprite_rows.h"
#include "editor/ui/panels/asset_parts.h"
#include "editor/ui/panels/asset_placement.h"
#include "editor/ui/panels/asset_tile.h"
#include "editor/ui/panels/inspector_selection.h"
#include "editor/ui/panels/priority_list.h"
#include "editor/ui/panels/script_rows.h"
#include "editor/ui/ui_common.h"
#include "editor/ui/volume_rows.h"

#include "conjure/editor/kit/kit.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/persist_list.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/play_edit_log.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/ui/panels/hierarchy_panel.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_slot.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/reflect/field_info.h"
#include "conjure/core/reflect/type_info.h"
#include "conjure/core/string_utils.h"
#include "conjure/ecs/entity_archive.h"
#include "conjure/ecs/observer.h"
#include "conjure/engine/main_camera.h"
#include "conjure/scene/components.h"
#include "conjure/scene/hierarchy.h"
#include "conjure/scene/prefab.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scene/scene_snapshot.h"
#include "engine/scene_gravity.h"

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
    #include "conjure/audio/components.h"
#endif

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/components.h"
    #include "engine/subsystems/renderer_components.h"
#endif

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/physics/character_controller.h"
    #include "conjure/physics/components.h"
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "editor/core/script_build.h"
    #include "conjure/engine/script_source.h"
    #include "conjure/scripting/script_class_registry.h"
    #include "conjure/scripting/script_component.h"
    #include "conjure/scripting/script_fields.h"
    #include "conjure/scripting/script_runtime.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstring>
#include <format>
#include <functional>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <tuple>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// The inspector, drawn with the widget kit alone (docs/design/04b_editor_widget_kit.md 3.16.3, 3.16.5, 3.16.11).

namespace conjure::editor::ui {

    namespace {
        /// <summary>
        /// script.open's arguments for an entry of a script component: its class, or the hash the entry always has
        /// while no loaded build knows the class.
        /// </summary>
        [[nodiscard]] core::json::document open_script_args(const core::json::value &entry, bool showInFolder) {
            core::json::document args = core::json::document::object();
            const std::string_view className = entry["class"].as_string("");
            if (className.empty()) {
                args.set("hash", entry["hash"].as_u64(0));
            } else {
                args.set("class", className);
            }
            args.set("showInFolder", showInFolder);
            return args;
        }

        using kit::pin_state;

        /*-------------------------------------------------------------------*/
        // Geometry and texts

        // The entity block's padding above and below its lines (3.16.3: 10 10 8), in pixels at 100 %; its sides are
        // metric::PAD_CONTROL and the gap between its lines metric::GAP_ROW.
        constexpr f32 ENTITY_BLOCK_TOP = 10.0f;
        constexpr f32 ENTITY_BLOCK_BOTTOM = 8.0f;

        // Add component's wrapper padding, above and below its button (3.16.3: 12 10).
        constexpr f32 ADD_COMPONENT_PADDING = 12.0f;

        // How wide the Add component menu's filter is, in pixels at 100 % (the menu's rows follow it).
        constexpr f32 ADD_FILTER_WIDTH = 240.0f;

        // The key Add component's reserved space is recorded under (the entity block's is the header's
        // inspector_panel::ENTITY_BLOCK_KEY, which reveals and tests name).
        constexpr std::string_view ADD_COMPONENT_BLOCK_KEY = "#add_component";

        // The registered names of the entity's own components start with it ("conjure.scene.layer").
        constexpr std::string_view OWN_COMPONENT_PREFIX = "conjure.scene.";

        constexpr std::string_view CHANGED_TEXT =
          "Changed during play: Stop puts back the value of before play. Pin it to keep it.";
        constexpr std::string_view CREATED_IN_PLAY_TEXT = "Created during play: a pin keeps the whole entity.";
        constexpr std::string_view INCOMPLETE_PREFAB_TEXT =
          "This prefab is incomplete after a code module change. Repair or rebuild the module and reload the prefab.";

        // The settings button's accessible name and tooltip, and its icon (editor UX round 2, item 12).
        constexpr std::string_view SETTINGS_TEXT = "Inspector settings";
        constexpr std::string_view SETTINGS_ICON = "action.more";

        // The Entity section's title and its rows' labels (items 13 and 13a).
        constexpr std::string_view ENTITY_SECTION_TITLE = "Entity";
        constexpr std::string_view LAYER_LABEL = "Layer";
        constexpr std::string_view GUID_LABEL = "Guid";

        // The Entity section pin's texts: what it persists is listed by the components' names (item 13a).
        constexpr std::string_view SETTINGS_PIN_PINNED_TEXT = "Stop persisting the entity's settings";
        constexpr std::string_view SETTINGS_PIN_COVERED_TEXT =
          "Kept when play stops by a wider pin; unpin that one to change it.";

        // The key of a row's value in its id scope (the drawers' too).
        constexpr std::string_view INSPECTOR_PANEL_VALUE_KEY = "value";

        // The axis names of a reflected vector's components in a property path ("position.y", item 14e).
        constexpr std::array<char, 4> AXIS_NAMES = {'x', 'y', 'z', 'w'};

        /// <summary>
        /// The help of a field of one of the scene's own components, whose row the panel draws itself.
        /// </summary>
        [[nodiscard]] std::string_view own_field_help(
          const ecs::component_registry &registry,
          ecs::component_id component,
          std::string_view fieldName
        ) {
            const core::reflect::type_info *type = access::reflection_of(registry, component);
            const core::reflect::field_info *field = type != nullptr ? type->find_field(fieldName) : nullptr;
            return field != nullptr ? help::field_text(*type, *field) : std::string_view();
        }

        /// <summary>
        /// A pin's tooltip (and accessible name) for each pin_state of one kind of target, indexed by the state.
        /// </summary>
        using pin_texts = std::array<std::string_view, 4>;

        constexpr pin_texts VALUE_PIN_TEXTS = {
            "Pin: keep this value as it is when play stops.",
            "Pinned: this value is kept when play stops. Click to unpin.",
            "Kept when play stops by a wider pin; unpin that one to change it.",
            "Pins inside keep part of this value. Click to keep all of it.",
        };
        constexpr pin_texts COMPONENT_PIN_TEXTS = {
            "Pin: keep the whole component as it is when play stops.",
            "Pinned: the whole component is kept when play stops. Click to unpin.",
            "Kept when play stops by a wider pin; unpin that one to change it.",
            "Pins inside keep part of the whole component. Click to keep all of it.",
        };
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        constexpr pin_texts SCRIPT_PIN_TEXTS = {
            "Pin: keep this script's values as they are when play stops.",
            "Pinned: this script's values are kept when play stops. Click to unpin.",
            "Kept when play stops by a wider pin; unpin that one to change it.",
            "Pins inside keep part of this script's values. Click to keep all of them.",
        };
#endif
        constexpr pin_texts ENTITY_PIN_TEXTS = {
            "Pin: keep the whole entity as it is when play stops.",
            "Pinned: the whole entity is kept when play stops. Click to unpin.",
            "Kept when play stops by a wider pin; unpin that one to change it.",
            "Pins inside keep part of the whole entity. Click to keep all of it.",
        };

        [[nodiscard]] std::string_view pin_text(const pin_texts &texts, pin_state state) noexcept {
            const usize index = static_cast<usize>(state);
            return index < texts.size() ? texts[index] : texts[0];
        }

        // The pin a value offers in a component the entity got during play: persist_list keeps that component whole.
        constexpr std::string_view ADDED_COMPONENT_PIN_TEXT =
          "Pin: added during play, so this keeps the whole component.";

        /// <summary>
        /// A value's pin text by its state, 'added' where its component is new on the entity since play started
        /// (added_in_play).
        /// </summary>
        [[nodiscard]] std::string_view value_pin_text(pin_state state, bool added) noexcept {
            return added && state == pin_state::OFF ? ADDED_COMPONENT_PIN_TEXT : pin_text(VALUE_PIN_TEXTS, state);
        }

        /// <summary>
        /// A constant given at 100 % in pixels at the tokens' scale, rounded to whole pixels as the metrics are.
        /// </summary>
        [[nodiscard]] f32 scaled_px(f32 base, const kit::token_set &tokens) noexcept {
            return std::round(base * tokens.scale);
        }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        // One or two short lines, each a label with the full explanation on hover.
        using script_note = std::array<std::string_view, 2>;
        constexpr script_note SCRIPTING_UNAVAILABLE_NOTE = {"Scripts can't run:", "no .NET found"};
        constexpr std::string_view SCRIPTING_UNAVAILABLE_HINT = "Install the .NET 10 SDK and start Conjure again.";
        constexpr script_note SCRIPT_NOT_RUNNING_NOTE = {"Not running.", "Only its own values are listed."};

        void note_lines(
          kit::property_section &section,
          const script_note &lines,
          std::string_view hint,
          kit::colour_token colour = kit::colour_token::FAINT
        ) {
            for (const std::string_view line : lines) {
                if (!line.empty()) {
                    section.note(line, colour);
                    (void) kit::tooltip(hint);
                }
            }
        }

        /// <summary>
        /// The two actions directly below the warning. A file picker belongs to the workspace and is opened after
        /// the panels draw. Remove is handled here, just as if the person had used the menu.
        /// </summary>
        enum class missing_action : u8 { NONE, LOCATE, REMOVE };

        [[nodiscard]] missing_action missing_script_actions(
          kit::property_section &section,
          bool playing,
          bool prefab
        ) {
            const kit::token_set &tokens = kit::require_kit().tokens();
            const f32 height = kit::height_of(kit::control_height::SMALL, tokens);
            const kit::rect row = section.place(math::vec2(0.0f, height));
            const f32 half = std::max(0.0f, (row.width() - tokens.px(kit::metric::GAP_ROW)) * 0.5f);
            const kit::rect left{row.min, math::vec2(row.min.x + half, row.max.y)};
            const kit::rect right{math::vec2(row.max.x - half, row.min.y), row.max};
            const std::string_view hint = playing ? "Stop the game first" :
              prefab ? "Changes this scene. Use Apply to change the prefab." : "";
            const kit::disabled_scope stopped(playing);
            const kit::button_props locate = {.label = "Locate", .height = kit::control_height::SMALL, .fill = true};
            const kit::button_props remove = {
              .label = "Remove", .emphasis = kit::tone::ERR, .height = kit::control_height::SMALL, .fill = true,
            };
            const bool found = kit::button(inspector_panel::LOCATE_SCRIPT_KEY, locate, left);
            (void) kit::tooltip(hint);
            const bool removed = kit::button(inspector_panel::REMOVE_SCRIPT_KEY, remove, right);
            (void) kit::tooltip(hint);
            return found ? missing_action::LOCATE : removed ? missing_action::REMOVE : missing_action::NONE;
        }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        /// <summary>
        /// Leaves out the values the class no longer has, but for those every selected object still holds.
        /// </summary>
        void drop_unshared_values(
          script_rows &rows,
          const scripting::script_class_info *type,
          std::string_view fieldsPointer,
          inspector_values &selected
        ) {
            std::vector<std::string> unshared = {};
            for (const core::json::member field : rows.shown.root().members()) {
                if (type != nullptr && type->find_field(field.key) != nullptr) {
                    continue;
                }
                // Its row asks for the same, so the samples are gone through once and not in every frame.
                const auto name = core::str::replace_all(core::str::replace_all(field.key, "~", "~0"), "/", "~1");
                if (selected.difference(std::format("{}/{}", fieldsPointer, name)).missing) {
                    unshared.emplace_back(field.key);
                }
            }
            for (const std::string &name : unshared) {
                (void) rows.shown.erase(name);
            }
        }
#endif

        /// <summary>
        /// One script of several is an edit of the component. Its slot identifies it even when every entry has the
        /// same class. The last script and every other kind of component use the registered name for removal.
        /// </summary>
        void remove_inspected_entry(
          editor_context &context,
          const core::uuid &guid,
          std::string_view typeName,
          const core::json::document *value,
          std::optional<usize> scriptEntry
        ) {
            if (scriptEntry.has_value() && value != nullptr && value->root()["scripts"].size() > 1) {
                const core::json::value scripts = value->root()["scripts"];
                core::json::document kept = core::json::document::array();
                for (usize index = 0; index < scripts.size(); ++index) {
                    if (index != *scriptEntry) {
                        kept.push_back(scripts[index]);
                    }
                }
                core::json::document edited = *value;
                edited.set("scripts", kept);
                support::fire_command(
                  context,
                  "component.set",
                  core::json::object({{"entity", guid.to_string()}, {"path", std::string(typeName)}, {"value", edited}})
                );
                return;
            }
            support::fire_command(
              context,
              "component.remove",
              core::json::object({{"entity", guid.to_string()}, {"type", std::string(typeName)}})
            );
        }

        /// <summary>
        /// Lines stacked down a block at explicit rectangles (take), and the kit's layout host for a widget measured
        /// in it (place: a banner across the block).
        /// </summary>
        class block_lines final : public kit::layout_host {
            private:
                f32 mLeft = 0.0f;
                f32 mRight = 0.0f;
                f32 mCursor = 0.0f;
                f32 mGap = 0.0f;

            public:
                block_lines(f32 left, f32 right, f32 top, f32 gap) :
                    mLeft(left),
                    mRight(std::max(left, right)),
                    mCursor(top),
                    mGap(gap) {}

                ~block_lines() override = default;

            public:
                /// <summary>
                /// The next line, 'height' tall across the block; the next one starts the gap below it.
                /// </summary>
                [[nodiscard]] kit::rect take(f32 height) {
                    const kit::rect line{math::vec2(mLeft, mCursor), math::vec2(mRight, mCursor + height)};
                    mCursor += height + mGap;
                    return line;
                }

                [[nodiscard]] kit::rect place(const math::vec2 &size) override {
                    kit::rect line = take(std::max(0.0f, size.y));
                    if (size.x > 0.0f && size.x < line.width()) {
                        line.max.x = line.min.x + size.x;
                    }
                    return line;
                }
        };

        /// <summary>
        /// A passive widget of the kit at 'bounds' that takes no hover and no focus: it reserves the space of a block
        /// drawn at explicit rectangles (the layout cursor ends below it) and records it under its key.
        /// </summary>
        void reserve_block(std::string_view key, const kit::rect &bounds) {
            kit::widget_options options = {};
            options.kind = kit::widget_kind::CONTAINER;
            options.interactive = false;
            options.hoverable = false;
            options.focusable = false;
            kit::widget_scope scope(key, bounds, options);
            scope.describe(
              kit::colour_token::CLEAR,
              kit::colour_token::CLEAR,
              kit::colour_token::CLEAR,
              kit::type_role::BODY
            );
        }

        /// <summary>
        /// The entity pin (editor UX round 2, item 12: the icon alone, without the word "Entity"): a compact value
        /// button of the pin, plain with the outline pin while nothing keeps the whole entity (pins inside it
        /// included), in the persist tone while its own pin or an ancestor's with children keeps it, its pin filled for
        /// its own; named by its state's text.
        /// </summary>
        [[nodiscard]] kit::button_props entity_pin_props(pin_state state, std::string_view name) noexcept {
            const bool lit = state == pin_state::PINNED || state == pin_state::COVERED;
            return kit::button_props{
              .icon = state == pin_state::PINNED ? "persist.pin" : "persist.pin.outline",
              .name = name,
              .emphasis = lit ? kit::tone::PERSIST : kit::tone::NONE,
              .height = kit::control_height::REGULAR,
              .iconSize = kit::metric::PIN_ICON,
              .compact = true,
            };
        }

        /// <summary>
        /// The settings button: an icon button of the "more" glyph, named "Inspector settings".
        /// </summary>
        [[nodiscard]] kit::icon_button_props settings_props() noexcept {
            return kit::icon_button_props{.icon = SETTINGS_ICON, .label = SETTINGS_TEXT};
        }

        /*-------------------------------------------------------------------*/
        // Pins

        /// <summary>
        /// True when 'pointer' is 'prefix' or lies below it ("/position/0" below "/position").
        /// </summary>
        [[nodiscard]] bool pointer_within(std::string_view pointer, std::string_view prefix) noexcept {
            if (!pointer.starts_with(prefix)) {
                return false;
            }
            return pointer.size() == prefix.size() || pointer[prefix.size()] == '/';
        }

        /// <summary>
        /// True when 'ancestor' is a strict ancestor of 'entity'.
        /// </summary>
        [[nodiscard]] bool is_below(const scene::scene &scene, ecs::entity entity, ecs::entity ancestor) noexcept {
            ecs::entity current = scene.tree().parent_of(entity);
            for (u32 depth = 0; !current.is_null() && depth < scene::MAX_HIERARCHY_DEPTH; ++depth) {
                if (current == ancestor) {
                    return true;
                }
                current = scene.tree().parent_of(current);
            }
            return false;
        }

        /// <summary>
        /// What the play session keeps of an entity: PINNED by an entity pin of its own, COVERED by an ancestor's pin
        /// with children, PARTIAL by pins on its components or fields, OFF otherwise.
        /// </summary>
        [[nodiscard]] pin_state entity_pin_state(editor_context &context, const core::uuid &guid) {
            const std::span<const persist_entry> entries = context.play().persisted().entries();
            const scene::scene &scene = context.scene();
            const ecs::entity entity = scene.find_guid(guid);
            bool partial = false;
            for (const persist_entry &entry : entries) {
                if (entry.entity == guid) {
                    if (entry.scope == persist_scope::ENTITY) {
                        return pin_state::PINNED;
                    }
                    partial = true;
                }
            }
            for (const persist_entry &entry : entries) {
                if (entry.scope != persist_scope::ENTITY || !entry.children || entry.entity == guid) {
                    continue;
                }
                const ecs::entity root = scene.find_guid(entry.entity);
                if (!root.is_null() && !entity.is_null() && is_below(scene, entity, root)) {
                    return pin_state::COVERED;
                }
            }
            return partial ? pin_state::PARTIAL : pin_state::OFF;
        }

        [[nodiscard]] pin_state component_pin_state(
          editor_context &context,
          const core::uuid &guid,
          pin_state entityState,
          std::string_view component
        ) {
            if (entityState == pin_state::PINNED || entityState == pin_state::COVERED) {
                return pin_state::COVERED;
            }
            bool partial = false;
            for (const persist_entry &entry : context.play().persisted().entries()) {
                if (entry.entity != guid || entry.component != component) {
                    continue;
                }
                if (entry.scope == persist_scope::COMPONENT) {
                    return pin_state::PINNED;
                }
                partial = true;
            }
            return partial ? pin_state::PARTIAL : pin_state::OFF;
        }

        [[nodiscard]] pin_state field_pin_state(
          editor_context &context,
          const core::uuid &guid,
          pin_state componentState,
          std::string_view component,
          std::string_view pointer
        ) {
            if (componentState == pin_state::PINNED || componentState == pin_state::COVERED) {
                return pin_state::COVERED;
            }
            pointer = access::pin_pointer(component, pointer);
            pin_state state = pin_state::OFF;
            for (const persist_entry &entry : context.play().persisted().entries()) {
                if (entry.entity != guid || entry.scope != persist_scope::FIELD || entry.component != component) {
                    continue;
                }
                if (entry.pointer == pointer) {
                    return pin_state::PINNED;
                }
                if (pointer_within(pointer, entry.pointer)) {
                    state = pin_state::COVERED;
                } else if (state == pin_state::OFF && pointer_within(entry.pointer, pointer)) {
                    state = pin_state::PARTIAL;
                }
            }
            return state;
        }

        void pin_or_warn(editor_context &context, persist_request request) {
            request.clientId = 0;
            const core::result<persist_pin_result> pinned = context.play().pin(request);
            if (!pinned.has_value()) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR, "{}",
                  support::failure_text("Couldn't pin this item.", pinned.get_error().message())
                );
            }
        }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        /// <summary>
        /// True when a pin keeps an item of the list at 'list', or a part of one, whose index is in ['first', 'end').
        /// </summary>
        [[nodiscard]] bool pins_items(
          editor_context &context,
          const core::uuid &guid,
          std::string_view component,
          std::string_view list,
          usize first,
          usize end
        ) {
            for (const persist_entry &pin : context.play().persisted().entries()) {
                if (pin.entity != guid || pin.component != component || pin.scope != persist_scope::FIELD ||
                  !pointer_within(pin.pointer, list) || pin.pointer.size() == list.size()) {
                    continue;
                }
                const auto rest = std::string_view(pin.pointer).substr(list.size() + 1);
                usize item = 0;
                const auto parsed = std::from_chars(rest.data(), rest.data() + rest.size(), item);
                if (parsed.ec == std::errc() && item >= first && item < end) {
                    return true;
                }
            }
            return false;
        }

        /// <summary>
        /// A list of a shared script whose items were taken out or moved. Its place is given below the script's fields,
        /// which stand at another path on each object.
        /// </summary>
        struct moved_items {
            std::string path = {};
            std::string pointer = {};
            usize first = 0;
            usize end = 0;
            std::vector<core::uuid> objects = {};
        };

        /// <summary>
        /// Keeps the whole list, with its new order, on each object that had one of these items pinned.
        /// </summary>
        void pin_moved_items(
          editor_context &context,
          const inspector_selection &selection,
          const script_key &script,
          const moved_items &moved
        ) {
            std::vector<persist_request> requests = {};
            for (const core::uuid &object : moved.objects) {
                const std::optional<usize> index = selection.script_index(context, object, script);
                if (!index.has_value()) {
                    continue;
                }
                const std::string list = std::format("/scripts/{}/fields{}", *index, moved.pointer);
                if (pins_items(context, object, SCRIPT_SECTION, list, moved.first, moved.end)) {
                    persist_request request = {};
                    request.entity = context.scene().find_guid(object);
                    request.path = std::format("{}.scripts[{}].fields{}", SCRIPT_SECTION, *index, moved.path);
                    requests.push_back(std::move(request));
                }
            }
            for (const auto &error : context.play().pin_many(requests)) {
                CONJURE_LOG_WARN(LOG_EDITOR, "{}", support::failure_text("Couldn't pin this item.", error.message()));
            }
        }
#endif

        void unpin_or_warn(editor_context &context, const persist_unpin_request &request) {
            const core::result<usize> removed = context.play().unpin(request);
            if (!removed.has_value()) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR, "{}",
                  support::failure_text("Couldn't unpin this item.", removed.get_error().message())
                );
            }
        }

        /// <summary>
        /// True for a component the entity did not have when play started, though the entity itself was there: any pin
        /// in it keeps the whole component (persist_list::pin). An entity created during play is kept whole instead,
        /// which its block says.
        /// </summary>
        [[nodiscard]] bool added_in_play(
          const editor_context &context,
          const core::uuid &guid,
          ecs::component_id component
        ) noexcept {
            const scene::scene_snapshot *snapshot = context.play().snapshot();
            return snapshot != nullptr && snapshot->contains(guid) && !snapshot->has_component(guid, component);
        }

        /// <summary>
        /// Pins what 'state' says is not pinned yet, or unpins it: a FIELD pin at 'path' when it is not empty, else a
        /// COMPONENT pin of 'component' when that is not empty, else the ENTITY pin. A COVERED target is never pressed.
        /// </summary>
        void toggle_pin(
          editor_context &context,
          const core::uuid &guid,
          pin_state state,
          std::string_view component,
          std::string_view path
        ) {
            if (state == pin_state::COVERED) {
                return;
            }
            if (state == pin_state::PINNED) {
                persist_unpin_request request = {};
                request.entity = guid;
                request.component = path.empty() ? std::string(component) : std::string();
                request.path = std::string(path);
                unpin_or_warn(context, request);
                return;
            }
            persist_request request = {};
            request.entity = context.scene().find_guid(guid);
            request.component = path.empty() ? std::string(component) : std::string();
            request.path = std::string(path);
            pin_or_warn(context, std::move(request));
        }

        /// <summary>
        /// The components of a vector field at 'pointer' a pin keeps one by one (bit k: "/k" is pinned or covered by a
        /// pin of its own): asked only while the field is kept in part (PARTIAL), the persisted mark of each such
        /// component (editor UX round 2, item 14f).
        /// </summary>
        [[nodiscard]] u8 persisted_components(
          editor_context &context,
          const core::uuid &guid,
          pin_state componentState,
          std::string_view component,
          std::string_view pointer
        ) {
            u8 bits = 0;
            for (u32 index = 0; index < AXIS_NAMES.size(); ++index) {
                const std::string part = std::format("{}/{}", pointer, index);
                const pin_state state = field_pin_state(context, guid, componentState, component, part);
                if (state == pin_state::PINNED || state == pin_state::COVERED) {
                    bits = static_cast<u8>(bits | (1u << index));
                }
            }
            return bits;
        }

        /// <summary>
        /// Toggles the pin of what a row's pin press names (item 14d, 14e): the field whole, or one component of its
        /// vector, the property path of a reflected vector's component its axis ("transform.position.y", pointer
        /// "/position/1"), of a script's number list its index ("fields.dir[1]"). A component a wider pin keeps is
        /// COVERED, so the press does nothing.
        /// </summary>
        void toggle_field_pin(
          editor_context &context,
          const core::uuid &guid,
          pin_state componentState,
          std::string_view component,
          const property_field &field
        ) {
            if (!field.component.has_value() || *field.component >= AXIS_NAMES.size()) {
                const pin_state state = field_pin_state(context, guid, componentState, component, field.pointer);
                toggle_pin(context, guid, state, component, field.path);
                return;
            }
            const u32 index = *field.component;
            const std::string pointer = std::format("{}/{}", field.pointer, index);
            const std::string path = field.field != nullptr ?
              std::format("{}.{}", field.path, AXIS_NAMES[index]) :
              std::format("{}[{}]", field.path, index);
            const pin_state state = field_pin_state(context, guid, componentState, component, pointer);
            toggle_pin(context, guid, state, component, path);
        }

        /// <summary>
        /// What the Entity section's pin keeps of the entity's own settings (item 13a): COVERED while an entity pin
        /// (its own or an ancestor's with children) keeps the entity, PINNED when a component pin keeps each of
        /// 'settings', PARTIAL when some are kept or a field inside one is, OFF otherwise.
        /// </summary>
        [[nodiscard]] pin_state settings_pin_state(
          editor_context &context,
          const core::uuid &guid,
          pin_state entityState,
          std::span<const std::string> settings
        ) {
            if (entityState == pin_state::PINNED || entityState == pin_state::COVERED) {
                return pin_state::COVERED;
            }
            usize pinned = 0;
            bool partial = false;
            for (const std::string &component : settings) {
                const pin_state state = component_pin_state(context, guid, entityState, component);
                if (state == pin_state::PINNED) {
                    ++pinned;
                } else if (state == pin_state::PARTIAL) {
                    partial = true;
                }
            }
            if (!settings.empty() && pinned == settings.size()) {
                return pin_state::PINNED;
            }
            return pinned > 0 || partial ? pin_state::PARTIAL : pin_state::OFF;
        }

        /// <summary>
        /// The Entity section pin's press: from PINNED it unpins each of 'settings'; from OFF or PARTIAL it pins each
        /// one not pinned yet (a component pin takes the field pins inside it). COVERED is never pressed; a pin that
        /// promotes to the whole entity (one created in play) ends the press.
        /// </summary>
        void toggle_settings_pin(
          editor_context &context,
          const core::uuid &guid,
          pin_state state,
          std::span<const std::string> settings
        ) {
            if (state == pin_state::COVERED) {
                return;
            }
            for (const std::string &component : settings) {
                const pin_state entityState = entity_pin_state(context, guid);
                if (entityState == pin_state::PINNED || entityState == pin_state::COVERED) {
                    return;
                }
                const pin_state current = component_pin_state(context, guid, entityState, component);
                if (state == pin_state::PINNED) {
                    if (current == pin_state::PINNED) {
                        toggle_pin(context, guid, current, component, {});
                    }
                } else if (current != pin_state::PINNED) {
                    toggle_pin(context, guid, current, component, {});
                }
            }
        }

        /// <summary>
        /// The Entity section pin's accessible name and tooltip: "Persist the entity's settings (name, layer)",
        /// listing what it acts on by the components' names, "Stop persisting the entity's settings" while PINNED.
        /// </summary>
        [[nodiscard]] std::string settings_pin_text(pin_state state, std::span<const std::string> settings) {
            if (state == pin_state::PINNED) {
                return std::string(SETTINGS_PIN_PINNED_TEXT);
            }
            if (state == pin_state::COVERED) {
                return std::string(SETTINGS_PIN_COVERED_TEXT);
            }
            std::string names = {};
            for (const std::string &component : settings) {
                if (!names.empty()) {
                    names += ", ";
                }
                std::string name = std::string(display::component_name(component));
                std::replace(name.begin(), name.end(), '_', ' ');
                names += name;
            }
            return std::format("Persist the entity's settings ({})", names);
        }

        /// <summary>
        /// True for the components the scene keeps, which Add component never offers (code sweep F087): the guid,
        /// the parent link, the children cache and the prefab markers. entity.set_parent and the prefab commands
        /// change them: component.add refuses the parent link, a guid it adds can never be removed, and a prefab
        /// marker added by hand links the entity to no instance.
        /// </summary>
        [[nodiscard]] bool scene_managed_component(const scene::scene &scene, ecs::component_id id) noexcept {
            const scene::scene_component_ids &ids = scene.ids();
            return id == ids.guid || id == ids.parent || id == ids.children || id == ids.prefabInstance ||
              id == ids.prefabLink;
        }

        struct component_choice {
            std::string_view registered = {};
            std::string_view group = {};
            std::string title = {};
            bool shared = false;
            i32 rank = 0;
            const std::string *script = nullptr;
        };

        /// <summary>Keep search by section title and module even when a group uses shorter names.</summary>
        [[nodiscard]] std::vector<component_choice> component_choices(
          editor_context &context,
          const core::uuid &guid,
          std::string_view filter,
          const script_attachment *scripts
        ) {
            scene::scene &scene = context.scene();
            const ecs::entity entity = scene.find_guid(guid);
            std::vector<component_choice> rows = {};
            std::unordered_map<std::string, usize> counts = {};
            for (const ecs::component_info &info : context.components().types()) {
                if (!access::is_editable(info) || info.id == scene.ids().disabled ||
                    scene_managed_component(scene, info.id)) {
                    continue;
                }
                const auto registered = info.name.view();
                if (registered == sprite_rows::ANIMATION || registered == "conjure.scripting.script_component") {
                    continue;
                }
                const auto group = info.menuGroup.view();
                const std::string full = display::component_title(registered);
                const std::string title = info.menuTitle.is_null() ? full : info.menuTitle.to_string();
                // Count even a type already present. Its namesake still needs the disambiguating detail.
                ++counts[title];
                if (!entity.is_null() && scene.world().has_raw(entity, info.id)) {
                    continue;
                }
                // An exact module name still finds its types, including Physics finding the Collider group.
                const auto module = display::component_name(registered.substr(0, registered.rfind('.')));
                i32 rank = 0;
                if (!filter.empty() && !core::str::istarts_with(title, filter)) {
                    if (core::str::icontains_unicode(title, filter)) {
                        rank = 1;
                    } else if (core::str::icontains_unicode(group, filter) ||
                               core::str::icontains_unicode(full, filter) || core::str::iequals(module, filter)) {
                        rank = 2;
                    } else {
                        continue;
                    }
                }
                rows.push_back({registered, group, title, false, rank});
            }
            if (scripts) {
                for (const auto &name : scripts->classes) {
                    const auto title = display::script_title(name);
                    ++counts[title];
                    i32 rank = 0;
                    if (!filter.empty() && !core::str::istarts_with(title, filter)) {
                        if (core::str::icontains_unicode(title, filter)) {
                            rank = 1;
                        } else if (core::str::icontains_unicode("Scripts", filter) ||
                                   core::str::icontains_unicode(name, filter)) {
                            rank = 2;
                        } else {
                            continue;
                        }
                    }
                    rows.push_back({name, "Scripts", title, false, rank, &name});
                }
            }
            for (auto &row : rows) {
                row.shared = counts[row.title] > 1;
            }
            std::sort(rows.begin(), rows.end(), [filter](const component_choice &a, const component_choice &b) {
                if (filter.empty() && a.group != b.group) {
                    return a.group < b.group;
                }
                return std::tie(a.rank, a.title, a.registered) < std::tie(b.rank, b.title, b.registered);
            });
            return rows;
        }

        /// <summary>
        /// True for the components a COMPONENT or FIELD pin can keep (persist_list refuses the others): not the guid,
        /// the parent link or the disabled tag, which belong to the entity, and only editable types.
        /// </summary>
        [[nodiscard]] bool pinnable_component(const scene::scene &scene, ecs::component_id id) noexcept {
            const scene::scene_component_ids &ids = scene.ids();
            if (id == ids.guid || id == ids.parent || id == ids.disabled) {
                return false;
            }
            const ecs::component_registry &registry = scene.world().registry();
            return registry.is_registered(id) && access::is_editable(registry.info(id));
        }

        [[nodiscard]] std::string switch_hint(std::string_view title, bool enabled) {
            return enabled ? std::format("Enabled: click to switch {} off", title) :
              std::format("Off: click to switch {} on", title);
        }

        [[nodiscard]] std::string_view switch_all_hint(bool enables) noexcept {
            return enables ? "Enable on all selected objects" : "Disable on all selected objects";
        }

        void toggle_switch(
          editor_context &context,
          const core::uuid &guid,
          std::string_view typeName,
          bool enabled,
          std::optional<usize> script = std::nullopt
        ) {
            auto args = core::json::object({{"entity", guid.to_string()}, {"type", typeName}, {"enabled", !enabled}});
            if (script.has_value()) {
                args.set("script", static_cast<u32>(*script));
            }
            support::fire_command(context, "component.set_enabled", std::move(args));
        }

        /*-------------------------------------------------------------------*/
        // Change markers

        /// <summary>
        /// True when the live component differs from the snapshot of play.start, or did not exist then (the entity or
        /// the component is new in play).
        /// </summary>
        [[nodiscard]] bool differs_from_snapshot(
          editor_context &context,
          std::string_view component,
          const core::json::document &live,
          const std::optional<core::json::document> &before
        ) {
            return !before.has_value() || !same_as_edited(context, component, live.root(), before->root());
        }

        /// <summary>
        /// True when play changed the value at 'pointer' of the live component (changed_from_edited), and for every
        /// value of a component without a snapshot: it is new in play. An open section's header leaves the dot to its
        /// rows (3.16.12), so they say it.
        /// </summary>
        [[nodiscard]] bool field_changed(
          editor_context &context,
          std::string_view component,
          const core::json::document &live,
          const std::optional<core::json::document> &before,
          std::string_view pointer
        ) {
            return !before.has_value() || changed_from_edited(context, component, live, *before, pointer);
        }

        /// <summary>
        /// True for a property path a FIELD pin can keep. A script entry's class, hash and started and created flags
        /// are not values: only its fields are (the path ".scripts[i].fields" and below).
        /// </summary>
        [[nodiscard]] bool pinnable_field(std::string_view component, std::string_view pointer) noexcept {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            if (component != scripting::SCRIPT_COMPONENT_NAME) {
                return true;
            }
            constexpr std::string_view SCRIPTS = "/scripts/";
            if (!pointer.starts_with(SCRIPTS)) {
                return false;
            }
            const std::string_view rest = pointer.substr(SCRIPTS.size());
            const usize slash = rest.find('/');
            if (slash == 0 || slash == std::string_view::npos) {
                return false;
            }
            return pointer_within(rest.substr(slash), "/fields");
#else
            (void) component;
            (void) pointer;
            return true;
#endif
        }

        // Revert keeps the root's name and local transform. Apply can take the name, rotation
        // and scale too. Placing a copy elsewhere in the scene is not a reason to write the file.
        [[nodiscard]] bool changed_prefab_root(
          const scene::scene &level, ecs::entity root, const scene::prefab_asset *source
        ) {
            if (source == nullptr || !source->archive || source->archive->entity_count() == 0) {
                return true;   // an unloaded prefab can still be loaded by Apply
            }
            scene::name name = {};
            const auto title = source->archive->component_bytes(0, level.ids().name);
            if (title.size() == sizeof(name)) {
                std::memcpy(&name, title.data(), sizeof(name));
            }
            if (level.name_of(root) != name.value) {
                return true;
            }
            scene::local_transform pose = {};
            const auto local = source->archive->component_bytes(0, level.ids().localTransform);
            if (local.size() == sizeof(pose)) {
                std::memcpy(&pose, local.data(), sizeof(pose));
            }
            const auto placed = level.local_transform_of(root).value_or(math::transform{});
            return placed.scale != pose.scale ||
              (placed.rotation != pose.rotation && placed.rotation != -pose.rotation);
        }

        /// <summary>
        /// The asset path of a prefab instance's prefab as people read it ("prefabs/cell" of
        /// "prefabs/cell.prefab.json"), or its guid shortened where the asset database does not know it.
        /// </summary>
        [[nodiscard]] std::string prefab_text(editor_context &context, const core::uuid &prefab) {
            constexpr std::string_view EXTENSION = ".prefab.json";
            if (const assets::asset_database *database = context.asset_database(); database != nullptr) {
                if (const std::optional<assets::asset_record> record = database->find(prefab); record.has_value()) {
                    std::string_view path = record->relativePath;
                    if (path.ends_with(EXTENSION)) {
                        path.remove_suffix(EXTENSION.size());
                    }
                    if (!path.empty()) {
                        return std::string(path);
                    }
                }
            }
            return display::short_guid(prefab.to_string());
        }

        /// <summary>
        /// Names an entity reference by the name of the entity of 'scene' its guid finds; nullopt for a guid that names
        /// none. The function holds 'scene' by reference.
        /// </summary>
        [[nodiscard]] entity_name_fn entity_names(const scene::scene &scene) {
            return [&scene](std::string_view reference) -> std::optional<std::string> {
                const std::optional<core::uuid> parsed = core::uuid::parse(reference);
                const ecs::entity target = parsed.has_value() ? scene.find_guid(*parsed) : ecs::entity{};
                if (target.is_null()) {
                    return std::nullopt;
                }
                return std::string(scene.name_of(target).view());
            };
        }

        /// <summary>
        /// Both the row at rest and the open list use the Hierarchy's icon precedence.
        /// </summary>
        [[nodiscard]] std::optional<object_choice> object_in_scene(
          const editor_context &context,
          const hierarchy_panel::icon_components &icons,
          u64 handle,
          std::string_view expected
        ) {
            const scene::scene &scene = context.scene();
            ecs::entity target = ecs::entity::from_u64(handle);
            if (target.is_null()) {
                const auto guid = core::uuid::parse(expected);
                if (!guid || guid->is_null()) {
                    return std::nullopt;
                }
                target = scene.find_guid(*guid);
            }
            if (!scene.contains(target)) {
                return std::nullopt;
            }
            const auto guid = scene.guid_of(target);
            if (!guid || (!expected.empty() && core::uuid::parse(expected) != guid)) {
                return std::nullopt;
            }
            hierarchy_row row = {};
            row.entity = target;
            if (!scene.tree().children_of(target).empty()) {
                row.flags |= hierarchy_row_flags::HAS_CHILDREN;
            }
            if (scene.world().has_raw(target, scene.ids().prefabInstance)) {
                row.flags |= hierarchy_row_flags::PREFAB_INSTANCE;
            }
            auto icon = hierarchy_panel::type_icon(context, row, icons);
            const auto name = scene.name_of(target).view();
            return object_choice{
              .handle = target.to_u64(),
              .guid = guid->to_string(),
              .name = name.empty() ? "Unnamed" : std::string(name),
              .icon = icon.empty() ? "component.transform" : icon,
            };
        }

        /// <summary>
        /// Unfiltered scene order includes children of closed groups. Build paths only for ambiguous names.
        /// </summary>
        [[nodiscard]] std::vector<object_choice> object_list_for(
          const scene::scene &scene,
          const object_source &source
        ) {
            std::vector<object_choice> options = {};
            for (const auto &root : scene.roots()) {
                scene.tree().for_each_in_subtree(root.entity, [&](ecs::entity item) {
                    if (auto choice = source.resolve(item.to_u64(), {})) {
                        options.push_back(std::move(*choice));
                    }
                });
            }
            std::unordered_map<std::string_view, usize> counts = {};
            for (const auto &option : options) {
                ++counts[option.name];
            }
            struct occurrence {
                usize count = 0;
                usize ordinal = 0;
            };
            std::unordered_map<std::string_view, std::unordered_map<std::string, occurrence>> namesakes = {};
            for (auto &option : options) {
                if (counts[option.name] == 1) {
                    continue;
                }
                auto parent = scene.tree().parent_of(ecs::entity::from_u64(option.handle));
                while (!parent.is_null()) {
                    const auto name = scene.name_of(parent).view();
                    if (!option.parent.empty()) {
                        option.parent.insert(0, " / ");
                    }
                    option.parent.insert(0, name.empty() ? std::string_view("Unnamed") : name);
                    parent = scene.tree().parent_of(parent);
                }
                ++namesakes[option.name][option.parent].count;
            }
            // Identical paths (including roots) keep their original order, even when search hides a sibling.
            for (auto &option : options) {
                const auto group = namesakes.find(option.name);
                if (group != namesakes.end()) {
                    auto &same = group->second[option.parent];
                    if (same.count > 1) {
                        option.parent += std::format("{}({})", option.parent.empty() ? "" : " ", ++same.ordinal);
                    }
                }
            }
            return options;
        }

        /// <summary>
        /// Names an asset reference by the file name of its asset path ("crate.png" of "textures/crate.png"), from the
        /// asset database; nullopt for a guid it does not know, or without one (editor UX round 2, item 13).
        /// </summary>
        [[nodiscard]] asset_name_fn asset_names(editor_context &context) {
            const assets::asset_database *database = context.asset_database();
            return [database](std::string_view reference) -> std::optional<std::string> {
                const std::optional<core::uuid> parsed = core::uuid::parse(reference);
                if (database == nullptr || !parsed.has_value()) {
                    return std::nullopt;
                }
                const std::optional<assets::asset_record> record = database->find(*parsed);
                if (!record.has_value()) {
                    return std::nullopt;
                }
                const std::string_view path = record->relativePath;
                const usize slash = path.find_last_of("/\\");
                const std::string_view file = slash == std::string_view::npos ? path : path.substr(slash + 1);
                if (file.empty()) {
                    return std::nullopt;
                }
                return std::string(file);
            };
        }

        /// <summary>
        /// Finds an asset's kind in the asset database (asset_kind); a clip's icon is a sound's until 'clips' has
        /// read that it is music, as its tile's in the Assets panel. An asset without a record is missing, and one
        /// whose file is gone, also where another asset's file is at its path now. The function holds both by
        /// reference.
        /// </summary>
        [[nodiscard]] asset_kind_fn asset_kinds(editor_context &context, clip_kinds &clips) {
            return [&context, &clips](std::string_view reference) {
                asset_kind kind = {};
                kind.icon = look_of_asset({}).icon;
                const assets::asset_database *database = context.asset_database();
                const std::optional<core::uuid> parsed = core::uuid::parse(reference);
                if (database == nullptr || !parsed.has_value()) {
                    return kind;
                }
                const std::optional<assets::asset_record> record = database->find(*parsed);
                if (!record.has_value()) {
                    kind.missing = true;
                    return kind;
                }
                kind.missing = record->status == assets::asset_record_status::MISSING_SOURCE;
                const assets::asset_type_desc *type = database->types().find(record->type);
                kind.type = type != nullptr ? type->name : std::string(asset_type_of_importer(record->importerId));
                kind.icon = look_of_asset(kind.type).icon;
                const bool clip = kind.icon == SOUND_TILE_ICON;
                if (clip && clips.kind_of(context, record->id, record->settingsHash, record->payloadHash) ==
                  clip_kind_shown::MUSIC) {
                    kind.icon = MUSIC_TILE_ICON;
                }
                return kind;
            };
        }

        /// <summary>
        /// The quiet line under the components of several objects: how many components not all of them have.
        /// </summary>
        void draw_omitted_line(std::string_view text, const kit::property_grid &grid) {
            const kit::kit_context &kit = kit::require_kit();
            const kit::token_set &tokens = kit.tokens();
            const f32 side = tokens.px(kit::metric::PAD_CONTROL);
            const f32 height = tokens.px(kit::metric::CONTROL_HEIGHT);
            const f32 top = kit::layout_cursor().y;
            const f32 right = grid.left() + grid.width();
            reserve_block("omitted_components", {{grid.left(), top}, {right, top + height}});
            const kit::layout_guard below;
            kit::label(
              {text, kit::type_role::CAPTION, kit::colour_token::FAINT},
              kit::rect{{grid.left() + side, top}, {std::max(grid.left() + side, right - side), top + height}}
            );
        }

        void scene_heading(std::string_view title, const kit::property_grid &grid) {
            const auto &tokens = kit::require_kit().tokens();
            const f32 side = tokens.px(kit::metric::PAD_CONTROL);
            const f32 size = tokens.px(kit::metric::ICON);
            const f32 height = tokens.px(kit::metric::CONTROL_HEIGHT) + 2.0f * side;
            const f32 top = kit::layout_cursor().y;
            const kit::rect heading = {{grid.left(), top}, {grid.left() + grid.width(), top + height}};
            reserve_block("scene_heading", heading);
            const kit::layout_guard below;
            const math::vec2 icon(heading.min.x + side, heading.centre().y - size * 0.5f);
            kit::painter::window().icon("entity.scene", icon, size, kit::colour_token::STRONG);
            const f32 start = icon.x + size + tokens.px(kit::metric::GAP_ICON_TEXT);
            kit::label(
              {title, kit::type_role::HEADING, kit::colour_token::STRONG},
              kit::rect{{start, top}, {std::max(start, heading.max.x - side), heading.max.y}}
            );
        }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        struct scene_sky {
            ecs::entity entity = {};
            core::uuid guid = {};
            assets::asset_id image = {};
            f32 brightness = 1.0f;
            f32 radians = 0.0f;
        };

        // Match renderer_subsystem's extraction order and switch filtering. Never hold a component pointer
        // across a command, which can move the entire archetype.
        [[nodiscard]] scene_sky active_sky(scene::scene &scene) {
            scene_sky sky = {};
            scene.world().view<const renderer::environment_component>()
              .without<scene::disabled>()
              .without<scene::inactive>()
              .for_each([&](ecs::entity entity, const renderer::environment_component &value) {
                  if (sky.entity.is_null()) {
                      sky.entity = entity;
                      sky.guid = scene.guid_of(entity).value_or(core::uuid{});
                      sky.image = value.environment.id();
                      sky.brightness = value.intensity;
                      sky.radians = value.rotationRadians;
                  }
              });
            return sky;
        }

        void edit_sky(
          editor_context &context,
          const scene_sky &target,
          std::string_view field,
          const core::json::document &value
        ) {
            const auto now = active_sky(context.scene());
            if (now.entity != target.entity || now.guid != target.guid || !context.selection().scene_selected()) {
                return;
            }
            if (target.entity.is_null()) {
                const auto settings = core::json::object({{field, value}});
                support::fire_command(context, "entity.create", core::json::object({
                  {"name", "Environment"}, {"components", core::json::object({{"environment", settings}})},
                }));
            } else if (!target.guid.is_null()) {
                support::fire_command(context, "component.set", core::json::object({
                  {"entity", target.guid.to_string()}, {"path", std::format("environment.{}", field)}, {"value", value},
                }));
            }
        }

        void sky_picture(
          editor_context &context,
          kit::property_section &section,
          const scene_sky &sky,
          asset_picker &picker,
          const asset_kind_fn &kind
        ) {
            const kit::property_row row(section, "/environment", {
              .label = "Sky", .hint = "The sky picture and its light. Clear it to use grey.", .lines = 2,
            });
            auto bounds = row.line(0);
            bounds.max = row.line(1).max;
            std::string value = sky.image.is_null() ? std::string() : sky.image.to_string();
            const auto name = asset_names(context)(value);
            kit::asset_slot_props props = {};
            props.placeholder = "None";
            props.icon = look_of_asset(asset_picker::ENVIRONMENT).icon;
            props.missing = !value.empty() && (!name || kind(value).missing);
            if (name) {
                props.display = *name;
            }
            if (const auto dragged = kit::dragged_tile()) {
                props.takesDrop = kind(*dragged).type == asset_picker::ENVIRONMENT;
                props.refusal = "Choose an environment image.";
            }
            const auto edit = picker.draw(
              "value", value, props, bounds, {.type = asset_picker::ENVIRONMENT, .sky = true}
            );
            if (edit == asset_picker::change::NONE) {
                return;
            }
            const auto id = value.empty() ? std::optional(core::uuid{}) : core::uuid::parse(value);
            if (!id || *id == sky.image) {
                return;
            }
            if (!id->is_null()) {
                const auto *database = context.asset_database();
                const auto record = database ? database->find(*id) : std::nullopt;
                if (!record || record->status != assets::asset_record_status::OK ||
                    kind(value).type != asset_picker::ENVIRONMENT) {
                    return;
                }
            }
            // A native asset reference uses JSON null for an unbound field, including on Undo.
            const auto image = id->is_null() ? core::json::init_value(nullptr) : core::json::init_value(value);
            edit_sky(context, sky, "environment", image.to_document());
        }
#endif
    }

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
    // Scene structure alone misses a component switched on or off by a script. The world's observers see that
    // too, including changes in additive levels. They own this cache, so replacing the engine expires the panel's
    // weak reference even if the new world occupies the very same address.
    struct listener_watch {
        ecs::world *owner = nullptr;
        ecs::component_id listener = {};
        std::vector<ecs::observer_id> observers = {};
        bool dirty = true;
        bool any = false;
        bool active = false;
        bool editing = false;
        u64 revision = 0;
        u64 offer = 0;
        ecs::entity camera = {};

        void detach() const {
            for (const auto id : observers) {
                owner->unobserve(id);
            }
        }

        static std::shared_ptr<listener_watch> attach(editor_context &context, ecs::component_id type) {
            auto watch = std::make_shared<listener_watch>();
            watch->owner = &context.world();
            watch->listener = type;
            const auto &ids = context.scene().ids();
            const auto off = context.components().info(type).offTag;
            const auto cameraId = context.components().find(core::string_id("conjure.renderer.camera"));
            const auto changed = [watch, cameraId](
              ecs::world &world, ecs::entity object, ecs::component_id, ecs::command_buffer &
            ) {
                // REMOVED runs before the move, ADDED after it. Ignore unrelated transforms and entity switches.
                const bool holdsCamera = cameraId.is_valid() && world.has_raw(object, cameraId);
                if (holdsCamera || world.has_raw(object, watch->listener)) {
                    watch->dirty = true;
                }
            };
            const std::array watched = {
              type, off, ids.disabled, ids.inactive, cameraId, ids.renderWorldTransform, ids.guid,
            };
            for (const auto id : watched) {
                if (id.is_valid()) {
                    for (const auto event : {ecs::component_event::ADDED, ecs::component_event::REMOVED}) {
                        watch->observers.push_back(watch->owner->observe(id, event, changed));
                    }
                }
            }
            return watch;
        }

        void refresh(editor_context &context) {
            const bool edit = context.play().is_editing();
            // A command can also change isMain or priority without moving the camera.
            if (!dirty && editing == edit && (!edit || revision == context.revision())) {
                return;
            }
            dirty = false;
            editing = edit;
            revision = context.revision();
            ++offer;    // never complete a press on a replacement camera or across a listener switch
            any = false;
            active = false;
            camera = {};
            const auto &ids = context.scene().ids();
            for (const auto *group : owner->archetypes()) {
                if (!group->has(listener) || group->entity_count() == 0) {
                    continue;
                }
                any = true;
                if (group->is_enabled(listener) && !group->has(ids.disabled) && !group->has(ids.inactive)) {
                    active = true;
                    return;
                }
            }
            if (edit) {
                camera = engine::find_main_camera(*owner);
                if (!camera.is_null() && !context.scene().guid_of(camera)) {
                    camera = {};
                }
            }
        }
    };

    namespace {
        [[nodiscard]] bool listener_notice(kit::property_section &section, const listener_watch &watch) {
            const bool enable = !watch.camera.is_null() && watch.owner->has_raw(watch.camera, watch.listener);
            const std::string_view title = watch.any ? "No enabled Audio Listener in this scene." :
              "No Audio Listener in this scene.";
            const std::string_view detail = watch.any ? "You hear nothing until a listener is enabled." :
              watch.editing ? "You hear the scene from the world's centre." : "The listening position stays fixed.";
            const kit::button_props action = {
              .label = enable ? "Enable Listener on Main Camera" : "Add Listener to Main Camera",
            };
            const auto &kit = kit::require_kit();
            const auto &tokens = kit.tokens();
            const auto &metrics = kit.metrics();
            const auto pad = tokens.px(kit::metric::PAD_CONTROL);
            const auto indent = tokens.px(kit::metric::ICON) + tokens.px(kit::metric::GAP_ICON_TEXT);
            const auto gap = tokens.px(kit::metric::GAP_ROW);
            const auto room = std::max(1.0f, section.header().width() - 4.0f * pad - indent);
            const auto line = metrics.measure(kit::type_role::BODY, "Ag").y;
            auto button = kit::measure(action, metrics, tokens);
            button.x = std::min(room, button.x);
            f32 height = 2.0f * (pad + gap) + button.y;
            const auto count = [&](std::string_view) { height += line; };
            kit::detail::for_each_wrapped_line(title, room, metrics, kit::type_role::BODY, count);
            kit::detail::for_each_wrapped_line(detail, room, metrics, kit::type_role::BODY, count);
            const auto area = section.place({0.0f, height});
            const auto origin = area.min + math::vec2(pad);
            {
                kit::widget_scope box("listener_hint", area, kit::detail::frame_options(kit::widget_kind::CONTAINER));
                const auto paint = box.paint();
                paint.fill(area, kit::colour_token::SUNKEN, tokens.px(kit::metric::RADIUS_CONTROL));
                paint.icon("asset.problem", origin, tokens.px(kit::metric::ICON), kit::colour_token::WARNING);
            }
            const kit::layout_guard below;
            auto at = origin + math::vec2(indent, 0.0f);
            const auto paragraph = [&](std::string_view text, kit::colour_token colour) {
                const auto draw = [&](std::string_view part) {
                    kit::label({part, kit::type_role::BODY, colour}, kit::rect::at(at, {room, line}));
                    at.y += line;
                };
                kit::detail::for_each_wrapped_line(text, room, metrics, kit::type_role::BODY, draw);
                at.y += gap;
            };
            paragraph(title, kit::colour_token::WARNING);
            paragraph(detail, kit::colour_token::BODY_TEXT);
            const kit::id_scope offer(watch.offer);
            const kit::disabled_scope unavailable(watch.camera.is_null());
            const bool pressed = kit::button("add_listener", action, kit::rect::at(at, button));
            (void) kit::tooltip(!watch.editing ? "Stop the game to edit the camera." :
              watch.camera.is_null() ? "Add or enable a camera first." : action.label);
            return pressed && !watch.camera.is_null();
        }

        void listen_from_camera(editor_context &context, listener_watch &watch) {
            const auto camera = engine::find_main_camera(context.world());
            if (camera != watch.camera || watch.dirty || !context.play().is_editing()) {
                watch.dirty = true;
                return;
            }
            const auto guid = context.scene().guid_of(camera);
            if (!guid) {
                return;
            }
            const bool enable = context.world().has_raw(camera, watch.listener);
            auto args = core::json::object({{"entity", guid->to_string()}, {"type", audio::AUDIO_LISTENER_TYPE_NAME}});
            if (enable) {
                args.set("enabled", true);
            }
            const auto command = enable ? "component.set_enabled" : "component.add";
            if (support::run_command(context, command, std::move(args)).has_value()) {
                context.selection().set(std::array{*guid});
            }
        }

        [[nodiscard]] bool offer_listener(
          editor_context &context,
          kit::property_section &section,
          std::weak_ptr<listener_watch> &cache
        ) {
            auto watch = cache.lock();
            if (watch && watch->owner != &context.world()) {
                watch->detach();
                watch.reset();
            }
            if (!watch) {
                const auto listener = context.components().find(core::string_id(audio::AUDIO_LISTENER_TYPE_NAME));
                if (!listener.is_valid()) {
                    return false;
                }
                watch = listener_watch::attach(context, listener);
                cache = watch;
            }
            watch->refresh(context);
            if (watch->active || !listener_notice(section, *watch)) {
                return false;
            }
            listen_from_camera(context, *watch);
            return true;
        }
    }
#endif

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    kit::pin_state priorities::field_pin(
      editor_context &context,
      const entry &item,
      const cell &value,
      const cell *tick,
      bool toggle
    ) {
        const auto type = component(item.type);
        const auto whole = component_pin_state(context, item.guid, entity_pin_state(context, item.guid), type);
        const auto own = field_pin_state(context, item.guid, whole, type, value.pointer);
        const auto flag = tick ? field_pin_state(context, item.guid, whole, type, tick->pointer) : own;
        const auto state = own == flag ? own : pin_state::PARTIAL;
        if (toggle) {
            if (state == pin_state::PINNED || own == pin_state::OFF) {
                toggle_pin(context, item.guid, own, type, value.path);
            }
            if (tick && (state == pin_state::PINNED || flag == pin_state::OFF)) {
                toggle_pin(context, item.guid, flag, type, tick->path);
            }
        }
        return state;
    }
#endif

    inspector_panel::inspector_panel(const property_drawer_registry &drawers) :
        editor_panel("Inspector"),
        mDrawers(&drawers),
        mClipKinds(std::make_unique<clip_kinds>()),
        mPartCache(std::make_unique<asset_part_cache>()) {}

    inspector_panel::~inspector_panel() {
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        if (auto watch = mListenerWatch.lock()) {
            watch->detach();
        }
#endif
    }

    u64 inspector_panel::take_locate_request() noexcept {
        return std::exchange(mLocateRequest, 0);
    }

    void inspector_panel::decorate(editor_context &context, kit::panel_shell &shell) {
        (void) context;
        shell.set_flush(true);
    }

    void inspector_panel::draw_scene(editor_context &context) {
        const auto moment = context.moment();
        const u64 revision = context.revision();
        kit::property_grid grid("scene_settings", {.pinColumn = false});
        scene_heading(context.scene_title(), grid);
        const kit::id_scope generation(moment.generation);
        const kit::id_scope play(moment.playStateChanges);
        // Keep a live drag in the field. On release, even a first edit that also creates the root is one step.
        const auto held = std::exchange(mSceneEdit, scene_edit{});
        const auto holds = [&](std::string_view field, const core::uuid &owner) {
            return held.field == field && held.owner == owner && held.moment == moment && held.revision == revision;
        };

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (kit::property_section section(grid, "scene.sky", {.title = "Sky"}); section.open()) {
            skylight_rows::draw_source(context, section);
            const kit::id_scope version(revision);
            const scene_sky sky = active_sky(context.scene());
            const kit::id_scope target(sky.entity.to_u64());
            const kit::disabled_scope disabled(!sky.entity.is_null() && sky.guid.is_null());
            mClipKinds->begin();
            sky_picture(context, section, sky, asset_fields(context), asset_kinds(context, *mClipKinds));
            mClipKinds->end(context);
            const auto number = [&](std::string_view key, std::string_view label, std::string_view field,
                                    f32 initial, const kit::number_field_props &props) {
                const kit::property_row row(section, key, {.label = label});
                f32 shown = holds(field, sky.guid) ? held.value.x : initial;
                const auto edit = kit::number_field("value", shown, props, row.line(0));
                if (edit.committed && shown != initial && std::isfinite(shown)) {
                    const f32 stored = field == "intensity" ? std::max(0.0f, shown) : glm::radians(shown);
                    edit_sky(context, sky, field, core::json::init_value(stored).to_document());
                } else if (!edit.committed && !edit.cancelled && (edit.changed || holds(field, sky.guid))) {
                    mSceneEdit = {moment, revision, sky.guid, field, math::vec3(shown, 0, 0)};
                }
            };
            number("/brightness", "Brightness", "intensity", sky.brightness, {.minimum = 0.0, .rounded = true});
            number("/rotation", "Rotation", "rotationRadians", glm::degrees(sky.radians), {
              .speed = 0.5, .unit = "°", .rounded = true,
            });
        }
#endif
        kit::property_section physics(grid, "scene.physics", {.title = "Physics"});
        if (!physics.open()) {
            return;
        }
        const kit::id_scope version(revision);
        constexpr auto key = engine::detail::SCENE_GRAVITY;
        const auto setting = context.scene().settings().root()[key];
        const auto fallback = context.project() ? context.project()->description().physics.gravity
                                                : engine::physics_config{}.gravity;
        const math::vec3 current = engine::detail::scene_gravity(setting).value_or(fallback);
        const kit::property_row row(physics, "/gravity", {
          .label = "Gravity", .hint = "Acceleration in m/s². Right-click to use the project default.",
          .marks = {.differs = setting.is_valid()},
        });
        const auto start = holds(key, {}) ? held.value : current;
        std::array<f32, 3> components = {start.x, start.y, start.z};
        const auto edit = kit::vector_field("value", components, {.number = {.rounded = true}}, row.line(0));
        const math::vec3 value(components[0], components[1], components[2]);
        if (row.menu_requested()) {
            kit::open_popup("gravity_menu");
        }
        const auto apply = [&](const core::json::document &next) {
            support::fire_command(context, "scene.set_settings", core::json::object({
              {"settings", core::json::object({{key, next}})},
            }));
        };
        if (edit.committed && value != current) {
            apply(core::json::array({value.x, value.y, value.z}));
        } else if (!edit.committed && !edit.cancelled && (edit.changed || holds(key, {}))) {
            mSceneEdit = {moment, revision, {}, key, value};
        }
        const kit::context_menu menu("gravity_menu", {.target = kit::context_target::NONE});
        constexpr std::string_view USE_DEFAULT = "Use Project Default";
        if (menu.open() && kit::menu_item(USE_DEFAULT, {.label = USE_DEFAULT, .enabled = setting.is_valid()})) {
            apply(core::json::init_value(nullptr).to_document());
        }
    }

    void inspector_panel::draw_contents(editor_context &context, kit::panel_shell &shell) {
        mComponentsDrawn = 0;
        mFieldsMarked = 0;
        // A draw that shows no entity marks nothing: changed_in_play() answers for the last draw, and the next entity
        // drawn starts a new key.
        const auto forget_markers = [this]() {
            mMarkers.clear();
            mMarkerEntity = {};
        };
        if (kit::current() == nullptr) {
            forget_markers();
            return;
        }
        if (!mListEdit.owner.empty() && mListEdit.frame + 1 != kit::require_kit().frame()) {
            mListEdit = {};
        }
        // A stock ImGui widget here would show the canary (3.16.7): the inspector draws with the kit alone.
        const kit::stock_canary_scope canary;
        mPartSource.picker = &asset_fields(context);
        mPartSource.find = [&context, this](std::string_view holder, std::string_view type) {
            return mPartCache->find(context.asset_database(), holder, type);
        };
        // Its edits are the Inspector's: the Persist panel's "Changed by" names it (play_edit_log.h).
        const edit_origin_scope inspectorEdits(context.play(), edit_origin::INSPECTOR);
        const kit::edit_session::scene_scope sceneEdits(kit::require_kit().edits());
        if (!shell.begin_content()) {
            return;
        }
        if (mChanges && !mChanges->draw(context)) {
            mChanges.reset();
        }
        if (context.selection().size() <= 1) {
            mSelection.reset();
        }
        const auto show_nothing = [&](std::string_view hint) {
            forget_markers();
            forget_apply();     // the same entity selected later starts afresh
            (void) kit::empty_state("empty", {.text = hint});
        };
        if (context.has_scene() && context.selection().scene_selected()) {
            forget_markers();
            forget_apply();
            if (context.editing_prefab()) {
                show_nothing("Return to the scene to change its settings.");
            } else {
                draw_scene(context);
            }
            return;
        }
        mSceneEdit = {};
        if (!context.has_scene()) {
            show_nothing("No scene open.");
            return;
        }
        core::uuid primary = context.selection().primary();
        if (primary.is_null()) {
            show_nothing("Nothing selected.");
            return;
        }
        scene::scene &scene = context.scene();
        if (context.selection().size() > 1) {
            if (!mSelection) {
                mSelection = std::make_unique<inspector_selection>();
                forget_apply();
            }
            if (!mSelection->prepare(context, mSelectionScope)) {
                show_nothing("The selected objects no longer exist.");
                return;
            }
            primary = mSelection->primary();
        }
        const ecs::entity entity = scene.find_guid(primary);
        if (entity.is_null()) {
            show_nothing("The selected entity no longer exists.");
            return;
        }
        // Keep drawing through release. The Inspector owns the script tile, including over a component slot.
        const auto file = dragged_asset();
        const bool script = file && dragging_script(context, *file);
        const kit::tile_drop_scope claim(script);
        const auto moment = context.moment();
        // A press and the popup it opens must end on their original selection, even if a command
        // switches away and back between draws. Keep section folding independent of that selection.
        if (!mSelectionChanged.is_active()) {
            mSelectionChanged = context.selection().on_changed().subscribe([this] { mActionTarget = {}; });
        }
        const action_target target = {primary, entity.to_u64(), moment.generation, context.play().session_changes()};
        if (mActionTarget != target) {
            mActionTarget = target;
            mSkyTimeRefused = false;
            ++mActionScope;
        }
        mObjects.scene = moment.generation;
        mObjects.play = moment.playStateChanges;
        mObjects.revision = context.revision();
        mObjects.resolve = [&context, icons = hierarchy_panel::icon_components_of(context)](
          u64 handle, std::string_view expected
        ) {
            return object_in_scene(context, icons, handle, expected);
        };
        mObjects.list = [&scene, this] { return object_list_for(scene, mObjects); };
        refresh_marker_key(context, primary);
        if (mReveal.pending() && mReveal.section() == sprite_rows::ANIMATION && sprite_rows::paired(context, primary)) {
            std::string row(mReveal.row());
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            const auto &world = std::as_const(scene.world());
            const auto *pose = world.get_enabled<renderer::sprite_animation_component>(entity);
            if (row == "/clip" && (!pose || pose->clip.is_null() || pose->clip == core::string_id(""))) {
                row = "/animated";
            }
#endif
            mReveal.request(sprite_rows::PICTURE, row);
        }
        // Pins exist only while playing or paused (3.13): the section headers show theirs then.
        kit::property_grid grid(
          GRID_KEY,
          {.reveal = &mReveal, .pinColumn = !context.play().is_editing(), .resizable = true, .persistScope = GRID_KEY}
        );
        // Editor UX round 2, item 13a: the entity block, the Entity section, then the components the entity was given
        // (the mockup's Transform, Sprite and script, 3.16.3); its own components (name, guid, parent, disabled, layer,
        // prefab markers) are shown by the entity block and the Entity section alone.
        mClipKinds->begin();
        draw_entity_block(context, grid, primary);
        draw_entity_section(context, grid, primary);
        const std::vector<ecs::component_id> components = access::components_of(scene.world(), entity);
        const auto sprite = context.components().find(core::string_id(sprite_rows::PICTURE));
        const bool hasPicture = mSelection ? mSelection->any_sprite(context) :
          sprite.is_valid() && scene.world().has_raw(entity, sprite);
        for (const ecs::component_id id : components) {
            if (entity_level_component(scene, id)) {
                continue;
            }
            const std::string registered = access::component_name(context.components(), id);
            if (registered == sprite_rows::ANIMATION && hasPicture) {
                continue;
            }
            // Objects that all hold scripts need not have one in common.
            const bool shared = !mSelection ||
              (registered == SCRIPT_SECTION ? !mSelection->scripts().empty() : mSelection->common(id));
            if (!shared) {
                continue;
            }
            draw_component(context, grid, primary, registered);
            ++mComponentsDrawn;
        }
        if (mSelection && !mSelection->omitted().empty()) {
            draw_omitted_line(mSelection->omitted(), grid);
            if (kit::tooltip_due()) {
                kit::show_tooltip(mSelection->omitted_names(context));
            }
        }
        {
            const kit::id_scope addOwner(mActionScope);
            draw_add_component(context, grid, primary);
        }
        mObjects.resolve = {};
        mObjects.list = {};
        mClipKinds->end(context);
        const auto *draft = context.viewed_prefab();
        if (script && context.play().is_editing() && !context.script_request() &&
          (!draft || (draft == context.editing_prefab() && draft->writable && !draft->fromModel))) {
            if (kit::mouse_released(kit::mouse_button::LEFT)) {
                kit::focus_window();
                drop_script(context, *file, primary);
            } else if (kit::mouse_down(kit::mouse_button::LEFT) && context.can_run_scripts() && context.has_project()) {
                kit::draw_drop_frame();
            }
        }
    }

    void inspector_panel::reveal_pin(const persist_entry &entry) {
        if (entry.scope == persist_scope::ENTITY) {
            mReveal.request(ENTITY_BLOCK_KEY);
            return;
        }
        // The entity's own components are shown by the entity block and the Entity section (editor UX round 2, item
        // 13a): the name and the disabled tag in the block, the layer as the Layer row, the parent link and the prefab
        // markers as their groups in Advanced, else the section's header.
        const std::string_view own = display::component_name(entry.component);
        if (entry.component.starts_with(OWN_COMPONENT_PREFIX)) {
            if (own == "name" || own == "disabled" || own == "guid") {
                mReveal.request(ENTITY_BLOCK_KEY);
                return;
            }
            if (own == "layer") {
                mReveal.request(ENTITY_SECTION_KEY, LAYER_KEY);
                return;
            }
            if (own == "parent" || own == "prefab_instance" || own == "prefab_link") {
                if (mAdvanced) {
                    mReveal.request(ENTITY_SECTION_KEY, entry.component);
                } else {
                    mReveal.request(ENTITY_SECTION_KEY);
                }
                return;
            }
        }
        const std::string section = section_key(entry.component, entry.pointer);
        if (entry.scope == persist_scope::COMPONENT) {
            mReveal.request(section);
            return;
        }
        // A pin of a script's entry or of all its fields is its section's (its header); every other field its row, and
        // a part of a value (an agent's "transform.position.x", "/position/0") the row drawing that value whole, which
        // the grid finds by the pointer's prefix (kit::property_row).
        std::string_view row = entry.pointer;
        if (entry.component == volume_rows::TYPE) {
            row = volume_rows::reveal_key(row);
        }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        const bool script = entry.component == scripting::SCRIPT_COMPONENT_NAME;
        if (script && entry.pointer.find("/fields/") == std::string::npos) {
            row = {};
        }
#endif
        mReveal.request(section, row);
    }

    std::string inspector_panel::section_key(std::string_view component, std::string_view pointer) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        if (component == scripting::SCRIPT_COMPONENT_NAME) {
            constexpr std::string_view SCRIPTS = "/scripts/";
            usize index = 0;
            if (pointer.starts_with(SCRIPTS)) {
                const std::string_view rest = pointer.substr(SCRIPTS.size());
                const std::string_view digits = rest.substr(0, rest.find('/'));
                const bool number = !digits.empty() && std::all_of(digits.begin(), digits.end(), [](char digit) {
                    return digit >= '0' && digit <= '9';
                });
                if (number) {
                    for (const char digit : digits) {
                        index = index * 10 + static_cast<usize>(digit - '0');
                    }
                }
            }
            return std::format("{}[{}]", component, index);
        }
#else
        (void) pointer;
#endif
        return std::string(component);
    }

    std::string inspector_panel::layer_name(editor_context &context, u8 layer) {
        const core::string_id name = context.scene_manager().layers().name(layer);
        if (name.is_null()) {
            return std::format("Layer {}", layer);
        }
        return std::string(name.view());
    }

    bool inspector_panel::changed_in_play(std::string_view component) const noexcept {
        for (const component_marker &marker : mMarkers) {
            if (marker.component == component) {
                return marker.changed;
            }
        }
        return false;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Private methods

    namespace {
        // Both Inspectors use the same header. Only the editable one can have extra lines below the name.
        [[nodiscard]] kit::rect reserve_header(kit::property_grid &grid, f32 content) {
            const auto &tokens = kit::require_kit().tokens();
            const f32 side = tokens.px(kit::metric::PAD_CONTROL);
            const f32 top = scaled_px(ENTITY_BLOCK_TOP, tokens);
            const f32 bottom = scaled_px(ENTITY_BLOCK_BOTTOM, tokens);
            const math::vec2 origin = kit::layout_cursor();
            const kit::rect block{
              math::vec2(grid.left(), origin.y),
              math::vec2(grid.left() + grid.width(), origin.y + top + content + bottom),
            };
            // An entity pin lights the block behind its parts.
            (void) grid.reveal(inspector_panel::ENTITY_BLOCK_KEY, block);
            reserve_block(inspector_panel::ENTITY_BLOCK_KEY, block);
            return {{block.min.x + side, block.min.y + top}, {block.max.x - side, block.max.y - bottom}};
        }

        struct header_buttons {
            kit::rect check = {};
            kit::rect settings = {};
        };

        [[nodiscard]] header_buttons header_controls(const kit::rect &row) {
            const auto &tokens = kit::require_kit().tokens();
            const auto &metrics = kit::require_kit().metrics();
            const f32 box = tokens.px(kit::metric::CHECKBOX);
            const kit::rect check = kit::rect::at(
              math::vec2(row.min.x, kit::centre_in(row.min.y, row.height(), box)),
              math::vec2(box, box)
            );
            const math::vec2 settingsSize = kit::measure(settings_props(), metrics, tokens);
            const kit::rect settingsButton = kit::rect::at(
              math::vec2(
                std::max(row.min.x, row.max.x - settingsSize.x),
                kit::centre_in(row.min.y, row.height(), settingsSize.y)
              ),
              settingsSize
            );
            return {check, settingsButton};
        }
    }

    /// <summary>
    /// The kit icon of a component's section, empty where no glyph exists yet (3.16.6).
    /// </summary>
    std::string_view inspector_panel::icon_of(std::string_view registered) noexcept {
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        if (registered == audio::AUDIO_SOURCE_TYPE_NAME || registered == audio::AUDIO_LISTENER_TYPE_NAME) {
            return SOUND_TILE_ICON;
        }
#endif
        if (registered == "conjure.renderer.post_process_volume") {
            return "view.bounds";
        }
        if (registered == "conjure.renderer.post_process") {
            return "view.shading";
        }
        if (registered == skylight_rows::TYPE) {
            return "entity.light.skylight";
        }
        if (registered == "conjure.physics.moving_platform") {
            return "view.physics";
        }
        const std::string_view name = display::component_name(registered);
        if (name == "local_transform") {
            return "component.transform";
        }
        if (name == "sprite") {
            return "component.sprite";
        }
        if (name == "script_component") {
            return "component.script";
        }
        if (name == "camera") {
            return "entity.camera";
        }
        return {};
    }

    asset_name_fn inspector_panel::asset_labels(editor_context &context) {
        return asset_names(context);
    }

    void inspector_panel::draw_locked_header(
      kit::property_grid &grid,
      bool enabled,
      std::string name,
      std::string_view hint
    ) {
        const auto &tokens = kit::require_kit().tokens();
        const auto row = reserve_header(grid, kit::height_of(kit::field_height::REGULAR, tokens));
        const auto [check, settings] = header_controls(row);
        const f32 gap = tokens.px(kit::metric::GAP_ROW);
        const f32 left = check.max.x + gap;
        const kit::rect nameArea{{left, row.min.y}, {std::max(left, settings.min.x - gap), row.max.y}};
        const kit::layout_guard below;
        const kit::disabled_scope locked;
        (void) kit::checkbox(ENABLED_KEY, {.checked = enabled, .name = "Enabled"}, check);
        (void) kit::tooltip(hint);
        (void) kit::text_field(NAME_KEY, name, {
          .role = kit::type_role::TITLE, .height = kit::field_height::REGULAR,
          .marks = kit::field_mark_flags::READ_ONLY,
        }, nameArea);
        (void) kit::tooltip(hint);
        (void) kit::icon_button(SETTINGS_KEY, settings_props(), settings);
        (void) kit::tooltip(hint);
    }

    void inspector_panel::draw_entity_block(editor_context &context, kit::property_grid &grid, const core::uuid &guid) {
        kit::kit_context &kit = kit::require_kit();
        const kit::token_set &tokens = kit.tokens();
        const kit::text_metrics &metrics = kit.metrics();
        scene::scene &scene = context.scene();
        const ecs::entity entity = scene.find_guid(guid);
        const bool playing = !context.play().is_editing();
        const std::string guidText = guid.to_string();

        // What the block shows, so its height is known before it is drawn (its highlight goes behind it). Editor UX
        // round 2, item 13: no guid line (the Entity section shows the guid in Advanced).
        const usize selected = mSelection ? mSelection->size() : context.selection().size();
        const scene::scene_snapshot *snapshot = context.play().snapshot();
        // persist_list promotes any pin on an entity created in play to the whole entity: say so before the click.
        const bool createdInPlay = !mSelection && playing && snapshot != nullptr && !snapshot->contains(guid);
        std::string prefabPath = {};
        bool prefabIncomplete = false;
        bool rootChanged = false;
        if (!mSelection && !entity.is_null() && scene.world().has_raw(entity, scene.ids().prefabInstance)) {
            if (const scene::prefab_instance *instance = scene.world().get<const scene::prefab_instance>(entity);
                instance != nullptr) {
                prefabPath = prefab_text(context, instance->prefab.id());
                const assets::asset_slot *slot = instance->prefab.slot();
                prefabIncomplete = slot != nullptr && slot->componentValuesStripped.load(std::memory_order_acquire);
                if (!prefabIncomplete) {
                    rootChanged = changed_prefab_root(scene, entity, instance->prefab.get());
                } else if (instance->prefab.state() == assets::asset_state::LOADED) {
                    // The reread failed. Let diff explain the missing count once, even on a cache hit.
                    const scene::prefab_asset *source = instance->prefab.get();
                    if (source != nullptr && !source->warnedAboutOverrides) {
                        (void) editor::support::prefab_override_count(scene, entity);
                    }
                }
            }
        }
        // The banner: "Prefab", its path in the prefab's own colour (3.16.12: the accent mixed two hues in one banner
        // in four themes), and the overrides Revert would drop, at its end, while there are any.
        const bool showPrefab = mSelection ? mSelection->has_prefab() : !prefabPath.empty();
        const std::optional<u32> overrides = prefabPath.empty() || prefabIncomplete ?
          std::nullopt : override_count(context, guid);
        const std::string overridesText = overrides.has_value() && *overrides > 0 ?
          std::format("{} {}", *overrides, *overrides == 1 ? "override" : "overrides") :
          std::string();
        std::array<kit::overlay_span, 3> prefabSpans = {
            kit::overlay_span{
              .text = "Prefab",
              .icon = "entity.prefab",
              .role = kit::type_role::BODY,
              .colour = kit::colour_token::STRONG,
            },
            kit::overlay_span{.text = prefabPath, .role = kit::type_role::MONO, .colour = kit::colour_token::PREFAB},
            kit::overlay_span{
              .text = overridesText,
              .role = kit::type_role::BODY,
              .colour = kit::colour_token::MUTED,
              .trailing = true,
            },
        };
        const usize prefabSpanCount = mSelection ? 1 : overridesText.empty() ? 2 : 3;
        const std::span<const kit::overlay_span> shownSpans(prefabSpans.data(), prefabSpanCount);

        const f32 gap = tokens.px(kit::metric::GAP_ROW);
        const f32 side = tokens.px(kit::metric::PAD_CONTROL);
        const f32 caption = metrics.measure(kit::type_role::CAPTION, "Ag").y;
        const f32 nameHeight = kit::height_of(kit::field_height::REGULAR, tokens);
        const f32 bannerHeight = kit::banner_height(kit::tone::PREFAB, shownSpans, metrics, tokens);
        const f32 applyHeight = kit::height_of(kit::control_height::SMALL, tokens);
        constexpr kit::button_props SHOW_CHANGES = {
          .label = "Changes...", .height = kit::control_height::SMALL, .compact = true, .fill = true
        };
        const f32 blockWidth = std::max(1.0f, grid.width() - 2.0f * side);
        // Changes..., Revert and Apply share a line in thirds while the longest label fits its own.
        const bool oneLine = (blockWidth - 2.0f * gap) / 3.0f >= kit::measure(SHOW_CHANGES, metrics, tokens).x;
        if (!mSelection) {
            take_apply_answer(context, guid);
        }
        // A copy: a press of Apply below changes it, and the block is measured for this one.
        const std::string problem = prefabPath.empty() ? std::string() : mApplyProblem;
        const f32 problemLine = metrics.measure(kit::type_role::BODY, "Ag").y;
        f32 problemHeight = 0.0f;
        const auto count_line = [&problemHeight, problemLine](std::string_view) {
            problemHeight += problemLine;
        };
        kit::detail::for_each_wrapped_line(problem, blockWidth, metrics, kit::type_role::BODY, count_line);
        f32 content = nameHeight;
        if (showPrefab) {
            content += gap + bannerHeight + (oneLine ? 1.0f : 2.0f) * (gap + applyHeight);
        }
        if (!problem.empty()) {
            content += gap + problemHeight;
        }
        if (createdInPlay) {
            content += gap + caption;
        }
        const auto headerArea = reserve_header(grid, content);
        // Its parts go at explicit rectangles: the layout cursor stays below the block whatever they do.
        const kit::layout_guard below;
        block_lines lines(headerArea.min.x, headerArea.max.x, headerArea.min.y, gap);

        // Row 1 (editor UX round 2, item 12): the enabled checkbox, the name field, while pins can exist the entity
        // pin, and the settings button at the row's end.
        const kit::rect row = lines.take(nameHeight);
        const auto [check, settingsButton] = header_controls(row);
        std::optional<kit::id_scope> targets = {};
        if (mSelection) {
            targets.emplace(mSelectionScope);
        }
        const bool enabled = scene.is_enabled(entity);
        const bool partly = mSelection && mSelection->partly_enabled();
        if (kit::checkbox(ENABLED_KEY, {.checked = enabled, .name = "Enabled", .partly = partly}, check)) {
            if (mSelection) {
                mSelection->set_enabled(context, partly || !enabled);
            } else {
                support::fire_command(
                  context,
                  "entity.set_enabled",
                  core::json::object({{"entity", guidText}, {"enabled", !enabled}})
                );
            }
        }
        if (mSelection) {
            (void) kit::tooltip(partly || !enabled ? "Enable all selected objects" : "Disable all selected objects");
        } else {
            const auto hint = enabled ? "Enabled: click to switch the entity off" :
              "Off: click to switch the entity on";
            (void) kit::tooltip(hint);
        }
        // The settings button's and the pin's places are known first (the pin's left of the settings button's), so the
        // name ends before them; the name is submitted first, so Tab goes checkbox, name, pin, settings, as they read
        // from left to right.
        f32 nameRight = settingsButton.min.x - gap;
        kit::rect pinButton = {};
        if (playing) {
            const pin_state state = entity_pin_state(context, guid);
            const kit::button_props pin = entity_pin_props(state, pin_text(ENTITY_PIN_TEXTS, state));
            const f32 width = kit::measure(pin, metrics, tokens).x;
            const f32 pinRight = std::max(row.min.x, settingsButton.min.x - gap);
            pinButton = kit::rect{
              math::vec2(std::max(row.min.x, pinRight - width), row.min.y),
              math::vec2(pinRight, row.max.y),
            };
            nameRight = pinButton.min.x - gap;
        }
        nameRight = std::max(check.max.x + gap, nameRight);
        std::string name = mSelection ? std::format("{} object{}", selected, selected == 1 ? "" : "s") :
          std::string(scene.name_of(entity).view());
        const kit::rect nameArea{math::vec2(check.max.x + gap, row.min.y), math::vec2(nameRight, row.max.y)};
        kit::text_field_props nameProps = {.role = kit::type_role::TITLE, .height = kit::field_height::REGULAR};
        if (mSelection) {
            nameProps.marks = kit::field_mark_flags::READ_ONLY;
        }
        const kit::edit_result edited = kit::text_field(NAME_KEY, name, nameProps, nameArea);
        if (mSelection) {
            (void) kit::tooltip(SINGLE_OBJECT_HINT);
        } else if (edited.committed || edited.cancelled) {
            // The single name field can return after a shared selection displaced its text. Never
            // substitute the current object, even when the original guid has been restored by Undo.
            const auto target = mNameEdit;
            mNameEdit = {};
            const ecs::entity renamed = scene.find_guid(target.guid);
            if (edited.committed && !renamed.is_null() && renamed.to_u64() == target.handle &&
              context.scene_generation() == target.generation && context.play().session_changes() == target.session &&
              name != scene.name_of(renamed).view()) {
                support::fire_command(
                  context,
                  "entity.rename",
                  core::json::object({{"entity", target.guid.to_string()}, {"name", name}})
                );
            }
        }
        if (!mSelection && edited.started) {
            mNameEdit = {guid, entity.to_u64(), context.scene_generation(), context.play().session_changes()};
        }
        targets.reset();
        if (playing) {
            const kit::id_scope pinOwner(mActionScope);
            draw_entity_pin(context, guid, pinButton);
        }
        draw_settings(context, settingsButton);

        if (showPrefab) {
            // The list inspects just one copy at a time, even when the selection has several.
            {
                kit::layout_host *previous = kit.host();
                kit.set_host(&lines);
                {
                    kit::banner prefab("prefab", {.emphasis = kit::tone::PREFAB});
                    for (const kit::overlay_span &span : shownSpans) {
                        prefab.span(span);
                    }
                }
                kit.set_host(previous);
            }
            kit::rect changesSlot = lines.take(applyHeight);
            const kit::rect actions = oneLine ? changesSlot : lines.take(applyHeight);
            const f32 parts = oneLine ? 3.0f : 2.0f;
            const f32 part = std::max(0.0f, (actions.width() - (parts - 1.0f) * gap) / parts);
            if (oneLine) {
                changesSlot.max.x = changesSlot.min.x + part;
            }
            const kit::rect applySlot{math::vec2(actions.max.x - part, actions.min.y), actions.max};
            const f32 revertLeft = applySlot.min.x - gap - part;
            const auto revertSlot = kit::rect::at({revertLeft, actions.min.y}, {part, actions.height()});
            const kit::id_scope prefabOwner(mActionScope);
            {
                const kit::disabled_scope stop(playing);
                if (kit::button(CHANGES_PREFAB_KEY, SHOW_CHANGES, changesSlot)) {
                    mChanges = std::make_unique<copy_changes_window>();
                }
                (void) kit::tooltip(playing ? "Stop Play to compare a copy with its prefab." :
                  "See what changed on a copy of this prefab.");
            }
            const bool insideSource = context.editing_prefab() != nullptr;
            const kit::disabled_scope incomplete(insideSource || prefabIncomplete || mSelection != nullptr);
            const bool nothing = overrides.has_value() && *overrides == 0;
            {
                // An unloaded prefab can still be loaded by prefab.revert. An incomplete copy cannot be used.
                const kit::disabled_scope none(nothing);
                const kit::button_props revert = {
                  .label = "Revert",
                  .height = kit::control_height::SMALL,
                  .fill = true,
                };
                if (kit::button(REVERT_PREFAB_KEY, revert, revertSlot)) {
                    support::fire_command(context, "prefab.revert", core::json::object({{"entity", guidText}}));
                }
                (void) kit::tooltip(
                  insideSource ? "Return to the scene to revert this copy." :
                  mSelection ? SINGLE_OBJECT_HINT :
                  prefabIncomplete ? INCOMPLETE_PREFAB_TEXT :
                  nothing ? "Nothing to revert: the instance is as its prefab has it" :
                            "Put the instance back as its prefab has it, dropping its overrides"
                );
            }
            const bool nothingToApply = nothing && !rootChanged;
            const kit::disabled_scope noChanges(nothingToApply);
            const kit::button_props apply = {.label = "Apply", .height = kit::control_height::SMALL, .fill = true};
            if (kit::button(APPLY_PREFAB_KEY, apply, applySlot)) {
                apply_prefab(context, guid);
            }
            (void) kit::tooltip(insideSource ? "Open this prefab to edit it." :
              mSelection ? SINGLE_OBJECT_HINT : prefabIncomplete ? INCOMPLETE_PREFAB_TEXT :
              nothingToApply ? "Nothing to apply: the instance is as its prefab has it" :
              "Write this instance's changes back into its prefab");
        }
        if (problemHeight > 0.0f) {
            const kit::rect area = lines.take(problemHeight);
            f32 lineTop = area.min.y;
            const auto draw_line = [&](std::string_view line) {
                const kit::rect at{math::vec2(area.min.x, lineTop), math::vec2(area.max.x, lineTop + problemLine)};
                kit::label({line, kit::type_role::BODY, kit::colour_token::ERR}, at);
                lineTop += problemLine;
            };
            kit::detail::for_each_wrapped_line(problem, blockWidth, metrics, kit::type_role::BODY, draw_line);
        }

        if (createdInPlay) {
            kit::label({CREATED_IN_PLAY_TEXT, kit::type_role::CAPTION, kit::colour_token::FAINT}, lines.take(caption));
        }
    }

    void inspector_panel::draw_entity_pin(editor_context &context, const core::uuid &guid, const kit::rect &bounds) {
        const pin_state state = entity_pin_state(context, guid);
        // A covered pin changes only through the wider pin that keeps the entity: a left click on it does nothing, so
        // it never presses, keeps its rest fill under the pointer and held, and shows the arrow, not the hand, as a
        // covered pin_toggle does (#331). It stays a button as kit::button draws it (the compact value button of
        // editor UX round 2, item 12), focusable and hovered, so its menu below still opens.
        if (mSelection) {
            const kit::disabled_scope disabled;
            (void) kit::button(ENTITY_PIN_KEY, entity_pin_props(pin_state::OFF, SINGLE_OBJECT_HINT), bounds);
            (void) kit::tooltip(SINGLE_OBJECT_HINT);
            return;
        }
        const bool covered = state == pin_state::COVERED;
        const kit::button_props props = entity_pin_props(state, pin_text(ENTITY_PIN_TEXTS, state));
        bool pressed = false;
        {
            kit::widget_scope scope(ENTITY_PIN_KEY, bounds, kit::detail::options_of(kit::widget_kind::BUTTON));
            kit::detail::pointer_cursor(scope, !covered);
            if (covered) {
                kit::detail::draw_inert(scope, props);
            } else {
                pressed = kit::draw(scope, props);
            }
        }
        if (pressed) {
            toggle_pin(context, guid, state, {}, {});
        }
        (void) kit::tooltip(pin_text(ENTITY_PIN_TEXTS, state));
        // Its menu: a right click on the button, as ImGui's context menus open.
        const kit::context_menu menu(ENTITY_PIN_MENU_KEY);
        if (!menu.open()) {
            return;
        }
        const pin_state now = entity_pin_state(context, guid);
        const kit::menu_item_props withChildren = {
          .label = PIN_WITH_CHILDREN_ITEM,
          .enabled = now != pin_state::COVERED,
        };
        if (kit::menu_item(PIN_WITH_CHILDREN_ITEM, withChildren)) {
            persist_request request = {};
            request.entity = context.scene().find_guid(guid);
            request.children = true;
            pin_or_warn(context, std::move(request));
        }
        if (kit::menu_item(UNPIN_ENTITY_ITEM, {.label = UNPIN_ENTITY_ITEM, .enabled = now == pin_state::PINNED})) {
            persist_unpin_request request = {};
            request.entity = guid;
            unpin_or_warn(context, request);
        }
        if (kit::menu_item(UNPIN_ALL_ITEM, {.label = UNPIN_ALL_ITEM, .enabled = now != pin_state::OFF})) {
            persist_unpin_request request = {};
            request.entity = guid;
            request.all = true;
            unpin_or_warn(context, request);
        }
    }

    void inspector_panel::draw_settings(editor_context &context, const kit::rect &bounds) {
        const kit::id_scope owner(mActionScope);
        if (kit::icon_button(SETTINGS_KEY, settings_props(), bounds)) {
            mComponentClipboard = component_values::read(context);
            kit::open_popup(SETTINGS_MENU_KEY);
        }
        (void) kit::tooltip(SETTINGS_TEXT);
        const kit::popup_menu menu(SETTINGS_MENU_KEY, {.anchor = bounds, .openerWidth = false});
        if (!menu.open()) {
            return;
        }
        if (kit::menu_item(ADVANCED_ITEM, {.label = ADVANCED_ITEM, .checked = mAdvanced})) {
            mAdvanced = !mAdvanced;
        }
        kit::menu_separator();
        (void) component_values::draw(context, mComponentClipboard, mSelection.get(), {}, {});
    }

    void inspector_panel::draw_entity_section(
      editor_context &context,
      kit::property_grid &grid,
      const core::uuid &guid
    ) {
        // Editor UX round 2, items 13 and 13a: the entity's own settings above its components, styled as a component's
        // section and open by default.
        scene::scene &scene = context.scene();
        const ecs::entity entity = scene.find_guid(guid);
        if (entity.is_null()) {
            return;
        }
        const scene::scene_component_ids &ids = scene.ids();
        const bool playing = !mSelection && !context.play().is_editing();

        // What the section's pin acts on: each of the entity's name, layer, prefab instance and prefab link it has
        // that a component pin can keep (the guid, the parent link and the disabled tag are the entity's own pin's).
        std::vector<std::string> settings = {};
        for (const ecs::component_id id : {ids.name, ids.layer, ids.prefabInstance, ids.prefabLink}) {
            if (scene.world().has_raw(entity, id) && pinnable_component(scene, id)) {
                settings.push_back(access::component_name(context.components(), id));
            }
        }
        const std::string layerName = access::component_name(context.components(), ids.layer);
        core::result<core::json::document> layer = core::json::document::object();
        const bool hasLayer = scene.world().has_raw(entity, ids.layer);
        if (playing && hasLayer) {
            layer = access::read_component(scene, entity, ids.layer);
        }
        const pin_state entityState = playing ? entity_pin_state(context, guid) : pin_state::OFF;
        const pin_state state = playing ? settings_pin_state(context, guid, entityState, settings) : pin_state::OFF;
        const std::string pinLabel = settings_pin_text(state, settings);
        // Its header's dot, shown while its rows hide (collapsed) or show none of it (a name changed in play).
        bool changed = false;
        if (playing) {
            for (const std::string &component : settings) {
                const core::json::document *live =
                  component == layerName && layer.has_value() ? &layer.value() : nullptr;
                changed = marker_of(context, guid, component, live).changed || changed;
            }
        }

        kit::property_section_props props = {};
        props.title = ENTITY_SECTION_TITLE;
        props.marks.changedByPlay = changed;
        props.marks.pinnable = playing && !settings.empty();
        props.marks.pin = state;
        props.pinLabel = pinLabel;
        if (mSelection && !context.play().is_editing()) {
            props.marks.pinnable = true;
            props.marks.pinDisabled = true;
            props.pinLabel = SINGLE_OBJECT_HINT;
        }
        props.changeLabel = CHANGED_TEXT;
        props.defaultOpen = true;
        kit::property_section section(grid, ENTITY_SECTION_KEY, props);
        if (!mSelection && section.pin_pressed()) {
            toggle_settings_pin(context, guid, state, settings);
        }
        if (!section.open()) {
            return;
        }
        draw_layer(context, section, guid, playing && hasLayer && layer.has_value() ? &layer.value() : nullptr);
        if (!mAdvanced) {
            return;
        }
        // Advanced: the guid in full, read only, and the entity's own components, each a group of its fields under its
        // registered name (their rows' keys never meet), without pins.
        {
            const std::string_view hint = own_field_help(context.components(), ids.guid, "value");
            const kit::property_row row(
              section,
              GUID_KEY,
              {.label = GUID_LABEL, .hint = hint, .readOnly = true, .valueClicks = true}
            );
            const kit::id_scope values(guid.to_string());
            std::string text = mSelection ? std::string() : guid.to_string();
            kit::text_field_props field = {.role = kit::type_role::MONO, .marks = row.field_marks()};
            if (mSelection) {
                field.marks |= kit::field_mark_flags::MIXED;
            }
            (void) kit::text_field(INSPECTOR_PANEL_VALUE_KEY, text, field, row.line(0));
            const core::json::document shown = core::json::object({{"value", std::string_view(text)}});
            const property_field_marks marks = {};
            const std::function<bool(const core::json::value &)> takesNone = {};
            const field_menu menu = {
                .name = "guid.value",
                .marks = marks,
                .value = shown.root()["value"],
                .fits = takesNone,
                .singleOnly = mSelection != nullptr,
            };
            (void) draw_field_menu(clicks_of(row), menu);
        }
        for (const ecs::component_id id : {ids.parent, ids.prefabInstance, ids.prefabLink}) {
            if (scene.world().has_raw(entity, id) && (!mSelection || mSelection->common(id))) {
                draw_own_component(context, section, guid, access::component_name(context.components(), id));
            }
        }
    }

    void inspector_panel::draw_layer(
      editor_context &context,
      kit::property_section &section,
      const core::uuid &guid,
      const core::json::document *live
    ) {
        // Editor UX round 2, item 13a: the layer is a property row of the Entity section, an enum field of every
        // layer by the project's names.
        scene::scene &scene = context.scene();
        const ecs::entity entity = scene.find_guid(guid);
        const u8 current = scene.layer_of(entity);
        const std::string layerName = access::component_name(context.components(), scene.ids().layer);
        const std::string pointer = "/index";
        const std::string path = std::format("{}.index", layerName);
        const bool playing = !mSelection && !context.play().is_editing();

        // Its marks in play: the change dot against the snapshot of play.start, and its pin while the entity has a
        // layer component (one play added makes it pinnable).
        kit::property_row_props props = {};
        props.label = LAYER_LABEL;
        props.hint = "Object Layer for finding objects in scripts. Set Collision Layer on the physics component.";
        props.changeLabel = CHANGED_TEXT;
        const bool mixed = mSelection && mSelection->mixed_layer();
        props.marks.differs = mixed || current != 0;
        pin_state state = pin_state::OFF;
        std::string_view pinItem = {};
        if (playing && live != nullptr) {
            const component_marker &marker = marker_of(context, guid, layerName, live);
            props.marks.changedByPlay = field_changed(context, layerName, *live, marker.before, pointer);
            if (pinnable_component(scene, scene.ids().layer)) {
                const pin_state entityState = entity_pin_state(context, guid);
                const pin_state componentState = component_pin_state(context, guid, entityState, layerName);
                state = field_pin_state(context, guid, componentState, layerName, pointer);
                props.marks.pinnable = true;
                props.marks.pin = state;
                props.marks.persisted = state == pin_state::PINNED || state == pin_state::COVERED;
                const bool added = added_in_play(context, guid, scene.ids().layer);
                props.pinLabel = value_pin_text(state, added);
                pinItem = added ? PIN_COMPONENT_ITEM : PIN_VALUE_ITEM;
            }
        }
        if (mSelection && !context.play().is_editing()) {
            props.marks.pinnable = true;
            props.marks.pinDisabled = true;
            props.pinLabel = SINGLE_OBJECT_HINT;
        }
        props.valueClicks = true;
        const kit::property_row row(section, LAYER_KEY, props);

        // Every layer, by its name in the project's layer table, or "Layer N" where the table names none.
        std::array<std::string, scene::layer_table::LAYER_COUNT> names = {};
        std::array<std::string_view, scene::layer_table::LAYER_COUNT> shown = {};
        for (u32 index = 0; index < scene::layer_table::LAYER_COUNT; ++index) {
            names[index] = layer_name(context, static_cast<u8>(index));
            shown[index] = names[index];
        }
        usize selected = current;
        std::optional<kit::id_scope> targets = {};
        if (mSelection) {
            targets.emplace(mSelectionScope);
        }
        const kit::id_scope values(guid.to_string());
        kit::enum_field_props field = {.names = shown, .marks = row.field_marks()};
        if (mixed) {
            field.marks |= kit::field_mark_flags::MIXED;
        }
        const kit::edit_result chosen = kit::enum_field(INSPECTOR_PANEL_VALUE_KEY, selected, field, row.line(0));
        const property_field_marks menuMarks = {.marks = props.marks, .pinLabel = props.pinLabel, .pinItem = pinItem};
        const std::function<bool(const core::json::value &)> fits = [&shown](const core::json::value &pasted) {
            const f64 index = pasted.as_f64(-1.0);
            return pasted.is_number() && index >= 0.0 && index < static_cast<f64>(shown.size()) &&
              std::trunc(index) == index;
        };
        const core::json::document held = core::json::object({{"index", static_cast<u32>(current)}});
        const field_menu menu = {
            .name = "layer.index",
            .marks = menuMarks,
            .value = held.root()["index"],
            .resets = props.marks.differs,
            .fits = fits,
            .singleOnly = mSelection != nullptr,
        };
        const field_menu_reply reply = draw_field_menu(clicks_of(row), menu);
        if (!mSelection && (row.pin_pressed() || reply.pin)) {
            toggle_pin(context, guid, state, layerName, path);
        }
        bool written = chosen.committed;
        if (reply.reset || reply.pasted.has_value()) {
            selected = reply.reset ? 0 : static_cast<usize>(reply.pasted->root().as_f64());
            written = true;
        }
        if (written && mSelection && selected < shown.size()) {
            mSelection->set_layer(context, static_cast<u8>(selected));
            return;
        }
        if (!written || selected == current || entity.is_null() || selected >= shown.size()) {
            return;
        }
        // Through the component's own commands, so undo puts back the entity's layer component as it was: set where
        // the entity has one, added where it has none (layer 0 then needs nothing).
        const std::string guidText = guid.to_string();
        if (scene.world().has_raw(entity, scene.ids().layer)) {
            support::fire_command(
              context,
              "component.set",
              core::json::object({{"entity", guidText}, {"path", "layer.index"}, {"value", static_cast<u32>(selected)}})
            );
            return;
        }
        support::fire_command(
          context,
          "component.add",
          core::json::object({
            {"entity", guidText},
            {"type", "layer"},
            {"value", core::json::object({{"index", static_cast<u32>(selected)}})},
          })
        );
    }

    void inspector_panel::draw_own_component(
      editor_context &context,
      kit::property_section &section,
      const core::uuid &guid,
      std::string_view typeName
    ) {
        // Editor UX round 2, item 13: in Advanced, one of the entity's own components (its parent link, its prefab
        // markers), never pinned (the entity's own pin keeps them), asset ids as their guids. Read only: the scene
        // keeps them, so component.set refuses them (code sweep F087); entity.set_parent and the prefab commands
        // change them.
        scene::scene &scene = context.scene();
        const ecs::entity entity = scene.find_guid(guid);
        const core::result<ecs::component_id> id = access::resolve_component_type(context.components(), typeName);
        if (!id.has_value() || entity.is_null()) {
            return;
        }
        const std::string title = display::component_title(typeName);
        const kit::property_group group(section, typeName, {.label = title, .defaultOpen = true});
        if (!group.open()) {
            return;
        }
        std::vector<std::string> missingObjects = {};
        auto value = access::read_component(scene, entity, id.value(), &missingObjects);
        if (!value.has_value()) {
            section.note(
              support::failure_text(std::format("Couldn't read {}.", title), value.get_error().message()),
              kit::colour_token::ERR
            );
            return;
        }
        const entity_name_fn entityName = entity_names(scene);
        const asset_kind_fn assetKind = asset_kinds(context, *mClipKinds);
        const std::string valueScope = mSelection ? std::format("{}/{}", guid.to_string(), mSelectionScope) :
          guid.to_string();
        property_walk walk = {};
        walk.basePath = typeName;
        walk.assetKind = &assetKind;
        walk.assetParts = &mPartSource;
        // The section holds several components, so a copied name says which one: "parent.value", as "layer.index".
        walk.nameBase = typeName.substr(0, typeName.rfind('.'));
        walk.entityName = &entityName;
        walk.objects = &mObjects;
        walk.missingObjects = missingObjects;
        walk.valueScope = valueScope;
        property_values values = {};
        if (mSelection) {
            values.selection = mSelection->read(context, id.value());
            if (values.selection == nullptr) {
                return;
            }
            walk.values = &values;
        }
        core::json::document shown = value.value();
        const ecs::component_info &info = context.components().info(id.value());
        if (info.reflection != nullptr) {
            (void) mDrawers->draw_object(*info.reflection, shown, true, section, walk);
        } else if (shown.root().is_object() && shown.root().size() > 0) {
            (void) mDrawers->draw_json(title, shown, true, section, walk);
        } else {
            section.note("No editable data.");
        }
    }

    void inspector_panel::apply_prefab(editor_context &context, const core::uuid &guid) {
        mApply = std::make_unique<support::tracked_command>();
        mApplyEntity = guid;
        mApplyScene = context.scene_generation();
        mApplyEditing = context.play().is_editing();
        mApplyProblem.clear();
        (void) mApply->start(context, "prefab.apply", core::json::object({{"entity", guid.to_string()}}));
        if (mApply->waiting()) {
            return;     // for the prefab, which still loads; the dispatcher logs a refusal that comes later
        }
        take_apply_answer(context, guid);
        if (!mApplyProblem.empty()) {
            CONJURE_LOG_WARN(LOG_EDITOR, "ui: prefab.apply failed: {}", mApplyProblem);
        }
    }

    void inspector_panel::forget_apply() {
        mApply.reset();
        mApplyEntity = {};
        mApplyProblem.clear();
    }

    void inspector_panel::take_apply_answer(editor_context &context, const core::uuid &shown) {
        // Opening a scene and changing the play state move no revision, and an entity keeps its id over both.
        if (mApplyEntity != shown || mApplyScene != context.scene_generation() ||
            mApplyEditing != context.play().is_editing()) {
            forget_apply();
            return;
        }
        if (mApply != nullptr) {
            const std::optional<protocol_response> answer = mApply->take();
            if (answer.has_value()) {
                mApplyProblem = answer->ok || answer->asked ? std::string() : answer->errorMessage;
                mApplyRevision = context.revision();
            }
            if (!mApply->waiting()) {
                mApply.reset();
            }
        } else if (mApplyRevision != context.revision()) {
            mApplyProblem.clear();
        }
    }

    std::optional<u32> inspector_panel::override_count(editor_context &context, const core::uuid &guid) {
        // A diff of the instance against its asset reads every entity of both, so it is not run every frame: it is
        // counted again for another instance or a new version of its asset (a reload changes it without a command),
        // for a scene revision once that revision has held for a frame (a gizmo drag sends a command every frame),
        // and while playing at most every OVERRIDE_RECOUNT_FRAMES simulated frames (the game moves values without a
        // command). Play and Stop count it again too: Stop brings the scene of before back without a new revision. In
        // between the count shown is the last one.
        const scene::scene &scene = context.scene();
        const ecs::entity root = scene.find_guid(guid);
        const scene::prefab_instance *instance = root.is_null() ? nullptr :
          scene.world().get<scene::prefab_instance>(root);
        const u32 assetVersion = instance != nullptr ? instance->prefab.version() : 0;
        const u64 revision = context.revision();
        const u64 frame = context.play().simulation_frame();
        const bool playing = !context.play().is_editing();
        const bool sameInstance = mOverridesEntity == guid && mOverridesAssetVersion == assetVersion &&
          mOverridesPlaying == playing;
        const bool simulationCurrent = frame >= mOverridesFrame && frame - mOverridesFrame < OVERRIDE_RECOUNT_FRAMES;
        const bool settling = revision != mOverridesSeenRevision;
        mOverridesSeenRevision = revision;
        if (sameInstance && (settling || (mOverridesRevision == revision && simulationCurrent))) {
            return mOverrides;
        }
        mOverridesEntity = guid;
        mOverridesAssetVersion = assetVersion;
        mOverridesRevision = revision;
        mOverridesFrame = frame;
        mOverridesPlaying = playing;
        ++mOverrideCounts;
        const core::result<u32> counted = editor::support::prefab_override_count(context, root);
        mOverrides = counted.has_value() ? std::optional<u32>(counted.value()) : std::nullopt;
        return mOverrides;
    }

    void inspector_panel::draw_component(
      editor_context &context,
      kit::property_grid &grid,
      const core::uuid &guid,
      std::string_view typeName
    ) {
        scene::scene &scene = context.scene();
        const ecs::entity entity = scene.find_guid(guid);
        const core::result<ecs::component_id> id = access::resolve_component_type(context.components(), typeName);
        if (!id.has_value() || entity.is_null()) {
            return;
        }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        if (typeName == scripting::SCRIPT_COMPONENT_NAME) {
            // A section per script: its entries are read for their titles, open or not.
            core::result<core::json::document> scripts = access::read_component(scene, entity, id.value());
            const bool entries = scripts.has_value() && scripts.value().root()["scripts"].is_array() &&
              scripts.value().root()["scripts"].size() > 0;
            if (entries) {
                draw_scripts(context, grid, guid, typeName, scripts.value());
                return;
            }
        }
#endif
        const std::string key = std::string(typeName);
        const bool multi = mSelection != nullptr;
        const bool playing = !multi && !context.play().is_editing();
        // Only an open section reads its component (a collapsed one is read for its change marker alone).
        const bool predictedOpen = grid.section_open(key, true);
        std::vector<std::string> missingObjects = {};
        core::result<core::json::document> value = core::json::document::object();
        if (predictedOpen) {
            value = access::read_component(scene, entity, id.value(), &missingObjects);
        }
        const bool pinnable = playing && pinnable_component(scene, id.value());
        const pin_state entityState = playing ? entity_pin_state(context, guid) : pin_state::OFF;
        const pin_state componentState = playing ?
          component_pin_state(context, guid, entityState, typeName) :
          pin_state::OFF;
        const bool picture = typeName == sprite_rows::PICTURE;
        const bool pair = playing && picture && sprite_rows::paired(context, guid);
        const auto animation = pair ? context.components().find(core::string_id(sprite_rows::ANIMATION)) :
          ecs::component_id{};
        const auto poseState = pair ? component_pin_state(context, guid, entityState, sprite_rows::ANIMATION) :
          pin_state::OFF;
        // Fetch this before holding a pointer into mMarkers. Reading a second marker can move the first.
        const bool poseChanged = pair && (marker_of(context, guid, sprite_rows::ANIMATION, nullptr).changed ||
          context.play().snapshot_component_enabled(guid, sprite_rows::ANIMATION) !=
            scene.world().is_component_enabled(entity, animation));
        const component_marker *marker = nullptr;
        if (playing) {
            const core::json::document *drawn = predictedOpen && value.has_value() ? &value.value() : nullptr;
            marker = &marker_of(context, guid, typeName, drawn);
        }

        kit::property_section_props props = {};
        const std::string title = display::component_title(typeName);
        props.title = title;
        props.icon = icon_of(typeName);
        if (typeName == "conjure.physics.moving_platform") {
            props.hint = "Help loose objects ride along when this surface starts, turns, or stops.";
        } else if (typeName == "conjure.renderer.post_process_volume") {
            props.hint = "Blend checked values as the camera enters. Higher numbers win. The camera wins ties.";
        } else if (typeName == skylight_rows::TYPE) {
            props.hint = "The sun and the sky of this scene. Turn the object to change the time of day.";
            props.initialLabelWidth = skylight_rows::label_width();
        }
        props.marks.changedByPlay = poseChanged || (marker != nullptr && marker->changed);
        std::string hint = {};
        if (context.components().info(id.value()).is_switchable()) {
            const bool enabled = scene.world().is_component_enabled(entity, id.value());
            hint = switch_hint(title, enabled);
            props.checked = enabled;
            props.partlyChecked = multi && mSelection->partly_enabled(id.value());
            if (multi) {
                props.checkScope = mSelectionScope;
                hint = switch_all_hint(props.partlyChecked || !enabled);
            }
            props.checkLabel = "Enabled";
            props.checkHint = hint;
            if (playing && context.play().snapshot_component_enabled(guid, typeName) != enabled) {
                props.marks.changedByPlay = true;
            }
        }
        props.marks.pinnable = pinnable;
        props.marks.pin = pair && poseState != componentState ? pin_state::PARTIAL : componentState;
        props.pinLabel = pin_text(COMPONENT_PIN_TEXTS, props.marks.pin);
        if (multi && !context.play().is_editing() && pinnable_component(scene, id.value())) {
            props.marks.pinnable = true;
            props.marks.pinDisabled = true;
            props.pinLabel = SINGLE_OBJECT_HINT;
        }
        props.changeLabel = CHANGED_TEXT;
        props.defaultOpen = true;
        kit::property_section section(grid, key, props);
        if (section.check_pressed() && props.checked.has_value()) {
            if (multi) {
                mSelection->set_enabled(context, props.partlyChecked || !*props.checked, id.value());
                return;
            }
            toggle_switch(context, guid, typeName, *props.checked);
        }
        if (!multi && section.pin_pressed()) {
            // A partial pin fills the gaps. Only a second click takes both pins off.
            if (!pair || componentState != pin_state::PINNED || poseState == pin_state::PINNED) {
                toggle_pin(context, guid, componentState, typeName, {});
            }
            if (pair && (poseState != pin_state::PINNED || componentState == pin_state::PINNED)) {
                toggle_pin(context, guid, poseState, sprite_rows::ANIMATION, {});
            }
        }
        const bool removed = draw_component_menu(
          context,
          section,
          guid,
          typeName,
          predictedOpen && value.has_value() ? &value.value() : nullptr,
          std::nullopt
        );
        if (removed || !section.open()) {
            return;
        }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        if (typeName == scripting::SCRIPT_COMPONENT_NAME && context.scripting() == nullptr) {
            note_lines(section, SCRIPTING_UNAVAILABLE_NOTE, SCRIPTING_UNAVAILABLE_HINT);
            return;
        }
#endif
        if (!predictedOpen) {
            // Opened by a click on its header in this frame.
            value = access::read_component(scene, entity, id.value(), &missingObjects);
        }
        if (!value.has_value()) {
            section.note(
              support::failure_text(std::format("Couldn't read {}.", title), value.get_error().message()),
              kit::colour_token::ERR
            );
            return;
        }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        if (typeName == "conjure.physics.moving_platform") {
            const auto &world = scene.world();
            const auto *body = world.get_enabled<physics::rigid_body>(entity);
            if (world.get_enabled<physics::character_controller>(entity) == nullptr
              && (body == nullptr || body->motionType == physics::motion_type::STATIC)) {
                section.note("Needs a moving rigid body", kit::colour_token::WARNING);
                section.note("or a character controller.", kit::colour_token::WARNING);
            }
        }
#endif

        // The rows' marks during play: the pin of each value a FIELD pin can keep, its persisted mark, and its change
        // dot against the snapshot of play.start.
        const core::json::document &live = value.value();
        property_marks marks = {};
        if (playing) {
            const std::optional<core::json::document> *before = marker != nullptr ? &marker->before : nullptr;
            const bool added = added_in_play(context, guid, id.value());
            marks.marks = [&, before, added](const property_field &field) {
                ++mFieldsMarked;
                property_field_marks out = {};
                out.changeLabel = CHANGED_TEXT;
                out.marks.changedByPlay =
                  before != nullptr && field_changed(context, typeName, live, *before, field.pointer);
                if (pinnable && pinnable_field(typeName, field.pointer)) {
                    const pin_state state = field_pin_state(context, guid, componentState, typeName, field.pointer);
                    out.marks.pinnable = true;
                    out.marks.pin = state;
                    // The value's persisted mark while it is kept whole; kept in part, the components kept alone
                    // (editor UX round 2, item 14f).
                    out.marks.persisted = state == pin_state::PINNED || state == pin_state::COVERED;
                    if (state == pin_state::PARTIAL && !field.container) {
                        out.persistedComponents =
                          persisted_components(context, guid, componentState, typeName, field.pointer);
                    }
                    out.pinLabel = value_pin_text(state, added);
                    out.pinItem = added ? PIN_COMPONENT_ITEM : PIN_VALUE_ITEM;
                }
                return out;
            };
            // The status pin or an Alt + left click: the whole value, or one component of a vector (items 14d, 14e).
            marks.pinPressed = [&](const property_field &field) {
                toggle_field_pin(context, guid, componentState, typeName, field);
            };
        } else if (props.marks.pinDisabled) {
            marks.marks = [typeName](const property_field &field) {
                property_field_marks out = {};
                out.marks.pinnable = pinnable_field(typeName, field.pointer);
                out.marks.pinDisabled = true;
                out.pinLabel = SINGLE_OBJECT_HINT;
                return out;
            };
        }
        const entity_name_fn entityName = entity_names(scene);
        const asset_name_fn assetName = asset_names(context);
        const asset_kind_fn assetKind = asset_kinds(context, *mClipKinds);
        // The values' ids are the entity's own: an edit left open as another entity is selected (a click in the
        // Hierarchy ends it) never writes into the next entity's component (code sweep F525's kind).
        const std::string valueScope = multi ? std::format("{}/{}", guid.to_string(), mSelectionScope) :
          guid.to_string();
        property_walk walk = {};
        walk.basePath = typeName;
        walk.marks = playing || props.marks.pinDisabled ? &marks : nullptr;
        walk.entityName = &entityName;
        walk.objects = &mObjects;
        walk.missingObjects = missingObjects;
        // Editor UX round 2, item 13: asset ids follow the guid, shown in Advanced; outside it an asset's name.
        walk.assetName = mAdvanced ? nullptr : &assetName;
        walk.assetKind = &assetKind;
        walk.assetParts = &mPartSource;
        walk.valueScope = valueScope;
        walk.project = context.project() != nullptr ? &context.project()->description() : nullptr;

        const ecs::component_info &info = context.components().info(id.value());
        // What a new component starts with, for Reset to default; nothing is reset while its module is not loaded.
        const core::result<core::json::document> defaults = access::default_component(scene, id.value());
        property_values values = {};
        if (multi) {
            values.selection = mSelection->read(context, id.value());
            if (values.selection == nullptr) {
                section.note("Cannot read this component on every selected object.");
                return;
            }
        }
        values.defaults = defaults.has_value() ? &defaults.value() : nullptr;
        values.fits = [&](const property_field &field, const core::json::value &pasted) {
            if (info.reflection == nullptr) {
                // Its own hook reads it, and cannot be asked first.
                return live.at_pointer(field.pointer).type() == pasted.type();
            }
            core::json::document next = live;
            return next.set_pointer(field.pointer, pasted) &&
              access::check_component(scene, entity, id.value(), next.root()).has_value();
        };
        values.formScope = typeName;
        if (mScaleOwner != entity || !kit::mouse_down(kit::mouse_button::LEFT)) {
            mScaleLock.held = false;        // a drag ends with its button, and with the object it began on
        }
        mScaleOwner = entity;
        mScaleLock.on = scale_locked(context);
        mScaleLock.pressed = false;
        values.scaleLock = &mScaleLock;
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        values.priorityList = &mPriorityList;
#endif
        values.rotationDefault = context.user_settings().rotationForm;
        values.colourDefault = context.user_settings().colourForm;
        values.form = [&context](std::string_view formKey) {
            const auto &forms = context.user_settings().valueForms;
            const auto found = forms.find(formKey);
            return found != forms.end() ? std::string_view(found->second) : std::string_view();
        };
        values.chooseForm = [this, &context](std::string_view formKey, std::string_view form) {
            choose_value_form(context, formKey, form);
        };
        walk.values = &values;

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        std::vector<std::string_view> cameraFields = {};
        const bool onCamera = typeName == renderer::POST_PROCESS_COMPONENT_TYPE_NAME;
        if (!multi && (onCamera || typeName == volume_rows::TYPE)) {
            const kit::id_scope source(valueScope);
            if (volume_rows::priority_notes(context, section, entity, onCamera, cameraFields)) {
                return;
            }
            values.cameraFields = cameraFields;
        }
#endif

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        if (typeName == audio::AUDIO_SOURCE_TYPE_NAME && live.root()["spatial"].as_bool(false) &&
          (!values.selection || !values.selection->difference("/spatial").mixed)) {
            const kit::id_scope source(mActionScope);
            if (offer_listener(context, section, mListenerWatch)) {
                return;
            }
        }
#endif

        core::json::document edited = live;
        mObjects.edited = false;
        bool changed = false;
        // Edits during play are allowed on purpose: the dispatcher executes them against the live scene without
        // recording them (play.stop restores the snapshot) and warns once with UNRECORDED_PLAY_EDIT.
        if (info.reflection != nullptr) {
            changed = mDrawers->draw_object(*info.reflection, edited, false, section, walk);
            if (mScaleLock.pressed) {
                toggle_scale_lock(context);
            }
            if (typeName == skylight_rows::TYPE) {
                skylight_rows::draw_time(context, section, valueScope, values.selection, mSkyTimeRefused);
                if (mSkyTimeRefused) {
                    section.note("Couldn't set the time of day.", kit::colour_token::WARNING);
                }
            }
        } else if (edited.root().is_object() && edited.root().size() > 0) {
            changed = mDrawers->draw_json(title, edited, false, section, walk);
        } else {
            section.note("No editable data.");
        }
        if (multi) {
            mSelection->apply(context, id.value());
        } else if (changed) {
            (void) support::run_command(
              context,
              "component.set",
              core::json::object({{"entity", guid.to_string()}, {"path", std::string(typeName)}, {"value", edited}}),
              mObjects.edited ? 0 : support::coalesce_key(guid.to_string(), typeName)
            );
        }
        if (picture && (!multi || mSelection->ready(context, id.value()))) {
            property_marks posePins = {};
            auto pose = core::json::document::object();
            if (pair) {
                const auto read = access::read_component(scene, entity, animation);
                if (!read.has_value()) {
                    return;
                }
                pose = read.value();
                const bool addedPose = added_in_play(context, guid, animation);
                posePins.marks = [&, addedPose](const property_field &field) {
                    ++mFieldsMarked;
                    const auto name = sprite_rows::ANIMATION;
                    const auto &before = marker_of(context, guid, name, &pose).before;
                    const auto state = field_pin_state(context, guid, poseState, name, field.pointer);
                    property_field_marks out = {};
                    out.marks.pinnable = true;
                    out.marks.pin = state;
                    out.marks.persisted = state == pin_state::PINNED || state == pin_state::COVERED;
                    out.marks.changedByPlay = field_changed(context, name, pose, before, field.pointer);
                    out.changeLabel = CHANGED_TEXT;
                    out.pinLabel = value_pin_text(state, addedPose);
                    out.pinItem = addedPose ? PIN_COMPONENT_ITEM : PIN_VALUE_ITEM;
                    return out;
                };
                posePins.pinPressed = [&](const property_field &field) {
                    toggle_field_pin(context, guid, poseState, sprite_rows::ANIMATION, field);
                };
            } else if (props.marks.pinDisabled) {
                posePins = marks;
            }
            sprite_rows::draw(context, section, *mDrawers, mSelection.get(), valueScope, posePins, mSpriteNeedsChoice);
        }
    }

    void inspector_panel::choose_value_form(editor_context &context, std::string_view key, std::string_view form) {
        keep_form(context, key, form, &mFormsWarned);
    }

    void inspector_panel::draw_scripts(
      editor_context &context,
      kit::property_grid &grid,
      const core::uuid &guid,
      std::string_view typeName,
      core::json::document &value
    ) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        scene::scene &scene = context.scene();
        const ecs::entity entity = scene.find_guid(guid);
        const core::result<ecs::component_id> id = access::resolve_component_type(context.components(), typeName);
        if (!id.has_value() || entity.is_null()) {
            return;
        }
        // Several objects have no pins and no change marks here, as in the components they share.
        const bool multi = mSelection != nullptr;
        const bool running = !context.play().is_editing();
        const bool playing = running && !multi;
        const bool pinnable = running && pinnable_component(scene, id.value());
        const pin_state entityState = playing ? entity_pin_state(context, guid) : pin_state::OFF;
        const pin_state componentState = playing ?
          component_pin_state(context, guid, entityState, typeName) :
          pin_state::OFF;
        const component_marker *marker = playing ? &marker_of(context, guid, typeName, &value) : nullptr;
        const std::optional<core::json::document> *before = marker != nullptr ? &marker->before : nullptr;
        const bool added = playing && added_in_play(context, guid, id.value());
        const core::json::document live = value;
        const entity_name_fn entityName = entity_names(scene);
        const asset_name_fn assetName = asset_names(context);
        const asset_kind_fn assetKind = asset_kinds(context, *mClipKinds);
        const scripting::script_runtime *runtime = context.scripting();
        script_build *scripts = context.scripts();
        const scripting::script_component *component = !multi ?
          std::as_const(scene.world()).get<scripting::script_component>(entity) : nullptr;

        bool changed = false;
        bool discrete = false;
        std::string listToPin = {};
        std::optional<usize> toggle = std::nullopt;
        // Of several objects: the scripts they share, and what this frame does to them. All of it waits for the end
        // of the loop, as a write during Play runs the game's callbacks, which may move what the loop looks at.
        const std::vector<script_key> shared = multi ? mSelection->scripts() : std::vector<script_key>();
        std::vector<std::pair<script_edit, std::optional<moved_items>>> edits = {};
        std::optional<std::pair<script_key, bool>> switched = std::nullopt;
        const usize count = multi ? shared.size() : live.root()["scripts"].size();
        for (usize number = 0; number < count; ++number) {
            const script_key script = multi ? shared[number] : script_key();
            const std::optional<usize> slot = multi ? mSelection->script_index(context, guid, script) : number;
            if (!slot.has_value()) {
                continue;       // the game took it away since the objects were compared
            }
            const usize index = *slot;
            const core::json::value entry = live.root()["scripts"][index];
            const u64 hash = entry["hash"].as_u64(0);
            const std::string_view stored = entry["class"].as_string("");
            const script_section *status = scripts != nullptr ? &scripts->section(hash, stored) : nullptr;
            const script_names names = script_names_of(status, stored);
            const bool missing = names.missing;
            const std::string_view title = names.title;
            const scripting::script_class_info *type = script_class_of(context, hash);
            const std::string key = section_key(typeName, std::format("/scripts/{}", index));
            const std::string fieldsPointer = std::format("/scripts/{}/fields", index);
            const std::string fieldsPath = std::format("{}.scripts[{}].fields", typeName, index);
            const pin_state state = playing ?
              field_pin_state(context, guid, componentState, typeName, fieldsPointer) :
              pin_state::OFF;
            // An entry with no counterpart at play.start (attached in play), or whose class there was another, is new
            // in play: every row of it says so, as a component new in play does (an open section leaves its dot to its
            // rows, which no comparison with another class's entry would mark).
            const scripting::script_entry *instance = component != nullptr && runtime != nullptr ?
              runtime->entry({component->setHandle, static_cast<u8>(index)}) : nullptr;
            const auto original = instance != nullptr ? instance->playIndex : std::optional<u8>();
            const auto movedFrom = original && *original != index ? original : std::optional<u8>();
            bool entryChanged = false;
            bool entryNew = false;
            if (marker != nullptr) {
                const auto then = original && before->has_value() ? (*before)->root()["scripts"][*original] :
                  core::json::value();
                entryNew = !then.is_valid() || then["class"].as_string("") != entry["class"].as_string("");
                entryChanged = entryNew ||
                  changed_from_edited(context, typeName, live, **before, std::format("/scripts/{}", index), movedFrom);
            }

            kit::property_section_props props = {};
            props.title = title;
            props.icon = missing ? "asset.problem" : icon_of(typeName);
            props.tag = missing ? (names.full.empty() ? "unknown class" : names.full) : names.nameSpace;
            props.keepTitle = true;
            props.problem = status != nullptr && status->state == engine::script_section_state::FILE_ERROR;
            std::string reason = {};
            if (props.problem) {
                reason = std::format("Script failed to compile. {}", status->tooltip);
                props.hint = reason;
            }
            std::string hint = {};
            if (missing) {
                props.hint = status->tooltip;
            } else {
                props.checked = entry["enabled"].as_bool(true);
                props.checkLabel = "Enabled";
                hint = switch_hint(title, *props.checked);
                if (multi) {
                    props.partlyChecked = mSelection->partly_enabled(script);
                    props.checkScope = mSelectionScope;
                    hint = switch_all_hint(props.partlyChecked || !*props.checked);
                }
                props.checkHint = hint;
            }
            props.marks.changedByPlay = entryChanged;
            props.marks.pinnable = pinnable;
            props.marks.pin = state;
            props.pinLabel = added && state == pin_state::OFF ? ADDED_COMPONENT_PIN_TEXT :
              pin_text(SCRIPT_PIN_TEXTS, state);
            if (multi && pinnable) {
                props.marks.pinDisabled = true;
                props.pinLabel = SINGLE_OBJECT_HINT;
            }
            props.changeLabel = CHANGED_TEXT;
            // A script's label width is its class's, whichever entity or slot shows it (the owner's round 5 look: "I
            // think width should be per component"); a script with no class shares its component type's.
            props.widthKey = status != nullptr && !status->widthKey.empty() ?
              std::string_view(status->widthKey) : typeName;
            // A fold made before a script vanished must not hide the repair buttons. The section's key still
            // identifies its slot to a reveal from the Persist panel.
            std::optional<kit::id_scope> lostClass = std::nullopt;
            if (missing) {
                lostClass.emplace(hash);
            }
            kit::property_section section(grid, key, props);
            if (section.check_pressed() && !missing) {
                if (multi) {
                    switched.emplace(script, props.partlyChecked || !*props.checked);
                } else {
                    toggle = index;
                }
            }
            if (!multi && section.pin_pressed()) {
                toggle_pin(context, guid, state, typeName, fieldsPath);
            }
            if (!missing && section.open_requested()) {
                support::fire_command(context, "script.open", open_script_args(entry, false));
            }
            const script_key *menuScript = multi ? &script : nullptr;
            const u64 identity = instance != nullptr ? instance->identity : 0;
            if (draw_component_menu(context, section, guid, typeName, &live, index, missing, menuScript, identity)) {
                return;
            }
            if (!section.open()) {
                continue;
            }
            script_rows rows = script_rows_of(type, entry["fields"], !running && !missing);
            inspector_values *selected = nullptr;
            if (multi) {
                selected = mSelection->read_script(context, script, fieldsPointer.size());
                if (selected == nullptr) {
                    section.note("Cannot read this component on every selected object.");
                    continue;
                }
                drop_unshared_values(rows, type, fieldsPointer, *selected);
            }
            const bool runs = multi ? mSelection->runs_on_all(script) : instance != nullptr && instance->is_live();
            if (missing) {
                const bool prefab = multi ? mSelection->any_in_prefab(scene) :
                  scene.world().has_raw(entity, scene.ids().prefabInstance) ||
                  scene.world().has_raw(entity, scene.ids().prefabLink);
                // A press on Remove belongs to the objects it began on.
                std::optional<kit::id_scope> targets = std::nullopt;
                if (multi) {
                    targets.emplace(mSelectionScope);
                }
                const kit::id_scope removeOwner(mActionScope);
                const kit::id_scope attachment(instance != nullptr ? instance->identity : 0);
                const missing_action action = missing_script_actions(section, running, prefab);
                if (action == missing_action::LOCATE) {
                    mLocateRequest = hash;
                } else if (action == missing_action::REMOVE) {
                    if (multi) {
                        mSelection->remove_script(context, script);
                    } else {
                        remove_inspected_entry(context, guid, typeName, &live, index);
                    }
                    return;
                }
            } else if (props.problem) {
                const f32 height = kit::height_of(kit::control_height::REGULAR, kit::require_kit().tokens());
                const kit::rect row = section.place(math::vec2(0.0f, height));
                if (kit::button("open_failed_script", {.label = "Open Script", .fill = true}, row)) {
                    // An unfinished declaration may be invisible to the class search. script.open validates the
                    // diagnosed file against the current project and checks it is still there.
                    support::fire_command(context, "script.open", core::json::object({
                      {"path", support::utf8_from_path(status->lastFile)},
                    }));
                }
            } else if (status != nullptr && !status->lines[0].empty()) {
                const auto tone = status->state == engine::script_section_state::BUILD_ERROR ?
                  kit::colour_token::ERR : kit::colour_token::FAINT;
                note_lines(section, {status->lines[0], status->lines[1]}, status->tooltip, tone);
            } else if (status == nullptr && !context.can_run_scripts()) {
                note_lines(section, SCRIPTING_UNAVAILABLE_NOTE, SCRIPTING_UNAVAILABLE_HINT);
            } else if (status == nullptr && type == nullptr) {
                note_lines(section, {"Not compiled yet", ""}, "Use Assets > Compile scripts.");
            } else if (running && !runs) {
                note_lines(section, SCRIPT_NOT_RUNNING_NOTE, "Not running. Only its own values are listed.");
            } else if (rows.shown.root().size() == 0) {
                section.note("No fields.");
            }
            if (rows.shown.root().size() == 0) {
                continue;
            }
            core::json::document fields = rows.shown;
            const json_member_fn member = [&rows, type, entry, &context, multi](std::string_view name) {
                const auto *field = type != nullptr ? type->find_field(name) : nullptr;
                json_member_info known = script_member_info(field, context.project());
                if (field == nullptr) {
                    // Only the shape of the last object's value says what it is, and another can hold a 1.5 for its 2.
                    known.readOnly = multi;
                    // With a missing class, only explicit link metadata distinguishes a handle from a long.
                    for (const auto marked : entry["entityFields"]) {
                        if (marked.as_string() == name) {
                            known.kind = core::reflect::field_kind::ENTITY;
                            known.list = rows.shown.root()[name].is_array();
                            known.readOnly = true;
                            break;
                        }
                    }
                }
                known.readOnly = known.readOnly || std::ranges::find(rows.readOnly, name) != rows.readOnly.end();
                return known;
            };
            property_marks marks = {};
            std::optional<moved_items> moved = std::nullopt;
            if (playing) {
                marks.marks = [&](const property_field &field) {
                    ++mFieldsMarked;
                    property_field_marks out = {};
                    out.changeLabel = CHANGED_TEXT;
                    out.marks.changedByPlay = entryNew ||
                      changed_from_edited(context, typeName, live, **before, field.pointer, movedFrom);
                    if (!missing && pinnable && pinnable_field(typeName, field.pointer)) {
                        const pin_state fieldState =
                          field_pin_state(context, guid, componentState, typeName, field.pointer);
                        out.marks.pinnable = true;
                        out.marks.pin = fieldState;
                        out.marks.persisted = fieldState == pin_state::PINNED || fieldState == pin_state::COVERED;
                        // A number list kept in part: its components kept alone (editor UX round 2, item 14f).
                        if (fieldState == pin_state::PARTIAL && !field.container) {
                            out.persistedComponents =
                              persisted_components(context, guid, componentState, typeName, field.pointer);
                        }
                        out.pinLabel = value_pin_text(fieldState, added);
                        out.pinItem = added ? PIN_COMPONENT_ITEM : PIN_VALUE_ITEM;
                    }
                    return out;
                };
                // The status pin or an Alt + left click: the whole value, or one number of a list (items 14d, 14e).
                marks.pinPressed = [&](const property_field &field) {
                    toggle_field_pin(context, guid, componentState, typeName, field);
                };
                // A pin follows a path. If that path will no longer name the same item, keep the new
                // order and its values together. A vector component pin also lies below the item.
                marks.itemsShifted = [&](const property_field &field, usize first, usize end) {
                    if (pins_items(context, guid, typeName, field.pointer, first, end)) {
                        listToPin = field.path;
                    }
                };
            } else if (props.marks.pinDisabled) {
                marks.marks = [missing, typeName](const property_field &field) {
                    property_field_marks out = {};
                    out.marks.pinnable = !missing && pinnable_field(typeName, field.pointer);
                    out.marks.pinDisabled = true;
                    out.pinLabel = SINGLE_OBJECT_HINT;
                    return out;
                };
                // No object is pinned from here, but one can have pins of its own that follow the items.
                marks.itemsShifted = [&](const property_field &field, usize first, usize end) {
                    moved.emplace();
                    moved->path = field.path.substr(fieldsPath.size());
                    moved->pointer = field.pointer.substr(fieldsPointer.size());
                    moved->first = first;
                    moved->end = end;
                };
            }
            property_walk walk = {};
            const std::string valueScope = instance != nullptr ?
              std::format("{}/attachment/{}", guid.to_string(), instance->identity) :
              std::format("{}/{}", guid.to_string(), mSelectionScope);
            // A command can select away and back, or reload the very same declaration between press and release.
            // Keep those generations off valueScope so an unchanged declaration still keeps pending numeric text.
            const std::string listScope = std::format(
              "{}/{}/{}/{}/{}/{}/{}", mObjects.scene, mObjects.play, valueScope, hash,
              mActionScope, mSelectionScope, script_class_revision(context)
            );
            walk.listScope = listScope;
            walk.listEdit = &mListEdit;
            walk.basePath = fieldsPath;
            walk.basePointer = fieldsPointer;
            walk.marks = playing || props.marks.pinDisabled ? &marks : nullptr;
            walk.entityName = &entityName;
            walk.objects = &mObjects;
            walk.assetName = mAdvanced ? nullptr : &assetName;
            walk.assetKind = &assetKind;
            walk.assetParts = &mPartSource;
            walk.valueScope = valueScope;
            walk.member = &member;
            const core::json::document defaults = script_defaults(type);
            bool reset = false;
            property_values values = {};
            values.defaults = &defaults;
            values.disableFields = missing;
            values.selection = selected;
            const auto declaration = [type](std::string_view place) {
                const std::string_view name = place.substr(1, place.find('/', 1) - 1);
                return type != nullptr ? type->find_field(name) : nullptr;
            };
            values.preparePaste = [&](const property_field &field, core::json::document &part) {
                const auto *declared = declaration(field.pointer.substr(fieldsPointer.size()));
                return declared == nullptr || prepare_script_paste(*declared, part);
            };
            values.fits = [&](const property_field &field, const core::json::value &pasted) {
                const std::string_view place = std::string_view(field.pointer).substr(fieldsPointer.size());
                const auto *declared = declaration(place);
                if (declared == nullptr) {
                    return rows.shown.at_pointer(place).type() == pasted.type();
                }
                using kind = scripting::script_field_kind;
                const auto element = declared->kind == kind::LIST ? declared->elementKind : declared->kind;
                if (element == kind::ENTITY || element == kind::ASSET) {
                    // Check only the pasted part. A sibling may be missing until the user undoes a deletion.
                    const auto valid = [&](const core::json::value &item) {
                        if (element == kind::ASSET) {
                            const auto *database = context.asset_database();
                            if (declared->assetType == assets::asset_type_id::INVALID || database == nullptr) {
                                return true;
                            }
                            // A missing reference may be repaired later. Only refuse a known mismatch.
                            const auto reference = core::uuid::parse(item.as_string());
                            const auto actual = reference ? database->type_of(*reference) : std::nullopt;
                            if (actual && *actual != declared->assetType) {
                                refuse_asset_paste();
                                return false;
                            }
                            return true;
                        }
                        const u64 packed = item.as_u64(std::numeric_limits<u64>::max());
                        return item.is_integer() && (packed == 0 || scene.contains(ecs::entity::from_u64(packed)));
                    };
                    if (pasted.is_array()) {
                        if (!std::all_of(pasted.begin(), pasted.end(), valid)) {
                            return false;
                        }
                    } else if (!valid(pasted)) {
                        return false;
                    }
                }
                core::json::document next = rows.shown;
                return next.set_pointer(place, pasted) && fits_script_field(*declared, next.root()[declared->name]);
            };
            std::string resetField = {};
            values.reset = [&](const property_field &field) {
                reset = true;
                if (const auto *declared = declaration(field.pointer.substr(fieldsPointer.size()))) {
                    resetField = declared->name;
                }
            };
            walk.values = &values;
            const bool drawnEdit = mDrawers->draw_json(title, fields, missing, section, walk);
            if (selected != nullptr) {
                if (!missing && !selected->writes.empty()) {
                    if (moved.has_value()) {
                        moved->objects = selected->objects;
                    }
                    edits.emplace_back(script_edit{
                      .script = script, .shown = std::move(rows.shown), .resetField = std::move(resetField),
                    }, std::move(moved));
                }
                continue;
            }
            if (drawnEdit && !missing) {
                for (const core::json::member field : fields.root().members()) {
                    const scripting::script_field_info *declared =
                      type != nullptr ? type->find_field(field.key) : nullptr;
                    if (declared == nullptr || field.item == rows.shown.root()[field.key]) {
                        continue;
                    }
                    using kind = scripting::script_field_kind;
                    const auto element = declared->kind == kind::LIST ? declared->elementKind : declared->kind;
                    discrete = discrete || (declared->kind == kind::LIST && kit::drag_of_frame() == 0) ||
                      element == kind::ENUM || element == kind::ENTITY || element == kind::ASSET;
                }
                if (fields != rows.shown) {
                    const core::json::document *codeValues = reset && !playing ? &defaults : nullptr;
                    (void) value.set_pointer(
                      fieldsPointer, own_fields_after(type, entry["fields"], rows.shown, fields, codeValues)
                    );
                    changed = true;
                }
            }
        }
        if (changed) {
            // Keep only the rounding of the item committed on this press. Reading the live list
            // next frame instead would also accept a replacement made by the running script.
            if (!mListEdit.committedList.empty()) {
                const auto committed = value.at_pointer(mListEdit.committedList);
                if (committed.is_array()) {
                    mListEdit.original = core::json::document::from_value(committed);
                }
            }
            const auto written = support::run_command(
              context,
              "component.set",
              core::json::object({{"entity", guid.to_string()}, {"path", std::string(typeName)}, {"value", value}}),
              discrete ? 0 : support::coalesce_key(guid.to_string(), typeName)
            );
            if (written.has_value() && !listToPin.empty()) {
                persist_request request = {};
                request.entity = entity;
                request.path = std::move(listToPin);
                pin_or_warn(context, std::move(request));
            }
        }
        for (const auto &[edit, moved] : edits) {
            if (mSelection->apply_script(context, edit) && moved.has_value()) {
                pin_moved_items(context, *mSelection, edit.script, *moved);
            }
        }
        if (switched) {
            mSelection->set_script_enabled(context, switched->second, switched->first);
        }
        // A field losing focus may also have committed its whole set this frame. Switch after that write.
        if (toggle) {
            const bool enabled = live.root()["scripts"][*toggle]["enabled"].as_bool(true);
            toggle_switch(context, guid, typeName, enabled, toggle);
        }
#else
        (void) context;
        (void) grid;
        (void) guid;
        (void) typeName;
        (void) value;
#endif
    }

    bool inspector_panel::draw_component_menu(
      editor_context &context,
      const kit::property_section &section,
      const core::uuid &guid,
      std::string_view typeName,
      const core::json::document *value,
      std::optional<usize> scriptEntry,
      bool missingScript,
      const script_key *sharedScript,
      u64 attachment
    ) {
        // The header's open state stays with the component. A pending Remove belongs to these targets only.
        const bool multi = mSelection != nullptr;
        std::optional<kit::id_scope> targets = {};
        if (multi) {
            targets.emplace(mSelectionScope);
        }
        // A slot can stay put through a reorder while a different class or occurrence takes its place.
        std::optional<kit::id_scope> scriptClass = {};
        std::optional<kit::id_scope> occurrence = {};
        script_key shown = {};
        if (scriptEntry && value != nullptr) {
            const auto entries = value->root()["scripts"];
            const auto hash = entries[*scriptEntry]["hash"].as_u64();
            usize turn = 0;
            for (usize index = 0; index < *scriptEntry; ++index) {
                if (entries[index]["hash"].as_u64() == hash) {
                    ++turn;
                }
            }
            shown = {hash, turn};
            scriptClass.emplace(shown.hash);
            occurrence.emplace(shown.turn);
        }
        if (section.menu_requested()) {
            mMenuAnchor = kit::rect{section.menu_at(), section.menu_at()};
            mMenuOwner = mActionScope;
            mMenuAttachment = attachment;
            mComponentClipboard = component_values::read(context);
            kit::open_popup(COMPONENT_MENU_KEY);
        } else if (mMenuOwner != mActionScope || mMenuAttachment != attachment) {
            // Section keys repeat across objects and a script slot can acquire another copy of the same class.
            kit::close_popup(COMPONENT_MENU_KEY);
            return false;
        }
        const kit::popup_menu menu(COMPONENT_MENU_KEY, {.anchor = mMenuAnchor});
        if (!menu.open()) {
            return false;
        }
        if (value != nullptr && scriptEntry.has_value()) {
            const core::json::value entry = value->root()["scripts"][*scriptEntry];
            const kit::menu_item_props open = {.label = "Open Script", .enabled = !missingScript};
            const kit::menu_item_props show = {.label = "Open in Explorer", .enabled = !missingScript};
            if (kit::menu_item(OPEN_SCRIPT_ITEM, open)) {
                support::fire_command(context, "script.open", open_script_args(entry, false));
            }
            if (kit::menu_item(SHOW_IN_FOLDER_ITEM, show)) {
                support::fire_command(context, "script.open", open_script_args(entry, true));
            }
        }
        if (component_values::draw(context, mComponentClipboard, mSelection.get(), typeName, shown)) {
            return true;
        }
        kit::menu_separator();
        scene::scene &scene = context.scene();
        const ecs::entity entity = scene.find_guid(guid);
        const core::result<ecs::component_id> id = access::resolve_component_type(context.components(), typeName);
        if (kit::menu_item(COPY_JSON_ITEM, {.label = COPY_JSON_ITEM, .enabled = !multi})) {
            if (typeName == sprite_rows::PICTURE && sprite_rows::paired(context, guid)) {
                sprite_rows::copy_pair(context, guid);
            } else if (value != nullptr && scriptEntry.has_value()) {
                // One script's section copies that script alone, as the component holding it only: still a value
                // component.set takes, like the section's Remove, which removes that script alone.
                core::json::document copied = *value;
                core::json::document scripts = core::json::document::array();
                if (*scriptEntry < value->root()["scripts"].size()) {
                    scripts.push_back(value->root()["scripts"][*scriptEntry]);
                }
                copied.set("scripts", scripts);
                kit::set_clipboard_text(copied.to_string(true));
            } else if (value != nullptr) {
                kit::set_clipboard_text(value->to_string(true));
            } else if (id.has_value() && !entity.is_null()) {
                const core::result<core::json::document> read = access::read_component(scene, entity, id.value());
                if (read.has_value()) {
                    kit::set_clipboard_text(read.value().to_string(true));
                }
            }
        }
        if (multi) {
            (void) kit::tooltip(SINGLE_OBJECT_HINT);
        }
        kit::menu_separator();
        const bool removable = id.has_value() && id.value() != scene.ids().localTransform &&
          (!missingScript || context.play().is_editing());
        const kit::menu_item_props remove = {.label = REMOVE_ITEM, .emphasis = kit::tone::ERR, .enabled = removable};
        if (kit::menu_item(REMOVE_ITEM, remove)) {
            if (typeName == sprite_rows::PICTURE && (multi || sprite_rows::paired(context, guid))) {
                if (!multi || mSelection->ready(context, id.value())) {
                    sprite_rows::remove(context);
                }
            } else if (sharedScript != nullptr) {
                mSelection->remove_script(context, *sharedScript);
            } else if (multi) {
                mSelection->remove(context, id.value());
            } else if (scriptEntry && !context.play().is_editing()) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
                remove_play_scripts(context, shown, std::span(&guid, 1));
#endif
            } else {
                remove_inspected_entry(context, guid, typeName, value, scriptEntry);
            }
            return true;
        }
        return false;
    }

    bool inspector_panel::draw_add_button(const kit::property_grid &grid, kit::rect &button, std::string_view reason) {
        const kit::kit_context &kit = kit::require_kit();
        const kit::token_set &tokens = kit.tokens();
        const f32 line = tokens.px(kit::metric::LINE_WIDTH);
        const f32 padding = scaled_px(ADD_COMPONENT_PADDING, tokens);
        const f32 side = tokens.px(kit::metric::PAD_CONTROL);
        const f32 height = kit::height_of(kit::control_height::LARGE, tokens);
        const math::vec2 origin = kit::layout_cursor();
        const f32 left = grid.left();
        const f32 right = grid.left() + grid.width();
        const kit::rect wrapper{
          math::vec2(left, origin.y),
          math::vec2(right, origin.y + line + padding * 2.0f + height),
        };
        button = {
          math::vec2(left + side, origin.y + line + padding),
          math::vec2(std::max(left + side, right - side), origin.y + line + padding + height),
        };
        reserve_block(ADD_COMPONENT_BLOCK_KEY, wrapper);
        const kit::layout_guard below;
        const kit::rect rule{wrapper.min, math::vec2(right, origin.y + line)};
        kit::separator({kit::separator_direction::HORIZONTAL}, rule);
        const kit::button_props props = {
          .label = "Add Component",
          .icon = "action.add",
          .look = kit::button_look::DASHED,
          .height = kit::control_height::LARGE,
          .iconSize = kit::metric::ICON_SMALL,
          .fill = true,
        };
        if (!reason.empty()) {
            const kit::disabled_scope disabled;
            (void) kit::button(ADD_COMPONENT_KEY, props, button);
            (void) kit::tooltip(reason);
            return false;
        }
        return kit::button(ADD_COMPONENT_KEY, props, button);
    }

    void inspector_panel::draw_add_component(
      editor_context &context,
      const kit::property_grid &grid,
      const core::uuid &guid
    ) {
        kit::rect button = {};
        const auto reason = mSelection ? SINGLE_OBJECT_HINT : std::string_view{};
        const bool pressed = draw_add_button(grid, button, reason);
        if (mSelection) {
            return;
        }
        const auto &tokens = kit::require_kit().tokens();
        const kit::layout_guard below;
        if (pressed) {
            mAddComponentFilter.clear();
            mAddScripts.reset();
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            if (context.play().is_editing() && context.can_run_scripts() && context.asset_database()) {
                mAddScripts = std::make_shared<script_attachment>();
                mAddScripts->shortcut = true;
                mAddScripts->prepare(context, guid);
            }
#endif
            mOpenComponentGroups.clear();
            mFilterFocus = true;
            kit::open_popup(ADD_COMPONENT_MENU_KEY);
        }
        (void) kit::tooltip("Add a component to the entity");

        const kit::popup_menu menu(
          ADD_COMPONENT_MENU_KEY, {.anchor = button, .openerWidth = false, .keepSide = true}
        );
        if (!menu.open()) {
            mAddScripts.reset();
            return;
        }
        // The filter takes the keyboard as the menu appears and narrows the list while it is typed.
        const kit::search_field_props filter = {
          .placeholder = "Search components",
          .height = kit::field_height::SMALL,
          .width = kit::popup_px(ADD_FILTER_WIDTH, tokens),
          .takeFocus = mFilterFocus,
          .live = true,
        };
        const auto edit = kit::search_field(ADD_FILTER_KEY, mAddComponentFilter, filter);
        mFilterFocus = false;
        const math::vec2 gap(filter.width, kit::popup_px(3.0f, tokens));
        reserve_block("filter_gap", kit::rect::at(kit::layout_cursor(), gap));

        const auto rows = component_choices(context, guid, mAddComponentFilter, mAddScripts.get());
        if (rows.empty()) {
            kit::label({"No component matches.", kit::type_role::BODY, kit::colour_token::MUTED});
            return;
        }
        const bool searching = !mAddComponentFilter.empty();
        const component_choice *suggestion = searching ? &rows[kit::menu_search_index(rows.size())] : nullptr;
        std::string_view group = {};
        bool expanded = false;
        for (const auto &row : rows) {
            if (!searching && row.group != group) {
                group = row.group;
                const kit::id_scope headings("groups");
                const auto found = std::ranges::find(mOpenComponentGroups, group);
                expanded = found != mOpenComponentGroups.end();
                if (kit::menu_item(group, {.label = group, .expanded = expanded})) {
                    if (expanded) {
                        mOpenComponentGroups.erase(found);
                    } else {
                        mOpenComponentGroups.emplace_back(group);
                    }
                    expanded = !expanded;
                }
            }
            if (!searching && !expanded) {
                continue;
            }

            std::string detail = searching ? std::string(row.group) : std::string();
            if (row.shared) {
                if (searching) {
                    detail += " / ";
                }
                detail += row.registered;
            }
            std::string refusal = {};
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            if (row.script) {
                refusal = mAddScripts->duplicate(context, *row.script);
            }
#endif
            const kit::menu_item_props choice = {
              .label = row.title,
              .detail = detail,
              .icon = row.script ? "component.script" :
                row.registered == "conjure.renderer.post_process_volume" ? icon_of(row.registered) : "",
              .enabled = refusal.empty(),
              .nested = !searching,
              .suggested = &row == suggestion,
            };
            const bool picked = kit::menu_item(row.registered, choice);
            if (!choice.enabled) {
                (void) kit::tooltip(refusal);
                continue;
            }
            if (picked || (choice.suggested && edit.submitted)) {
                if (!picked) {
                    kit::close_current_popup();
                }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
                if (row.script) {
                    if (!mAddScripts->attach(context, *row.script, true)) {
                        context.script_request() = mAddScripts;
                    }
                    return;
                }
#endif
                support::fire_command(
                  context,
                  "component.add",
                  core::json::object({{"entity", guid.to_string()}, {"type", row.registered}})
                );
                return;
            }
        }
    }

    void inspector_panel::refresh_marker_key(editor_context &context, const core::uuid &guid) {
        const play_controller &play = context.play();
        // The game changes values without a command, so a running session moves the key every simulated frame; a
        // paused one only when a command, a pin or play.start / stop does.
        const bool same = mMarkerEntity == guid && mMarkerRevision == context.revision() &&
          mMarkerVersion == play.marker_version() && mMarkerFrame == play.simulation_frame();
        if (same) {
            return;
        }
        mMarkers.clear();
        mMarkerEntity = guid;
        mMarkerRevision = context.revision();
        mMarkerVersion = play.marker_version();
        mMarkerFrame = play.simulation_frame();
    }

    const inspector_panel::component_marker &inspector_panel::marker_of(
      editor_context &context,
      const core::uuid &guid,
      std::string_view typeName,
      const core::json::document *value
    ) {
        for (const component_marker &marker : mMarkers) {
            if (marker.component == typeName) {
                return marker;
            }
        }
        component_marker marker = {};
        marker.component = std::string(typeName);
        core::result<core::json::document> before = context.play().snapshot_component_json(guid, typeName);
        if (before.has_value()) {
            marker.before = std::move(before).value();
        }
        if (value != nullptr) {
            marker.changed = differs_from_snapshot(context, typeName, *value, marker.before);
        } else {
            // A collapsed section: its fields are not drawn, so the component is read for the marker alone.
            const scene::scene &scene = context.scene();
            const ecs::entity entity = scene.find_guid(guid);
            const core::result<ecs::component_id> id = access::resolve_component_type(context.components(), typeName);
            core::result<core::json::document> live = core::json::document::object();
            if (id.has_value() && !entity.is_null()) {
                live = access::read_component(scene, entity, id.value());
                ++mMarkerReads;
            }
            marker.changed = live.has_value() && id.has_value() &&
              differs_from_snapshot(context, typeName, live.value(), marker.before);
        }
        mMarkers.push_back(std::move(marker));
        return mMarkers.back();
    }
}
