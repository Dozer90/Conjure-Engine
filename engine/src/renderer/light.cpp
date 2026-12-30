#include "conjure/renderer/light.h"

#include <algorithm>
#include <cmath>

using namespace conjure;
using namespace conjure::renderer;

namespace {
    // The same three layers as skylight_air.hlsli. Integrate once along the direct beam, one
    // metre above the ground. Rationalise the sphere intersections to retain small heights even
    // for a million-kilometre planet. The shadow of the ground is handled by the disc coverage.
    [[nodiscard]] math::vec3 beam_transmission(const skylight_component &sky, f32 altitude) noexcept {
        constexpr f32 HEIGHT = 0.001f;
        constexpr f32 TOP = 100.0f;
        constexpr u32 STEPS = 32;
        const f32 radius = sky.planetRadius;
        const f32 along = (radius + HEIGHT) * std::sin(std::clamp(altitude, 0.0f, math::radians(90.0f)));
        const f32 shell = (TOP - HEIGHT) * (2.0f * radius + TOP + HEIGHT);
        const f32 step = shell / (std::sqrt(along * along + shell) + along) / static_cast<f32>(STEPS);
        math::vec3 columns(0.0f);
        for (u32 i = 0; i < STEPS; ++i) {
            const f32 distance = (static_cast<f32>(i) + 0.5f) * step;
            const f32 delta = HEIGHT * (2.0f * radius + HEIGHT) + distance * (distance + 2.0f * along);
            const f32 height = delta / (std::sqrt(radius * radius + delta) + radius);
            columns.x += std::exp(-height / 8.0f);
            columns.y += std::exp(-height / 1.2f);
            columns.z += std::max(0.0f, 1.0f - std::abs(height - 25.0f) / 15.0f);
        }
        const auto air = columns.x * sky.air * math::vec3(0.005802f, 0.013558f, 0.033100f);
        const auto haze = math::vec3(columns.y * sky.haze * 0.004400f);
        const auto ozone = columns.z * sky.ozone * math::vec3(0.000650f, 0.001881f, 0.000085f);
        return glm::exp(-step * (air + haze + ozone));
    }
}

math::vec3 conjure::renderer::skylight_incident_colour(const skylight_component &sky) noexcept {
    static const auto sWhite = beam_transmission(skylight_component{}, math::radians(40.0f));
    return sky.colour / sWhite;
}

math::vec3 conjure::renderer::skylight_sun_colour(const skylight_component &sky, f32 altitude) noexcept {
    return skylight_incident_colour(sky) * beam_transmission(sky, altitude);
}

u16 conjure::renderer::clamp_shadow_resolution(u16 requested) noexcept {
    // Nearest of {256, 512, 1024}: the midpoints are 384 and 768.
    if (requested < 384) {
        return MIN_SHADOW_TILE_SIZE;
    }
    if (requested < 768) {
        return 512;
    }
    return MAX_SHADOW_TILE_SIZE;
}

std::string_view conjure::renderer::to_string(light_type type) noexcept {
    switch (type) {
        case light_type::DIRECTIONAL: {
            return "DIRECTIONAL";
        }
        case light_type::POINT: {
            return "POINT";
        }
        case light_type::SPOT: {
            return "SPOT";
        }
    }
    return "POINT";
}

std::string_view conjure::renderer::to_string(shadow_filter filter) noexcept {
    switch (filter) {
        case shadow_filter::DEFAULT: {
            return "DEFAULT";
        }
        case shadow_filter::HARD: {
            return "HARD";
        }
        case shadow_filter::PCF: {
            return "PCF";
        }
        case shadow_filter::PCSS: {
            return "PCSS";
        }
    }
    return "DEFAULT";
}
