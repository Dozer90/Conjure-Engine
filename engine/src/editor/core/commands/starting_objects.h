#pragma once

#include "conjure/core/json/document.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"

#include <array>
#include <string_view>

namespace conjure::editor {
    class editor_context;
}

namespace conjure::editor::support {

    struct starting_object {
        std::string_view kind = {};
        std::string_view name = {};
        std::string_view group = {};
        f32 lift = 0.0f;
        std::string_view unavailable = {};
    };

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    inline constexpr std::string_view NEEDS_RENDERER = {};
#else
    inline constexpr std::string_view NEEDS_RENDERER = "Requires the renderer.";
#endif
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    inline constexpr std::string_view NEEDS_SHAPES = NEEDS_RENDERER;
#else
    inline constexpr std::string_view NEEDS_SHAPES = "Requires physics.";
#endif
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
    inline constexpr std::string_view NEEDS_AUDIO = {};
#else
    inline constexpr std::string_view NEEDS_AUDIO = "Requires audio.";
#endif

    // Menu order and the lift above a supporting surface in metres, including clearance for lights.
    inline constexpr std::array STARTING_OBJECTS = {
        starting_object{"cube", "Cube", "Shape", 0.5f, NEEDS_SHAPES},
        starting_object{"sphere", "Sphere", "Shape", 0.5f, NEEDS_SHAPES},
        starting_object{"plane", "Plane", "Shape", 0.0f, NEEDS_SHAPES},
        starting_object{"cylinder", "Cylinder", "Shape", 0.5f, NEEDS_SHAPES},
        starting_object{"capsule", "Capsule", "Shape", 0.5f, NEEDS_SHAPES},
        starting_object{"directional", "Directional", "Light", 0.0f, NEEDS_RENDERER},
        starting_object{"point", "Point", "Light", 2.0f, NEEDS_RENDERER},
        starting_object{"spot", "Spot", "Light", 2.0f, NEEDS_RENDERER},
        starting_object{"skylight", "Skylight", "Light", 0.0f, NEEDS_RENDERER},
        starting_object{"camera", "Camera", {}, 0.0f, NEEDS_RENDERER},
        starting_object{"sprite", "Sprite", {}, 0.5f, NEEDS_RENDERER},
        starting_object{"sound", "Sound", {}, 0.0f, NEEDS_AUDIO},
    };

    // Read the installed ids even when the start screen has no project or asset database.
    [[nodiscard]] core::result<core::uuid> starting_asset(
      editor_context &context,
      std::string_view path,
      std::string_view importer,
      std::string_view part = {}
    );

    [[nodiscard]] core::result<core::json::document> shape_components(editor_context &context, std::string_view kind);

    // Return ordinary entity.create arguments, suitable for both the initial edit and its replay.
    [[nodiscard]] core::result<core::json::document> expand_kind(
      editor_context &context,
      const core::json::value &args
    );
}
