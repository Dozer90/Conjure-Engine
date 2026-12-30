#include "bindings/entry_support.h"

#include "conjure/engine/application.h"
#include "conjure/engine/game_screen.h"
#include "conjure/engine/main_camera.h"

#include "conjure/core/math.h"
#include "conjure/renderer/camera.h"
#include "conjure/renderer/components.h"
#include "conjure/renderer/render_scene.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"

#include <cmath>

// camera_* (wave 3 GAP-CSHARP 2.2): the main camera and screen-to-world picking for scripts. Screen coordinates
// are pixels of the game screen (application::current_game_screen, the picture the player sees), origin top-left,
// y down; depth is metres along the camera's forward axis. The picking entries compose the current local
// transforms at the call. camera_drawn_ray also follows the same physics interpolation as the picture.
// An entity without a local_transform uses its render_world_transform. The view matrix
// comes from renderer::make_camera_view and the projection from renderer::clip_from_view, as the renderer draws
// them. Built only with CONJURE_WITH_RENDERER; the stubs cover the group otherwise. No GPU is needed.

using namespace conjure;
using namespace conjure::bindings;
using namespace conjure::bindings::detail;

namespace {

    constexpr std::string_view ENTRIES_CAMERA_NAME = "camera";
    constexpr std::string_view TRANSFORM = "transform";
    constexpr std::string_view NON_FINITE = "non-finite input";
    constexpr std::string_view INVALID_CAMERA =
      "camera data out of range (near > 0, far > near, 0 < fov < pi, orthographic height > 0)";

    /// <summary>
    /// What the entries need of one camera: its projection data, its pose both ways and the game screen size.
    /// </summary>
    struct camera_frame {
        renderer::camera data = {};
        math::mat4 worldFromView = math::mat4(1.0f);
        math::mat4 viewFromWorld = math::mat4(1.0f);
        math::vec2 screen = math::vec2(0.0f);      // pixels; 0 x 0 while minimised or without a window
    };

    [[nodiscard]] bool is_finite(const conjure_vec2 &value) noexcept {
        return std::isfinite(value.x) && std::isfinite(value.y);
    }

    [[nodiscard]] bool is_finite(const conjure_vec3 &value) noexcept {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    }

    [[nodiscard]] conjure_vec3 to_abi(const math::vec3 &value) noexcept {
        return conjure_vec3{value.x, value.y, value.z};
    }

    /// <summary>
    /// The rule clip_from_view asserts on, without the aspect ratio (the entries check the screen apart), with
    /// non-finite values refused too.
    /// </summary>
    [[nodiscard]] bool valid_camera_data(const renderer::camera &data) noexcept {
        if (!std::isfinite(data.nearPlane) || !std::isfinite(data.farPlane)) {
            return false;
        }
        if (!(data.nearPlane > 0.0f) || !(data.farPlane > data.nearPlane)) {
            return false;
        }
        if (data.projection == renderer::projection_type::PERSPECTIVE) {
            return data.verticalFovRadians > 0.0f && data.verticalFovRadians < math::PI;
        }
        return std::isfinite(data.orthographicHeight) && data.orthographicHeight > 0.0f;
    }

    [[nodiscard]] bool camera_matrix(native_function_id id, ecs::entity entity, math::mat4 &matrix) {
        const scene::scene *target = active_scene();
        if (target != nullptr) {
            if (id == native_function_id::camera_drawn_ray) {
                if (drawn_world_matrix(*target, entity, matrix)) {
                    return true;
                }
            } else if (const auto pose = target->world_transform_of(entity)) {
                matrix = pose->to_matrix();
                return true;
            }
        }
        // Module-built cameras may carry only the propagated render matrix.
        const ecs::world &world = *active_world();
        const auto *rendered = world.get<scene::render_world_transform>(entity);
        if (rendered == nullptr) {
            return false;
        }
        matrix = rendered->matrix;
        return true;
    }

    /// <summary>
    /// The camera of 'packed' at the requested pose with the game screen; records ENTITY_NOT_ALIVE,
    /// COMPONENT_MISSING "camera" or "transform" (neither a local nor a render world transform) or
    /// INVALID_ARGUMENT (camera data clip_from_view would refuse) and returns false otherwise.
    /// </summary>
    [[nodiscard]] bool resolve_camera(
      native_function_id id,
      uint64_t packed,
      camera_frame &frame,
      int32_t &status
    ) {
        const renderer::camera_component *camera = named_component_for_read<renderer::camera_component>(
          id, packed, renderer::CAMERA_COMPONENT_TYPE_NAME, ENTRIES_CAMERA_NAME, status
        );
        if (camera == nullptr) {
            return false;
        }
        math::mat4 worldFromCamera = math::mat4(1.0f);
        if (!camera_matrix(id, marshal::to_entity(packed), worldFromCamera)) {
            status = fail_entry(id, bindings_error::COMPONENT_MISSING, TRANSFORM);
            return false;
        }
        if (!valid_camera_data(camera->cameraData)) {
            status = fail_entry(id, bindings_error::INVALID_ARGUMENT, INVALID_CAMERA);
            return false;
        }

        const renderer::render_view view = renderer::make_camera_view(*camera, worldFromCamera);
        const binding_context &context = active_context();
        const engine::game_screen screen = context.app != nullptr ? context.app->current_game_screen()
          : engine::game_screen_of(context.window);
        frame.data = camera->cameraData;
        frame.viewFromWorld = view.viewFromWorld;
        frame.worldFromView = glm::inverse(view.viewFromWorld);
        frame.screen = math::vec2(static_cast<f32>(screen.pixels.x), static_cast<f32>(screen.pixels.y));
        return true;
    }

    [[nodiscard]] bool has_area(const camera_frame &frame) noexcept {
        return frame.screen.x > 0.0f && frame.screen.y > 0.0f;
    }

    [[nodiscard]] math::vec3 eye_of(const camera_frame &frame) noexcept {
        return math::vec3(frame.worldFromView[3]);
    }

    [[nodiscard]] math::vec3 forward_of(const camera_frame &frame) noexcept {
        return math::safe_normalize(-math::vec3(frame.worldFromView[2]));
    }

    /// <summary>
    /// The two scale terms of clip_from_view: x and y in clip space per view-space unit (perspective: at a depth
    /// of 1 m). Needs a screen with area and valid camera data.
    /// </summary>
    [[nodiscard]] math::vec2 projection_scale(const camera_frame &frame) noexcept {
        const f32 aspectRatio = frame.screen.x / frame.screen.y;
        const math::mat4 clipFromView = renderer::clip_from_view(frame.data, aspectRatio);
        return math::vec2(clipFromView[0][0], clipFromView[1][1]);
    }

    /// <summary>
    /// The world point under a pixel at 'depth' metres along the forward axis (a screen with area).
    /// </summary>
    [[nodiscard]] math::vec3 unproject(
      const camera_frame &frame, math::vec2 pixels, f32 depth, math::vec3 *drawnDirection = nullptr
    ) noexcept {
        const math::vec2 scale = projection_scale(frame);
        const f32 ndcX = (pixels.x / frame.screen.x) * 2.0f - 1.0f;
        const f32 ndcY = 1.0f - (pixels.y / frame.screen.y) * 2.0f;
        if (drawnDirection != nullptr) {
            // Rotate a perspective ray at unit depth. Translation can swallow the offset at the near plane.
            const math::vec4 ray = math::vec4(ndcX / scale.x, ndcY / scale.y, -1.0f, 0.0f);
            *drawnDirection = math::safe_normalize(math::vec3(frame.worldFromView * ray), forward_of(frame));
        }
        // Perspective clip coordinates are divided by the view depth, orthographic ones are not.
        const f32 spread = frame.data.projection == renderer::projection_type::PERSPECTIVE ? depth : 1.0f;
        const math::vec4 inView = math::vec4(ndcX * spread / scale.x, ndcY * spread / scale.y, -depth, 1.0f);
        return math::vec3(frame.worldFromView * inView);
    }

    [[nodiscard]] int32_t screen_ray(
      native_function_id id,
      uint64_t camera,
      const conjure_vec2 *screenPixels,
      const conjure_vec4 *viewport,
      conjure_vec3 *outOrigin,
      conjure_vec3 *outDirection
    ) {
        if (screenPixels == nullptr || outOrigin == nullptr || outDirection == nullptr) {
            return fail_entry(id, bindings_error::INVALID_ARGUMENT, "null pointer");
        }
        if (!is_finite(*screenPixels)) {
            return fail_entry(id, bindings_error::INVALID_ARGUMENT, NON_FINITE);
        }
        int32_t status = 0;
        camera_frame frame = {};
        if (!resolve_camera(id, camera, frame, status)) {
            return status;
        }

        math::vec2 pixels = math::vec2(screenPixels->x, screenPixels->y);
        if (viewport != nullptr) {
            pixels -= math::vec2(viewport->x, viewport->y);
            const f32 width = viewport->z;
            const f32 height = viewport->w;
            if (!std::isfinite(pixels.x) || !std::isfinite(pixels.y) || !std::isfinite(width) ||
              !std::isfinite(height) || width < 0.0f || height < 0.0f) {
                return fail_entry(id, bindings_error::INVALID_ARGUMENT, "invalid viewport in pixels");
            }
            if (width > 0.0f && height > 0.0f) {
                const f32 aspect = width / height;
                if (!(aspect > 0.0f) || !std::isfinite(aspect)) {
                    return fail_entry(id, bindings_error::INVALID_ARGUMENT, "invalid viewport aspect");
                }
            }
            if (has_area(frame)) {
                frame.screen = math::vec2(width, height);
            }
        }
        const math::vec3 forward = forward_of(frame);
        if (!has_area(frame)) {
            *outOrigin = to_abi(eye_of(frame));
            *outDirection = to_abi(forward);
            return 0;
        }
        // Both rays start on the near plane. Only a perspective ray passes through the eye.
        const bool perspective = frame.data.projection == renderer::projection_type::PERSPECTIVE;
        const bool drawn = id == native_function_id::camera_drawn_ray;
        math::vec3 direction = forward;
        const math::vec3 origin =
          unproject(frame, pixels, frame.data.nearPlane, perspective && drawn ? &direction : nullptr);
        if (perspective && !drawn) {
            // Preserve ScreenPointToRay's original calculation.
            direction = math::safe_normalize(origin - eye_of(frame), forward);
        }
        *outOrigin = to_abi(origin);
        *outDirection = to_abi(direction);
        return 1;
    }
}

uint64_t conjure::bindings::entries::camera_main() {
    constexpr native_function_id ID = native_function_id::camera_main;
    CONJURE_BINDINGS_GUARD_ENTITY(ID);
    const ecs::world *world = active_world();
    if (world == nullptr) {
        static_cast<void>(unavailable(ID, "world"));
        return 0;
    }
    return marshal::from_entity(engine::find_main_camera(*world));
}

int32_t conjure::bindings::entries::camera_screen_ray(
  uint64_t camera,
  const conjure_vec2 *screenPixels,
  conjure_vec3 *outOrigin,
  conjure_vec3 *outDirection
) {
    constexpr native_function_id ID = native_function_id::camera_screen_ray;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    return screen_ray(ID, camera, screenPixels, nullptr, outOrigin, outDirection);
}

int32_t conjure::bindings::entries::camera_drawn_ray(
  uint64_t camera,
  const conjure_vec2 *screenPixels,
  const conjure_vec4 *viewport,
  conjure_vec3 *outOrigin,
  conjure_vec3 *outDirection
) {
    constexpr native_function_id ID = native_function_id::camera_drawn_ray;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    return screen_ray(ID, camera, screenPixels, viewport, outOrigin, outDirection);
}

int32_t conjure::bindings::entries::camera_screen_to_world(
  uint64_t camera,
  const conjure_vec3 *screenPixelsAndDepth,
  conjure_vec3 *outWorld
) {
    constexpr native_function_id ID = native_function_id::camera_screen_to_world;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (screenPixelsAndDepth == nullptr || outWorld == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "null pointer");
    }
    if (!is_finite(*screenPixelsAndDepth)) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, NON_FINITE);
    }
    int32_t status = 0;
    camera_frame frame = {};
    if (!resolve_camera(ID, camera, frame, status)) {
        return status;
    }

    const f32 depth = screenPixelsAndDepth->z;
    if (!has_area(frame)) {
        *outWorld = to_abi(eye_of(frame) + forward_of(frame) * depth);
        return 0;
    }
    const math::vec2 pixels = math::vec2(screenPixelsAndDepth->x, screenPixelsAndDepth->y);
    *outWorld = to_abi(unproject(frame, pixels, depth));
    return 1;
}

int32_t conjure::bindings::entries::camera_world_to_screen(
  uint64_t camera,
  const conjure_vec3 *world,
  conjure_vec3 *outScreenPixelsAndDepth
) {
    constexpr native_function_id ID = native_function_id::camera_world_to_screen;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (world == nullptr || outScreenPixelsAndDepth == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "null pointer");
    }
    if (!is_finite(*world)) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, NON_FINITE);
    }
    int32_t status = 0;
    camera_frame frame = {};
    if (!resolve_camera(ID, camera, frame, status)) {
        return status;
    }

    const math::vec4 inView = frame.viewFromWorld * math::vec4(world->x, world->y, world->z, 1.0f);
    const f32 depth = -inView.z;
    if (!has_area(frame)) {
        *outScreenPixelsAndDepth = conjure_vec3{0.0f, 0.0f, depth};
        return 0;
    }
    const math::vec2 scale = projection_scale(frame);
    const bool perspective = frame.data.projection == renderer::projection_type::PERSPECTIVE;
    // A perspective point on the camera plane (|depth| <= EPSILON) has no projection: it is written at the screen
    // centre and answers 0, even a hair in front of the eye.
    const bool divisible = !perspective || math::absolute(depth) > math::EPSILON;
    const f32 divisor = perspective ? depth : 1.0f;
    const f32 ndcX = divisible ? inView.x * scale.x / divisor : 0.0f;
    const f32 ndcY = divisible ? inView.y * scale.y / divisor : 0.0f;
    const f32 pixelX = (ndcX + 1.0f) * 0.5f * frame.screen.x;
    const f32 pixelY = (1.0f - ndcY) * 0.5f * frame.screen.y;
    *outScreenPixelsAndDepth = conjure_vec3{pixelX, pixelY, depth};
    return divisible && depth > 0.0f ? 1 : 0;
}
