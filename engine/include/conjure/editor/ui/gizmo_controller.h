#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/ui/theme_applier.h"

#include "conjure/core/api.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"

#include <memory>
#include <optional>
#include <string_view>
#include <vector>

// Transform gizmos over ImGuizmo (docs/design/04_editor.md 3.9): the first manipulated frame opens a
// transaction and caches the selected entities' world matrices; every frame with a delta dispatches
// component.set_many on the local transforms (through the parents' inverse world matrices, pivoting at the
// centroid) with the drag session as coalesce key; the release ends the transaction. Descendants of selected
// entities follow their ancestor instead of receiving the delta themselves. A drag keeps the operation it began
// with; a tool chosen meanwhile applies from the next drag. The Select tool (SELECT) draws no handles and starts no
// drag: the Scene view still picks entities by click.
//
// ImGuizmo keeps one state for the whole process (the drag in progress, the handle hovered in the last frame) and one
// style, not one per ImGui context. A gizmo drawn in another ImGui context than the last one (a project.open restart,
// a test's frame scope) therefore resets that state first, so no drag or hover carries over from the old context, and
// every draw colours ImGuizmo from the shown theme (apply_gizmo_style with highlight()), then gives its axes and planes
// the kit's axis tokens and, in an edit, a hovered or dragged axis handle that axis's own hover colour
// (gizmo_hover_colour): ImGuizmo lights every hovered handle in one colour, which the controller sets before each draw
// from the handle ImGuizmo reported in its last frame. A handle of no single axis (the centre, a screen rotation, a
// uniform scale) and every handle during play keep the highlight's role.
//
// The rings of ROTATE and UNIVERSAL are the editor's own (rotate_rings.h): ImGuizmo's could hardly be taken, nor turned
// evenly, when seen from their edge. So are the handles of SCALE (scale_handles.h): ImGuizmo has none for two axes.
// They wear the same style.

namespace conjure::editor::ui {

    class rotate_rings;
    class scale_handles;
    struct handle_view;
    enum class ring_handle : u8;

    /// <summary>
    /// The gizmo's tool: TRANSLATE (Move), ROTATE, SCALE, UNIVERSAL (all three at once; no toolbar button reaches it),
    /// and SELECT, which has no handles: the Select tool, under which the Scene view still picks by click.
    /// </summary>
    enum class gizmo_operation : u8 {
        TRANSLATE = 0,
        ROTATE,
        SCALE,
        UNIVERSAL,
        SELECT                  // no handles: the Select tool; the Scene view still picks by click
    };

    enum class gizmo_space : u8 {
        LOCAL = 0,
        WORLD
    };

    /// <summary>
    /// A world axis: of the gizmo's handles, and of the Scene view's view-axes disc.
    /// </summary>
    enum class gizmo_axis : u8 {
        X = 0,
        Y,
        Z
    };

    /// <summary>
    /// A handle of the Scale tool: a line scales its axis, a square its two axes, and ALL all three. ALL is the centre
    /// and, while the axes are locked together, the one line there is.
    /// </summary>
    enum class scale_handle : u8 {
        X = 0,
        Y,
        Z,
        YZ,
        ZX,
        XY,
        ALL
    };

    /// <summary>
    /// How far a gizmo handle of an axis moves from its axis colour towards white while it is under the pointer or
    /// dragged in an edit (04b 3.16.12): far enough to show at a glance, near enough to stay that axis's colour.
    /// </summary>
    inline constexpr f32 GIZMO_HOVER_MIX = 0.45f;

    /// <summary>
    /// The wire name of an operation ("translate", "select").
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(gizmo_operation operation) noexcept;

    /// <summary>
    /// "x", "y", "z"; "" outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(gizmo_axis axis) noexcept;

    /// <summary>
    /// An axis's colour: the current kit context's AXIS_X, AXIS_Y or AXIS_Z token, or the kit's fixed constant of that
    /// token without one (the same in every theme, 04b 3.16.2).
    /// </summary>
    [[nodiscard]] CONJURE_API theme_colour gizmo_axis_colour(gizmo_axis axis) noexcept;

    /// <summary>
    /// The colour a handle of an axis takes under the pointer and while dragged in an edit: its axis colour mixed
    /// GIZMO_HOVER_MIX towards white, opaque. One colour served every axis before, the accent, which is the Z axis's
    /// blue in Midnight, so a hovered X or Y handle read as Z (04b 3.16.12).
    /// </summary>
    [[nodiscard]] CONJURE_API theme_colour gizmo_hover_colour(gizmo_axis axis) noexcept;

    class CONJURE_API gizmo_controller {
        private:
            struct dragged_entity {
                core::uuid guid = {};
                math::mat4 worldMatrix = math::mat4(1.0f);
                math::vec3 initialScale = math::vec3(1.0f);
                math::vec3 stretch = math::vec3(1.0f);
                bool sentPosition = false;
                bool sentRotation = false;
                bool sentScale = false;
            };

            std::vector<dragged_entity> mDragged = {};
            math::mat4 mPivot = math::mat4(1.0f);
            gizmo_operation mOperation = gizmo_operation::TRANSLATE;        // the tool chosen
            gizmo_operation mDragOperation = gizmo_operation::TRANSLATE;    // the tool the open drag began with
            gizmo_space mSpace = gizmo_space::WORLD;
            scene_moment mDragMoment = {};
            u64 mDragSession = 0;
            u32 mManipulations = 0;
            f32 mSnapTranslate = 0.5f;
            f32 mSnapRotateDegrees = 15.0f;
            f32 mSnapScale = 0.1f;
            std::unique_ptr<rotate_rings> mRings{};
            std::unique_ptr<scale_handles> mScales{};
            std::optional<gizmo_axis> mLitAxis = std::nullopt;     // the axis handle the last draw lit
            std::optional<scale_handle> mLitScale = std::nullopt;   // the Scale tool's handle it lit
            bool mDragging = false;
            bool mUseSnap = false;
            bool mOverHandle = false;
            bool mOverRing = false;         // the handle the last draw was over is a ring
            bool mAwaitRelease = false;     // a drag was ended with the button down: no gizmo until it is released

        public:
            gizmo_controller();
            ~gizmo_controller();

            gizmo_controller(const gizmo_controller &) = delete;
            gizmo_controller &operator=(const gizmo_controller &) = delete;

        public:
            /// <summary>
            /// Draws the gizmo for the current selection inside the viewport rectangle and applies the user's
            /// manipulation. Call once per frame between ImGui::Begin and End of the viewport window.
            /// Returns true in a frame that moved the selection (ImGuizmo reported a manipulation, or a drag's delta
            /// was applied). While SELECT is the active operation it draws nothing, reports no hover and starts no
            /// drag; a drag begun with another tool before SELECT was chosen finishes with that tool. While
            /// 'covered', something drawn over the handles has the pointer: they neither light nor take the press.
            /// </summary>
            bool draw(
              editor_context &context,
              const math::vec2 &rectMin,
              const math::vec2 &rectSize,
              bool navigating = false,
              bool covered = false
            );

            /// <summary>
            /// Applies a delta matrix to the selection as if the gizmo produced it (tests, keyboard nudges):
            /// begins the drag when none is open.
            /// </summary>
            void apply_delta(editor_context &context, const math::mat4 &deltaWorld);

            /// <summary>
            /// Ends an open drag and its undo transaction (the release does it in draw()). When the left mouse
            /// button is still down, the drag was cut short (the viewport was hidden, the selection went away):
            /// draw() then shows no gizmo until the button is released, so the press that belonged to the ended
            /// drag cannot start another one.
            /// </summary>
            void end_drag(editor_context &context);

            /// <summary>
            /// Chooses the tool. An open drag keeps the tool it began with until it ends: ImGuizmo finishes a drag
            /// only in the handler of its own operation, so switching mid-drag would leave it open (and its undo
            /// transaction with it) and make the entity jump when the tool came back.
            /// </summary>
            void set_operation(gizmo_operation operation) noexcept {
                mOperation = operation;
            }

            /// <summary>
            /// The tool chosen; the one an open drag uses is active_operation().
            /// </summary>
            [[nodiscard]] gizmo_operation operation() const noexcept {
                return mOperation;
            }

            /// <summary>
            /// The tool the gizmo draws and edits with: the open drag's, else the one chosen.
            /// </summary>
            [[nodiscard]] gizmo_operation active_operation() const noexcept {
                return mDragging ? mDragOperation : mOperation;
            }

            void set_space(gizmo_space space) noexcept {
                mSpace = space;
            }

            [[nodiscard]] gizmo_space space() const noexcept {
                return mSpace;
            }

            /// <summary>
            /// Snapping and its steps: world units for translate (and universal's arrows and scale handles), degrees
            /// for rotate (and universal's rings), a factor for scale. The defaults are 0.5, 15 and 0.1 with snapping
            /// off; the workspace toolbar's Snap toggle and step field drive it. Ctrl, held during a drag, turns it
            /// round for that long.
            /// </summary>
            void set_snap(bool enabled, f32 translate, f32 rotateDegrees, f32 scale) noexcept;

            [[nodiscard]] bool snap_enabled() const noexcept {
                return mUseSnap;
            }

            [[nodiscard]] f32 snap_translate() const noexcept {
                return mSnapTranslate;
            }

            [[nodiscard]] f32 snap_rotate_degrees() const noexcept {
                return mSnapRotateDegrees;
            }

            [[nodiscard]] f32 snap_scale() const noexcept {
                return mSnapScale;
            }

            /// <summary>
            /// World centre of the handles, including the shared pivot of a multiple selection. Other Scene
            /// tools leave the gizmo's centre clear even when their own object is away from that pivot.
            /// </summary>
            [[nodiscard]] std::optional<math::vec3> pivot_position() const noexcept {
                if (active_operation() == gizmo_operation::SELECT || mDragged.empty() || mAwaitRelease) {
                    return std::nullopt;
                }
                return math::vec3(mPivot[3]);
            }

            [[nodiscard]] bool is_dragging() const noexcept {
                return mDragging;
            }

            /// <summary>
            /// True when the last draw() showed the gizmo and the mouse was over one of its handles (the previous
            /// frame's hotspot, as ImGuizmo reports it) or a drag is in progress. False after a draw() that showed
            /// no gizmo (no frame, no scene, an empty selection, or a cut-short drag whose button is still down),
            /// so the viewport can pick again.
            /// </summary>
            [[nodiscard]] bool is_over() const noexcept {
                return mOverHandle;
            }

            [[nodiscard]] u32 manipulation_count() const noexcept {
                return mManipulations;
            }

            /// <summary>
            /// The axis whose handle the last draw() lit in its hover colour (gizmo_hover_colour): in an edit, the axis
            /// handle (or the plane across that axis) ImGuizmo found under the pointer or dragged in its frame before.
            /// Nullopt when that was no axis handle, while playing or paused, and after a draw() that showed no gizmo.
            /// </summary>
            [[nodiscard]] const std::optional<gizmo_axis> &lit_axis() const noexcept {
                return mLitAxis;
            }

            /// <summary>
            /// The Scale tool's handle under the pointer or held in the last draw(), in an edit and in play.
            /// </summary>
            [[nodiscard]] const std::optional<scale_handle> &lit_scale() const noexcept {
                return mLitScale;
            }

            /// <summary>
            /// The role the gizmo highlights its handles with (theme_applier.h): ACCENT while editing; while playing or
            /// paused PERSIST when every entity the gizmo moves has an entity pin of its own (stopping keeps the drag),
            /// PLAY otherwise, a field, component or ancestor pin included (stopping keeps only what those pins
            /// cover). draw() colours ImGuizmo with it before every draw.
            /// </summary>
            [[nodiscard]] gizmo_highlight highlight(const editor_context &context) const;

        private:
            void begin_drag(editor_context &context);
            [[nodiscard]] bool gather_selection(editor_context &context);
            void apply_axis_style(gizmo_highlight highlight, bool wasOver);
            /// <summary>
            /// Finds, takes, and draws the Scale tool's handles; returns what the drag scales the selection by since
            /// the last frame.
            /// </summary>
            [[nodiscard]] math::mat4 use_scale_handles(
              const handle_view &view,
              gizmo_highlight highlight,
              bool locked,
              bool snapping,
              bool reachable,
              bool pressed
            );
            void draw_scale_handles(const handle_view &view, gizmo_highlight highlight);
            void draw_rings(
              const math::vec2 &rectMin,
              const math::vec2 &rectSize,
              gizmo_highlight highlight,
              std::optional<ring_handle> over
            );
    };
}
