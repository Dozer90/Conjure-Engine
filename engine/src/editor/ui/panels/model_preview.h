#pragma once

#include "conjure/core/types.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

#include "conjure/editor/editor_camera.h"

#include "conjure/assets/asset_ref.h"
#include "conjure/ecs/world.h"
#include "conjure/renderer/components.h"
#include "conjure/renderer/model_asset.h"
#include "conjure/renderer/render_scene.h"
#include "conjure/renderer/renderer.h"

#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace conjure::editor {
    class editor_context;
}

namespace conjure::editor::ui {

    struct model_instance {
        math::mat4 matrix = math::mat4(1);
        renderer::mesh_renderer_component surface = {};
        u32 meshIndex = 0;
    };

    struct model_camera {
        editor_camera camera = {};
        bool fitting = true;

        // Shows every point of the parts, or the whole box when there are none or too many to walk.
        void fit(const math::aabb &box, f32 aspect, std::span<const model_instance> parts = {});
        void move(math::vec2 delta, bool middle, f32 height, f32 wheel);
    };

    [[nodiscard]] core::result<renderer::mesh_asset> model_ground(const math::aabb &bounds, bool grid);

    // The preview's view: its exposure is fixed, so neither the project's settings nor what the picture shows change
    // how light a model looks.
    [[nodiscard]] renderer::render_view model_view(const editor_camera &camera);

    struct model_line {
        math::vec3 a = {};
        math::vec3 b = {};
    };

    // Only the imported nodes. No prefab, scene camera, animation, or systems
    // accompany them. The application retains this world through extraction.
    class model_preview {
        private:
            struct watch {
                assets::asset_handle handle = {};
                u32 version = 0;
            };

            std::vector<watch> mParts = {};
            std::vector<assets::asset_id> mWaitingMeshes = {};
            std::vector<assets::asset_id> mWaitingMaterials = {};
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
            std::vector<assets::asset_handle> mShapes = {};
            bool mConvex = false;
#endif
            renderer::renderer *mRenderer = nullptr;
            assets::asset_id mFloor = {};
            renderer::gpu_mesh_id mGround = {};
            bool mGrid = false;

        public:
            ecs::world world;
            std::vector<model_instance> instances = {};
            math::aabb bounds = {};
            u64 triangles = 0;
            usize materials = 0;

            explicit model_preview(editor_context &context);
            ~model_preview();

            model_preview(const model_preview &) = delete;
            model_preview &operator=(const model_preview &) = delete;

            [[nodiscard]] bool build(editor_context &context, const renderer::model_asset &model,
              std::string_view source, std::string_view collision);
            [[nodiscard]] bool changed() const;
            [[nodiscard]] bool has_collision() const;
            void ground(renderer::renderer &instance, bool grid);
            [[nodiscard]] bool uploads_changed(const renderer::renderer &instance);
            [[nodiscard]] bool edges(bool collision, std::vector<model_line> &lines) const;

        private:
            void hold(editor_context &context, assets::asset_id id);
            [[nodiscard]] bool place(const renderer::mesh_renderer_component &surface, const math::mat4 &matrix);
    };
}

#endif

namespace conjure::editor::ui {

    // The level or the active prefab shares the single extraction slot.
    enum class picture_claim : u8 { NONE, SHARE, RESERVE };

    // A new turn is chosen from last frame's visible tabs, before either level
    // panel submits a view. A refused or unavailable preview costs no level frame.
    struct model_turns {
        usize next = 0;
        f64 last = -1.0;
        bool previous = false;

        template <class Submit>
        bool choose(usize count, picture_claim claim, f64 now, Submit submit) {
            const bool rest = claim == picture_claim::RESERVE ||
              (claim == picture_claim::SHARE && (previous || now - last < 1.0 / 30.0));
            previous = false;
            if (!rest) {
                for (usize step = 0; step < count; ++step) {
                    const usize index = (next + step) % count;
                    if (submit(index)) {
                        next = index + 1;
                        last = now;
                        previous = true;
                        break;
                    }
                }
            }
            return previous;
        }
    };
}
