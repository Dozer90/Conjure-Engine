#include "renderer/shadows/local_light_projection.h"

#include "renderer/gpu_types.h"

#include "conjure/renderer/camera.h"

#include "conjure/core/assert.h"

#include <algorithm>

using namespace conjure;
using namespace conjure::renderer;

math::mat4 conjure::renderer::local_light_clip_from_world(const light &value, u32 face, f32 fovRadians) noexcept {
    camera projection = {};
    projection.projection = projection_type::PERSPECTIVE;
    projection.verticalFovRadians = fovRadians;
    projection.nearPlane = gpu::LOCAL_SHADOW_NEAR_PLANE;
    projection.farPlane = std::max(value.range, gpu::LOCAL_SHADOW_NEAR_PLANE * 2.0f);
    math::vec3 forward = math::safe_normalize(value.direction, math::vec3(0.0f, -1.0f, 0.0f));
    math::vec3 up = math::absolute(forward.y) < 0.99f ? math::vec3(0.0f, 1.0f, 0.0f) : math::vec3(1.0f, 0.0f, 0.0f);
    if (value.type == light_type::POINT) {
        CONJURE_ASSERT(face < POINT_LIGHT_FACE_COUNT, "local_light_clip_from_world: face {} out of range", face);
        const u32 safeFace = std::min(face, POINT_LIGHT_FACE_COUNT - 1);
        forward = CUBE_FACE_FORWARD[safeFace];
        up = CUBE_FACE_UP[safeFace];
    }
    const math::mat4 viewFromWorld = math::look_at(value.position, value.position + forward, up);
    return clip_from_view(projection, 1.0f) * viewFromWorld;
}
