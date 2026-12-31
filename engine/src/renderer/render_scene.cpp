#include "conjure/renderer/render_scene.h"

#include "conjure/core/assert.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string_view>
#include <type_traits>

using namespace conjure;
using namespace conjure::renderer;

/*===========================================================================*/
/*===========================================================================*/
// render_view

// Squared distance to the box (including edges and corners), or to the centre of a sphere.
// Only the transition band needs a square root. Both distances are measured in world metres.
f32 conjure::renderer::region_weight(const post_process_shape &region, const math::vec3 &point) noexcept {
    const auto delta = point - region.centre;
    const auto outside = region.radius > 0.0f ? delta :
      glm::max(glm::abs(region.worldToBox * delta) - region.halfSize, math::vec3(0.0f));
    const f32 squared = glm::dot(outside, outside);
    if (squared <= region.radius * region.radius) {
        return 1.0f;
    }
    const f32 end = region.radius + region.fadeDistance;
    if (!(region.fadeDistance > 0.0f && squared < end * end)) {
        return 0.0f;
    }
    const f32 t = (std::sqrt(squared) - region.radius) / region.fadeDistance;
    return 1.0f - glm::smoothstep(0.0f, 1.0f, t);
}

namespace {
    void blend_region(view_render_settings &settings, const post_process_region &region, f32 weight) noexcept {
        const auto blend = [&]<typename Group, typename Value>(
          std::string_view, Value Group::*member, Value target, f32 strength
        ) {
            auto &group = [&]() -> Group & {
                if constexpr (std::is_same_v<Group, ssao_settings>) {
                    return settings.ssao;
                } else {
                    return settings.postProcess;
                }
            }();
            if constexpr (std::is_same_v<Value, f32>) {
                group.*member = std::lerp(group.*member, target, strength);
            } else {
                group.*member = target;
            }
        };
        region.visit_settings(weight, blend);
        auto &post = settings.postProcess;
        // An override of just one limit must never move the other. For a crossed pair, as for
        // sanitise(), the lower limit wins.
        if (post.maxEv100 < post.minEv100) {
            if (region.maxEv100) {
                post.maxEv100 = post.minEv100;
            } else {
                post.minEv100 = post.maxEv100;
            }
        }
    }
}

void conjure::renderer::match_exposure(
  post_process_settings &destination,
  const post_process_settings &source
) noexcept {
    destination.exposure = source.exposure;
    destination.manualEv100 = source.manualEv100;
    destination.exposureCompensation = source.exposureCompensation;
    destination.minEv100 = source.minEv100;
    destination.maxEv100 = source.maxEv100;
    destination.adaptationSpeedUp = source.adaptationSpeedUp;
    destination.adaptationSpeedDown = source.adaptationSpeedDown;
}

usize conjure::renderer::camera_layer_index(std::span<const post_process_region> regions, i32 priority) noexcept {
    return static_cast<usize>(std::ranges::upper_bound(regions, priority, {}, &post_process_region::priority) -
      regions.begin());
}

view_render_settings conjure::renderer::effective_view_settings(
  const post_process_settings &scenePostProcess,
  const ssao_settings &sceneSsao,
  const render_view &view,
  std::span<const post_process_region> regions
) noexcept {
    const bool ownPostProcess = has_flag(view.settingsOverride, view_settings_override_flags::POST_PROCESS);
    const bool ownSsao = has_flag(view.settingsOverride, view_settings_override_flags::SSAO);
    if (regions.empty()) {
        return {ownPostProcess ? view.postProcess : scenePostProcess, ownSsao ? view.ssao : sceneSsao};
    }
    view_render_settings settings{scenePostProcess, sceneSsao};
    const auto blend = [&](std::span<const post_process_region> layers) {
        for (const auto &region : layers) {
            const f32 weight = region_weight(region, view.cameraPosition);
            if (weight > 0.0f) {
                blend_region(settings, region, weight);
            }
        }
    };
    const usize split = ownPostProcess || ownSsao ? camera_layer_index(regions, view.postProcessPriority) : 0;
    if (!ownPostProcess || !ownSsao) {
        blend(regions.first(split));
    }
    if (ownPostProcess) {
        settings.postProcess = view.postProcess;
    }
    if (ownSsao) {
        settings.ssao = view.ssao;
    }
    blend(regions.subspan(split));
    return settings;
}

/*===========================================================================*/
/*===========================================================================*/
// render_scene

std::span<mesh_instance> conjure::renderer::render_scene::allocate_meshes(u32 count) {
    meshes.clear();
    meshes.resize(count);
    return std::span<mesh_instance>(meshes.data(), meshes.size());
}

ui_draw_list &conjure::renderer::render_scene::add_ui_list() {
    // A count past the kept lists (set by hand) continues after the last of them.
    if (uiListCount >= uiLists.size()) {
        uiListCount = static_cast<u32>(uiLists.size());
        uiLists.emplace_back();
    }
    ui_draw_list &list = uiLists[uiListCount];
    ++uiListCount;
    list.clear();
    return list;
}

std::span<const ui_draw_list> conjure::renderer::render_scene::ui_lists() const noexcept {
    return std::span<const ui_draw_list>(uiLists.data(), std::min<usize>(uiListCount, uiLists.size()));
}

void conjure::renderer::render_scene::clear() noexcept {
    frameIndex = 0;
    deltaSeconds = 0.0f;
    views.clear();
    meshes.clear();
    lights.clear();
    sprites.clear();
    ribbons.clear();
    ribbonPoints.clear();
    particles.clear();
    particleGroups.clear();
    regions.clear();
    environment = environment_settings();
    skylight.reset();
    postProcess = post_process_settings();
    shadows = shadow_settings();
    ssao = ssao_settings();
    antiAliasing = anti_aliasing_settings();
    debugDraw.clear();
    // The lists themselves stay: vector::clear would destroy them and free the arrays they own.
    uiListCount = 0;
    for (ui_draw_list &list : uiLists) {
        list.clear();
    }
}

/*===========================================================================*/
/*===========================================================================*/
// render_scene_pair

render_scene_pair::render_scene_pair() {}

render_scene_pair::~render_scene_pair() {}

render_scene &render_scene_pair::begin_extract() {
    CONJURE_ASSERT(!mExtracting, "render_scene_pair: begin_extract while an extraction is open");
    if (mOwner == std::thread::id()) {
        mOwner = std::this_thread::get_id();
    }
    CONJURE_ASSERT(mOwner == std::this_thread::get_id(), "render_scene_pair: begin_extract from a foreign thread");
    mExtracting = true;
    render_scene &slot = mScenes[mWriteIndex];
    slot.clear();
    return slot;
}

void render_scene_pair::end_extract() {
    CONJURE_ASSERT(mExtracting, "render_scene_pair: end_extract without begin_extract");
    CONJURE_ASSERT(
      mOwner == std::thread::id() || mOwner == std::this_thread::get_id(),
      "render_scene_pair: end_extract from a foreign thread"
    );
    if (!mExtracting) {
        return;
    }
    mExtracting = false;
    mWriteIndex ^= 1u;
}

const render_scene &render_scene_pair::read() const noexcept {
    return mScenes[mWriteIndex ^ 1u];
}

render_scene &render_scene_pair::write() noexcept {
    return mScenes[mWriteIndex];
}
