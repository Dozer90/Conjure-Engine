#pragma once

#include "editor/core/object_shapes.h"
#include "editor/ui/volume_overlay.h"

#include "conjure/editor/protocol/protocol_message.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/entity.h"

#include <optional>

namespace conjure::editor {
    class editor_context;
    struct shape_target;
    struct volume_target;
    struct theme_colour;
}

namespace conjure::editor::kit {
    struct rect;
}

namespace conjure::editor::ui {

    class gizmo_controller;
    struct light_field;

    // A drag keeps the document token and grab geometry by value. An intervening command
    // can move components or remove the light or volume altogether.
    class light_handles {
        private:
            struct sun_drag {
                skylight_pose initial = {};
                math::quat last = math::quat(1.0f, 0.0f, 0.0f, 0.0f);
                math::vec2 mouse = math::vec2(0.0f);
            };

            struct drag {
                core::uuid document = {};
                scene_moment moment = {};
                core::uuid guid = {};
                ecs::entity entity = {};
                object_shape_kind kind = object_shape_kind::SPHERE;
                const light_field *field = nullptr;
                math::vec3 line = math::vec3(0.0f);
                math::vec3 origin = math::vec3(0.0f);
                math::vec3 forward = math::vec3(0.0f);
                f32 range = 0.0f;
                f32 initial = 0.0f;
                f32 last = 0.0f;
                f32 grab = 0.0f;
                bool transaction = false;
                f32 original = 0.0f;   // the stored value before the first write, before any display clamp
                bool wasDirty = false;
                u64 expectedRevision = 0;
                u64 expectedEdits = 0;
                std::optional<volume_pin> pin = {};
                std::optional<sun_drag> sun = {};
                ecs::component_id component = {};
                math::vec3 size = {};
                math::vec3 offset = {};
                math::vec3 scale = {};
                bool sphere = false;

                [[nodiscard]] math::vec3 box_size(f32 value) const;
                [[nodiscard]] math::vec3 box_offset(f32 value) const;
            };

            std::optional<drag> mDrag = {};
            u64 mSession = 0;

        public:
            [[nodiscard]] bool is_dragging() const noexcept {
                return mDrag.has_value();
            }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            volume_overlay volumes = {};

            [[nodiscard]] const volume_pin *held_pin() const noexcept {
                return mDrag && mDrag->pin ? &*mDrag->pin : nullptr;
            }
#endif

            // True through the release frame. The surface keeps delivering positions outside the picture.
            [[nodiscard]] bool draw(
              editor_context &context,
              const shape_target *target,
              bool showVolume,
              const kit::rect &picture,
              const gizmo_controller &gizmo,
              const theme_colour &ink,
              bool canPress
            );

            // Whether the pointer is on a dot. Dots lie over the transform gizmo, so the panel asks before it draws
            // the gizmo: what is on top takes the press.
            [[nodiscard]] bool is_over(
              editor_context &context,
              const shape_target &target,
              const kit::rect &picture,
              const gizmo_controller &gizmo
            ) const;

            void end_drag(editor_context &context);

        private:
            [[nodiscard]] bool apply(editor_context &context, f32 value, const math::quat *rotation = nullptr);
            [[nodiscard]] bool matches(editor_context &context, const shape_target *light, bool showVolume) const;
    };
}
