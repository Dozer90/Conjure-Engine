#include "conjure/editor/ui/gizmo_controller.h"

#include "editor/core/commands/command_support.h"
#include "editor/ui/ui_common.h"

#include "conjure/editor/editor_camera.h"
#include "conjure/editor/kit/input.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/persist_list.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/undo_stack.h"

#include "conjure/core/assert.h"

// ImGuizmo.h names ImGui's types without including imgui.h: imgui.h comes first.
#include <imgui.h>
#include <ImGuizmo.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <optional>
#include <span>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        // The ImGui context ImGuizmo last ran in. ImGuizmo's state is one per process (it is not kept per context), so
        // this is too; a context's shutdown hook clears it.
        ImGuiContext *sImGuizmoContext = nullptr;
        ImGuiID sImGuizmoHook = 0;          // the shutdown hook on sImGuizmoContext

        void forget_imguizmo_context(ImGuiContext *context, ImGuiContextHook *hook) {
            (void) hook;
            if (sImGuizmoContext == context) {
                sImGuizmoContext = nullptr;
                sImGuizmoHook = 0;
            }
        }

        /// <summary>
        /// Points ImGuizmo at the current context and begins its frame. In another context than last time it first
        /// drops what it kept from the old one: a drag in progress (which would make the first Manipulate there report
        /// a manipulation) and the handle hovered in the old context's last frame.
        /// </summary>
        void begin_imguizmo_frame() {
            ImGuiContext *current = ImGui::GetCurrentContext();
            ImGuizmo::SetImGuiContext(current);
            if (current == sImGuizmoContext) {
                ImGuizmo::BeginFrame();
                return;
            }
            // Disabling ends any interaction in progress; the gizmo is enabled again at once.
            ImGuizmo::Enable(false);
            ImGuizmo::Enable(true);
            // BeginFrame moves this frame's hover into "last frame" and clears this frame's: twice clears both.
            ImGuizmo::BeginFrame();
            ImGuizmo::BeginFrame();
            // The old context, when it still exists (its hook would have cleared the pointer otherwise), lets go of
            // its hook, so switching back and forth between two contexts adds no hooks.
            if (sImGuizmoContext != nullptr) {
                ImGui::RemoveContextHook(sImGuizmoContext, sImGuizmoHook);
            }
            ImGuiContextHook hook = {};
            hook.Type = ImGuiContextHookType_Shutdown;
            hook.Callback = &forget_imguizmo_context;
            sImGuizmoHook = ImGui::AddContextHook(current, &hook);
            sImGuizmoContext = current;
        }

        [[nodiscard]] ImGuizmo::OPERATION to_imguizmo(gizmo_operation operation) noexcept {
            switch (operation) {
                case gizmo_operation::TRANSLATE:
                    return ImGuizmo::TRANSLATE;
                case gizmo_operation::ROTATE:
                    return ImGuizmo::ROTATE;
                case gizmo_operation::SCALE:
                    return ImGuizmo::SCALE;
                case gizmo_operation::UNIVERSAL:
                    return ImGuizmo::UNIVERSAL;
                case gizmo_operation::SELECT:
                    // draw() never hands ImGuizmo the Select tool: it has no handles.
                    CONJURE_ASSERT(false, "to_imguizmo: the Select tool has no ImGuizmo operation");
                    break;
            }
            return ImGuizmo::TRANSLATE;
        }

        [[nodiscard]] ImVec4 imguizmo_colour(const theme_colour &colour, f32 alpha) noexcept {
            return ImVec4(
              static_cast<f32>(colour.r) / 255.0f,
              static_cast<f32>(colour.g) / 255.0f,
              static_cast<f32>(colour.b) / 255.0f,
              alpha
            );
        }

        /// <summary>
        /// The axis a handle belongs to: an axis's arrow, ring or scale handle, or the plane across it (ImGuizmo
        /// colours a plane after the axis it is across: YZ is X's); nullopt for the centre, a screen rotation and a
        /// uniform scale.
        /// </summary>
        [[nodiscard]] std::optional<gizmo_axis> axis_of(ImGuizmo::MOVETYPE handle) noexcept {
            switch (handle) {
                case ImGuizmo::MT_MOVE_X:
                case ImGuizmo::MT_MOVE_YZ:
                case ImGuizmo::MT_ROTATE_X:
                case ImGuizmo::MT_SCALE_X:
                    return gizmo_axis::X;
                case ImGuizmo::MT_MOVE_Y:
                case ImGuizmo::MT_MOVE_ZX:
                case ImGuizmo::MT_ROTATE_Y:
                case ImGuizmo::MT_SCALE_Y:
                    return gizmo_axis::Y;
                case ImGuizmo::MT_MOVE_Z:
                case ImGuizmo::MT_MOVE_XY:
                case ImGuizmo::MT_ROTATE_Z:
                case ImGuizmo::MT_SCALE_Z:
                    return gizmo_axis::Z;
                default:
                    return std::nullopt;
            }
        }

        // ImGuizmo's scale handle gives positive axis ratios alone, even in Universal.
        // Already composed world deltas from other callers retain their original meaning.
        [[nodiscard]] bool axis_scale(gizmo_operation operation, const math::mat4 &delta) noexcept {
            if (operation != gizmo_operation::SCALE && operation != gizmo_operation::UNIVERSAL) {
                return false;
            }
            const math::vec3 ratios(delta[0][0], delta[1][1], delta[2][2]);
            return ratios.x > 0.0f && ratios.y > 0.0f && ratios.z > 0.0f &&
              delta == glm::scale(math::mat4(1.0f), ratios);
        }

        [[nodiscard]] bool is_identity(const math::mat4 &matrix) noexcept {
            const math::mat4 identity = math::mat4(1.0f);
            for (glm::length_t column = 0; column < 4; ++column) {
                for (glm::length_t row = 0; row < 4; ++row) {
                    if (std::abs(matrix[column][row] - identity[column][row]) > 1.0e-6f) {
                        return false;
                    }
                }
            }
            return true;
        }

        /// <summary>
        /// How far a decomposed member may stray from the stored one and still count as unchanged: the noise
        /// math::transform::from_matrix leaves in a member the drag never touched, relative to the member's size
        /// (at least 1). A rotate drag about an entity's own origin must not resend its position and scale, or the
        /// play edit log counts them as changed in play and their dots stay lit after pinning the rotation alone.
        /// </summary>
        constexpr f32 UNCHANGED_MEMBER_TOLERANCE = 1.0e-5f;

        [[nodiscard]] bool same_member(const math::vec3 &left, const math::vec3 &right) noexcept {
            for (glm::length_t axis = 0; axis < 3; ++axis) {
                const f32 scale = std::max(1.0f, std::abs(right[axis]));
                if (std::abs(left[axis] - right[axis]) > UNCHANGED_MEMBER_TOLERANCE * scale) {
                    return false;
                }
            }
            return true;
        }

        /// q and -q are the same rotation: either sign matching within the tolerance is unchanged.
        [[nodiscard]] bool same_member(const math::quat &left, const math::quat &right) noexcept {
            f32 same = 0.0f;
            f32 flipped = 0.0f;
            for (glm::length_t index = 0; index < 4; ++index) {
                same = std::max(same, std::abs(left[index] - right[index]));
                flipped = std::max(flipped, std::abs(left[index] + right[index]));
            }
            return std::min(same, flipped) <= UNCHANGED_MEMBER_TOLERANCE;
        }

        /// <summary>
        /// True when an ancestor of the entity is selected: the entity then follows that ancestor and must not
        /// receive the delta a second time.
        /// </summary>
        [[nodiscard]] bool has_selected_ancestor(editor_context &context, ecs::entity entity) {
            const scene::scene &scene = context.scene();
            for (ecs::entity up = scene.tree().parent_of(entity); !up.is_null(); up = scene.tree().parent_of(up)) {
                const std::optional<core::uuid> guid = scene.guid_of(up);
                if (guid.has_value() && context.selection().contains(*guid)) {
                    return true;
                }
            }
            return false;
        }
    }

    std::string_view to_string(gizmo_operation operation) noexcept {
        switch (operation) {
            case gizmo_operation::TRANSLATE:
                return "translate";
            case gizmo_operation::ROTATE:
                return "rotate";
            case gizmo_operation::SCALE:
                return "scale";
            case gizmo_operation::UNIVERSAL:
                return "universal";
            case gizmo_operation::SELECT:
                return "select";
        }
        return "translate";
    }

    std::string_view to_string(gizmo_axis axis) noexcept {
        switch (axis) {
            case gizmo_axis::X:
                return "x";
            case gizmo_axis::Y:
                return "y";
            case gizmo_axis::Z:
                return "z";
            default:
                return {};
        }
    }

    theme_colour gizmo_axis_colour(gizmo_axis axis) noexcept {
        kit::colour_token token = kit::colour_token::AXIS_X;
        theme_colour fixed = kit::AXIS_X_COLOUR;
        if (axis == gizmo_axis::Y) {
            token = kit::colour_token::AXIS_Y;
            fixed = kit::AXIS_Y_COLOUR;
        } else if (axis == gizmo_axis::Z) {
            token = kit::colour_token::AXIS_Z;
            fixed = kit::AXIS_Z_COLOUR;
        }
        const kit::kit_context *kit = kit::current();
        return kit != nullptr ? kit->tokens().colour(token) : fixed;
    }

    theme_colour gizmo_hover_colour(gizmo_axis axis) noexcept {
        constexpr theme_colour WHITE = {255, 255, 255, 255};
        theme_colour hovered = mix_theme_colours(gizmo_axis_colour(axis), WHITE, GIZMO_HOVER_MIX);
        hovered.a = 255;
        return hovered;
    }

    gizmo_controller::gizmo_controller() = default;
    gizmo_controller::~gizmo_controller() = default;

    void gizmo_controller::set_snap(bool enabled, f32 translate, f32 rotateDegrees, f32 scale) noexcept {
        mUseSnap = enabled;
        mSnapTranslate = translate;
        mSnapRotateDegrees = rotateDegrees;
        mSnapScale = scale;
    }

    bool gizmo_controller::draw(
      editor_context &context,
      const math::vec2 &rectMin,
      const math::vec2 &rectSize,
      bool navigating,
      bool covered
    ) {
        // ImGuizmo's own hover flag is refreshed only by a frame that draws the gizmo, so it would go stale here; so
        // would the handle it reported, which lights an axis only when the last draw showed the gizmo.
        const bool wasOver = mOverHandle;
        mOverHandle = false;
        mLitAxis = std::nullopt;
        if (!support::frame_is_open()) {
            return false;
        }
        if (mDragging && (mDragMoment != context.moment() || ImGui::IsKeyPressed(ImGuiKey_Escape, false))) {
            end_drag(context);
            return false;
        }
        if (rectSize.x <= 1.0f || rectSize.y <= 1.0f) {
            end_drag(context);
            return false;
        }
        if (!context.has_scene() || context.selection().empty()) {
            if (mDragging) {
                end_drag(context);
            }
            return false;
        }
        if (active_operation() == gizmo_operation::SELECT) {
            // The Select tool has no handles: nothing is drawn, hovered or dragged, and the Scene view picks by click.
            // A drag begun with another tool is not cut short: it keeps that tool (active_operation) until released.
            return false;
        }
        if (mAwaitRelease) {
            if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                return false;
            }
            mAwaitRelease = false;
        }
        if (!gather_selection(context)) {
            return false;
        }
        begin_imguizmo_frame();
        // ImGuizmo's style is process-global too: every draw takes the shown theme's colours and the state's highlight,
        // the kit's axis colours and, in an edit, the hovered axis's own hover colour.
        const gizmo_highlight role = highlight(context);
        apply_gizmo_style(support::theme_roles(context), role);
        apply_axis_style(role, wasOver);
        ImGuizmo::SetDrawlist(ImGui::GetWindowDrawList());
        ImGuizmo::SetRect(rectMin.x, rectMin.y, rectSize.x, rectSize.y);
        ImGuizmo::SetOrthographic(context.camera().is_orthographic());
        const math::mat4 view = context.camera().view_matrix();
        const math::mat4 projection = context.camera().projection_matrix(rectSize.x / rectSize.y);
        math::mat4 pivot = mPivot;
        // Universal draws the scale handles in the object's frame. Its centre move also snaps in the
        // supplied frame, so give that handle world axes once it has the press.
        if (mDragging && mDragOperation == gizmo_operation::UNIVERSAL && mSpace == gizmo_space::WORLD &&
          ImGuizmo::GetActiveHandleType() == ImGuizmo::MT_MOVE_SCREEN) {
            pivot = glm::translate(math::mat4(1.0f), math::vec3(mPivot[3]));
        }
        math::mat4 delta = math::mat4(1.0f);
        // The open drag's operation, whatever was chosen since: only the handler of that operation ends the drag.
        const gizmo_operation operation = active_operation();
        std::array<f32, 3> snap = {mSnapTranslate, mSnapTranslate, mSnapTranslate};
        if (operation == gizmo_operation::ROTATE) {
            snap = {mSnapRotateDegrees, mSnapRotateDegrees, mSnapRotateDegrees};
        } else if (operation == gizmo_operation::SCALE) {
            snap = {mSnapScale, mSnapScale, mSnapScale};
        }
        // Disabling ImGuizmo greys the handles. Hide only the dismissing press for this call so
        // the axes keep their colours and the popup still sees the press. Leave existing drags alone.
        const bool dismissing = !mDragging &&
          (navigating || covered || (kit::any_popup_open() && kit::mouse_clicked(kit::mouse_button::LEFT)));
        ImGuiIO &io = ImGui::GetIO();
        const bool down = io.MouseDown[ImGuiMouseButton_Left];
        const bool clicked = io.MouseClicked[ImGuiMouseButton_Left];
        const ImVec2 pointer = io.MousePos;
        const bool hidden = covered && !mDragging;
        if (dismissing) {
            io.MouseDown[ImGuiMouseButton_Left] = false;
            io.MouseClicked[ImGuiMouseButton_Left] = false;
        }
        if (hidden) {
            // Far from every handle, so none lights.
            io.MousePos = ImVec2(rectMin.x - 1.0e4f, rectMin.y - 1.0e4f);
        }
        const bool manipulated = ImGuizmo::Manipulate(
          &view[0][0],
          &projection[0][0],
          to_imguizmo(operation),
          mSpace == gizmo_space::LOCAL ? ImGuizmo::LOCAL : ImGuizmo::WORLD,
          &pivot[0][0],
          &delta[0][0],
          mUseSnap ? snap.data() : nullptr
        );
        if (dismissing) {
            io.MouseDown[ImGuiMouseButton_Left] = down;
            io.MouseClicked[ImGuiMouseButton_Left] = clicked;
        }
        io.MousePos = pointer;
        mOverHandle = !hidden && ImGuizmo::IsOver();
        const bool inUse = ImGuizmo::IsUsing();
        if (inUse && !mDragging) {
            begin_drag(context);
        }
        // Every delta ImGuizmo hands over while dragging is applied, not only those it reports as manipulated: it
        // reports a change against the last delta of any drag (it never resets that between drags, nor in a new
        // context), so a drag whose first move equals the previous drag's last one was lost. Its delta is measured
        // from the pivot passed in, which takes each applied delta, so an unchanged pointer gives the identity.
        const bool applied = mDragging && !is_identity(delta);
        if (applied) {
            mPivot = pivot;
            apply_delta(context, delta);
        }
        if (mDragging && (!inUse || !down)) {
            end_drag(context);
        }
        return manipulated || applied;
    }

    void gizmo_controller::apply_delta(editor_context &context, const math::mat4 &deltaWorld) {
        if (mDragged.empty() || !context.has_scene()) {
            return;
        }
        scene::scene &scene = context.scene();
        core::json::document sets = core::json::document::array();
        const bool scaling = axis_scale(active_operation(), deltaWorld);
        bool joined = false;
        const auto include = [&joined](bool &sent, bool changed) {
            if (changed && !sent) {
                sent = true;
                joined = true;
            }
            return sent;
        };
        for (dragged_entity &dragged : mDragged) {
            const ecs::entity entity = scene.find_guid(dragged.guid);
            if (entity.is_null()) {
                continue;
            }
            const auto stored = scene.local_transform_of(entity);
            const ecs::entity parent = scene.tree().parent_of(entity);
            math::mat4 toLocal = math::mat4(1.0f);
            if (!parent.is_null()) {
                const auto parentWorld = scene.world_transform_of(parent);
                if (parentWorld.has_value()) {
                    toLocal = glm::inverse(parentWorld->to_matrix());
                }
            }
            math::transform local = {};
            if (scaling && stored.has_value()) {
                // Stretching world axes can introduce shear. Keep the local frame and move only
                // the roots' centres in world space. A single object stays exactly where it is.
                local = *stored;
                const math::vec3 ratios(deltaWorld[0][0], deltaWorld[1][1], deltaWorld[2][2]);
                dragged.stretch *= ratios;
                local.scale = dragged.initialScale * dragged.stretch;
                if (mDragged.size() > 1) {
                    const math::vec3 centre(mPivot[3]);
                    const math::vec3 offset = math::vec3(dragged.worldMatrix[3]) - centre;
                    dragged.worldMatrix[3] = math::vec4(centre + ratios * offset, 1.0f);
                    local.position = math::vec3(toLocal * dragged.worldMatrix[3]);
                }
            } else {
                dragged.worldMatrix = deltaWorld * dragged.worldMatrix;
                local = math::transform::from_matrix(toLocal * dragged.worldMatrix);
            }
            const std::string guid = dragged.guid.to_string();
            // Only the members the drag changed (editor UX round 2, item 22): a move sends its position alone, and a
            // rotate or scale sends what moved, so pinning that member alone leaves nothing of the drag unpinned.
            const bool moves = active_operation() == gizmo_operation::TRANSLATE;
            if (include(dragged.sentPosition, !stored || !same_member(local.position, stored->position))) {
                sets.push_back(core::json::object({
                  {"entity", guid},
                  {"path", "transform.position"},
                  {"value", editor::support::vec3_json(local.position)},
                }));
            }
            if (!moves && include(dragged.sentRotation, !stored || !same_member(local.rotation, stored->rotation))) {
                sets.push_back(core::json::object({
                  {"entity", guid},
                  {"path", "transform.rotation"},
                  {"value", editor::support::quat_json(local.rotation)},
                }));
            }
            if (!moves && include(dragged.sentScale, !stored || !same_member(local.scale, stored->scale))) {
                sets.push_back(core::json::object({
                  {"entity", guid},
                  {"path", "transform.scale"},
                  {"value", editor::support::vec3_json(local.scale)},
                }));
            }
        }
        if (sets.root().size() == 0) {
            return;
        }
        // Coalescing keeps the first inverse and the last replay. A new member needs its own inverse,
        // and every replay from then on must include it, even on a frame with only a tiny change.
        if (joined) {
            ++mDragSession;
        }
        ++mManipulations;
        (void) support::run_command(context, "component.set_many", core::json::object({{"sets", sets}}), mDragSession);
    }

    void gizmo_controller::apply_axis_style(gizmo_highlight highlight, bool wasOver) {
        ImGuizmo::Style &style = ImGuizmo::GetStyle();
        // The planes keep ImGuizmo's own opacity, as apply_gizmo_style gives them.
        const ImGuizmo::Style defaults = ImGuizmo::Style();
        for (u8 index = 0; index < 3; ++index) {
            const theme_colour colour = gizmo_axis_colour(static_cast<gizmo_axis>(index));
            const int direction = ImGuizmo::DIRECTION_X + index;
            const int plane = ImGuizmo::PLANE_X + index;
            style.Colors[direction] = imguizmo_colour(colour, 1.0f);
            style.Colors[plane] = imguizmo_colour(colour, defaults.Colors[plane].w);
        }
        // During play the hovered handle keeps the highlight's role, which says whether Stop keeps the drag.
        if (highlight != gizmo_highlight::ACCENT) {
            return;
        }
        // ImGuizmo lights the handle it finds under the pointer in the same call that draws it, in one colour, so that
        // colour is set from the handle its last frame reported: the one being dragged, else the one hovered.
        if (mDragging) {
            mLitAxis = axis_of(ImGuizmo::GetActiveHandleType());
        } else if (wasOver) {
            mLitAxis = axis_of(ImGuizmo::GetHoveredHandleType());
        }
        if (mLitAxis.has_value()) {
            style.Colors[ImGuizmo::SELECTION] = imguizmo_colour(gizmo_hover_colour(*mLitAxis), 1.0f);
        }
    }

    gizmo_highlight gizmo_controller::highlight(const editor_context &context) const {
        if (context.play().is_editing()) {
            return gizmo_highlight::ACCENT;
        }
        if (mDragged.empty()) {
            return gizmo_highlight::PLAY;
        }
        const std::span<const persist_entry> pins = context.play().persisted().entries();
        for (const dragged_entity &dragged : mDragged) {
            const bool pinned = std::any_of(pins.begin(), pins.end(), [&dragged](const persist_entry &pin) {
                return pin.scope == persist_scope::ENTITY && pin.entity == dragged.guid;
            });
            if (!pinned) {
                return gizmo_highlight::PLAY;
            }
        }
        return gizmo_highlight::PERSIST;
    }

    void gizmo_controller::end_drag(editor_context &context) {
        if (!mDragging) {
            return;
        }
        mDragging = false;
        mDragged.clear();
        // Scale and Rotate can miss a release over another window. Drop their capture too.
        if (ImGui::GetCurrentContext() != nullptr && ImGuizmo::IsUsing()) {
            ImGuizmo::Enable(false);
            ImGuizmo::Enable(true);
        }
        mAwaitRelease = ImGui::GetCurrentContext() != nullptr && ImGui::IsMouseDown(ImGuiMouseButton_Left);
        if (context.undo().has_transaction(0)) {
            support::fire_command(context, "editor.end_transaction", core::json::document::object());
        }
    }

    void gizmo_controller::begin_drag(editor_context &context) {
        mDragging = true;
        mDragOperation = mOperation;
        mDragMoment = context.moment();
        ++mDragSession;
        const std::string label = std::format(
          "{} {}",
          to_string(mDragOperation),
          mDragged.size() == 1 ? "entity" : "entities"
        );
        support::fire_command(context, "editor.begin_transaction", core::json::object({{"label", label}}));
    }

    bool gizmo_controller::gather_selection(editor_context &context) {
        if (mDragging) {
            // The cached matrices move with the drag; the pivot is what ImGuizmo edits.
            return !mDragged.empty();
        }
        scene::scene &scene = context.scene();
        mDragged.clear();
        math::vec3 centroid = math::vec3(0.0f);
        math::quat rotation = math::quat(1.0f, 0.0f, 0.0f, 0.0f);
        for (const core::uuid &guid : context.selection().guids()) {
            const ecs::entity entity = scene.find_guid(guid);
            if (entity.is_null() || has_selected_ancestor(context, entity)) {
                continue;
            }
            const std::optional<math::transform> world = scene.world_transform_of(entity);
            if (!world.has_value()) {
                continue;
            }
            dragged_entity dragged = {};
            dragged.guid = guid;
            dragged.worldMatrix = world->to_matrix();
            if (const auto local = scene.local_transform_of(entity)) {
                dragged.initialScale = local->scale;
            }
            mDragged.push_back(dragged);
            centroid += world->position;
            rotation = world->rotation;
        }
        if (mDragged.empty()) {
            return false;
        }
        centroid /= static_cast<f32>(mDragged.size());
        math::transform pivot = {};
        pivot.position = centroid;
        const bool scales = mOperation == gizmo_operation::SCALE || mOperation == gizmo_operation::UNIVERSAL;
        if (mDragged.size() == 1 && (mSpace == gizmo_space::LOCAL || scales)) {
            pivot.rotation = rotation;
        }
        mPivot = pivot.to_matrix();
        return true;
    }
}
