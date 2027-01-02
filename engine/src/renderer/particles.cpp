#include "conjure/renderer/particles.h"

#include "conjure/renderer/log_category.h"
#include "renderer/particle_batch.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <numbers>

using namespace conjure;
using namespace conjure::renderer;

namespace {
    [[nodiscard]] f32 particle_value(f32 value, f32 fallback, f32 low, f32 high) noexcept {
        return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
    }

    [[nodiscard]] particle_emitter_component particle_settings(particle_emitter_component s) noexcept {
        const particle_emitter_component defaults = {};
        s.rate = particle_value(s.rate, defaults.rate, 0.0f, 10000.0f);
        s.burstCount = std::min(s.burstCount, 4096u);
        s.burstInterval = particle_value(s.burstInterval, defaults.burstInterval, 0.0f, 600.0f);
        s.lifetime = particle_value(s.lifetime, defaults.lifetime, 0.01f, 600.0f);
        s.lifetimeVariation = particle_value(s.lifetimeVariation, defaults.lifetimeVariation, 0.0f, 1.0f);
        s.speed = particle_value(s.speed, defaults.speed, 0.0f, 1000.0f);
        s.speedVariation = particle_value(s.speedVariation, defaults.speedVariation, 0.0f, 1.0f);
        s.spreadRadians = particle_value(s.spreadRadians, defaults.spreadRadians, 0.0f, std::numbers::pi_v<f32>);
        s.startSize = particle_value(s.startSize, defaults.startSize, 0.0f, 100.0f);
        s.endSize = particle_value(s.endSize, defaults.endSize, 0.0f, 100.0f);
        s.maxParticles = std::clamp(s.maxParticles, 1u, 4096u);
        for (int i = 0; i < 3; ++i) {
            s.gravity[i] = particle_value(s.gravity[i], defaults.gravity[i], -1000.0f, 1000.0f);
        }
        for (int i = 0; i < 4; ++i) {
            s.startColour[i] = particle_value(s.startColour[i], defaults.startColour[i], 0.0f, 1.0f);
            s.endColour[i] = particle_value(s.endColour[i], defaults.endColour[i], 0.0f, 1.0f);
        }
        return s;
    }
}

f32 conjure::renderer::particle_reach(const particle_emitter_component &settings) noexcept {
    const auto s = particle_settings(settings);
    const f32 life = s.lifetime * (1.0f + s.lifetimeVariation);
    const f32 speed = s.speed * (1.0f + s.speedVariation);
    return (speed + 0.5f * glm::length(s.gravity) * life) * life + std::max(s.startSize, s.endSize);
}

void particle_history::begin_step(bool presenting) noexcept {
    if (!presenting || !mPresenting) {
        mPresented = mNext;
    }
    mPresenting = presenting;
    mLatest = mNext;
    mStepped = true;
}

void particle_history::begin_picture(f32 lag) noexcept {
    mExtras.clear();
    // A second view or a frozen clock must see the same flashes. With positive lag, this
    // step's bursts are still in the future, so they keep their chance at the next picture.
    if (mStepped || lag != mLag) {
        mFirstUnseen = mPresented;
        mPresented = std::max(mPresented, lag > 0.0f ? mLatest : mNext);
        mStepped = false;
        mLag = lag;
    }
}

void particle_history::finish_picture(render_scene &scene) {
    if (mExtras.empty() || scene.particles.size() >= MAX_WORLD_PARTICLES) {
        return;
    }
    const usize room = MAX_WORLD_PARTICLES - scene.particles.size();
    const usize count = std::min(room, mExtras.size());
    std::ranges::partial_sort(mExtras, mExtras.begin() + static_cast<isize>(count), {}, &extra::birth);
    math::aabb bounds = {};
    for (usize i = 0; i < count; ++i) {
        const particle &sample = mExtras[i].sample;
        scene.particles.push_back(sample);
        const math::vec3 radius(sample.size * 0.7072f);
        bounds.expand(sample.position - radius);
        bounds.expand(sample.position + radius);
    }
    scene.particleGroups.push_back({bounds, static_cast<u32>(scene.particles.size())});
}

particle_simulation::particle_simulation() {}

particle_simulation::particle_simulation(particle_history &history) : mHistory(&history) {}

particle_simulation::~particle_simulation() {}

void particle_simulation::rewind() noexcept {
    mSamples.clear();
    mAlive = 0;
    mStarted = false;
    mHasPose = false;
    mBurst = 0;
    mRate = 0;
    mFraction = 0.0;
    mBurstTime = 0.0;
}

void particle_simulation::advance(const particle_emitter_component &settings, f32 seconds) {
    mBurst = 0;
    mRate = 0;
    if (!(seconds > 0.0f) || !std::isfinite(seconds)) {
        return;
    }

    const auto next = particle_settings(settings);
    if (mSettings.seed != next.seed || mSettings.burstCount != next.burstCount ||
        mSettings.burstInterval != next.burstInterval) {
        rewind();
    }
    mSettings = next;
    f64 scheduled = 0.0;
    if (!mStarted) {
        mStarted = true;
        scheduled = static_cast<f64>(next.burstCount);
        if (mRandom) {
            mRandom->seed(next.seed);
        }
    } else if (next.burstInterval > 0.0f && next.burstCount != 0) {
        // Even an interval much shorter than one tick takes constant time here.
        mBurstTime += static_cast<f64>(seconds);
        const f64 interval = static_cast<f64>(next.burstInterval);
        scheduled = std::floor(mBurstTime / interval) * static_cast<f64>(next.burstCount);
        mBurstTime = std::fmod(mBurstTime, interval);
    }
    mFraction += static_cast<f64>(next.rate) * static_cast<f64>(seconds);
    const f64 whole = std::floor(mFraction);
    mFraction -= whole;
    constexpr f64 MAX_REQUESTS = static_cast<f64>(std::numeric_limits<u32>::max());
    mBurst = static_cast<u32>(std::min(scheduled, MAX_REQUESTS));
    mRate = static_cast<u32>(std::min(whole, MAX_REQUESTS));
    mStep = seconds;

    // Free simulation slots immediately. Keep one interval for interpolation, and retain
    // a missed flash across catch-up ticks only until its first possible picture.
    std::erase_if(mSamples, [this](const mote &item) {
        const bool unseen = mHistory != nullptr && mHistory->mPresenting && item.flash &&
          item.birth >= mHistory->mPresented;
        return item.age >= item.lifetime && !unseen;
    });
    mAlive = 0;
    for (mote &item : mSamples) {
        item.age += seconds;
        item.position += item.velocity * seconds + next.gravity * (0.5f * seconds * seconds);
        item.velocity += next.gravity * seconds;
        if (item.age < item.lifetime) {
            ++mAlive;
        }
    }
}

u32 particle_simulation::wanted(u32 requested, bool continuous) const noexcept {
    const u32 room = mSettings.maxParticles - std::min(count(), mSettings.maxParticles);
    const u32 priority = static_cast<u32>(std::min<u64>(room, static_cast<u64>(requested) + mBurst));
    return continuous ? std::min(room - priority, mRate) : priority;
}

void particle_simulation::emit(
  const math::transform &origin,
  u32 available,
  u32 requested,
  u32 owner,
  std::span<const particle_request> calls,
  core::string_id name,
  bool repeatingPreview,
  const core::uuid &object
) {
    // Same cutoff as audio's Doppler sample, including builds without audio. A respawn
    // breaks the trail, including any calls queued since the previous fixed pose.
    constexpr f32 MAX_TRAIL_SPEED = 343.0f;
    const auto travel = origin.position - mPrevious.position;
    const f32 limit = mStep * MAX_TRAIL_SPEED;
    const bool jump = mHasPose && glm::dot(travel, travel) > limit * limit;
    const math::transform previous = mHasPose && !jump ? mPrevious : origin;
    mPrevious = origin;
    mHasPose = true;
    const u32 room = mSettings.maxParticles - std::min(count(), mSettings.maxParticles);
    const u64 priority = static_cast<u64>(requested) + mBurst;
    const u64 total = priority + mRate;
    const u32 births = static_cast<u32>(std::min<u64>(total, std::min(room, available)));
    const u32 rate = mRate;
    mBurst = 0;
    mRate = 0;
    if (total > births) {
        if (!mFull) {
            CONJURE_LOG_WARN(
              LOG_RENDERER,
              "Particle emitter on {} reached the {} limit of {}. New particles are dropped until space opens.",
              core::log_label{
                .text = name.view().empty() ? std::format("entity {}", owner) : name.to_string(),
                .subject = {object},
              },
              available < room ? "world" : "emitter",
              available < room ? MAX_WORLD_PARTICLES : mSettings.maxParticles
            );
            mFull = true;
        }
        mQuiet = 0.0;
        mDropped += std::min(total - births, std::numeric_limits<u64>::max() - mDropped);
    } else if (mFull && !repeatingPreview) {
        mQuiet += static_cast<f64>(mStep);
        if (mQuiet >= std::max(1.0, static_cast<f64>(mSettings.lifetime))) {
            mFull = false;
        }
    }
    if (births == 0) {
        return;
    }
    if (!mRandom) {
        mRandom = std::make_unique<core::random::engine>(mSettings.seed);
    }
    const f32 edge = std::cos(mSettings.spreadRadians);
    usize call = 0;
    u32 remaining = calls.empty() ? 0 : calls.front().count;
    for (u32 i = 0; i < births; ++i) {
        math::transform pose = origin;
        f32 age = 0.0f;
        if (i < requested && call < calls.size()) {
            pose = jump ? origin : calls[call].pose;
            if (--remaining == 0 && ++call < calls.size()) {
                remaining = calls[call].count;
            }
        } else if (i >= priority) {
            // The accumulator holds the fraction of a birth since the last one.
            const auto later = rate - 1 - static_cast<u32>(i - priority);
            age = std::min(mStep, static_cast<f32>((static_cast<f64>(later) + mFraction) /
              static_cast<f64>(mSettings.rate)));
            pose = math::transform::lerp(previous, origin, 1.0f - age / mStep);
        }
        const f32 y = std::lerp(edge, 1.0f, core::random::uniform(*mRandom, 0.0f, 1.0f));
        const f32 angle = core::random::uniform(*mRandom, 0.0f, 2.0f * std::numbers::pi_v<f32>);
        const f32 radius = std::sqrt(std::max(0.0f, 1.0f - y * y));
        const math::vec3 direction(radius * std::cos(angle), y, radius * std::sin(angle));
        const f32 speedDraw = core::random::uniform(*mRandom, -1.0f, 1.0f);
        const f32 lifeDraw = core::random::uniform(*mRandom, -1.0f, 1.0f);
        const f32 speed = mSettings.speed * (1.0f + speedDraw * mSettings.speedVariation);
        const f32 lifetime = mSettings.lifetime * (1.0f + lifeDraw * mSettings.lifetimeVariation);
        const math::vec3 velocity = pose.rotation * direction * speed;
        const auto position = pose.position + velocity * age + mSettings.gravity * (0.5f * age * age);
        const f32 duration = std::max(0.000001f, lifetime);
        const u64 birth = mHistory != nullptr ? mHistory->mNext++ : 0;
        mSamples.push_back({position, velocity + mSettings.gravity * age, duration, age, pose.position, birth,
                            i < priority});
        if (age < duration) {
            ++mAlive;
        }
    }
}

u32 particle_simulation::count() const noexcept {
    return mAlive;
}

u64 particle_simulation::dropped() const noexcept {
    return mDropped;
}

math::aabb particle_simulation::append(
  std::vector<particle> &output,
  gpu_texture_id texture,
  u32 textureKey,
  const particle_emitter_component *look,
  f32 lag
) const {
    math::aabb bounds = {};
    const auto appearance = look != nullptr ? particle_settings(*look) : mSettings;
    for (const mote &item : mSamples) {
        const f32 age = item.age - lag;
        if (age < 0.0f) {
            continue;
        }
        const bool missed = age >= item.lifetime;
        if (missed && (mHistory == nullptr || !mHistory->mPresenting || !item.flash ||
                       item.birth < mHistory->mFirstUnseen)) {
            continue;
        }
        const f32 t = missed ? 0.0f : age / item.lifetime;
        const f32 size = std::lerp(appearance.startSize, appearance.endSize, t);
        const auto colour = glm::mix(appearance.startColour, appearance.endColour, t);
        const auto position = item.position - item.velocity * lag + mSettings.gravity * (0.5f * lag * lag);
        if (mHistory != nullptr && item.age >= item.lifetime) {
            const auto centre = missed ? item.origin : position;
            mHistory->mExtras.push_back({item.birth, {centre, size, colour, texture, textureKey, appearance.additive}});
            continue;
        }
        output.push_back({position, size, colour, texture, textureKey, appearance.additive});
        const math::vec3 radius(size * 0.7072f);
        bounds.expand(position - radius);
        bounds.expand(position + radius);
    }
    return bounds;
}

particle_batch::particle_batch() {}

particle_batch::~particle_batch() {}

const sprite_batcher &particle_batch::build(
  std::span<const particle> particles,
  const math::mat4 &viewFromWorld,
  bool additive,
  const math::frustum *frustum,
  std::span<const particle_group> groups,
  const std::optional<radial_far_limit> &farLimit
) {
    mCulled = 0;
    mOrder.clear();
    mQuads.clear();
    const u32 count = static_cast<u32>(std::min<usize>(particles.size(), MAX_WORLD_PARTICLES));
    const auto visible = [&](const particle &point) {
        const f32 radius = point.size * 0.7072f;
        if (farLimit && !farLimit->reaches(point.position, radius)) {
            return false;
        }
        if (frustum == nullptr) {
            return true;
        }
        if (!farLimit) {
            return frustum->intersects_sphere(point.position, radius);
        }
        for (usize side = 0; side < math::FRUSTUM_PLANE_COUNT; ++side) {
            if (side != static_cast<usize>(math::frustum_plane::FAR_PLANE) &&
                frustum->planes[side].signed_distance(point.position) < -radius) {
                return false;
            }
        }
        return true;
    };
    u32 index = 0;
    const auto include = [&](u32 end) {
        for (; index < end; ++index) {
            const particle &point = particles[index];
            if (point.additive != additive || !visible(point)) {
                continue;
            }
            const f32 z = (viewFromWorld * math::vec4(point.position, 1.0f)).z;
            if (std::isfinite(z)) {
                mOrder.push_back({z, index});
            }
        }
    };
    for (const auto &group : groups) {
        if (group.end <= index) {
            continue;
        }
        const auto end = std::min(group.end, count);
        if (frustum != nullptr && group.bounds.is_valid() &&
            !box_intersects(group.bounds, *frustum, false, farLimit)) {
            ++mCulled;
            index = end;
        } else {
            include(end);
        }
    }
    include(count);
    if (!additive) {
        // Forward is -Z. Original order breaks equal-depth ties without a temporary stable-sort allocation.
        std::ranges::sort(mOrder, [](const sort_item &a, const sort_item &b) {
            return a.depth == b.depth ? a.index < b.index : a.depth < b.depth;
        });
    }
    const math::mat4 facing(glm::transpose(math::mat3(viewFromWorld)));
    for (const sort_item &item : mOrder) {
        const particle &point = particles[item.index];
        sprite &quad = mQuads.emplace_back();
        quad.worldFromLocal = facing;
        quad.worldFromLocal[3] = math::vec4(point.position, 1.0f);
        quad.size = math::vec2(point.size);
        quad.colour = point.colour;
        quad.texture = point.texture;
        quad.textureKey = additive ? point.textureKey : 0;
    }
    mBatch.build(mQuads);
    return mBatch;
}

void particle_batch::append_runs(
  std::vector<particle_draw> &draws, u32 firstQuad, bool additive, u32 extraIndices
) const {
    for (sprite_run run : mBatch.runs()) {
        run.firstIndex += firstQuad * 6 + extraIndices;
        draws.push_back({run, firstQuad * 4, additive});
    }
}
