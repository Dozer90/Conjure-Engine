#include "conjure/renderer/render_scene.h"

#include "conjure/core/assert.h"

#include <algorithm>
#include <cmath>
#include <optional>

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
        const auto blend = [weight](f32 &field, const std::optional<f32> &target) {
            if (target) {
                field = std::lerp(field, *target, weight);
            }
        };
        auto &post = settings.postProcess;
        blend(post.manualEv100, region.manualEv100);
        blend(post.exposureCompensation, region.exposureCompensation);
        blend(post.adaptationSpeedUp, region.adaptationSpeedUp);
        blend(post.adaptationSpeedDown, region.adaptationSpeedDown);
        blend(post.minEv100, region.minEv100);
        blend(post.maxEv100, region.maxEv100);
        blend(post.bloomIntensity, region.bloomIntensity);
        blend(post.reinhardWhitePoint, region.reinhardWhitePoint);
        blend(settings.ssao.radius, region.ssaoRadius);
        blend(settings.ssao.intensity, region.ssaoIntensity);
        blend(settings.ssao.thickness, region.ssaoThickness);
        if (weight >= 0.5f) {
            post.exposure = region.exposure.value_or(post.exposure);
            post.tonemap = region.tonemap.value_or(post.tonemap);
            post.agxLook = region.agxLook.value_or(post.agxLook);
            post.bloomEnabled = region.bloomEnabled.value_or(post.bloomEnabled);
            settings.ssao.enabled = region.ssaoEnabled.value_or(settings.ssao.enabled);
        }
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

view_render_settings conjure::renderer::effective_view_settings(
  const post_process_settings &scenePostProcess,
  const ssao_settings &sceneSsao,
  const render_view &view,
  std::span<const post_process_region> regions
) noexcept {
    const bool ownPostProcess = has_flag(view.settingsOverride, view_settings_override_flags::POST_PROCESS);
    const bool ownSsao = has_flag(view.settingsOverride, view_settings_override_flags::SSAO);
    if (regions.empty() || (ownPostProcess && ownSsao)) {
        return {ownPostProcess ? view.postProcess : scenePostProcess, ownSsao ? view.ssao : sceneSsao};
    }
    view_render_settings settings{scenePostProcess, sceneSsao};
    for (const auto &region : regions) {
        const f32 weight = region_weight(region, view.cameraPosition);
        if (weight > 0.0f) {
            blend_region(settings, region, weight);
        }
    }
    if (ownPostProcess) {
        settings.postProcess = view.postProcess;
    }
    if (ownSsao) {
        settings.ssao = view.ssao;
    }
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
