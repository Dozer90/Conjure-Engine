#include "conjure/editor/ui/panels/toolbar_panel.h"

#include "editor/ui/own_layouts.h"
#include "editor/ui/prefab_screen.h"
#include "editor/ui/ui_common.h"

#include "conjure/editor/kit/kit.h"
#include "conjure/editor/play_controller.h"

#include <algorithm>
#include <array>
#include <format>
#include <string_view>

// The toolbar, drawn with the widget kit alone (docs/design/04b_editor_widget_kit.md 3.16.3 E3 to E9). The pins of a
// play session are the Persist panel's (editor UX round 2, items 5 and 16): no toolbar control lists them.

namespace conjure::editor::ui {

    namespace {
        constexpr f32 MIN_SNAP_STEP = 0.001f;       // ImGuizmo silently skips steps near zero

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
              "Select: pick entities in the Scene view (Q in the Scene panel)",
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
        /// <summary>Room for the usual value at 40 px, growing only when a longer step needs it.</summary>
        [[nodiscard]] f32 snap_step_width(const kit::kit_context &kit, f32 step) {
            std::array<char, 32> buffer = {};
            const std::string_view text = kit::format_number(static_cast<f64>(step), -1, true, buffer);
            const f32 width = kit.metrics().measure(kit::type_role::MONO, text).x;
            return std::max(40.0f * kit.tokens().scale, width + kit.tokens().px(kit::metric::PAD_FIELD) * 2.0f);
        }

        /// <summary>
        /// The space toggle (editor UX round 2, item 2): one icon button alone in its group, never lit (neither space
        /// is an "on" state): the globe in global space, the cube in local space; a click switches to the other.
        /// </summary>
        void draw_space(kit::toolbar_strip &strip, gizmo_controller &gizmo, bool preview) {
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
              preview ? PREFAB_READ_ONLY : world ? "Global space: the gizmo follows the world axes (click for local)"
                    : "Local space: the gizmo follows the entity's axes (click for global)"
            );
        }

        /// <summary>The same segmented track and toggle as the tools, followed by the current tool's step.</summary>
        void draw_snap(kit::toolbar_strip &strip, gizmo_controller &gizmo, bool preview) {
            kit::toolbar_group group(strip, kit::group_look::SEGMENTED);
            const kit::kit_context &kit = kit::require_kit();
            const kit::token_set &tokens = kit.tokens();
            const bool snap = gizmo.snap_enabled();
            const kit::toggle_props toggle = {.icon = "snap.magnet", .label = "Snap", .on = snap};
            f32 translate = gizmo.snap_translate();
            f32 rotate = gizmo.snap_rotate_degrees();
            f32 scale = gizmo.snap_scale();
            f32 &step = step_of(gizmo.operation(), translate, rotate, scale);
            bool enabled = snap;
            if (kit::toggle(toolbar_panel::SNAP_KEY, toggle)) {
                enabled = !snap;
            }
            (void) kit::tooltip(
              preview ? PREFAB_READ_ONLY : snap ? "Snap is on (hold Ctrl during a drag to switch it off)"
                    : "Snap is off (hold Ctrl during a drag to switch it on)"
            );
            const f32 before = step;
            {
                const kit::disabled_scope off(!snap);
                const snap_range range = range_of(gizmo.operation());
                const kit::number_field_props props = {
                  .speed = range.speed,
                  .minimum = static_cast<f64>(range.minimum),
                  .maximum = static_cast<f64>(range.maximum),
                  .height = kit::field_height::REGULAR,
                  .corners = kit::corner_flags::NONE,
                };
                const auto field = group.place({snap_step_width(kit, step), kit::height_of(props.height, tokens)});
                // The track supplies the field's edge. Leave its whole hit area available for typing and dragging.
                const auto paint = kit::painter::window();
                const kit::clip_scope inside(paint, field.inset(tokens.px(kit::metric::LINE_WIDTH)));
                (void) kit::number_field(toolbar_panel::SNAP_STEP_KEY, step, props, field);
                (void) kit::tooltip(
                  preview ? PREFAB_READ_ONLY : "The snap step of the current tool: drag it, or click to type"
                );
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
        const bool preview = context.viewed_prefab() && !context.viewed_prefab()->writable;
        // The Scene panel owns the gizmo; without that panel the tools, the space toggle and Snap show the defaults,
        // disabled (a member: a gizmo made per frame would allocate its drag list in a Debug build).
        gizmo_controller &target = gizmo != nullptr ? *gizmo : mDefaults;
        {
            const kit::disabled_scope noGizmo(gizmo == nullptr);
            draw_tools(target, strip, preview);
            const kit::disabled_scope locked(preview);
            draw_space(strip, target, preview);
            draw_snap(strip, target, preview);
        }
        // The play group, the only centred cluster, between two equal spacers (editor UX round 2, item 5: the
        // Persist pill that followed it is gone).
        (void) strip.spacer();
        const kit::disabled_scope readOnly(context.viewed_prefab() != nullptr);
        draw_play_controls(context, strip);
        (void) strip.spacer();
        draw_layout(context);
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

    void toolbar_panel::draw_tools(gizmo_controller &gizmo, kit::toolbar_strip &strip, bool preview) {
        const kit::toolbar_group tools(strip, kit::group_look::SEGMENTED);
        for (usize index = 0; index < TOOLS.size(); ++index) {
            const tool_entry &entry = TOOLS[index];
            const bool blocked = preview && entry.operation != gizmo_operation::SELECT;
            const kit::disabled_scope locked(blocked);
            const kit::toggle_props props = {
              .icon = entry.icon,
              .label = entry.name,
              .on = preview ? !blocked : gizmo.operation() == entry.operation,
            };
            if (kit::toggle(TOOL_KEYS[index], props) && !preview) {
                gizmo.set_operation(entry.operation);
            }
            (void) kit::tooltip(blocked ? PREFAB_READ_ONLY : entry.hint);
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
            // when it resumes the game. In Safe Mode the game can't play.
            const kit::disabled_scope off(editing && (!context.has_scene() || context.safe_mode()));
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
                if (editing) {
                    support::start_play(context);
                } else {
                    const std::string_view command = paused ? "play.resume" : "play.pause";
                    support::fire_command(context, command, core::json::document::object());
                }
            }
            (void) kit::tooltip(
              context.viewed_prefab() ? "Choose Back to play the scene." : editing ? "Play the scene (F5)"
              : paused ? "Resume the game (F5)"
                       : "Pause the game (F5)"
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
        const auto *current = mLayouts != nullptr ? mLayouts->library.find(mLayouts->active) : nullptr;
        const bool custom = mLayouts != nullptr && !mLayouts->active.empty() && current == nullptr;
        const kit::dropdown_props props = {
          .label = "Layout:",
          .value = current != nullptr ? std::string_view(current->name) : custom ? "Custom" : CURRENT_LAYOUT,
          .open = kit::is_popup_open(LAYOUT_MENU_KEY),
        };
        if (kit::dropdown(LAYOUT_KEY, props)) {
            // In the strip's window, at the dropdown's id level, where the menu below is drawn.
            kit::open_popup(LAYOUT_MENU_KEY);
        }
        (void) kit::tooltip(context.viewed_prefab() ? prefab_panel_notice(context) : "Choose or save a panel layout.");
        // Under the dropdown (the item submitted last; the tooltip's window gives it back).
        const kit::popup_menu menu(LAYOUT_MENU_KEY);
        if (!menu.open()) {
            return;
        }
        if (kit::menu_item("layout.default", {.label = CURRENT_LAYOUT})) {
            support::fire_command(context, "editor.layout.reset", core::json::document::object());
        }
        const bool writable = mLayouts != nullptr && mLayouts->library.error().empty();
        if (mLayouts != nullptr) {
            usize index = 0;
            for (const auto &entry : mLayouts->library.entries()) {
                const auto choose = [&](layout_action action) {
                    mLayouts->action = action;
                    mLayouts->target = entry.id;
                    mLayouts->field = entry.name;
                    mLayouts->error.clear();
                };
                const kit::menu row(std::format("layout.{}", index++), {.label = entry.name, .split = true});
                if (row.chosen()) {
                    choose(layout_action::USE);
                }
                if (row.open()) {
                    if (kit::menu_item("layout.update", {.label = "Update to Current", .enabled = writable})) {
                        choose(layout_action::UPDATE);
                    }
                    if (kit::menu_item("layout.rename", {.label = "Rename...", .enabled = writable})) {
                        choose(layout_action::RENAME);
                    }
                    kit::menu_separator();
                    if (kit::menu_item("layout.remove", {
                      .label = "Remove", .emphasis = kit::tone::ERR, .enabled = writable
                    })) {
                        choose(layout_action::REMOVE);
                    }
                }
            }
        }
        kit::menu_separator();
        if (kit::menu_item("layout.save", {.label = "Save Current Layout...", .enabled = writable})) {
            mLayouts->action = layout_action::SAVE;
            mLayouts->field.clear();
            mLayouts->error.clear();
        }
        if (!writable && mLayouts != nullptr) {
            (void) kit::tooltip(mLayouts->library.error());
        }
        if (kit::menu_item(LAYOUT_RESET_ITEM, {.label = "Reset Layout"})) {
            support::fire_command(context, "editor.layout.reset", core::json::document::object());
        }
    }
}
