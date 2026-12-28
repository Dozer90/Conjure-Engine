#include "conjure/testing/doctest.h"

#include "conjure/testing/approx.h"
#include "conjure/testing/log_capture.h"

#include "conjure/renderer/particles.h"

#include <cmath>
#include <limits>
#include <vector>

using namespace conjure;
using namespace conjure::renderer;

namespace {
    [[nodiscard]] std::vector<particle> particle_picture(const particle_simulation &simulation) {
        std::vector<particle> result = {};
        simulation.append(result, {}, 0);
        return result;
    }

    [[nodiscard]] particle_emitter_component particle_burst() {
        particle_emitter_component settings = {};
        settings.rate = 0.0f;
        settings.burstCount = 1;
        settings.spreadRadians = 0.0f;
        settings.speedVariation = 0.0f;
        settings.lifetimeVariation = 0.0f;
        settings.gravity = math::vec3(0.0f);
        return settings;
    }
}

TEST_SUITE("renderer/particles") {
    TEST_CASE("particle_simulation - one seed repeats independent speed and lifetime draws") {
        const auto spray = [](u32 seed, f32 speed, f32 lifetime) {
            particle_simulation simulation = {};
            auto settings = particle_burst();
            settings.seed = seed;
            settings.burstCount = 16;
            settings.speedVariation = speed;
            settings.lifetimeVariation = lifetime;
            simulation.advance(settings, 0.25f);
            simulation.emit({}, MAX_WORLD_PARTICLES, 0, 1);
            simulation.advance(settings, 0.25f);
            return particle_picture(simulation);
        };
        const auto both = spray(123, 0.5f, 0.5f);
        REQUIRE(both.size() == 16);
        CHECK(both == spray(123, 0.5f, 0.5f));
        CHECK(both != spray(124, 0.5f, 0.5f));
        const auto fixedTime = spray(123, 0.5f, 0.0f);
        const auto fixedSpeed = spray(123, 0.0f, 0.5f);
        REQUIRE(fixedTime.size() == both.size());
        REQUIRE(fixedSpeed.size() == both.size());
        CHECK(both[0].position != both[1].position);
        CHECK(both[0].colour != both[1].colour);
        for (usize i = 0; i < both.size(); ++i) {
            CHECK(both[i].position.y >= 0.25f);
            CHECK(both[i].position.y <= 0.75f);
            CHECK(both[i].colour.w >= 0.5f);
            CHECK(both[i].colour.w <= 0.834f);
            CHECK(fixedTime[i].position == both[i].position);
            CHECK(fixedTime[i].colour.w == 0.75f);
            CHECK(fixedSpeed[i].position.y == 0.5f);
            CHECK(fixedSpeed[i].colour == both[i].colour);
        }
    }

    TEST_CASE("particle_simulation - moving an emitter leaves a fading world trail across live edits") {
        particle_simulation simulation = {};
        auto settings = particle_burst();
        math::transform origin = {};
        origin.position.x = 2.0f;
        origin.scale = math::vec3(9.0f);
        origin.rotation = math::quat(0.0f, 0.0f, 0.0f, 1.0f);
        simulation.advance(settings, 0.25f);
        simulation.emit(origin, MAX_WORLD_PARTICLES, 0, 1);
        origin.position.x = 10.0f;
        settings.rate = 2.0f;
        settings.speed = 0.0f;
        settings.lifetime = 10.0f;
        settings.gravity.y = -4.0f;
        settings.startSize = 4.0f;
        settings.endSize = 2.0f;
        settings.endColour.x = 0.0f;
        settings.additive = false;
        simulation.advance(settings, 0.5f);
        simulation.emit(origin, MAX_WORLD_PARTICLES, 0, 1);
        const auto drawn = particle_picture(simulation);
        REQUIRE(drawn.size() == 2);
        CONJURE_CHECK_APPROX(drawn[0].position, math::vec3(2.0f, -1.5f, 0.0f));
        CHECK(drawn[0].size == 3.0f);
        CHECK(drawn[0].colour.x == 0.5f);
        CHECK_FALSE(drawn[0].additive);
        CHECK(drawn[1].position == origin.position);
        settings.rate = 0.0f;
        simulation.advance(settings, 0.5f);
        simulation.emit(origin, MAX_WORLD_PARTICLES, 0, 1);
        const auto next = particle_picture(simulation);
        REQUIRE(next.size() == 1);
        CONJURE_CHECK_APPROX(next.front().position, math::vec3(10.0f, -0.5f, 0.0f));
    }

    TEST_CASE("particle_simulation - rate births trace both poses and draw only after their birth time") {
        particle_simulation simulation = {};
        auto settings = particle_burst();
        settings.burstCount = 0;
        settings.rate = 8.0f;
        settings.lifetime = 2.0f;
        settings.gravity.y = -2.0f;
        settings.startSize = 2.0f;
        settings.endSize = 0.0f;
        settings.speed = 2.0f;
        math::transform pose = {};
        pose.position.x = 2.0f;
        simulation.advance(settings, 0.5f);
        simulation.emit(pose, MAX_WORLD_PARTICLES, 0, 1);
        const auto first = particle_picture(simulation);
        REQUIRE(first.size() == 4);
        CHECK(first.front().position.x == 2.0f);
        pose.position.x = 6.0f;
        simulation.advance(settings, 0.5f);
        simulation.emit(pose, MAX_WORLD_PARTICLES, 0, 1);
        const auto atStep = particle_picture(simulation);
        REQUIRE(atStep.size() == 8);
        for (usize i = 0; i < 4; ++i) {
            const f32 age = static_cast<f32>(3 - i) * 0.125f;
            const auto &point = atStep[i + 4];
            CHECK(point.position.x == 3.0f + static_cast<f32>(i));
            CHECK(point.position.y == 2.0f * age - age * age);
            CHECK(point.size == 2.0f - age);
        }
        std::vector<particle> delayed = {};
        simulation.append(delayed, {}, 0, &settings, 0.25f);
        REQUIRE(delayed.size() == 6);
        CHECK(delayed[4].position.x == 3.0f);
        CHECK(delayed[4].position.y == 0.25f - 0.015625f);
        CHECK(delayed[4].size == 1.875f);
        CHECK(delayed[4].colour.w == 0.9375f);
        CHECK(delayed.back().position == math::vec3(4.0f, 0.0f, 0.0f));
        CHECK(atStep == particle_picture(simulation));

        settings.seed += 1;
        pose.position.x = 12.0f;
        simulation.advance(settings, 0.5f);
        simulation.emit(pose, MAX_WORLD_PARTICLES, 0, 1);
        CHECK(particle_picture(simulation).front().position.x == 12.0f);
    }

    TEST_CASE("particle_simulation - only a jump faster than sound starts the entire trail at the new pose") {
        auto settings = particle_burst();
        settings.burstCount = 0;
        settings.speed = 0.0f;
        particle_simulation simulation = {};
        simulation.advance(settings, 0.5f);
        simulation.emit({}, MAX_WORLD_PARTICLES, 0, 1);

        math::transform pose = {};
        SUBCASE("exactly 343 metres per second still trails") {
            pose.position.x = 171.5f;
        }
        SUBCASE("a teleport cuts both the trail and the previous call pose") {
            pose.position.x = 200.0f;
        }
        settings.rate = 4.0f;
        const particle_request call = {{}, 1};
        simulation.advance(settings, 0.5f);
        simulation.emit(pose, MAX_WORLD_PARTICLES, 1, 1, {&call, 1});
        const auto picture = particle_picture(simulation);
        REQUIRE(picture.size() == 3);
        CHECK(picture[0].position.x == (pose.position.x == 200.0f ? 200.0f : 0.0f));
        CHECK(picture[1].position.x == (pose.position.x == 200.0f ? 200.0f : 85.75f));
        CHECK(picture[2].position.x == pose.position.x);
    }

    TEST_CASE("particle_simulation - the drawn tail of a flash occupies no birth slot") {
        particle_simulation simulation = {};
        auto settings = particle_burst();
        settings.maxParticles = 1;
        settings.lifetime = 0.1875f;
        settings.speed = 1.0f;
        simulation.advance(settings, 0.125f);
        simulation.emit({}, 1, 0, 1);
        simulation.advance(settings, 0.125f);
        simulation.emit({}, 0, 0, 1);
        REQUIRE(simulation.count() == 1);
        simulation.advance(settings, 0.125f);
        REQUIRE(simulation.count() == 0);
        CHECK(simulation.wanted(1, false) == 1);
        math::transform pose = {};
        pose.position.x = 1.0f;
        simulation.emit(pose, 1, 1, 1);
        REQUIRE(simulation.count() == 1);
        CHECK(simulation.dropped() == 0);

        std::vector<particle> picture = {};
        simulation.append(picture, {}, 0, nullptr, 0.09375f);
        REQUIRE(picture.size() == 1);
        CHECK(picture.front().position == math::vec3(0.0f, 0.15625f, 0.0f));
        picture.clear();
        simulation.append(picture, {}, 0, nullptr, 0.0625f);
        CHECK(picture.empty());
        simulation.append(picture, {}, 0);
        REQUIRE(picture.size() == 1);
        CHECK(picture.front().position == pose.position);
    }

    TEST_CASE("particle_simulation - live births win and extra space goes to the oldest flash or tail") {
        testing::log_capture logs = {};
        particle_history history = {};
        particle_simulation first(history);
        particle_simulation second(history);
        auto settings = particle_burst();
        settings.speed = 0.0f;
        settings.lifetime = 0.01f;
        math::transform pose = {};

        history.begin_step(true);
        first.advance(settings, 0.125f);
        first.emit(pose, 1, 0, 1);
        history.begin_step(true);
        settings.lifetime = 1.0f;
        pose.position.x = 3.0f;
        first.advance(settings, 0.125f);
        first.emit(pose, 1, 1, 1);
        pose.position.x = 2.0f;
        settings.lifetime = 0.1f;
        second.advance(settings, 0.125f);
        second.emit(pose, 1, 0, 2);

        history.begin_step(true);
        first.advance(settings, 0.125f);
        second.advance(settings, 0.125f);
        first.emit(pose, 1, 0, 1);
        second.emit(pose, 1, 0, 2);
        render_scene scene = {};
        history.begin_picture(0.0625f);
        // Leave one live slot and one extra, collecting the younger tail before the older flash.
        scene.particles.resize(MAX_WORLD_PARTICLES - 2);
        second.append(scene.particles, {}, 0, nullptr, 0.0625f);
        first.append(scene.particles, {}, 0, nullptr, 0.0625f);
        REQUIRE(scene.particles.size() == MAX_WORLD_PARTICLES - 1);
        history.finish_picture(scene);
        REQUIRE(scene.particles.size() == MAX_WORLD_PARTICLES);
        CHECK(scene.particles[MAX_WORLD_PARTICLES - 2].position.x == 3.0f);
        CHECK(scene.particles.back().position.x == 0.0f);
        CHECK(logs.count(core::log_level::WARN) == 0);

        // Two views of the same instant agree, and more space admits the younger tail as well.
        scene.clear();
        history.begin_picture(0.0625f);
        second.append(scene.particles, {}, 0, nullptr, 0.0625f);
        first.append(scene.particles, {}, 0, nullptr, 0.0625f);
        history.finish_picture(scene);
        REQUIRE(scene.particles.size() == 3);
        CHECK(scene.particles[1].position.x == 0.0f);
        CHECK(scene.particles[2].position.x == 2.0f);
        REQUIRE_FALSE(scene.particleGroups.empty());
        CHECK(scene.particleGroups.back().bounds.is_valid());
    }

    TEST_CASE("particle_simulation - ticks without pictures do not queue missed flashes") {
        particle_history history = {};
        particle_simulation simulation(history);
        auto settings = particle_burst();
        settings.lifetime = 0.01f;
        settings.burstInterval = 0.125f;
        for (u32 i = 0; i < 32; ++i) {
            history.begin_step(false);
            simulation.advance(settings, 0.125f);
            simulation.emit({}, 1, 0, 1);
            CHECK(simulation.count() == 1);
        }
        history.begin_step(true);
        simulation.advance(settings, 0.125f);
        simulation.emit({}, 1, 0, 1);
        render_scene scene = {};
        history.begin_picture(0.0f);
        simulation.append(scene.particles, {}, 0);
        history.finish_picture(scene);
        CHECK(scene.particles.size() == 1);
    }

    TEST_CASE("particle_simulation - births already expired at the end of a tick can still be sampled") {
        particle_simulation simulation = {};
        auto settings = particle_burst();
        settings.rate = 8.0f;
        settings.burstCount = 0;
        settings.lifetime = 0.015f;
        simulation.advance(settings, 0.25f);
        simulation.emit({}, 2, 0, 1);
        CHECK(simulation.count() == 1);
        std::vector<particle> picture = {};
        simulation.append(picture, {}, 0, nullptr, 0.125f);
        REQUIRE(picture.size() == 1);
        CHECK(picture.front().size == settings.startSize);
    }

    TEST_CASE("particle_simulation - fractional rate carries and only seed or burst edits restart") {
        particle_simulation simulation = {};
        auto settings = particle_burst();
        settings.rate = 2.0f;
        settings.burstInterval = 0.5f;
        settings.lifetime = 5.0f;
        auto tick = [&] {
            simulation.advance(settings, 0.25f);
            simulation.emit({}, MAX_WORLD_PARTICLES, 0, 1);
            return simulation.count();
        };
        CHECK(tick() == 1);
        CHECK(tick() == 2);
        CHECK(tick() == 3);
        settings.speedVariation = 1.0f;
        settings.lifetimeVariation = 1.0f;
        CHECK(tick() == 4);
        settings.seed = 17;
        CHECK(tick() == 1);
        settings.burstCount = 5;
        CHECK(tick() == 5);
        settings.burstInterval = 0.125f;
        CHECK(tick() == 5);
        CHECK(tick() == 16);
    }

    TEST_CASE("particle_simulation - a full pool keeps survivors warns once and never queues missed births") {
        testing::log_capture logs = {};
        particle_simulation simulation = {};
        auto settings = particle_burst();
        settings.maxParticles = 2;
        settings.burstCount = 3;
        simulation.advance(settings, 0.25f);
        simulation.emit({}, MAX_WORLD_PARTICLES, 0, 9);
        CHECK(simulation.count() == 2);
        CHECK(simulation.dropped() == 1);
        settings.maxParticles = 1;
        simulation.advance(settings, 0.5f);
        simulation.emit({}, MAX_WORLD_PARTICLES, 20, 9);
        CHECK(simulation.count() == 2);
        CHECK(simulation.dropped() == 21);
        CHECK(logs.count(core::log_level::WARN) == 1);
        simulation.advance(settings, 0.5f);
        simulation.emit({}, MAX_WORLD_PARTICLES, 0, 9);
        CHECK(simulation.count() == 0);
        settings.maxParticles = 20;
        simulation.advance(settings, 0.25f);
        simulation.emit({}, 1, 3, 9);
        CHECK(simulation.count() == 1);
        CHECK(simulation.dropped() == 23);
        // Half a second of quiet is still the same overflow.
        CHECK(logs.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("particle_simulation - drops near the limit warn once until a full lifetime of quiet") {
        testing::log_capture logs = {};
        particle_simulation simulation = {};
        particle_emitter_component settings = {};
        settings.rate = 300.0f;
        for (int i = 0; i < 360; ++i) {
            simulation.advance(settings, 1.0f / 60.0f);
            simulation.emit({}, MAX_WORLD_PARTICLES, 0, 1);
        }
        REQUIRE(simulation.dropped() > 0);
        CHECK(logs.count(core::log_level::WARN) == 1);

        settings.rate = 0.0f;
        settings.lifetime = 2.0f;
        int ticks = 8;
        SUBCASE("one second minimum") {
            settings.lifetime = 0.25f;
            ticks = 4;
        }
        SUBCASE("the whole lifetime for a longer spray") {}
        const auto tick = [&](u32 request) {
            simulation.advance(settings, 0.25f);
            simulation.emit({}, 0, request, 1);
        };
        tick(1);
        for (int i = 0; i < ticks - 1; ++i) {
            tick(0);
        }
        tick(1);
        CHECK(logs.count(core::log_level::WARN) == 1);
        for (int i = 0; i < ticks; ++i) {
            tick(0);
        }
        tick(1);
        CHECK(logs.count(core::log_level::WARN) == 2);
    }

    TEST_CASE("particle_simulation - invalid inputs are bounded without changing authored settings") {
        auto settings = particle_burst();
        settings.speed = std::numeric_limits<f32>::infinity();
        settings.burstInterval = 1e-32f;
        settings.startSize = -3.0f;
        settings.gravity.y = std::numeric_limits<f32>::quiet_NaN();
        settings.maxParticles = 0;
        particle_simulation simulation = {};
        simulation.advance(settings, 0.25f);
        simulation.emit({}, MAX_WORLD_PARTICLES, 0, 1);
        simulation.advance(settings, 0.25f);
        simulation.emit({}, MAX_WORLD_PARTICLES, 0, 1);
        const auto drawn = particle_picture(simulation);
        REQUIRE(drawn.size() == 1);
        CHECK(drawn.front().size == 0.0f);
        CHECK(drawn.front().position.y == 0.40625f);
        CHECK(std::isnan(settings.gravity.y));
        CHECK(simulation.dropped() > 0);
    }
}
