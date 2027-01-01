#pragma once

#include "editor/core/box_select.h"
#include "editor/core/object_shapes.h"
#include "editor/core/overlay_shapes.h"
#include "editor/core/view_range.h"

#include "conjure/editor/picker.h"
#include "conjure/editor/protocol/protocol_message.h"

#include "conjure/core/math.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/render_scene.h"
#endif

#include <array>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace conjure::assets {
    class asset_manager;
    struct asset_slot;
}

namespace conjure::editor {

    class editor_context;
    struct prefab_view;

    // Compose from the same axes as scene propagation, including local edits since the last sync.
    // Missing on an object without a local transform. A transformless ancestor contributes identity.
    [[nodiscard]] std::optional<math::mat4> picture_matrix(const scene::scene &scene, ecs::entity entity);

    // The object's local_bounds placed by picture_matrix, if both exist.
    [[nodiscard]] std::optional<math::aabb> picture_bounds(const scene::scene &scene, ecs::entity entity);

    // A screen picture has no surface in world space. Other components keep their own framing.
    [[nodiscard]] bool screen_sprite(const ecs::world &world, const pick_components &ids, ecs::entity entity);

    // What 'entity', whose component set is 'mask', draws in its own space: the authored local_bounds, else the mesh
    // asset's or the sprite quad's own bounds. An invalid box when neither is known.
    [[nodiscard]] math::aabb drawn_box(
      const ecs::world &world,
      const pick_components &ids,
      const ecs::component_mask &mask,
      ecs::entity entity
    );

    // The upright box in the world around a picked box: what pick_bounds gives.
    [[nodiscard]] math::aabb world_box(const pick_box &box) noexcept;

    // The picker's box with the pose already composed by the Scene view, including for inactive objects.
    [[nodiscard]] std::optional<pick_box> prepared_box(
      const scene::scene &scene,
      const pick_components &ids,
      ecs::entity entity,
      const math::mat4 &pose
    );

    // Fixed pixels or the projected diameter of a world icon before perspective division.
    struct scene_icon_scale {
        f32 pixels = 0.0f;
        bool world = false;
        f32 interface = 1.0f;       // the UI scale, which a world icon's smallest and largest size follow

        [[nodiscard]] bool operator==(const scene_icon_scale &) const = default;
    };

    [[nodiscard]] scene_icon_scale icon_scale_for(
      editor_context &context, f32 height, f32 scale = 1.0f, const prefab_view *preview = nullptr
    );

    struct scene_icon {
        core::uuid guid = {};
        math::vec3 position = math::vec3(0.0f);
        std::string_view name = {};
        std::optional<math::vec3> tint = {};
        bool active = true;
        bool hasBox = false;
    };

    // Only the primary selection needs a frame for editing. Keep the composed axes from the same
    // hierarchy walk that placed its shape, without adding a matrix to every light in the scene.
    struct shape_target {
        object_shape shape = {};
        ecs::entity entity = {};
        ecs::component_id component = {};
        math::mat3 axes = math::mat3(1.0f);
    };

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    struct volume_target {
        renderer::post_process_shape shape = {};
        core::uuid guid = {};
        ecs::entity entity = {};
        ecs::component_id component = {};
        math::vec3 scale = math::vec3(1.0f);
        math::vec3 size = math::vec3(0.0f);
        math::vec3 offset = math::vec3(0.0f);
        f32 radius = 0.0f;
        bool sphere = false;
        bool active = true;

        [[nodiscard]] bool operator==(const volume_target &) const noexcept = default;
    };
#endif

    // Keep the placed scene between pictures. A camera move only refits and reorders it.
    class scene_view_items {
        private:
            struct bound {
                math::aabb box = {};
                core::uuid guid = {};
                view_sphere sphere = {};
            };

            struct inputs {
                const scene::scene *source = nullptr;
                const assets::asset_manager *assets = nullptr;
                scene_moment moment = {};
                u64 previewToken = 0;
                u64 structure = 0;
                u32 population = 0;
                core::uuid primary = {};
                bool fit = false;
                bool bounds = false;
                bool icons = false;
                bool shapes = false;
                bool precise = false;

                [[nodiscard]] bool operator==(const inputs &) const = default;
            };

            struct placed_box {
                math::vec3 centre = {};
                math::vec3 extent = {};
            };

            struct origin {
                math::vec3 point = {};
                f32 travel = 0.0f;
            };

            struct publication {
                const assets::asset_slot *slot = nullptr;
                u32 version = 0;
            };

            inputs mInputs = {};
            u64 mSince = 0;
            u32 mTransforms = 0;
            std::array<ecs::component_id, 12> mColumns = {};
            std::vector<publication> mMeshes = {};
            std::vector<origin> mOrigins = {};
            std::vector<placed_box> mPlaced = {};
            math::vec3 mEye = {};
            math::vec3 mForward = {};
            bool mOrthographic = false;
            f64 mReach = 0.0;

            [[nodiscard]] bool current(const scene::scene &scene) const;
            void fit_view(editor_camera &camera, bool rebuilt);

            std::vector<box_target> mTargets = {};
            std::vector<bound> mBounds = {};
            overlay_walk mWalk = {};
            std::vector<scene_icon> mIcons = {};
            std::vector<object_shape> mShapes = {};
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            std::vector<volume_target> mVolumes = {};
#endif
            std::vector<scene_mark> mMarks = {};
            usize mVisible = 0;   // visible icons first, then placements for selection rings alone
            bool mKeepRings = false;
            std::optional<shape_target> mTarget = {};

        public:
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            [[nodiscard]] std::span<const volume_target> volumes() const noexcept {
                return mVolumes;
            }
#endif

            [[nodiscard]] const std::optional<shape_target> &target() const noexcept {
                return mTarget;
            }

            void collect(
              editor_context &context, bool overlays = true, bool precise = false, bool includeIcons = true,
              bool keepRings = false, prefab_view *preview = nullptr
            );

            [[nodiscard]] std::span<const box_target> targets() const noexcept {
                return mTargets;
            }

            // Count a projected icon only when its object has no pick box of its own.
            [[nodiscard]] usize candidates(usize boxes) const noexcept;

            // An icon shows while its object's position is in 'range', whichever way the camera looks.
            void project(
              const math::mat4 &clipFromWorld, bool show, bool twoD = false, const view_range &range = {},
              scene_icon_scale scale = {}
            );

            [[nodiscard]] std::span<const scene_icon> icons() const noexcept {
                return mIcons;
            }

            // The lights' and cameras' shapes, collected with the icons, the nearest to the editor's camera first.
            [[nodiscard]] std::span<const object_shape> shapes() const noexcept {
                return mShapes;
            }

            // A ring can stay visible without exposing an invisible icon to clicks or selection boxes.
            [[nodiscard]] std::span<const scene_mark> placements() const noexcept {
                return mMarks;
            }

            [[nodiscard]] std::span<const scene_mark> marks() const noexcept {
                return placements().first(mVisible);
            }

            [[nodiscard]] std::optional<core::uuid> hit(
              const math::vec2 &uv, const math::vec2 &size, f32 diameter = 24.0f
            ) const;
            // The boxes of the objects in 'range', which are the drawn ones.
            [[nodiscard]] overlay_walk draw_bounds(
              const selection_set &selection, overlay_line_sink &sink, const view_range &range = {}
            ) const;
    };

    // Headless view requests have no panel to supply the projection.
    void fit_editor_view(editor_context &context);
}
