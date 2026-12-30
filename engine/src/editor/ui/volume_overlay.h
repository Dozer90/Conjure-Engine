#pragma once

#include "editor/core/scene_view_items.h"

#include "conjure/editor/kit/layout.h"

#include <array>
#include <optional>
#include <span>
#include <vector>

namespace conjure::editor::ui {

    enum class volume_control : u8 { WIDTH, HEIGHT, DEPTH, RADIUS, FADE };

    struct volume_pin {
        volume_control control = volume_control::FADE;
        i32 side = 0;                     // signed local face, or the index of the held silhouette edge
        math::vec3 origin = {};
        math::vec3 direction = {};
        math::vec2 foot = {};
        math::vec2 screen = {};
        std::array<math::vec2, 4> square = {};
        std::array<math::vec2, 4> face = {};
        f32 value = 0.0f;
        f32 scale = 1.0f;                // world metres per local metre

        [[nodiscard]] bool edits_box() const noexcept {
            return control <= volume_control::DEPTH;
        }
    };

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    struct volume_stroke {
        math::vec2 start = {};
        math::vec2 end = {};
        f32 strength = 0.0f;
        f32 phase = 0.0f;
        bool dashed = false;
        bool primary = false;
    };

    // Retain clipped linework and the exact same dots for hover and press while the picture stands still.
    class volume_overlay {
        private:
            std::vector<volume_target> mShapes = {};
            std::vector<core::uuid> mSelection = {};
            std::vector<volume_stroke> mLines = {};
            std::array<volume_pin, 4> mPins = {};
            usize mCount = 0;
            math::mat4 mClip = {};
            kit::rect mPicture = {};
            core::uuid mPrimary = {};
            f32 mScale = 0.0f;
            bool mTwoD = false;
            bool mPartial = false;
            std::optional<volume_pin> mHeld = {};

        public:
            std::optional<volume_target> target = {};

            [[nodiscard]] bool draw(
              editor_context &context, const kit::rect &picture, std::span<const volume_target> volumes,
              std::span<const core::uuid> selected, core::uuid primary, const volume_pin *held
            );

            [[nodiscard]] const volume_pin *hit(math::vec2 mouse, f32 maxDistance) const;
            void draw_pins(const volume_pin *hot) const;
    };
#endif
}
