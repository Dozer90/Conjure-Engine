#include "conjure/editor/ui/gizmo_controller.h"

#include "editor/core/commands/command_support.h"
#include "editor/kit/typography.h"
#include "editor/ui/handle_view.h"
#include "editor/ui/rotate_rings.h"
#include "editor/ui/scale_handles.h"
#include "editor/ui/scale_lock.h"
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
        /// a manipulation) and the handle hovered in the old context's last frame, and returns false.
        /// </summary>
        [[nodiscard]] bool begin_imguizmo_frame() {
            ImGuiContext *current = ImGui::GetCurrentContext();
            ImGuizmo::SetImGuiContext(current);
            if (current == sImGuizmoContext) {
                ImGuizmo::BeginFrame();
                return true;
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
            return false;
        }

        [[nodiscard]] ImGuizmo::OPERATION to_imguizmo(gizmo_operation operation) noexcept {
            switch (operation) {
                case gizmo_operation::TRANSLATE:
                    return ImGuizmo::TRANSLATE;
                case gizmo_operation::UNIVERSAL:
                    return ImGuizmo::TRANSLATE | ImGuizmo::SCALEU;
                case gizmo_operation::ROTATE:
                case gizmo_operation::SCALE:
                case gizmo_operation::SELECT:
                    // draw() never hands ImGuizmo these: their handles are the editor's own, and Select has none.
                    CONJURE_ASSERT(false, "to_imguizmo: the tool has no ImGuizmo operation");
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

        /// How far from the drawn line of one of our own handles, at 100 %, the pointer still takes it.
        constexpr f32 HANDLE_REACH = 8.0f;
        constexpr f32 LOCKED_SQUARE_HALF = 7.0f;    // half a side of the square at the end of the locked line
        constexpr int RING_SEGMENTS = 64;           // of the outer ring, as ImGuizmo draws it

        [[nodiscard]] f32 handle_reach() noexcept {
            const kit::kit_context *kit = kit::current();
            return HANDLE_REACH * (kit != nullptr ? kit->tokens().scale : 1.0f);
        }

        [[nodiscard]] ImVec2 to_imgui(const math::vec2 &point) noexcept {
            return ImVec2(point.x, point.y);
        }

        template <usize Count>
        [[nodiscard]] std::array<ImVec2, Count> to_imgui(const std::array<math::vec2, Count> &points) noexcept {
            std::array<ImVec2, Count> converted = {};
            std::transform(points.begin(), points.end(), converted.begin(), [](const math::vec2 &point) {
                return to_imgui(point);
            });
            return converted;
        }

        /// <summary>
        /// ImGuizmo's own test of whether its handles may have the pointer: over the window being drawn, or over no
        /// window at all but inside the picture.
        /// </summary>
        [[nodiscard]] bool pointer_on_picture(const math::vec2 &rectMin, const math::vec2 &rectSize) noexcept {
            const ImGuiContext &context = *ImGui::GetCurrentContext();
            if (context.HoveredWindow != nullptr && context.HoveredWindow != ImGui::GetCurrentWindowRead()) {
                return false;
            }
            const math::vec2 at(context.IO.MousePos.x - rectMin.x, context.IO.MousePos.y - rectMin.y);
            return at.x >= 0.0f && at.y >= 0.0f && at.x < rectSize.x && at.y < rectSize.y;
        }

        /// <summary>
        /// Draws text in the kit's caption font while it lives: the readouts beside a drag, ImGuizmo's and our own,
        /// take ImGui's current font, which does not follow the UI scale. Nothing without a kit or its fonts.
        /// </summary>
        class readout_font {
            private:
                bool mPushed = false;

            public:
                readout_font() {
                    const kit::kit_context *kit = kit::current();
                    ImFont *font = kit != nullptr ? kit->type().font(kit::type_role::CAPTION) : nullptr;
                    if (font != nullptr) {
                        ImGui::PushFont(font);
                        mPushed = true;
                    }
                }

                ~readout_font() {
                    if (mPushed) {
                        ImGui::PopFont();
                    }
                }

                readout_font(const readout_font &) = delete;
                readout_font &operator=(const readout_font &) = delete;
        };

        /// <summary>
        /// The axis (0 to 2) of a handle that scales along one axis; nullopt for every other handle.
        /// </summary>
        [[nodiscard]] std::optional<glm::length_t> scale_axis_of(ImGuizmo::MOVETYPE handle) noexcept {
            if (handle < ImGuizmo::MT_SCALE_X || handle > ImGuizmo::MT_SCALE_Z) {
                return std::nullopt;
            }
            return static_cast<glm::length_t>(handle - ImGuizmo::MT_SCALE_X);
        }

        /// <summary>
        /// The pivot turned about 'axis' until the axis after it points at the eye as far as it can. ImGuizmo follows
        /// a scale drag in the plane across that next axis, whatever the view. Seen from its edge that plane turns a
        /// pixel across the handle into any scale at all, and a drag along it into none. The handle itself stays where
        /// it is, and ImGuizmo draws no other one during its drag.
        /// </summary>
        [[nodiscard]] math::mat4 turned_to_eye(
          const math::mat4 &pivot,
          glm::length_t axis,
          const math::vec3 &towardsEye
        ) noexcept {
            const math::vec3 along = glm::normalize(math::vec3(pivot[axis]));
            const math::vec3 across = towardsEye - glm::dot(towardsEye, along) * along;
            const f32 length = glm::length(across);
            if (length <= glm::length(towardsEye) * 1.0e-4f) {
                return pivot;       // the handle points at the eye: every plane along it is as good
            }
            const glm::length_t next = (axis + 1) % 3;
            const glm::length_t last = (axis + 2) % 3;
            const math::vec3 normal = across / length;
            math::mat4 turned = pivot;
            turned[next] = math::vec4(normal * glm::length(math::vec3(pivot[next])), 0.0f);
            turned[last] = math::vec4(glm::cross(along, normal) * glm::length(math::vec3(pivot[last])), 0.0f);
            return turned;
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

    gizmo_controller::gizmo_controller() :
        mRings(std::make_unique<rotate_rings>()),
        mScales(std::make_unique<scale_handles>()) {
    }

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
        const bool wasOverRing = mOverRing;
        mOverHandle = false;
        mOverRing = false;
        mLitAxis = std::nullopt;
        mLitScale = std::nullopt;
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
        if (!begin_imguizmo_frame() && (mRings->held().has_value() || mScales->held().has_value())) {
            // ImGuizmo dropped the drag it had in the old context; one of our own ends with it.
            end_drag(context);
            return false;
        }
        // ImGuizmo's style is process-global too: every draw takes the shown theme's colours and the state's highlight,
        // the kit's axis colours and, in an edit, the hovered axis's own hover colour.
        const gizmo_highlight role = highlight(context);
        apply_gizmo_style(support::theme_roles(context), role);
        const readout_font font;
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
        const bool scales = operation == gizmo_operation::SCALE;
        apply_axis_style(role, wasOver && !wasOverRing && !scales);
        // Ctrl turns snapping round for as long as it is held, also within a drag: every handle counts its steps from
        // the press, so the object goes to where the drag would have it without or with them.
        const bool snapping = mUseSnap != has_flag(kit::modifiers_held(), platform::key_modifier_flags::CONTROL);
        const std::array<f32, 3> snap = {mSnapTranslate, mSnapTranslate, mSnapTranslate};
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
        // Our own handles look for the pointer themselves.
        const bool reachable = !hidden && pointer_on_picture(rectMin, rectSize);
        const bool pressed = clicked && !dismissing && !ImGui::IsAnyItemHovered() && !ImGui::IsAnyItemActive();
        handle_view seen = {};
        seen.view = view;
        seen.projection = projection;
        seen.centre = math::vec3(mPivot[3]);
        seen.rectMin = rectMin;
        seen.rectSize = rectSize;
        if (scales || mSpace == gizmo_space::LOCAL) {
            const math::mat3 axes(mPivot);
            seen.axes = math::mat3(glm::normalize(axes[0]), glm::normalize(axes[1]), glm::normalize(axes[2]));
        }
        if (scales) {
            delta = use_scale_handles(seen, role, scale_locked(context), snapping, reachable, pressed);
        }
        // The rings come first, so the other handles of Universal are drawn over them. A handle ImGuizmo lit in the
        // last frame keeps the pointer.
        const bool turns = operation == gizmo_operation::ROTATE || operation == gizmo_operation::UNIVERSAL;
        std::optional<ring_handle> ring = std::nullopt;
        if (turns && (!mDragging || mRings->held().has_value())) {
            mRings->place(seen);
            if (mDragging) {
                ring = mRings->held();
            } else if (reachable && (!wasOver || wasOverRing)) {
                ring = mRings->at(math::vec2(pointer.x, pointer.y), handle_reach());
                if (ring.has_value() && pressed) {
                    mRings->take(*ring, math::vec2(pointer.x, pointer.y));
                }
            }
            if (ring.has_value()) {
                ImGui::SetNextFrameWantCaptureMouse(true);
            }
            if (mRings->held().has_value()) {
                const f32 step = snapping ? glm::radians(mSnapRotateDegrees) : 0.0f;
                const f32 angle = mRings->turn(math::vec2(pointer.x, pointer.y), step);
                if (angle != 0.0f) {
                    const math::vec3 centre(mPivot[3]);
                    delta = glm::translate(math::mat4(1.0f), centre) *
                      glm::rotate(math::mat4(1.0f), angle, mRings->axis()) *
                      glm::translate(math::mat4(1.0f), -centre);
                    pivot = delta * mPivot;
                    pivot[3] = mPivot[3];
                }
            }
            draw_rings(rectMin, rectSize, role, ring);
        }
        const bool ringHeld = mRings->held().has_value();
        // The handle a drag has, or the one this press takes: the last frame lit it.
        ImGuizmo::MOVETYPE handle = ImGuizmo::MT_NONE;
        if (ringHeld || scales || operation == gizmo_operation::ROTATE) {
            handle = ImGuizmo::MT_NONE;
        } else if (mDragging) {
            handle = ImGuizmo::GetActiveHandleType();
        } else if (clicked && wasOver && !wasOverRing && !dismissing) {
            handle = ImGuizmo::GetHoveredHandleType();
        }
        const bool perspective = !context.camera().is_orthographic();
        const math::vec3 place(pivot[3]);
        const math::vec3 eye = context.camera().position();
        const std::optional<glm::length_t> scaled = scale_axis_of(handle);
        if (scaled.has_value()) {
            pivot = turned_to_eye(
              pivot,
              *scaled,
              perspective ? eye - place : math::vec3(view[0][2], view[1][2], view[2][2])
            );
        }
        // The turned axes must not take the press from the handle.
        ImGuizmo::SetAxisMask(scaled && *scaled != 0, scaled && *scaled != 1, scaled && *scaled != 2);
        // A ring that is held is the only handle, as any other one is during its drag.
        const bool others = operation != gizmo_operation::ROTATE && !scales && !ringHeld;
        const bool manipulated = others && ImGuizmo::Manipulate(
          &view[0][0],
          &projection[0][0],
          to_imguizmo(operation),
          mSpace == gizmo_space::LOCAL ? ImGuizmo::LOCAL : ImGuizmo::WORLD,
          &pivot[0][0],
          &delta[0][0],
          snapping ? snap.data() : nullptr
        );
        if (scaled.has_value()) {
            // The two other axes stay exactly as they are: neither rounding nor snapping their 1 changes them.
            const f32 ratio = delta[*scaled][*scaled];
            delta = math::mat4(1.0f);
            delta[*scaled][*scaled] = ratio;
        }
        if (dismissing) {
            io.MouseDown[ImGuiMouseButton_Left] = down;
            io.MouseClicked[ImGuiMouseButton_Left] = clicked;
        }
        io.MousePos = pointer;
        const bool overOther = others && !hidden && ImGuizmo::IsOver();
        mOverRing = !overOther && (ringHeld || (!hidden && ring.has_value()));
        mOverHandle = overOther || mOverRing || mLitScale.has_value();
        const bool inUse = ringHeld || mScales->held().has_value() || (others && ImGuizmo::IsUsing());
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
                // Our own handles know the whole of it, so no rounding adds up.
                dragged.stretch = mScales->held().has_value() ? mScales->stretched() : dragged.stretch * ratios;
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
            mLitAxis = mRings->held().has_value() ? std::nullopt : axis_of(ImGuizmo::GetActiveHandleType());
        } else if (wasOver) {
            mLitAxis = axis_of(ImGuizmo::GetHoveredHandleType());
        }
        if (mLitAxis.has_value()) {
            style.Colors[ImGuizmo::SELECTION] = imguizmo_colour(gizmo_hover_colour(*mLitAxis), 1.0f);
        }
    }

    math::mat4 gizmo_controller::use_scale_handles(
      const handle_view &view,
      gizmo_highlight highlight,
      bool locked,
      bool snapping,
      bool reachable,
      bool pressed
    ) {
        mScales->place(view, locked);
        const math::vec2 pointer(ImGui::GetIO().MousePos.x, ImGui::GetIO().MousePos.y);
        if (mDragging) {
            mLitScale = mScales->held();
        } else if (reachable) {
            mLitScale = mScales->at(pointer, handle_reach());
            if (mLitScale.has_value() && pressed) {
                mScales->take(*mLitScale, pointer);
            }
        }
        if (mLitScale.has_value()) {
            ImGui::SetNextFrameWantCaptureMouse(true);
        }
        const math::vec3 ratios = mScales->stretch(pointer, snapping ? mSnapScale : 0.0f);
        draw_scale_handles(view, highlight);
        return glm::scale(math::mat4(1.0f), ratios);
    }

    void gizmo_controller::draw_scale_handles(const handle_view &view, gizmo_highlight highlight) {
        if (!mScales->shown()) {
            return;
        }
        const ImGuizmo::Style &style = ImGuizmo::GetStyle();
        const auto colour = [&style](int role) {
            return ImGui::ColorConvertFloat4ToU32(style.Colors[role]);
        };
        ImU32 lit = colour(ImGuizmo::SELECTION);
        if (highlight == gizmo_highlight::ACCENT && mLitScale.has_value() && !mScales->locked()) {
            mLitAxis = axis_of(*mLitScale);
            if (mLitAxis.has_value()) {
                lit = ImGui::ColorConvertFloat4ToU32(imguizmo_colour(gizmo_hover_colour(*mLitAxis), 1.0f));
            }
        }
        ImDrawList &list = *ImGui::GetWindowDrawList();
        const math::vec2 centre = mScales->centre();
        list.PushClipRect(to_imgui(view.rectMin), to_imgui(view.rectMin + view.rectSize), false);
        const auto draw_line = [&](scale_handle handle, f32 ratio, ImU32 shade) {
            const math::vec2 &way = mScales->way(handle);
            const math::vec2 end = centre + ratio * way;
            list.AddLine(
              to_imgui(centre + scale_handles::LINE_START * way), to_imgui(end), shade, style.ScaleLineThickness
            );
            if (handle == scale_handle::ALL) {
                const math::vec2 half(LOCKED_SQUARE_HALF);
                list.AddRectFilled(to_imgui(end - half), to_imgui(end + half), shade);
            } else {
                list.AddCircleFilled(to_imgui(end), style.ScaleLineCircleSize, shade);
            }
        };
        const auto draw_square = [&](scale_handle handle, f32 ratio, ImU32 fill, ImU32 line) {
            const auto corners = to_imgui(mScales->corners(handle, ratio));
            list.AddConvexPolyFilled(corners.data(), static_cast<int>(corners.size()), fill);
            list.AddPolyline(corners.data(), static_cast<int>(corners.size()), line, ImDrawFlags_Closed, 1.0f);
        };
        const std::optional<scale_handle> &held = mScales->held();
        if (!held.has_value()) {
            for (const scale_handle square : {scale_handle::YZ, scale_handle::ZX, scale_handle::XY}) {
                if (mScales->shown(square)) {
                    const int axis = static_cast<int>(*axis_of(square));
                    const ImU32 fill = mLitScale == square ? lit : colour(ImGuizmo::PLANE_X + axis);
                    draw_square(square, 1.0f, fill, colour(ImGuizmo::DIRECTION_X + axis));
                }
            }
            for (const scale_handle line : {scale_handle::Z, scale_handle::Y, scale_handle::X}) {
                if (mScales->shown(line)) {
                    const int axis = static_cast<int>(line);
                    draw_line(line, 1.0f, mLitScale == line ? lit : colour(ImGuizmo::DIRECTION_X + axis));
                }
            }
            const ImU32 all = mLitScale == scale_handle::ALL ? lit : IM_COL32_WHITE;
            if (mScales->locked()) {
                draw_line(scale_handle::ALL, 1.0f, all);
            }
            list.AddCircleFilled(to_imgui(centre), style.CenterCircleSize, all);
            list.PopClipRect();
            return;
        }
        // The held handle alone, over a shadow of where it was taken.
        const ImU32 shadow = colour(ImGuizmo::SCALE_LINE);
        if (is_square(*held)) {
            draw_square(*held, 1.0f, IM_COL32_BLACK_TRANS, shadow);
            draw_square(*held, mScales->ratio(), lit, lit);
        } else if (*held != scale_handle::ALL || mScales->locked()) {
            draw_line(*held, 1.0f, shadow);
            draw_line(*held, mScales->ratio(), lit);
        }
        const ImU32 middle = *held == scale_handle::ALL ? lit : IM_COL32_WHITE;
        list.AddCircleFilled(to_imgui(centre), style.CenterCircleSize, middle);
        constexpr std::array<const char *, 7> NAMES = {"X", "Y", "Z", "YZ", "XZ", "XY", "XYZ"};
        std::array<char, 32> text = {};
        ImFormatString(
          text.data(),
          text.size(),
          "%s : %.2f",
          NAMES[static_cast<usize>(mScales->locked() ? scale_handle::ALL : *held)],
          static_cast<f64>(mScales->ratio())
        );
        list.AddText(to_imgui(centre + 15.0f), colour(ImGuizmo::TEXT_SHADOW), text.data());
        list.AddText(to_imgui(centre + 14.0f), colour(ImGuizmo::TEXT), text.data());
        list.PopClipRect();
    }

    void gizmo_controller::draw_rings(
      const math::vec2 &rectMin,
      const math::vec2 &rectSize,
      gizmo_highlight highlight,
      std::optional<ring_handle> over
    ) {
        if (!mRings->shown()) {
            return;
        }
        // What ImGuizmo draws for a rotation, in its style.
        const ImGuizmo::Style &style = ImGuizmo::GetStyle();
        const auto colour = [&style](int role) {
            return ImGui::ColorConvertFloat4ToU32(style.Colors[role]);
        };
        ImU32 lit = colour(ImGuizmo::SELECTION);
        if (highlight == gizmo_highlight::ACCENT && over.has_value() && *over != ring_handle::SCREEN) {
            mLitAxis = static_cast<gizmo_axis>(*over);
            lit = ImGui::ColorConvertFloat4ToU32(imguizmo_colour(gizmo_hover_colour(*mLitAxis), 1.0f));
        }
        ImDrawList &list = *ImGui::GetWindowDrawList();
        const ImVec2 centre = to_imgui(mRings->centre());
        list.PushClipRect(to_imgui(rectMin), to_imgui(rectMin + rectSize), false);
        if (!mRings->held().has_value()) {
            for (const ring_handle handle : {ring_handle::Z, ring_handle::Y, ring_handle::X}) {
                const auto points = to_imgui(mRings->half_ring(handle));
                const ImU32 line = over == handle ? lit : colour(ImGuizmo::DIRECTION_X + static_cast<int>(handle));
                list.AddPolyline(
                  points.data(), static_cast<int>(points.size()), line, ImDrawFlags_None, style.RotationLineThickness
                );
            }
            const ImU32 line = over == ring_handle::SCREEN ? lit : IM_COL32_WHITE;
            list.AddCircle(centre, mRings->outer_radius(), line, RING_SEGMENTS, style.RotationOuterLineThickness);
            list.PopClipRect();
            return;
        }
        if (mRings->held() == ring_handle::SCREEN) {
            list.AddCircle(centre, mRings->outer_radius(), lit, RING_SEGMENTS, style.RotationOuterLineThickness);
        } else {
            const auto points = to_imgui(mRings->held_ring());
            list.AddPolyline(
              points.data(), static_cast<int>(points.size()), lit, ImDrawFlags_None, style.RotationLineThickness
            );
        }
        // How far it has turned, from where it was taken.
        const auto part = to_imgui(mRings->turned_part());
        const int count = static_cast<int>(part.size());
        const ImU32 border = colour(ImGuizmo::ROTATION_USING_BORDER);
        list.AddConvexPolyFilled(part.data(), count, colour(ImGuizmo::ROTATION_USING_FILL));
        list.AddPolyline(part.data(), count, border, ImDrawFlags_Closed, style.RotationLineThickness);
        constexpr std::array<const char *, 4> NAMES = {"X", "Y", "Z", "Screen"};
        const f64 turned = static_cast<f64>(mRings->turned());
        std::array<char, 64> text = {};
        ImFormatString(
          text.data(),
          text.size(),
          "%s : %5.2f deg %5.2f rad",
          NAMES[static_cast<usize>(*mRings->held())],
          glm::degrees(turned),
          turned
        );
        const ImVec2 start = part[1];
        list.AddText(ImVec2(start.x + 15.0f, start.y + 15.0f), colour(ImGuizmo::TEXT_SHADOW), text.data());
        list.AddText(ImVec2(start.x + 14.0f, start.y + 14.0f), colour(ImGuizmo::TEXT), text.data());
        list.PopClipRect();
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
        mRings->release();
        mScales->release();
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
