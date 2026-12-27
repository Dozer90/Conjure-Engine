#pragma once

#include "editor/core/object_shapes.h"

#include "conjure/editor/protocol/protocol_message.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/entity.h"

#include <optional>

namespace conjure::editor {
    class editor_context;
    struct shape_target;
    struct theme_colour;
}

namespace conjure::editor::kit {
    struct rect;
}

namespace conjure::editor::ui {

    class gizmo_controller;
    struct light_field;

    // A Scene-only drag. A handle refers to a field and a line, never to component storage: an
    // intervening command can move components or remove the light altogether.
    class light_handles {
        private:
            struct drag {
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
            };

            std::optional<drag> mDrag = {};
            u64 mSession = 0;

        public:
            [[nodiscard]] bool is_dragging() const noexcept {
                return mDrag.has_value();
            }

            // True through the release frame. The surface keeps delivering positions outside the picture.
            [[nodiscard]] bool draw(
              editor_context &context,
              const shape_target &target,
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
            [[nodiscard]] bool apply(editor_context &context, f32 value);
    };
}
