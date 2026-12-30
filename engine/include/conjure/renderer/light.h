#pragma once

#include "conjure/core/api.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <string_view>

// Lights as the extraction contract carries them (docs/design/02_renderer.md 2.4). Units follow
// glTF KHR_lights_punctual: lux for directional lights, candela for point and spot lights.

namespace conjure::renderer {

    /// <summary>
    /// A single sun and its atmosphere. Linear colours, angular diameter and horizon shift in degrees,
    /// noon illuminance in lux and planet radius in kilometres. The local negative Y axis shines down.
    /// </summary>
    struct skylight_component {
        f32 sunSize = 0.53f;
        f32 glow = 0.0f;   // Disc halo only, independent of sunlight and reflections.
        math::vec3 colour = math::vec3(1.0f);
        f32 strength = 3.0f;
        bool shadows = true;
        f32 air = 1.0f;
        f32 haze = 1.0f;
        f32 ozone = 1.0f;
        math::vec3 groundColour = math::vec3(0.2f);
        f32 horizonOffset = 0.0f;
        f32 planetRadius = 6371.0f;
        math::vec3 nightColour = math::vec3(0.12f, 0.24f, 0.60f);
        f32 nightStrength = 0.04f;
        bool dayClock = false;
        f32 dayLength = 10.0f;   // Game minutes per turn about local X. The rotation is the clock.

        [[nodiscard]] bool operator==(const skylight_component &) const noexcept = default;
    };

    /// <summary>
    /// Sun colour outside the atmosphere. Default air at 40 degrees transmits the authored colour.
    /// Strength is applied separately, in lux.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec3 skylight_incident_colour(const skylight_component &sky) noexcept;

    /// <summary>
    /// Transmitted sun colour at ground level for an elevation above the local horizon in radians.
    /// The directional light handles visibility of the disc separately through its intensity.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec3 skylight_sun_colour(const skylight_component &sky, f32 altitude) noexcept;

    enum class light_type : u8 {
        DIRECTIONAL = 0,
        POINT,
        SPOT
    };

    /// <summary>
    /// How a point light fades between its inner range and its outer limit.
    /// </summary>
    enum class light_attenuation : u8 {
        NATURAL = 0,   // windowed inverse square
        SMOOTH         // a smooth transition shaped by falloff
    };

    /// <summary>
    /// Per-light shadow filter. DEFAULT resolves to shadow_settings::defaultFilter at render time
    /// so the editor can flip every light at once.
    /// </summary>
    enum class shadow_filter : u8 {
        DEFAULT = 0,
        HARD,
        PCF,
        PCSS
    };

    // The fields lie in the order they are registered in (components.h): the C# LightData mirrors both at once.
    struct light {
        light_type type = light_type::POINT;
        math::vec3 position = math::vec3(0.0f);
        math::vec3 direction = math::vec3(0.0f, -1.0f, 0.0f);
        math::vec3 colour = math::vec3(1.0f);           // linear
        f32 intensity = 10.0f;                          // lux (directional) or candela (point/spot)
        f32 range = 10.0f;
        f32 innerRange = 0.0f;                          // metres of constant brightness on a point light
        light_attenuation attenuation = light_attenuation::NATURAL;   // point lights only
        f32 falloff = 1.0f;                             // exponent for SMOOTH, clamped to [0.1, 8]
        f32 innerConeRadians = 0.4f;
        f32 outerConeRadians = 0.6f;
        f32 sourceRadius = 0.05f;                       // PCSS penumbra; angular radius for directional
        bool castsShadows = false;
        shadow_filter filter = shadow_filter::DEFAULT;
        u16 shadowResolution = 512;                     // atlas tile request, clamped to {256, 512, 1024}
        // Stable identity across frames so a local light keeps its shadow atlas tile (the engine's
        // extraction writes the entity id; 0 = derive the identity from the light's attributes).
        // Runtime only: not reflected, never serialised.
        u32 entityId = 0;

        [[nodiscard]] bool operator==(const light &other) const noexcept = default;
    };

    /// <summary>
    /// The smallest and largest atlas tile a local light may request.
    /// </summary>
    inline constexpr u16 MIN_SHADOW_TILE_SIZE = 256;
    inline constexpr u16 MAX_SHADOW_TILE_SIZE = 1024;

    /// <summary>
    /// Rounds a requested tile size to the nearest allowed size (256, 512 or 1024).
    /// </summary>
    [[nodiscard]] CONJURE_API u16 clamp_shadow_resolution(u16 requested) noexcept;

    /// <summary>
    /// The enumerator name of a light type ("POINT").
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(light_type type) noexcept;

    /// <summary>
    /// The enumerator name of a shadow filter ("PCF").
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(shadow_filter filter) noexcept;
}
