#include "conjure/editor/ui/panels/toolbar_panel.h"

#include "editor/ui/display_text.h"
#include "editor/ui/ui_common.h"

#include "conjure/editor/kit/kit.h"
#include "conjure/editor/persist_list.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/ui/panels/persist_panel.h"

#include "conjure/ecs/entity.h"
#include "conjure/scene/scene.h"

#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

// The toolbar, drawn with the widget kit alone (docs/design/04b_editor_widget_kit.md 3.16.3 E3 to E9, 3.16.11), and
// the Persist pill's pinned list (3.16.11, phase 2).

namespace conjure::editor::ui {

    namespace {
        constexpr f32 MIN_SNAP_STEP = 0.001f;       // ImGuizmo silently skips steps near zero

        /// <summary>
        /// The widest text the snap step field usually shows ("12.25"), so it keeps one width while the step changes;
        /// a longer step widens it rather than being cut.
        /// </summary>
        constexpr std::string_view SNAP_STEP_SAMPLE = "00.00";

        /// <summary>
        /// One tool of the segmented group: its icon, its accessible name and its tooltip.
        /// </summary>
        struct tool_entry {
            std::string_view icon = {};
            std::string_view name = {};
            std::string_view hint = {};
            gizmo_operation operation = gizmo_operation::TRANSLATE;
        };

        // Q, W, E and R belong to the Scene panel (they act while it is focused or under the cursor). All, the
        // universal gizmo, left the toolbar (editor UX round 2, item 1): UNIVERSAL stays reachable from code alone.
        constexpr std::array<tool_entry, 4> TOOLS = {
            tool_entry{
              "tool.select",
              "Select (Q)",
              "Select: pick entities in the Scene view, no handles (Q in the Scene panel)",
              gizmo_operation::SELECT,
            },
            tool_entry{
              "tool.move", "Move (W)", "Move the selection (W in the Scene panel)", gizmo_operation::TRANSLATE,
            },
            tool_entry{
              "tool.rotate", "Rotate (E)", "Rotate the selection (E in the Scene panel)", gizmo_operation::ROTATE,
            },
            tool_entry{"tool.scale", "Scale (R)", "Scale the selection (R in the Scene panel)", gizmo_operation::SCALE},
        };

        /// <summary>
        /// The snap step field's range and drag speed for one gizmo operation (Select and universal snap with the
        /// translate step).
        /// </summary>
        struct snap_range {
            f32 minimum = 0.01f;
            f32 maximum = 100.0f;
            f64 speed = 0.05;
        };

        [[nodiscard]] snap_range range_of(gizmo_operation operation) noexcept {
            switch (operation) {
                case gizmo_operation::ROTATE:
                    return {1.0f, 180.0f, 1.0};
                case gizmo_operation::SCALE:
                    return {0.01f, 10.0f, 0.01};
                case gizmo_operation::TRANSLATE:
                case gizmo_operation::UNIVERSAL:
                case gizmo_operation::SELECT:
                default:
                    return {0.01f, 100.0f, 0.05};
            }
        }

        /// <summary>
        /// The step the snap field edits for one gizmo operation: rotate and scale have their own, the others snap
        /// with the translate step.
        /// </summary>
        [[nodiscard]] f32 &step_of(gizmo_operation operation, f32 &translate, f32 &rotate, f32 &scale) noexcept {
            if (operation == gizmo_operation::ROTATE) {
                return rotate;
            }
            if (operation == gizmo_operation::SCALE) {
                return scale;
            }
            return translate;
        }

        /// <summary>
        /// The width of a field that shows 'text' whole: the text in MONO, with the field's padding on both sides.
        /// </summary>
        [[nodiscard]] f32 field_width(const kit::kit_context &kit, std::string_view text) {
            return kit.metrics().measure(kit::type_role::MONO, text).x + kit.tokens().px(kit::metric::PAD_FIELD) * 2.0f;
        }

        /// <summary>
        /// The snap step field's width: the wider of the sample and the step as the field shows it (a 32-bit float's
        /// shortest text).
        /// </summary>
        [[nodiscard]] f32 snap_step_width(const kit::kit_context &kit, f32 step) {
            std::array<char, 32> buffer = {};
            const std::string_view text = kit::format_number(static_cast<f64>(step), -1, true, buffer);
            return std::max(field_width(kit, SNAP_STEP_SAMPLE), field_width(kit, text));
        }

        /// <summary>
        /// The space toggle (editor UX round 2, item 2): one icon button alone in its group, never lit (neither space
        /// is an "on" state): the globe in global space, the cube in local space; a click switches to the other.
        /// </summary>
        void draw_space(kit::toolbar_strip &strip, gizmo_controller &gizmo) {
            const kit::toolbar_group group(strip, kit::group_look::SEGMENTED);
            const bool world = gizmo.space() == gizmo_space::WORLD;
            const kit::icon_button_props props = {
              .icon = world ? "space.global" : "space.local",
              .label = world ? "Global space" : "Local space",
              .size = kit::icon_button_size::REGULAR,
              .iconSize = kit::metric::ICON_XLARGE,
            };
            if (kit::icon_button(toolbar_panel::SPACE_KEY, props)) {
                gizmo.set_space(world ? gizmo_space::LOCAL : gizmo_space::WORLD);
            }
            (void) kit::tooltip(
              world ? "Global space: the gizmo follows the world axes (click for local)"
                    : "Local space: the gizmo follows the entity's axes (click for global)"
            );
        }

        /// <summary>
        /// The Snap toggle, the magnet icon (editor UX round 2, item 3), with the step field joined to its right (one
        /// control, as the mockup's "Snap 0.5"): the button turns snapping on and off and is lit while it is on, the
        /// field edits the step of the gizmo's current tool and is disabled while snapping is off.
        /// </summary>
        void draw_snap(kit::toolbar_strip &strip, gizmo_controller &gizmo) {
            const kit::kit_context &kit = kit::require_kit();
            const kit::token_set &tokens = kit.tokens();
            const bool snap = gizmo.snap_enabled();
            const kit::button_props toggle = {
              .icon = "snap.magnet",
              .name = "Snap",
              .emphasis = snap ? kit::tone::ACCENT : kit::tone::NONE,
              .iconSize = kit::metric::ICON_LARGE,
              .corners = kit::corner_flags::LEFT,
            };
            f32 translate = gizmo.snap_translate();
            f32 rotate = gizmo.snap_rotate_degrees();
            f32 scale = gizmo.snap_scale();
            f32 &step = step_of(gizmo.operation(), translate, rotate, scale);
            const math::vec2 button = kit::measure(toggle, kit.metrics(), tokens);
            const f32 field = snap_step_width(kit, step);
            // The field overlaps the button by its edge, so the two share one line between them. The button draws it
            // and the field leaves it (joinedLeft): Snap's edge stays whole while the step is disabled (3.16.12).
            const f32 line = tokens.px(kit::metric::LINE_WIDTH);
            const kit::rect whole = strip.place(math::vec2(button.x + field - line, button.y));
            const kit::rect buttonArea{whole.min, math::vec2(whole.min.x + button.x, whole.max.y)};
            const kit::rect fieldArea{math::vec2(buttonArea.max.x - line, whole.min.y), whole.max};

            bool enabled = snap;
            if (kit::button(toolbar_panel::SNAP_KEY, toggle, buttonArea)) {
                enabled = !snap;
            }
            (void) kit::tooltip(snap ? "Snap on" : "Snap off");
            const f32 before = step;
            {
                const kit::disabled_scope off(!snap);
                const snap_range range = range_of(gizmo.operation());
                const kit::number_field_props props = {
                  .speed = range.speed,
                  .minimum = static_cast<f64>(range.minimum),
                  .maximum = static_cast<f64>(range.maximum),
                  .height = kit::field_height::REGULAR,
                  .corners = kit::corner_flags::RIGHT,
                  .joinedLeft = true,
                };
                (void) kit::number_field(toolbar_panel::SNAP_STEP_KEY, step, props, fieldArea);
                (void) kit::tooltip("The snap step of the current tool: drag it, or click to type");
            }
            if (enabled != snap || step != before) {
                gizmo.set_snap(
                  enabled,
                  std::max(translate, MIN_SNAP_STEP),
                  std::max(rotate, MIN_SNAP_STEP),
                  std::max(scale, MIN_SNAP_STEP)
                );
            }
        }
    }

    toolbar_panel::toolbar_panel() = default;

    toolbar_panel::~toolbar_panel() = default;

    void toolbar_panel::draw(editor_context &context, gizmo_controller *gizmo) {
        if (kit::current() == nullptr || !support::frame_is_open()) {
            return;
        }
        // A stock ImGui widget here would show the canary (3.16.7): the toolbar is drawn with the kit alone.
        const kit::stock_canary_scope canary;
        const kit::viewport_bar bar(WINDOW_NAME, kit::bar_edge::TOP, height());
        if (!bar.visible()) {
            return;
        }
        kit::toolbar_strip strip(STRIP_KEY, kit::strip_size::MAIN);
        // The Scene panel owns the gizmo; without that panel the tools, the space toggle and Snap show the defaults,
        // disabled (a member: a gizmo made per frame would allocate its drag list in a Debug build).
        gizmo_controller &target = gizmo != nullptr ? *gizmo : mDefaults;
        {
            const kit::disabled_scope noGizmo(gizmo == nullptr);
            draw_tools(target, strip);
            draw_space(strip, target);
            draw_snap(strip, target);
        }
        (void) strip.spacer();
        draw_play_controls(context, strip);
        draw_persist(context);
        (void) strip.spacer();
        draw_layout(context);
    }

    std::string_view toolbar_panel::take_panel_request() noexcept {
        return std::exchange(mPanelRequest, std::string_view());
    }

    std::optional<persist_entry> toolbar_panel::take_reveal_request() noexcept {
        return std::exchange(mRevealRequest, std::nullopt);
    }

    f32 toolbar_panel::height() noexcept {
        const kit::kit_context *kit = kit::current();
        if (kit == nullptr) {
            return 0.0f;
        }
        const kit::token_set &tokens = kit->tokens();
        return kit::height_of(kit::strip_size::MAIN, tokens) + tokens.px(kit::metric::LINE_WIDTH);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Private methods

    void toolbar_panel::draw_tools(gizmo_controller &gizmo, kit::toolbar_strip &strip) {
        const kit::toolbar_group tools(strip, kit::group_look::SEGMENTED);
        for (usize index = 0; index < TOOLS.size(); ++index) {
            const tool_entry &entry = TOOLS[index];
            const kit::toggle_props props = {
              .icon = entry.icon,
              .label = entry.name,
              .on = gizmo.operation() == entry.operation,
            };
            if (kit::toggle(TOOL_KEYS[index], props)) {
                gizmo.set_operation(entry.operation);
            }
            (void) kit::tooltip(entry.hint);
        }
    }

    void toolbar_panel::draw_play_controls(editor_context &context, kit::toolbar_strip &strip) {
        const play_state state = context.play().state();
        const bool editing = state == play_state::EDITING;
        const bool paused = state == play_state::PAUSED;
        // The lit controls show the play state (Play in the play colour, Pause lit while paused, faint what has nothing
        // to do): no text beside the group repeats it. Play/Pause, Stop, Step (editor UX round 2, item 4).
        const kit::toolbar_group play(strip, kit::group_look::SEGMENTED);
        {
            // One toggle: Play in Edit mode (as F5 and the Play menu's Play), Pause while playing, lit while paused,
            // when it resumes the game.
            const kit::disabled_scope off(editing && !context.has_scene());
            const kit::toggle_props props = {
              .icon = editing ? "play.play" : "play.pause",
              .label = editing ? "Play (F5)" : "Pause",
              .size = kit::icon_button_size::PLAY,
              .iconSize = kit::metric::ICON,
              .iconColour = editing ? kit::colour_token::PLAY : kit::colour_token::BODY_TEXT,
              .emphasis = kit::tone::PLAY,
              .on = paused,
            };
            if (kit::toggle(PLAY_KEY, props)) {
                const std::string_view command = editing ? "play.start" : paused ? "play.resume" : "play.pause";
                support::fire_command(context, command, core::json::document::object());
            }
            (void) kit::tooltip(
              editing  ? "Play the scene (F5)"
              : paused ? "Resume the game (F5)"
                       : "Pause the game"
            );
        }
        {
            const kit::disabled_scope off(editing);
            const kit::icon_button_props props = {
              .icon = "play.stop",
              .label = "Stop (Shift+F5)",
              .size = kit::icon_button_size::PLAY,
              .iconSize = kit::metric::ICON,
            };
            if (kit::icon_button(STOP_KEY, props)) {
                support::fire_command(context, "play.stop", core::json::document::object());
            }
            (void) kit::tooltip("Stop and return to the edited scene; pinned values are kept (Shift+F5)");
        }
        {
            // One fixed update per click in Play mode, as the Play menu's Step: a running game is paused first (pause
            // is synchronous, so the step finds it paused). play.step without a count; agents and tests that need
            // more send play.step {fixedSteps} themselves.
            const kit::disabled_scope off(editing);
            const kit::icon_button_props props = {
              .icon = "play.step",
              .label = "Step",
              .size = kit::icon_button_size::PLAY,
              .iconSize = kit::metric::ICON,
            };
            if (kit::icon_button(STEP_KEY, props)) {
                const bool ready =
                  paused || support::run_status(context, "play.pause", core::json::document::object()).has_value();
                if (ready) {
                    support::fire_command(context, "play.step", core::json::document::object());
                }
            }
            (void) kit::tooltip("Step one fixed update");
        }
    }

    void toolbar_panel::draw_layout(editor_context &context) {
        // The layouts menu, never an action of its own (3.16.12, the v12 images: one click reset the arrangement, with
        // no menu, no confirmation and no undo, so a misclick discarded it). A reset takes two deliberate clicks.
        const kit::dropdown_props props = {
          .label = "Layout",
          .value = CURRENT_LAYOUT,
          .open = kit::is_popup_open(LAYOUT_MENU_KEY),
        };
        if (kit::dropdown(LAYOUT_KEY, props)) {
            // In the strip's window, at the dropdown's id level, where the menu below is drawn.
            kit::open_popup(LAYOUT_MENU_KEY);
        }
        (void) kit::tooltip("Opens the layout menu: Reset layout");
        // Under the dropdown (the item submitted last; the tooltip's window gives it back).
        const kit::popup_menu menu(LAYOUT_MENU_KEY);
        if (!menu.open()) {
            return;
        }
        // Reset layout alone until named layouts exist: the dropdown names the one layout there is, and a row for it
        // would do nothing (no control without a use, 3.16.12).
        if (kit::menu_item(LAYOUT_RESET_ITEM, {.label = "Reset layout"})) {
            support::fire_command(context, "editor.layout.reset", core::json::document::object());
        }
    }

    void toolbar_panel::draw_persist(editor_context &context) {
        // "Persist 4", one label as the mockup draws it, in a fixed buffer: the toolbar draws every frame and must
        // not allocate for its counter.
        std::array<char, 32> text = {};
        const usize pins = context.play().persisted().size();
        const auto written = std::format_to_n(text.data(), text.size() - 1, "Persist {}", pins);
        const std::string_view shown(text.data(), static_cast<usize>(written.out - text.data()));
        {
            // Pins exist only while playing or paused (3.13), whatever is selected.
            const kit::disabled_scope off(context.play().is_editing());
            const kit::button_props props = {
              .label = shown,
              .icon = "persist.pin",
              .emphasis = kit::tone::PERSIST,
              .iconSize = kit::metric::PIN_ICON,
              // Drawn open while its list is up, as a dropdown is (3.16.12, S2).
              .open = kit::is_popup_open(PINNED_LIST_KEY),
            };
            if (kit::button(PERSIST_KEY, props)) {
                // In the strip's window, at the pill's id level, where the list below is drawn.
                kit::open_popup(PINNED_LIST_KEY);
            }
            (void) kit::tooltip("The values pinned in this play session: click to list them and go to one");
        }
        // Pins exist only while playing or paused: a list open when play stops (Shift+F5 or an agent's play.stop,
        // which leave it up) closes with the session, rather than say how to pin while nothing can be pinned.
        if (context.play().is_editing()) {
            kit::close_popup(PINNED_LIST_KEY);
        }
        // Under the pill (the item submitted last; the tooltip's window gives it back). The rows are rebuilt only
        // while the list is open, so the closed toolbar allocates nothing; the values change as the game plays.
        if (kit::is_popup_open(PINNED_LIST_KEY)) {
            build_pinned_rows(context);
        }
        const kit::popup_list_props props = {.empty = PINNED_LIST_EMPTY};
        if (const std::optional<usize> chosen = kit::popup_list(PINNED_LIST_KEY, mPinRows, props); chosen.has_value()) {
            go_to_pin(context, *chosen);
        }
    }

    void toolbar_panel::build_pinned_rows(editor_context &context) {
        const std::span<const persist_entry> entries = context.play().persisted().entries();
        const scene::scene *scene = context.has_scene() ? &context.scene() : nullptr;
        // Resized, not cleared: the strings keep their memory from one frame of the open list to the next.
        mPins.resize(entries.size());
        for (usize index = 0; index < entries.size(); ++index) {
            const persist_entry &entry = entries[index];
            pinned_pin &pin = mPins[index];
            const ecs::entity entity = scene != nullptr ? scene->find_guid(entry.entity) : ecs::entity{};
            pin.entity = entry.entity;
            pin.destroyed = entity.is_null();
            // "Entity > Component > Field" in the names people see (the inspector's, display_text.h), 3.16.11: the
            // entity named as the Persist panel names it, its guid shortened where it has no name or is gone, so what
            // was pinned still shows.
            pin.text.clear();
            persist_panel::append_entity_label(pin.text, scene, entry.entity);
            if (entry.scope == persist_scope::ENTITY) {
                if (entry.children) {
                    pin.text += " + children";
                }
            } else {
                pin.text += " > ";
                pin.text += persist_panel::target_title(context, entry);
            }
            if (pin.destroyed) {
                pin.detail.assign(DESTROYED_NOTE);
            } else if (entry.scope == persist_scope::ENTITY) {
                pin.detail.clear();
            } else {
                pin.detail = persist_panel::value_summary(context, entry);
            }
        }
        // The rows view the strings above, which stay put until the next rebuild.
        mPinRows.resize(mPins.size());
        for (usize index = 0; index < mPins.size(); ++index) {
            const pinned_pin &pin = mPins[index];
            kit::list_row &row = mPinRows[index];
            row.text = pin.text;
            row.detail = pin.detail;
            row.icon = {};
            row.detailRole = pin.destroyed ? kit::type_role::BODY : kit::type_role::MONO;
            row.detailColour = pin.destroyed ? kit::colour_token::FAINT : kit::colour_token::MUTED;
        }
    }

    void toolbar_panel::go_to_pin(editor_context &context, usize index) {
        if (index >= mPins.size()) {
            return;
        }
        const pinned_pin &pin = mPins[index];
        // A pin on an entity destroyed in play has nothing to select: selection.set would be refused (a WARN), so the
        // list only closes and the selection stays as it was.
        if (pin.destroyed) {
            return;
        }
        core::json::document entities = core::json::document::array();
        entities.push_back(pin.entity.to_string());
        const core::result<core::json::document> selected = support::run_command(
          context,
          "selection.set",
          core::json::object({{"entities", std::move(entities)}})
        );
        if (!selected.has_value()) {
            return;
        }
        mPanelRequest = INSPECTOR_PANEL;
        // The rows were built from the pins of this frame, in their order: the row's index is its pin's.
        const std::span<const persist_entry> entries = context.play().persisted().entries();
        if (index < entries.size()) {
            mRevealRequest = entries[index];
        }
    }
}
