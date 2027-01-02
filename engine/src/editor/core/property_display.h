#pragma once

#include "editor/ui/display_text.h"

#include "conjure/core/math.h"
#include "conjure/core/reflect/field_info.h"
#include "conjure/core/string_utils.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <string>
#include <string_view>

// Shared by the property drawer and the read-only comparison. None of the conversion
// functions needs a widget context or the Inspector's memory of a previous edit.
namespace conjure::editor::ui::display {
    inline constexpr std::string_view DEGREES = "\xC2\xB0";

    struct unit_display {
        f64 scale = 1.0;
        std::string_view unit = {};
        bool isAngle = false;
    };

    [[nodiscard]] inline unit_display unit_of(const core::reflect::field_info *field) noexcept {
        if (field == nullptr || !core::reflect::is_float_kind(field->value_kind())) {
            return unit_display{};
        }
        switch (field->attributes.unit) {
            case core::reflect::field_unit::RADIANS:
                return unit_display{180.0 / std::numbers::pi_v<f64>, DEGREES, true};
            case core::reflect::field_unit::DEGREES:
                return unit_display{1.0, DEGREES, true};
            case core::reflect::field_unit::NONE:
                break;
        }
        return unit_display{};
    }

    /// <summary>
    /// Recover X, Y and Z for Z * Y * X. Near either pole the sine of Y rounds to one in magnitude
    /// long before the cosine vanishes. Keep both, forming the matrix terms in double precision.
    /// At a pole only the combination of X and Z is known. Put it all on X and start Z at zero.
    /// </summary>
    [[nodiscard]] inline std::array<f32, 3> rotation_angles(const math::quat &rotation) {
        const f64 x = static_cast<f64>(rotation.x);
        const f64 y = static_cast<f64>(rotation.y);
        const f64 z = static_cast<f64>(rotation.z);
        const f64 w = static_cast<f64>(rotation.w);
        const f64 pitchSin = 2.0 * (w * x + y * z);
        const f64 pitchCos = (w * w - y * y) + (z * z - x * x);
        const f64 yawCos = std::hypot(pitchSin, pitchCos);
        const f64 yawSin = 2.0 * (w * y - x * z);
        const auto degrees = [](f64 sine, f64 cosine) {
            return static_cast<f32>(glm::degrees(std::atan2(sine, cosine)));
        };
        // Nearer than single floats tell apart, X and Z would be two arbitrary halves of one turn.
        if (yawCos < 5.0e-7) {
            return {degrees(2.0 * w * x, w * w - x * x), degrees(yawSin, yawCos), 0.0f};
        }
        return {
          degrees(pitchSin, pitchCos),
          degrees(yawSin, yawCos),
          degrees(2.0 * (w * z + x * y), (w * w - y * y) + (x * x - z * z)),
        };
    }

    /// <summary>
    /// True when typing these angles would store this rotation: each component is as close as single floats keep
    /// it, measured by the products it is summed from, so a turn that is small beside no other still counts.
    /// </summary>
    [[nodiscard]] inline bool gives_rotation(const std::array<f32, 3> &degrees, const math::quat &rotation) {
        constexpr f32 ROUNDING = std::numeric_limits<f32>::epsilon();
        const math::vec3 radians = glm::radians(math::vec3(degrees[0], degrees[1], degrees[2]));
        math::quat made = glm::normalize(math::quat(radians));
        if (glm::dot(made, rotation) < 0.0f) {
            made = -made;
        }
        const math::vec3 half = glm::abs(radians) * 0.5f;
        const math::vec3 c = glm::abs(glm::cos(half));
        const math::vec3 s = glm::abs(glm::sin(half));
        const f32 turn = ROUNDING * (half.x + half.y + half.z);
        const auto near = [turn](f32 first, f32 second, f32 products) {
            return std::abs(first - second) <= 4.0f * ROUNDING * products + turn;
        };
        return near(made.w, rotation.w, c.x * c.y * c.z + s.x * s.y * s.z) &&
          near(made.x, rotation.x, s.x * c.y * c.z + c.x * s.y * s.z) &&
          near(made.y, rotation.y, c.x * s.y * c.z + s.x * c.y * s.z) &&
          near(made.z, rotation.z, c.x * c.y * s.z + s.x * s.y * c.z);
    }

    /// <summary>
    /// The angles to show for a rotation: each with the fewest decimals that, with the other two, still give it. A
    /// quaternion holds -9 degrees as single floats, which come back as -9.000001. Where all three can't be short,
    /// as beside a turn made on purpose that is smaller than four decimals, as few as possible keep every digit.
    /// </summary>
    [[nodiscard]] inline std::array<f32, 3> short_angles(const std::array<f32, 3> &values, const math::quat &rotation) {
        constexpr f64 NOISE_DEGREES = 5.0e-5;                       // more than single floats ever add to an angle
        constexpr std::array<f64, 5> STEPS_PER_DEGREE = {1.0, 10.0, 100.0, 1000.0, 10000.0};
        constexpr std::array<u32, 7> FULL_AXES = {0b000, 0b001, 0b010, 0b100, 0b011, 0b101, 0b110};
        // X and Z share one turn close to a pole, so their own noise grows as Y nears 90 degrees.
        const f64 level = std::max(std::cos(glm::radians(static_cast<f64>(values[1]))), 1.0e-3);
        std::array<f32, 3> brief = values;
        for (usize axis = 0; axis < values.size(); ++axis) {
            const auto value = static_cast<f64>(values[axis]);
            const f64 noise = axis == 1 ? NOISE_DEGREES : NOISE_DEGREES / level;
            for (const f64 steps : STEPS_PER_DEGREE) {
                const f64 rounded = std::round(value * steps) / steps;
                if (std::abs(value - rounded) <= noise) {
                    brief[axis] = static_cast<f32>(rounded + 0.0);   // adding zero turns -0 into 0
                    break;
                }
            }
        }
        for (const u32 full : FULL_AXES) {
            std::array<f32, 3> shown = brief;
            for (usize axis = 0; axis < shown.size(); ++axis) {
                if ((full & (1u << axis)) != 0) {
                    shown[axis] = values[axis];
                }
            }
            if (gives_rotation(shown, rotation)) {
                return shown;
            }
        }
        return values;
    }

    [[nodiscard]] inline std::string choice_label(const core::reflect::enum_info &info, std::string_view name) {
        if (info.name == "conjure.physics.one_way_face") {
            if (name == "UP") {
                return "Up (+Y)";
            }
            if (name == "DOWN") {
                return "Down (-Y)";
            }
            if (name == "RIGHT") {
                return "Right (+X)";
            }
            if (name == "LEFT") {
                return "Left (-X)";
            }
            if (name == "FORWARD") {
                return "Forward (-Z)";
            }
            if (name == "BACK") {
                return "Back (+Z)";
            }
        }
        if (info.name == "conjure.physics.platform_leave") {
            if (name == "KEEP_SIDEWAYS_SPEED") {
                return "Keep Sideways Speed";
            }
            if (name == "KEEP_ALL_SPEED") {
                return "Keep All Speed";
            }
            if (name == "KEEP_ALL_BUT_DOWNWARD_SPEED") {
                return "Keep All But Downward Speed";
            }
            if (name == "DROP_SPEED") {
                return "Drop Speed";
            }
        }
        return display::sentence_words(name);
    }

    struct sky_row {
        std::string_view field = {};
        std::string_view label = {};
        std::string_view heading = {};
    };

    inline constexpr sky_row SKY_ROWS[] = {
        {"sunSize", "Size", "Sun"},
        {"glow", "Glow"},
        {"colour", "Colour"},
        {"strength", "Strength"},
        {"shadows", "Shadows"},
        {"air", "Air", "Atmosphere"},
        {"haze", "Haze"},
        {"ozone", "Ozone"},
        {"groundColour", "Ground colour"},
        {"horizonOffset", "Horizon offset"},
        {"planetRadius", "Planet radius"},
        {"nightColour", "Colour", "Night"},
        {"nightStrength", "Strength"},
        {"dayClock", "Day clock", "Day"},
        {"dayLength", "Day length"},
    };

    // Keep the real pointers for marks, Persist and edits. Only the left-hand labels are abbreviated.
    struct volume_row {
        std::string_view label = {};
        std::string_view value = {};
        std::string_view tick = {};
        std::string_view heading = {};
    };

    inline constexpr volume_row VOLUME_ROWS[] = {
        {"Shape", "/shape"},
        {"Size", "/size"},
        {"Radius", "/radius"},
        {"Offset", "/offset"},
        {"Fade", "/fadeDistance"},
        {"Priority", "/priority"},

        {"Mode", "/exposure", "/overrideExposure", "Exposure"},
        {"EV100", "/manualEv100", "/overrideManualEv100"},
        {"Compensation", "/exposureCompensation", "/overrideExposureCompensation"},
        {"Minimum", "/minEv100", "/overrideMinEv100"},
        {"Maximum", "/maxEv100", "/overrideMaxEv100"},
        {"Speed up", "/adaptationSpeedUp", "/overrideAdaptationSpeedUp"},
        {"Speed down", "/adaptationSpeedDown", "/overrideAdaptationSpeedDown"},

        {"Curve", "/tonemap", "/overrideTonemap", "Tone Mapping"},
        {"Look", "/agxLook", "/overrideAgxLook"},
        {"White point", "/reinhardWhitePoint", "/overrideReinhardWhitePoint"},

        {"Enabled", "/bloomEnabled", "/overrideBloomEnabled", "Bloom"},
        {"Intensity", "/bloomIntensity", "/overrideBloomIntensity"},

        {"Enabled", "/ssaoEnabled", "/overrideSsaoEnabled", "Ambient Occlusion"},
        {"Radius", "/ssaoRadius", "/overrideSsaoRadius"},
        {"Intensity", "/ssaoIntensity", "/overrideSsaoIntensity"},
        {"Thickness", "/ssaoThickness", "/overrideSsaoThickness"},
    };

    [[nodiscard]] inline std::string_view sky_unit(std::string_view field) {
        return field == "planetRadius" ? "km" : field == "dayLength" ? "min" : "";
    }

    [[nodiscard]] inline std::string property_label(std::string_view type, std::string_view field) {
        const bool joint = type == "conjure.physics.joint";
        const bool light = type == "conjure.renderer.light_data";
        const bool character = type == "conjure.physics.character_controller";
        if (type == "conjure.renderer.skylight") {
            for (const auto &row : SKY_ROWS) {
                if (row.field == field) {
                    return std::string(row.label);
                }
            }
        }
        if (type == "conjure.renderer.post_process_volume") {
            for (const auto &row : VOLUME_ROWS) {
                if (row.value.substr(1) == field) {
                    return std::string(row.label);
                }
            }
        }
        std::string label = field_title(field);
        if (type == "conjure.renderer.post_process") {
            if (field == "ssao") {
                label = "Ambient Occlusion";
            } else if (field == "postProcess") {
                label = "Post Process";
            }
        }
        if (field == "layer" && (type == "conjure.physics.rigid_body" ||
            type == "conjure.physics.character_controller")) {
            label = "Collision Layer";
        }
        if (type == "conjure.audio.audio_source" && field == "group") {
            label = "Sound Group";
        }
        if (light && field == "innerRange") {
            label = "Inner Range";
        }
        if (type == "conjure.renderer.particle_emitter" && field == "spreadRadians") {
            label = "Spread";
        }
        if (character) {
            if (field == "rideMovingGround") {
                label = "Ride Moving Ground";
            } else if (field == "slideOnMovingGround") {
                label = "Slide on Moving Ground";
            } else if (field == "counterSlide") {
                label = "Counter Slide";
            } else if (field == "whenLeavingAPlatform") {
                label = "When Leaving a Platform";
            }
        }
        if (joint) {
            // Each multiword joint label has two words, such as Max Force and World Offset.
            const auto space = label.find(' ');
            if (space != std::string::npos && space + 1 < label.size()) {
                label[space + 1] = core::str::to_upper(label[space + 1]);
            }
        }
        return label;
    }
}
