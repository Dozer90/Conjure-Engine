#include "conjure/editor/ui/panels/viewport_panel.h"

#include "editor/core/box_precision.h"
#include "editor/core/box_select.h"
#include "editor/core/overlay_shapes.h"
#include "editor/core/play_placement.h"
#include "editor/core/prefab_view.h"
#include "editor/core/scene_view.h"
#include "editor/core/scene_view_items.h"
#include "editor/core/view_placement.h"
#include "editor/core/view_range.h"
#include "editor/kit/shaded_line.h"
#include "editor/kit/tile_drop.h"
#include "editor/kit/widget_look.h"
#include "editor/ui/display_text.h"
#include "editor/ui/light_handles.h"
#include "editor/ui/object_clipboard.h"
#include "editor/ui/panels/asset_placement.h"
#include "editor/ui/material_drop.h"
#include "editor/ui/script_attachment.h"
#include "editor/ui/panels/entity_menu.h"
#include "editor/ui/prefab_screen.h"
#include "editor/ui/scene_overlays.h"
#include "editor/ui/scene_picture.h"
#include "editor/ui/ui_common.h"

#include "conjure/editor/editor_camera.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/fields.h"
#include "conjure/editor/kit/icons.h"
#include "conjure/editor/kit/input.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/kit/views.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/picker.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/ui/gizmo_controller.h"
#include "conjure/editor/user_settings.h"

#include "conjure/core/bit_vector.h"
#include "conjure/core/image.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/ecs/world.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/engine_time.h"
#include "conjure/engine/frame_stats.h"
#include "conjure/engine/project.h"
#include "conjure/platform/input.h"
#include "conjure/platform/key.h"
#include "conjure/platform/native_handle.h"
#include "conjure/platform/window.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/transform_system.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/assets/asset_types.h"
    #include "conjure/renderer/camera.h"
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/mesh_asset.h"
    #include "conjure/renderer/particles.h"
    #include "conjure/renderer/render_scene.h"
    #include "conjure/renderer/renderer.h"
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace conjure::editor::ui {

    struct scene_navigation {
        static constexpr std::string_view FILE_NAME = "project://.conjure/editor_camera.json";
        static constexpr std::array KEYS = {
          platform::key::D, platform::key::A, platform::key::E, platform::key::Q, platform::key::W, platform::key::S,
        };
        std::filesystem::path project = {};
        u64 projectVersion = 0;
        f32 speed = editor_camera::DEFAULT_SPEED;
        f32 chipSeconds = 0.0f;
        bool changed = false;
        bool flying = false;
        bool moved = false;
        bool consumed = false;
        bool captured = false;
        bool leavingText = false;
        bool rightOrbit = false;
        std::optional<u32> sizeBeforeDrag = std::nullopt;
        scene_moment optionsMoment = {};
        ecs::entity optionsCamera = {};
        play_placement::target optionsStart = {};
        ecs::entity menuCamera = {};
        u64 menuClipboard = 0;
        math::vec2 menuUv = math::vec2(0.0f);
        math::vec3 pivot = math::vec3(0.0f);
        math::vec2 press = math::vec2(0.0f);
        math::vec2 lockPosition = math::vec2(0.0f);
        scene_moment moment = {};
        std::array<bool, KEYS.size()> blocked = {};

        [[nodiscard]] bool same_project(const editor_context &context) const {
            return context.project() == nullptr ? project.empty() : context.project()->root_directory() == project;
        }

        void load(editor_context &context) {
            project = context.project() == nullptr ? std::filesystem::path() : context.project()->root_directory();
            ++projectVersion;
            changed = false;
            speed = editor_camera::DEFAULT_SPEED;
            chipSeconds = 0.0f;
            if (project.empty()) {
                return;
            }
            const auto text = context.filesystem().read_text_file(FILE_NAME);
            if (text.has_value()) {
                const auto parsed = core::json::document::parse(text.value());
                if (parsed.has_value()) {
                    const f32 loaded = parsed.value().root()["speed"].as_f32();
                    if (loaded >= editor_camera::MIN_SPEED && loaded <= editor_camera::MAX_SPEED) {
                        speed = loaded;
                        return;
                    }
                }
            }
            CONJURE_LOG_INFO(LOG_EDITOR, "No usable Scene speed in {}, starting at 5 m/s", FILE_NAME);
        }

        void save(editor_context &context) {
            if (!std::exchange(changed, false) || project.empty() || !same_project(context)) {
                return;
            }
            const auto text = core::json::object({{"speed", speed}}).to_string();
            const auto result = context.filesystem().write_file_atomic(FILE_NAME, std::as_bytes(std::span(text)));
            if (!result.has_value()) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR, "{}",
                  support::failure_text("Couldn't save the Scene speed.", result.get_error().message())
                );
            }
        }

        void capture(editor_context &context) {
            if (moved) {
                return;
            }
            moved = true;
            auto &engine = context.engine_context();
            if (engine.window == nullptr || engine.window->current_cursor_mode() != platform::cursor_mode::NORMAL) {
                return;
            }
            lockPosition = kit::mouse_position().value_or(press);
            const auto result = engine.window->set_cursor_mode(platform::cursor_mode::DISABLED);
            if (!result.has_value()) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR, "{}",
                  support::failure_text("Couldn't lock the Scene pointer.", result.get_error().message())
                );
                return;
            }
            captured = true;
            if (engine.input != nullptr) {
                engine.input->skip_next_mouse_delta();
            }
        }

        void release(editor_context &context) {
            auto &engine = context.engine_context();
            if (!std::exchange(captured, false) || engine.window == nullptr ||
              engine.window->current_cursor_mode() != platform::cursor_mode::DISABLED) {
                return;
            }
            const auto result = engine.window->set_cursor_mode(platform::cursor_mode::NORMAL);
            if (!result.has_value()) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR, "{}",
                  support::failure_text("Couldn't release the Scene pointer.", result.get_error().message())
                );
                return;
            }
            if (engine.window->is_focused() && !kit::application_focus_lost()) {
                // Wayland shows the pointer where the lock began and does not support warping.
                const bool canWarp = engine.window->native_handle().kind != platform::native_handle_kind::WAYLAND;
                if (canWarp) {
                    engine.window->set_cursor_position(press);
                }
                kit::restore_pointer(canWarp ? press : lockPosition);
            }
            if (engine.input != nullptr) {
                engine.input->skip_next_mouse_delta();
            }
        }
    };

    /// <summary>
    /// A press with the Select tool: where it began and is, in the view's coordinates, and once it has moved the box it
    /// draws, with the entities it can take and the selection it would make as of the last frame.
    /// </summary>
    struct box_drag {
        box_area area = {};
        u64 sceneGeneration = 0;
        bool drawn = false;
        bool icons = false;
        scene_icon_scale iconScale = {};
        bool precise = false;
        bool refreshAfterUpdate = false;
        u32 height = 0;
        box_frame_cache frames = {};
        std::vector<box_candidate> candidates = {};
        // What they were gathered at: the editor's revision, and play_controller's state changes and simulation frame.
        std::array<u64, 3> gatheredAt = {};
        // What 'selection' was found with.
        box_view view = {};
        box_area found = {};
        box_mode mode = box_mode::REPLACE;
        box_selection style = box_selection::ENCOMPASS;
        std::vector<core::uuid> before = {};        // the selection there is
        core::uuid active = {};                     // and its active entity
        std::vector<core::uuid> selection = {};
        std::vector<core::uuid> sortedPreview = {};

        [[nodiscard]] bool past_threshold(
          const math::vec2 &mouse,
          const math::vec2 &origin,
          const math::vec2 &size
        ) const noexcept {
            return glm::length(mouse - origin - area.from * size) >= kit::mouse_drag_threshold();
        }
    };

    // The preview belongs to this panel. Nothing enters the world's fixed-step simulation or Undo.
    class viewport_particles {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        private:
            using picture = std::vector<renderer::particle>;
            std::array<std::shared_ptr<picture>, 3> mPictures = {};
            std::unique_ptr<renderer::particle_simulation> mSpray = {};
            scene_moment mMoment = {};
            ecs::entity mOwner = {};
            f64 mCarry = 0.0;
            f64 mIdle = 0.0;

        public:
            void prepare(editor_context &context, renderer::render_view &view) {
                const auto *time = context.engine_context().time;
                const auto *instance = context.renderer();
                if (time == nullptr || instance == nullptr || !context.play().is_editing() ||
                    !context.has_scene() || context.selection().empty() || !(time->fixedDeltaTime > 0.0f)) {
                    mOwner = {};
                    return;
                }
                const scene::scene &scene = context.scene();
                const ecs::world &world = scene.world();
                const auto selected = scene.find_guid(context.selection().primary());
                const core::string_id name(renderer::PARTICLE_EMITTER_COMPONENT_TYPE_NAME);
                const auto type = world.registry().find(name);
                if (!type.is_valid() || !scene.is_active(selected) || !world.is_component_enabled(selected, type)) {
                    mOwner = {};
                    return;
                }
                using emitter = renderer::particle_emitter_component;
                const auto *settings = static_cast<const emitter *>(world.get_raw(selected, type));
                if (settings == nullptr) {
                    mOwner = {};
                    return;
                }

                const f64 step = static_cast<f64>(time->fixedDeltaTime);
                if (selected != mOwner || context.moment() != mMoment) {
                    mOwner = selected;
                    mMoment = context.moment();
                    mCarry = step;
                    mIdle = 0.0;
                    mSpray = std::make_unique<renderer::particle_simulation>();
                } else {
                    // Limit catch-up after a long import or a background window.
                    mCarry = std::min(mCarry + static_cast<f64>(time->unscaledDeltaTime), 8.0 * step);
                }
                const auto origin = scene::compute_world_transform(scene, selected);
                const auto *named = world.get<scene::name>(selected);
                const bool oneShot = settings->burstCount > 0 && settings->burstInterval == 0.0f &&
                  settings->rate == 0.0f;
                while (mCarry >= step) {
                    mCarry -= step;
                    mSpray->advance(*settings, time->fixedDeltaTime);
                    mSpray->emit(
                      origin, renderer::MAX_WORLD_PARTICLES, 0, selected.index, {},
                      named != nullptr ? named->value : core::string_id{}, oneShot
                    );
                    mIdle = oneShot && mSpray->count() == 0 ? mIdle + step : 0.0;
                    if (mIdle >= 1.0) {
                        mSpray->rewind();
                        mIdle = 0.0;
                    }
                }

                // Submitted views keep an immutable snapshot. Reuse a buffer only after all readers let go.
                auto slot = std::ranges::find_if(mPictures, [](const auto &p) { return p.use_count() == 1; });
                if (slot == mPictures.end()) {
                    slot = std::ranges::find_if(mPictures, [](const auto &p) { return !p; });
                    if (slot == mPictures.end()) {
                        slot = mPictures.begin();
                    }
                    *slot = std::make_shared<picture>();
                }
                picture &output = **slot;
                output.clear();
                const auto &id = settings->texture.id();
                const u64 hash = id.hash();
                const u32 key = static_cast<u32>(hash ^ (hash >> 32)) & 0x7FFF'FFFFu;
                view.particlePreviewBounds = mSpray->append(output, instance->find_texture(id), key, settings);
                view.particlePreview = *slot;
            }
#endif
    };

    /// <summary>
    /// Resolve the editor's selection into one immutable request for this Scene picture. The other pictures,
    /// including a screenshot through the same editor camera, never see it.
    /// </summary>
    class viewport_outlines {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        private:
            std::vector<ecs::entity> mRoots = {};
            core::bit_vector mMarked = {};
            std::vector<renderer::outline_member> mMembers = {};
            std::vector<renderer::post_process_shape> mVolumes = {};
            assets::asset_id mLastMesh = {};
            bool mLastMeshFound = false;
            std::shared_ptr<const renderer::selection_outline> mRequest = {};
            theme_colour mDropTone = {};
            f32 mWidth = 0.0f;

        public:
            void set_style(const kit::token_set &tokens) noexcept {
                // Keep the pixel scale of the rectangle the last draw measured for this picture.
                mWidth = 2.0f * tokens.scale * kit::framebuffer_scale().x;
                mDropTone = tokens.colour(kit::colour_token::DROP_LINE);
            }

            void prepare(
              editor_context &context, renderer::render_view &view, bool preview,
              std::span<const volume_target> volumes, const core::uuid &dropHit
            ) {
                mMarked.clear();
                renderer::renderer *instance = context.renderer();
                const bool single = !dropHit.is_null() && !context.selection().contains(dropHit);
                const auto roots = single ? std::span<const core::uuid>(&dropHit, 1) : context.selection().guids();
                if (preview || mWidth == 0.0f || roots.empty() || !context.has_scene() ||
                    instance == nullptr || instance->imgui() == nullptr) {
                    mRequest.reset();
                    return;
                }
                // Resolve live handles every time. A script can replace a child or disable an ancestor while
                // the same guid stays selected, and the renderer can gain or lose a mesh as an asset changes.
                const scene::scene &scene = context.scene();
                mRoots.clear();
                for (const core::uuid &guid : roots) {
                    const ecs::entity entity = scene.find_guid(guid);
                    if (scene.is_active(entity)) {
                        mark(entity);
                        mRoots.push_back(entity);
                    }
                }
                // Selecting both an ancestor and a child keeps the ancestor's silhouette whole. Prune before
                // walking the subtrees, so each entity is visited once even with the whole hierarchy selected.
                std::erase_if(mRoots, [&](ecs::entity entity) {
                    return has_selected_parent(scene.world(), entity);
                });
                // Reuse the marks to tell the overlay which entities have a silhouette instead of a box.
                mMarked.clear();
                mMembers.clear();
                // Like extraction, pay the renderer's lookup lock once per run of the same mesh. Uploads
                // and releases can change the answer between pictures without changing the selection.
                mLastMesh = {};
                mLastMeshFound = false;
                const pick_components ids = overlay_pick_components(scene);
                u32 group = 1;
                for (const ecs::entity root : mRoots) {
                    if (append_subtree(scene, ids, *instance, root, group, 0)) {
                        ++group;
                    }
                }
                mVolumes.clear();
                for (const auto &volume : volumes) {
                    const bool target = single ? volume.guid == dropHit : context.selection().contains(volume.guid);
                    if (target && (volume.sphere ? volume.shape.radius > 0.0f :
                      glm::all(glm::greaterThan(volume.shape.halfSize, math::vec3(0.0f))))) {
                        mVolumes.push_back(volume.shape);
                    }
                }
                if (mMembers.empty() && mVolumes.empty()) {
                    mRequest.reset();
                    return;
                }
                if (!std::ranges::is_sorted(mMembers, {}, &renderer::outline_member::entityId)) {
                    std::ranges::sort(mMembers, {}, &renderer::outline_member::entityId);
                }
                // The kit applies the shown theme, including a live preview, after update(). Use the same
                // accent it will give the boxes on this frame, even on the first picture after a switch.
                const theme_colour &tone = dropHit.is_null() ? support::theme_roles(context).accent : mDropTone;
                const core::rgba8 colour{tone.r, tone.g, tone.b, 255};
                // The members trigger a pipeline retry. Even if it succeeds, the boxes have already been
                // drawn by then. Leave the stroke off until the next picture can omit the boxes.
                const bool retry = instance->selection_unavailable();
                const f32 width = retry ? 0.0f : mWidth;
                if (retry) {
                    mMarked.clear();
                }
                // Reuse an unchanged request without ever editing a view the renderer may still hold.
                const bool flat = context.current_view_mode() == editor_context::view_mode::TWO_D;
                if (mRequest == nullptr || mRequest->width != width || mRequest->colour != colour ||
                    mRequest->members != mMembers || mRequest->volumes != mVolumes ||
                    mRequest->tintFromInside != flat) {
                    mRequest = std::make_shared<const renderer::selection_outline>(
                      renderer::selection_outline{
                        .members = mMembers, .colour = colour, .width = width, .volumes = mVolumes,
                        .tintFromInside = flat
                      }
                    );
                }
                view.outline = mRequest;
            }

            [[nodiscard]] bool marked(ecs::entity entity) const noexcept {
                return !entity.is_null() && entity.index < mMarked.size() && mMarked.test(entity.index);
            }

        private:
            void mark(ecs::entity entity) {
                if (entity.index >= mMarked.size()) {
                    mMarked.resize(static_cast<usize>(entity.index) + 1);
                }
                mMarked.set(entity.index);
            }

            [[nodiscard]] bool has_selected_parent(const ecs::world &world, ecs::entity entity) const {
                // The scene repairs raw parent edits after update(). Bound even a chain awaiting repair.
                for (u32 depth = 0; depth < scene::MAX_HIERARCHY_DEPTH; ++depth) {
                    const auto *parent = world.get<scene::parent>(entity);
                    if (parent == nullptr) {
                        return false;
                    }
                    entity = parent->value;
                    if (marked(entity)) {
                        return true;
                    }
                }
                return false;
            }

            [[nodiscard]] bool drawable(
              const ecs::world &world,
              const pick_components &ids,
              const renderer::renderer &instance,
              ecs::entity entity
            ) {
                if (!world.has<scene::render_world_transform>(entity)) {
                    return false;
                }
                // Extraction draws a missing sprite texture with the fallback, but skips a missing mesh.
                const void *spriteData = ids.sprite.is_valid() ? world.get_raw(entity, ids.sprite) : nullptr;
                const auto *sprite = static_cast<const renderer::sprite_component *>(spriteData);
                // The batcher rounds alpha to eight bits. Below half a step every mask sample is discarded.
                if (sprite != nullptr && sprite->colour.w >= 0.5f / 255.0f) {
                    return true;
                }
                const void *raw = ids.mesh.is_valid() ? world.get_raw(entity, ids.mesh) : nullptr;
                const auto *mesh = static_cast<const renderer::mesh_renderer_component *>(raw);
                if (mesh == nullptr || mesh->layerMask == 0) {
                    return false;
                }
                const assets::asset_id &asset = mesh->mesh.id();
                if (asset != mLastMesh) {
                    mLastMesh = asset;
                    mLastMeshFound = instance.find_mesh(asset).is_valid();
                }
                return mLastMeshFound;
            }

            [[nodiscard]] bool append_subtree(
              const scene::scene &scene,
              const pick_components &ids,
              const renderer::renderer &instance,
              ecs::entity entity,
              u32 group,
              u32 depth
            ) {
                if (depth >= scene::MAX_HIERARCHY_DEPTH || marked(entity) || !scene.is_active(entity)) {
                    return false;
                }
                // A raw parent edit can still disagree with the cached children. A slot may enter the
                // request only once, even if two selected roots currently lead to it.
                mark(entity);
                const usize before = mMembers.size();
                if (drawable(scene.world(), ids, instance, entity)) {
                    mMembers.push_back({entity.index, group, entity.generation});
                }
                if (const auto *children = scene.world().get<scene::children>(entity); children != nullptr) {
                    for (const ecs::entity child : children->entities) {
                        (void) append_subtree(scene, ids, instance, child, group, depth + 1);
                    }
                }
                if (mMembers.size() == before) {
                    mMarked.reset(entity.index);
                    return false;
                }
                return true;
            }
#endif
    };

    namespace {
        // Only the Scene panel follows the foreground document. Commands still address the parked level.
        [[nodiscard]] editor_camera &panel_camera(editor_context &context) {
            auto *preview = context.viewed_prefab();
            return preview ? preview->camera : context.camera();
        }

        [[nodiscard]] editor_context::view_mode panel_mode(editor_context &context) {
            const auto *preview = context.viewed_prefab();
            return preview ? preview->mode : context.current_view_mode();
        }

        [[nodiscard]] editor_context::debug_draw_flags &panel_flags(editor_context &context) {
            auto *preview = context.viewed_prefab();
            return preview ? preview->flags : context.debug_draw();
        }

        [[nodiscard]] editor_context::shading_mode panel_shading(editor_context &context) {
            const auto *preview = context.viewed_prefab();
            return preview ? preview->shading : context.current_shading_mode();
        }

        [[nodiscard]] editor_user_settings &panel_settings(editor_context &context) {
            auto *preview = context.viewed_prefab();
            return preview ? preview->options : context.user_settings();
        }

        constexpr f32 ORBIT_RADIANS_PER_PIXEL = 0.005f;
        constexpr f32 ZOOM_PER_WHEEL_TICK = 0.9f;

        // Fly Speed's icon and its field.
        constexpr std::string_view FLY_SPEED_TOOLTIP =
          "Sets the flying speed of the viewport camera. To fly, hold the right mouse button and move with WASD. You "
          "can set this value by scrolling the mouse wheel during flight.";

        // The selection box: its fill is the accent at this opacity under an outline in the accent.
        constexpr f32 BOX_FILL_OPACITY = 0.15f;

        /// <summary>
        /// What a box does with the selection by the modifiers held: Ctrl switches, Shift adds.
        /// </summary>
        [[nodiscard]] box_mode held_box_mode() noexcept {
            const platform::key_modifier_flags held = kit::modifiers_held();
            if (has_flag(held, platform::key_modifier_flags::CONTROL)) {
                return box_mode::TOGGLE;
            }
            return has_flag(held, platform::key_modifier_flags::SHIFT) ? box_mode::ADD : box_mode::REPLACE;
        }

        // The game camera's frame is drawn at the shape of the game's window: the project's window settings, or 16:9
        // without a project (the shape the editor assumes for a view it has no panel for).
        constexpr f32 DEFAULT_GAME_ASPECT = 16.0f / 9.0f;

        // The camera frame's label names the camera the Game view shows by its entity's name, else its short guid,
        // else (an entity without a guid, which only code can make) this.
        constexpr std::string_view UNNAMED_CAMERA = "Camera";

        static_assert(
          viewport_panel::CAMERA_LABEL_CAPACITY == OVERLAY_TEXT_CAPACITY,
          "the camera frame's label is kept whole as format_camera_label writes it"
        );

        /// <summary>
        /// A passive widget that records an overlay or a mark the panel paints itself: never hovered or focused, so the
        /// picture and the gizmo under it keep the pointer.
        /// </summary>
        [[nodiscard]] kit::widget_options passive_options(kit::widget_kind kind) noexcept {
            kit::widget_options options = {};
            options.kind = kind;
            options.interactive = false;
            options.hoverable = false;
            options.focusable = false;
            return options;
        }

        [[nodiscard]] kit::colour_token axis_token(gizmo_axis axis) noexcept {
            switch (axis) {
                case gizmo_axis::X:
                    return kit::colour_token::AXIS_X;
                case gizmo_axis::Y:
                    return kit::colour_token::AXIS_Y;
                case gizmo_axis::Z:
                    return kit::colour_token::AXIS_Z;
            }
            return kit::colour_token::AXIS_X;
        }

        [[nodiscard]] std::string_view axis_key(gizmo_axis axis) noexcept {
            switch (axis) {
                case gizmo_axis::X:
                    return "axis.x";
                case gizmo_axis::Y:
                    return "axis.y";
                case gizmo_axis::Z:
                    return "axis.z";
            }
            return "axis.x";
        }

        [[nodiscard]] std::string_view axis_name(gizmo_axis axis) noexcept {
            switch (axis) {
                case gizmo_axis::X:
                    return "Look along the X axis";
                case gizmo_axis::Y:
                    return "Look along the Y axis";
                case gizmo_axis::Z:
                    return "Look along the Z axis";
            }
            return "Look along the X axis";
        }

        /// <summary>
        /// The square a ball of the view-axes disc fills.
        /// </summary>
        [[nodiscard]] kit::rect ball_area(const view_axis &axis, const view_axes_layout &layout) noexcept {
            return kit::rect::at(axis.tip - math::vec2(layout.ball * 0.5f), math::vec2(layout.ball));
        }

        struct placement {
            math::vec3 point = math::vec3(0.0f);
            bool supported = false;
        };

        /// <summary>
        /// Pick before inserting the new object. A ray starts on the near plane. In perspective the far limit is a
        /// distance from the camera, and an object that reaches across it is drawn whole (view_range.h): it says which
        /// objects the ray can land on, not how far along them. An orthographic ray ends at the flat far plane. Empty
        /// sky lands at the orbit target's depth.
        /// </summary>
        [[nodiscard]] placement drop_position(editor_context &context, const math::vec2 &uv, bool twoD) {
            const auto &camera = context.camera();
            const math::ray ray = camera.screen_ray(uv, context.viewport_aspect());
            const math::vec3 forward = camera.forward();
            const auto orbit = ray_plane_point(ray, camera.target(), forward).value_or(camera.target());
            if (twoD || !context.has_scene()) {
                return {orbit, false};
            }
            pick_context options = {};
            options.scene = &context.scene();
            options.jobs = context.engine_context().jobs;
            const view_range range = view_range_of(camera);
            options.maxDistance = camera.is_orthographic() ? camera.far_plane() - camera.near_plane() :
                                                             std::numeric_limits<f32>::infinity();
            auto candidates = gather_pick_candidates(*options.scene);
            // Selection also hits the framing boxes of lights, cameras and meshes with no CPU triangles.
            // Only a real surface ahead of the near plane, of an object the picture shows, is a place to put another. A
            // ray inside a building starts at distance zero in its box but can still hit the floor triangles.
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            const ecs::world &world = options.scene->world();
            const auto ids = pick_component_ids(*options.scene);
            std::erase_if(candidates, [&](const pick_candidate &candidate) {
                const std::optional<pick_box> box = find_pick_box(*options.scene, ids, candidate.entity);
                if (!box.has_value() || !range.reaches(sphere_of(*box))) {
                    return true;
                }
                if (ids.mesh.is_valid() && world.has_raw(candidate.entity, ids.mesh)) {
                    const auto *raw = world.get_raw(candidate.entity, ids.mesh);
                    const auto *component = static_cast<const renderer::mesh_renderer_component *>(raw);
                    const auto *mesh = component != nullptr ? component->mesh.get() : nullptr;
                    if (mesh == nullptr) {
                        return true;
                    }
                    const auto geometry = mesh->cpu_geometry();
                    return geometry.positions.empty() || geometry.indices.empty();
                }
                return !ids.sprite.is_valid() || !world.is_component_enabled(candidate.entity, ids.sprite) ||
                  screen_sprite(world, ids, candidate.entity);
            });
#else
            candidates.clear();
#endif
            const auto surface = pick(ray, candidates, pick_mode::MESH, options);
            if (surface.hit && surface.distance > 0.0f) {
                return {surface.point, true};
            }
            const auto ground = ray_plane_point(ray, math::vec3(0.0f), math::vec3(0.0f, 1.0f, 0.0f));
            if (!ground.has_value()) {
                return {orbit, false};
            }
            const bool shown = camera.is_orthographic() ?
              glm::dot(*ground - camera.position(), forward) <= camera.far_plane() :
              range.reaches(*ground);
            return shown ? placement{*ground, true} : placement{orbit, false};
        }

        [[nodiscard]] f32 placement_coordinate(f32 value, bool snapped) noexcept {
            // Keep the grid's exact step. At 2^10 m even adjacent floats are more than 0.0001 m apart.
            if (!snapped && std::abs(value) < 1024.0f) {
                constexpr f64 STEPS_PER_METRE = 10000.0;
                value = static_cast<f32>(std::round(static_cast<f64>(value) * STEPS_PER_METRE) / STEPS_PER_METRE);
            }
            return value == 0.0f ? 0.0f : value;
        }

        [[nodiscard]] placement placement_position(
          editor_context &context,
          const math::vec2 &uv,
          bool twoD,
          const gizmo_controller &gizmo
        ) {
            auto result = drop_position(context, uv, twoD);
            auto &position = result.point;
            const f32 step = gizmo.snap_translate();
            const bool snap = gizmo.snap_enabled() && step > 0.0f && std::isfinite(step);
            if (snap) {
                // Snap in the grid plane to preserve the surface height in 3D and the prefab depth in 2D.
                f32 &secondAxis = twoD ? position.y : position.z;
                position.x = std::round(position.x / step) * step;
                secondAxis = std::round(secondAxis / step) * step;
            }
            position.x = placement_coordinate(position.x, snap);
            position.y = placement_coordinate(position.y, snap && twoD);
            position.z = placement_coordinate(position.z, snap && !twoD);
            return result;
        }

        /// <summary>
        /// The CPU's share of the last frames (their frame time less the pacer's sleep, as the engine's debug overlay
        /// counts it), averaged over up to 'frames'; nullopt before the first frame was measured.
        /// </summary>
        [[nodiscard]] std::optional<f32> cpu_milliseconds(const engine::frame_stats &stats, usize frames) noexcept {
            const usize count = std::min(frames, stats.sample_count());
            if (count == 0) {
                return std::nullopt;
            }
            f64 total = 0.0;
            for (usize age = 0; age < count; ++age) {
                const engine::frame_sample &sample = stats.sample_at(age);
                total += static_cast<f64>(std::max(sample.frameMilliseconds - sample.pacerSleepMilliseconds, 0.0f));
            }
            return static_cast<f32>(total / static_cast<f64>(count));
        }

        /// <summary>
        /// The shape of the game's picture, which the game camera's frame takes: the project's aspect ratio, or the
        /// shape of its window where the picture fills it.
        /// </summary>
        [[nodiscard]] f32 game_aspect(editor_context &context) noexcept {
            if (const engine::aspect_ratio ratio = game_aspect_ratio(context); !ratio.fills()) {
                return ratio.value();
            }
            const engine::project *project = context.project();
            if (project == nullptr) {
                return DEFAULT_GAME_ASPECT;
            }
            const engine::window_settings &window = project->description().window;
            if (window.width == 0 || window.height == 0) {
                return DEFAULT_GAME_ASPECT;
            }
            return static_cast<f32>(window.width) / static_cast<f32>(window.height);
        }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        /// <summary>
        /// True when an orthographic camera makes a box renderer::clip_from_view projects without asserting (its
        /// renderer::camera rules): finite planes with near above zero and far beyond near, a finite height above
        /// zero, and a window shape above zero. The renderer clamps any other camera with a WARN.
        /// </summary>
        [[nodiscard]] bool usable_orthographic(const renderer::camera &camera, f32 aspect) noexcept {
            const bool finite = std::isfinite(camera.nearPlane) && std::isfinite(camera.farPlane) &&
              std::isfinite(camera.orthographicHeight) && std::isfinite(aspect);
            return finite && aspect > 0.0f && camera.nearPlane > 0.0f && camera.farPlane > camera.nearPlane &&
              camera.orthographicHeight > 0.0f;
        }
#endif

        /// <summary>
        /// The renderer's numbers for the view it drew into the picture's target in its last frame
        /// (picture_frame_stats_of): none without a renderer (headless) or a target.
        /// </summary>
        [[nodiscard]] picture_frame_stats picture_numbers(editor_context &context, u64 target) noexcept {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            const renderer::renderer *instance = context.renderer();
            if (instance == nullptr) {
                return {};
            }
            return picture_frame_stats_of(instance->stats(), target);
#else
            (void) context;
            (void) target;
            return {};
#endif
        }

        /// <summary>
        /// The editor camera's clip-from-world matrix at the picture's shape, as the picture is drawn: without a far
        /// plane in perspective, where the view's range says what is too far away (view_range.h).
        /// </summary>
        [[nodiscard]] math::mat4 editor_clip_from_world(const editor_camera &camera, const math::vec2 &size) noexcept {
            return picture_clip_from_world(camera, size.x / std::max(size.y, 1.0f));
        }

        /*-------------------------------------------------------------------*/
        // The editor's overlays (3.16.12: Grid, Bounds and Physics)

        // Two ends of a line closer than this across (pixels) lie on one row or column, which is drawn crisp.
        constexpr f32 AXIS_SNAP = 0.01f;

        // A projected line shorter than this (pixels) is an edge seen end on (a flat box's depth): nothing to draw.
        constexpr f32 MIN_LINE_LENGTH = 0.01f;

        // A line whose start lies this near the last line's end on screen (pixels) runs on from it: a trigger's dashes
        // go on across the join. A circle's segments meet within a millionth of a pixel; unrelated lines meet exactly
        // only at a shared corner, where running on is as right.
        constexpr f32 JOIN_TOLERANCE = 0.05f;

        /// <summary>
        /// The theme the kit shows (a theme being previewed in the Theme editor too), else the editor's active one: the
        /// grid's colours are its chrome's, which no colour token carries.
        /// </summary>
        [[nodiscard]] const theme &shown_theme(editor_context &context) noexcept {
            const kit::kit_context *kit = kit::current();
            if (kit != nullptr && kit->applied_theme().has_value()) {
                return *kit->applied_theme();
            }
            return context.themes().active();
        }

        /// <summary>
        /// A colour with its alpha scaled by an opacity from 0 to 1.
        /// </summary>
        [[nodiscard]] theme_colour with_opacity(const theme_colour &colour, f32 opacity) noexcept {
            theme_colour faded = colour;
            const f32 alpha = static_cast<f32>(colour.a) * std::clamp(opacity, 0.0f, 1.0f);
            faded.a = static_cast<u8>(std::lround(alpha));
            return faded;
        }

        /// <summary>
        /// One piece of a grid line: crisp on whole pixels where it runs along a row or a column in one colour (the 2D
        /// grid), as painter::line draws such a line, else shaded from one end's colour to the other's.
        /// </summary>
        void paint_grid_piece(
          const kit::painter &paint,
          math::vec2 from,
          math::vec2 to,
          const theme_colour &fromColour,
          const theme_colour &toColour,
          f32 width
        ) {
            const bool flat = fromColour == toColour;
            if (flat && std::abs(from.x - to.x) < AXIS_SNAP) {
                const f32 left = std::round(from.x - width * 0.5f);
                paint.fill_colour(
                  kit::rect{math::vec2(left, std::min(from.y, to.y)), math::vec2(left + width, std::max(from.y, to.y))},
                  fromColour
                );
                return;
            }
            if (flat && std::abs(from.y - to.y) < AXIS_SNAP) {
                const f32 top = std::round(from.y - width * 0.5f);
                paint.fill_colour(
                  kit::rect{math::vec2(std::min(from.x, to.x), top), math::vec2(std::max(from.x, to.x), top + width)},
                  fromColour
                );
                return;
            }
            (void) kit::paint_shaded_line(paint, from, to, fromColour, toColour, width);
        }

        /// <summary>
        /// One level of the grid: its lines of constant u, then of constant v, each from end to end of the level's
        /// stretch, cut to the view's range and to the picture once, in 'colour' at the level's opacity. Where the
        /// level fades with the distance (3D), the part a line shows is drawn in GRID_SEGMENTS pieces, each shaded
        /// from its ends' opacity, a clear piece left out. A minor level leaves out the lines a major one draws.
        /// Returns the lines that showed.
        /// </summary>
        [[nodiscard]] u32 paint_grid_level(
          const kit::painter &paint,
          const grid_layout &layout,
          const grid_level &level,
          bool minor,
          const theme_colour &colour,
          const math::mat4 &clipFromWorld,
          const view_range &range,
          const kit::rect &picture
        ) {
            const f32 width = paint.tokens().px(kit::metric::LINE_WIDTH);
            const bool fades = level.fadeEnd > 0.0f;
            u32 shown = 0;
            for (usize axis = 0; axis < 2; ++axis) {
                for (i64 index = level.first[axis]; index <= level.last[axis]; ++index) {
                    if (minor && index % GRID_MAJOR_EVERY == 0) {
                        continue;
                    }
                    const f32 at = static_cast<f32>(index) * level.step;
                    const std::optional<world_segment> line = range.part_in_range(
                      axis == 0 ? grid_point(layout.plane, at, level.low.y) :
                        grid_point(layout.plane, level.low.x, at),
                      axis == 0 ? grid_point(layout.plane, at, level.high.y) :
                        grid_point(layout.plane, level.high.x, at)
                    );
                    if (!line.has_value()) {
                        continue;
                    }
                    const auto &[start, end] = *line;
                    const std::optional<picture_segment> visible = clip_segment(clipFromWorld, start, end, picture);
                    if (!visible.has_value()) {
                        continue;
                    }
                    if (!fades) {
                        const theme_colour flat = with_opacity(colour, level.opacity);
                        if (flat.a > 0) {
                            paint_grid_piece(paint, visible->from, visible->to, flat, flat, width);
                            ++shown;
                        }
                        continue;
                    }
                    // The pieces of the part shown: their ends inside the view, so each projects whole.
                    bool drawn = false;
                    math::vec2 fromScreen = visible->from;
                    f32 fromOpacity = grid_opacity(level, layout.eye, glm::mix(start, end, visible->fromAt));
                    for (u32 piece = 1; piece <= GRID_SEGMENTS; ++piece) {
                        const f32 share = static_cast<f32>(piece) / static_cast<f32>(GRID_SEGMENTS);
                        const math::vec3 point = glm::mix(start, end, glm::mix(visible->fromAt, visible->toAt, share));
                        const std::optional<math::vec2> projected = piece == GRID_SEGMENTS ?
                          std::optional<math::vec2>(visible->to) :
                          project_to_picture(clipFromWorld, point, picture);
                        if (!projected.has_value()) {
                            break;
                        }
                        const f32 toOpacity = grid_opacity(level, layout.eye, point);
                        if (fromOpacity > 0.0f || toOpacity > 0.0f) {
                            const theme_colour fromColour = with_opacity(colour, fromOpacity);
                            const theme_colour toColour = with_opacity(colour, toOpacity);
                            paint_grid_piece(paint, fromScreen, *projected, fromColour, toColour, width);
                            drawn = true;
                        }
                        fromScreen = *projected;
                        fromOpacity = toOpacity;
                    }
                    shown += drawn ? 1 : 0;
                }
            }
            return shown;
        }

        /// <summary>
        /// The colour a mark of the Bounds and Physics overlays is drawn in: an entity's bounds muted, a selected
        /// entity's in the accent (as its outline), a collider's in script (no theme role names physics: script's
        /// violet reads on the backdrop and on sprites and is no other mark's colour in the Scene view).
        /// </summary>
        [[nodiscard]] kit::colour_token mark_colour(overlay_mark mark) noexcept {
            switch (mark) {
                case overlay_mark::BOUNDS:
                case overlay_mark::OBJECT:
                case overlay_mark::OBJECT_INNER:
                    return kit::colour_token::MUTED;
                case overlay_mark::SELECTED_BOUNDS:
                    return kit::colour_token::ACCENT;
                case overlay_mark::MISSING_JOINT:
                    return kit::colour_token::WARNING;
                case overlay_mark::JOINT:
                case overlay_mark::COLLIDER:
                case overlay_mark::TRIGGER:
                    return kit::colour_token::SCRIPT;
            }
            return kit::colour_token::MUTED;
        }

        /// <summary>
        /// Paints the overlays' world-space lines over the picture: each cut to what the camera shows, crisp along a
        /// row or a column, a trigger's dashed, its dashes running on along the lines of an outline that join (a small
        /// circle's segments are shorter than a dash). At most MAX_OVERLAY_LINES are handed to it a walk, those the
        /// view cuts away included, after which it refuses the rest; a shape whose box the view cannot show, or that is
        /// out of its range, is never handed over (sees).
        /// </summary>
        class overlay_painter final : public overlay_line_sink {
            private:
                kit::painter mPaint;                // no default: the painter that draws nothing is the kit's own
                math::mat4 mClipFromWorld = math::mat4(1.0f);
                view_range mRange = {};
                kit::rect mPicture = {};
                f32 mWidth = 1.0f;
                f32 mDash = 3.0f;
                f32 mScale = 1.0f;
                u32 mLines = 0;
                std::optional<theme_colour> mInk = {};      // in place of the marks' own colours
                // Where the last dashed line ended on screen and how far into the dash pattern: the next one that
                // starts there runs on.
                math::vec2 mDashEnd = math::vec2(0.0f);
                f32 mDashPhase = 0.0f;
                bool mDashRuns = false;

            public:
                overlay_painter(
                  const kit::painter &paint,
                  const math::mat4 &clipFromWorld,
                  const view_range &range,
                  const kit::rect &picture
                ) :
                    mPaint(paint),
                    mClipFromWorld(clipFromWorld),
                    mRange(range),
                    mPicture(picture),
                    mWidth(paint.tokens().px(kit::metric::LINE_WIDTH)),
                    mDash(paint.tokens().px(kit::metric::DASH)),
                    mScale(paint.tokens().scale) {}

                ~overlay_painter() override = default;

            public:
                [[nodiscard]] bool line(const math::vec3 &from, const math::vec3 &to, overlay_mark mark) override {
                    // Every line handed over counts, the ones the view cuts away too: the walk's cost is bounded by
                    // the lines it makes, not only by those that show.
                    if (mLines >= MAX_OVERLAY_LINES) {
                        return false;
                    }
                    ++mLines;
                    const std::optional<picture_segment> cut = clip_segment(mClipFromWorld, from, to, mPicture);
                    const bool dashed = mark == overlay_mark::TRIGGER || mark == overlay_mark::MISSING_JOINT ||
                      mark == overlay_mark::OBJECT_INNER;
                    if (!cut.has_value()) {
                        mDashRuns = false;
                        return true;
                    }
                    const math::vec2 start = cut->from;
                    math::vec2 end = cut->to;
                    if (std::abs(end.y - start.y) < AXIS_SNAP) {
                        end.y = start.y;
                    }
                    if (std::abs(end.x - start.x) < AXIS_SNAP) {
                        end.x = start.x;
                    }
                    const f32 length = glm::length(end - start);
                    const bool runsOn = dashed && mDashRuns && glm::length(start - mDashEnd) <= JOIN_TOLERANCE;
                    const f32 phase = runsOn ? mDashPhase : 0.0f;
                    mDashRuns = dashed;
                    mDashEnd = end;
                    mDashPhase = dashed ? std::fmod(phase + length, mDash * 2.0f) : 0.0f;
                    if (length < MIN_LINE_LENGTH) {
                        return true;
                    }
                    if (mInk && dashed) {
                        paint_dashes(start, end, phase, *mInk, *mInk);
                    } else if (mInk) {
                        paint_grid_piece(mPaint, start, end, *mInk, *mInk, mWidth);
                    } else if (dashed) {
                        mPaint.dashed_line(start, end, mark_colour(mark), mDash, mDash, mWidth, phase);
                    } else {
                        mPaint.line(start, end, mark_colour(mark), mWidth);
                    }
                    return true;
                }

                [[nodiscard]] bool fading_line(
                  const math::vec3 &from, const math::vec3 &to, overlay_mark mark
                ) override {
                    if (mLines >= MAX_OVERLAY_LINES) {
                        return false;
                    }
                    ++mLines;
                    const bool runsOn = mDashRuns;
                    mDashRuns = false;
                    const std::optional<picture_segment> cut = clip_segment(mClipFromWorld, from, to, mPicture);
                    if (!cut.has_value() || glm::length(cut->to - cut->from) < MIN_LINE_LENGTH) {
                        return true;
                    }
                    const theme_colour ink = mInk.value_or(mPaint.tokens().colour(mark_colour(mark)));
                    const theme_colour start = with_opacity(ink, 1.0f - cut->fromAt);
                    const theme_colour end = with_opacity(ink, 1.0f - cut->toAt);
                    if (mark == overlay_mark::OBJECT_INNER) {
                        const bool joins = runsOn && glm::length(cut->from - mDashEnd) <= JOIN_TOLERANCE;
                        paint_dashes(cut->from, cut->to, joins ? mDashPhase : 0.0f, start, end);
                    } else {
                        (void) kit::paint_shaded_line(mPaint, cut->from, cut->to, start, end, mWidth);
                    }
                    return true;
                }

                [[nodiscard]] f32 pixel_size(const math::vec3 &point) const override {
                    return overlay_pixel_size(mClipFromWorld, point, mPicture.height(), mScale);
                }

                // The colour of the lines that follow.
                void set_ink(const theme_colour &ink) noexcept {
                    mInk = ink;
                    mDashRuns = false;
                }

                [[nodiscard]] bool sees(const math::aabb &bounds) const override {
                    return box_in_view(mClipFromWorld, bounds) &&
                      mRange.reaches(bounds.center(), glm::length(bounds.extents()));
                }

            private:
                // From one strength of a colour to another.
                void paint_dashes(
                  const math::vec2 &from, const math::vec2 &to, f32 phase,
                  const theme_colour &fromInk, const theme_colour &toInk
                ) const {
                    const f32 length = glm::length(to - from);
                    const auto ink_at = [&](f32 at) {
                        const f32 alpha = glm::mix(static_cast<f32>(fromInk.a), static_cast<f32>(toInk.a), at / length);
                        theme_colour ink = fromInk;
                        ink.a = static_cast<u8>(std::round(alpha));
                        return ink;
                    };
                    const math::vec2 step = (to - from) / length;
                    const f32 period = mDash * 2.0f;
                    // The cut bounds the length by the picture's diagonal, and the dash is a few pixels.
                    for (f32 at = -phase; at < length; at += period) {
                        const f32 start = std::max(at, 0.0f);
                        const f32 end = std::min(at + mDash, length);
                        if (end > start) {
                            (void) kit::paint_shaded_line(
                              mPaint, from + step * start, from + step * end, ink_at(start), ink_at(end), mWidth
                            );
                        }
                    }
                }
        };
    }

    viewport_panel::viewport_panel() :
        editor_panel("Scene"),
        mNavigation(std::make_unique<scene_navigation>()),
        mItems(std::make_unique<scene_view_items>()),
        mPicture(std::make_unique<scene_picture>("Scene panel")),
        mSelection(std::make_unique<viewport_outlines>()),
        mHulls(std::make_unique<convex_hull_cache>()) {}

    // The picture, selection, hulls and box drag are complete only here.
    viewport_panel::~viewport_panel() = default;

    u64 viewport_panel::views_submitted() const noexcept {
        return mPicture->views_submitted();
    }

    u64 viewport_panel::shown_texture() const noexcept {
        return mPicture->shown_texture();
    }

    void viewport_panel::update(editor_context &context) {
        mSceneKeys = false;
        mNavigationKeys = mNavigation->flying;
        const bool switched = !mNavigation->same_project(context);
        const bool navigating = mNavigation->flying || mCameraDrag == camera_drag::ORBIT;
        if (switched || (navigating && (context.moment() != mNavigation->moment ||
          context.current_view_mode() == editor_context::view_mode::TWO_D))) {
            end_navigation(context);
            mRightPress.reset();
        }
        if (switched) {
            mNavigation->load(context);
        }
        mRequestReveal = false;
        mShown = mDrawnSinceUpdate;
        mDrawnSinceUpdate = false;
        if (!mShown && mGizmo.is_dragging()) {
            // Nobody sees the drag any more (the tab was switched away or the panel closed) and draw_contents,
            // which would notice the release, no longer runs: the undo transaction would stay open until the
            // panel came back.
            mGizmo.end_drag(context);
        }
        if (!mShown || !is_open()) {
            mParticles.reset();
            mBox.reset();       // nobody sees the box either, nor where it is let go
            end_navigation(context);
            mRightPress.reset();
            mMenuOpen = false;
        }
        if (!is_open()) {
            return;
        }
        context.camera().advance_axis_turn(kit::frame_seconds());
        const auto &settings = context.user_settings();
        const bool needRings = mBox != nullptr || !context.selection().empty() || kit::dragged_tile().has_value();
        mItems->collect(context, true, mBox != nullptr &&
          precise_intersect(settings.boxSelection, settings.preciseIntersect), true, needRings);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        // The Scene panel keeps coverage for the theme and grid where an editor capture shows opaque grey.
        auto view = scene_panel_view(context, {}, context.current_shading_mode());
        view.flags |= renderer::view_flags::KEEP_COVERAGE_ALPHA;
        if (context.current_view_mode() == editor_context::view_mode::TWO_D && context.debug_draw().grid) {
            view.flags |= renderer::view_flags::HIDE_SKYLIGHT_BACKGROUND;
        }
        prepare_outline(context, view);
        if (mShown) {
            if (!mParticles) {
                mParticles = std::make_unique<viewport_particles>();
            }
            mParticles->prepare(context, view);
        }
        if (!mHoldPicture) {
            mPicture->render(context.renderer(), view);
        }
#endif
    }

    void viewport_panel::decorate(editor_context &context, kit::panel_shell &shell) {
        (void) context;
        shell.set_flush(true);
        shell.set_scrollable(false);
    }

    void viewport_panel::draw_contents(editor_context &context, kit::panel_shell &shell) {
        (void) shell;
        if (kit::current() == nullptr) {
            // Nothing can be laid out without the kit: the panel counts as hidden, so update() ends a gizmo drag.
            return;
        }
        mDrawnSinceUpdate = true;
        // A stock ImGui widget here would show the canary (3.16.7): the Scene view is drawn with the kit alone.
        const kit::stock_canary_scope canary;
        const kit::token_set &tokens = kit::require_kit().tokens();

        // The options strip across the top, the picture under its line to the bottom of the window.
        const math::vec2 origin = kit::layout_cursor();
        const math::vec2 available = kit::available_size();
        kit::rect strip = {};
        draw_options_strip(context, strip);
        const f32 top = strip.max.y + tokens.px(kit::metric::LINE_WIDTH);
        const kit::rect picture{
          math::vec2(origin.x, top),
          math::vec2(origin.x + std::max(available.x, 1.0f), std::max(origin.y + available.y, top + 1.0f)),
        };
        mRectMin = picture.min;
        mRectSize = math::vec2(std::max(picture.width(), 1.0f), std::max(picture.height(), 1.0f));
        // view.pick from a protocol client builds its ray with the shape the user sees.
        context.set_viewport_aspect(mRectSize.x / std::max(mRectSize.y, 1.0f));

        // The picture update() queued, at this frame's rectangle (the next update() sizes the target to it), over the
        // theme's viewport backdrop and the grid: the picture is transparent where the scene draws nothing (its view
        // keeps the coverage as alpha, renderer::view_flags::KEEP_COVERAGE_ALPHA), and only there do the backdrop and
        // the grid show (3.15: the scene itself is never themed), so the grid lies behind the scene. Playing or paused,
        // the play border says that what this view shows is the play session; it is stroked again last of all (below),
        // so it stays closed on all four sides over everything drawn on the picture.
        mPicture->set_rectangle(mRectMin, mRectSize);
        // The command projects in framebuffer pixels. The panel measures icon limits in logical units.
        const u32 pixelHeight = mPicture->pixel_size().y;
        context.set_viewport_height(pixelHeight, tokens.scale * (static_cast<f32>(pixelHeight) / mRectSize.y));
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        mSelection->set_style(tokens);
#endif
        (void) kit::painter::window().fill(picture, kit::fill_token::VIEWPORT);
        draw_grid(context, picture);
        const u64 texture = mPicture->shown_texture();
        kit::picture_props shown = {};
        shown.texture = texture;
        shown.backdrop = kit::picture_backdrop::NONE;
        shown.playBorder = !context.play().is_editing();
        (void) kit::picture(PICTURE_KEY, shown, picture);
        if (texture != 0) {
            ++mPicturesDrawn;
        }
        draw_scene_tools(context, picture);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    void viewport_panel::prepare_outline(editor_context &context, renderer::render_view &view) {
        if (context.editing_prefab()) {
            mSelection->set_style(kit::require_kit().tokens());
            mIconScale = kit::require_kit().tokens().scale;
        }
        // The box preview replaces the selection even on the frame it crosses the drag threshold. Its
        // candidates are gathered when the panel draws, too late to take the silhouettes out of this view.
        bool preview = is_drawing_box();
        if (mBox != nullptr && !preview) {
            const std::optional<math::vec2> mouse = kit::mouse_position();
            preview = mouse.has_value() && mBox->past_threshold(*mouse, mRectMin, mRectSize);
        }
        find_drop_target(context);
        mSelection->prepare(context, view, preview, mItems->volumes(), mDropHit);
    }
#endif

    void viewport_panel::clear_picture_input(editor_context &context) {
        mDropHit = {};
        end_navigation(context);
        mBox.reset();
        mRightPress.reset();
        mMenuOpen = false;
        mSceneKeys = false;
        mSurfaceActive = false;
        mRequestRename = false;
        mRequestReveal = false;
    }

    void viewport_panel::project_marks(editor_context &context) {
        mItems->project(
          editor_clip_from_world(context.camera(), mRectSize),
          context.debug_draw().icons,
          context.current_view_mode() == editor_context::view_mode::TWO_D,
          view_range_of(context.camera()),
          icon_scale_for(context, mRectSize.y, mIconScale, context.editing_prefab())
        );
    }

    void viewport_panel::find_drop_target(editor_context &context) {
        // Resolve in time for the renderer's mask. On release draw the usual selection and pick again
        // against the actual drop rectangle in draw_scene_tools, without changing the selection.
        mDropHit = {};
        const auto tile = kit::dragged_tile();
        if (!tile || !kit::mouse_down(kit::mouse_button::LEFT) || !context.has_scene() ||
          !context.play().is_editing() || mBox || mNavigationKeys || (mLightHandles && mLightHandles->is_dragging())) {
            return;
        }
        const auto mouse = kit::mouse_position();
        if (!mouse || !kit::rect::at(mRectMin, mRectSize).contains(*mouse) ||
          !(context.editing_prefab() ? kit::window_takes_drop() : kit::tile_over_window(window_name()))) {
            return;
        }
        const auto file = core::uuid::parse(*tile);
        if (file && is_material(context, *file)) {
            const math::vec2 uv = (*mouse - mRectMin) / mRectSize;
            const core::uuid object =
              material_target_at(context, uv, mRectSize.x / std::max(mRectSize.y, 1.0f)).object;
            mDropHit = takes_material(context, object) ? object : core::uuid{};
        } else if (file && dragging_script(context, *file)) {
            project_marks(context);
            mDropHit = pick_target(context, (*mouse - mRectMin) / mRectSize, true).value_or(core::uuid{});
        }
    }

    void viewport_panel::draw_scene_tools(editor_context &context, const kit::rect &picture) {
        const auto &tokens = kit::require_kit().tokens();
        if (context.editing_prefab()) {
            mNavigationKeys = mNavigation->flying;
        }
        // Under the gizmo: the game camera's frame and the selection's outlines, a box's while one is drawn.
        const bool lightDrag = mLightHandles != nullptr && mLightHandles->is_dragging();
        const bool dragging = mBox != nullptr || mGizmo.is_dragging() || lightDrag;
        mIconScale = tokens.scale;
#if !defined(CONJURE_WITH_RENDERER) || !CONJURE_WITH_RENDERER
        find_drop_target(context);
#endif
        project_marks(context);
        const std::optional<math::vec2> click = update_box(context, picture);
        draw_scene_marks(context, picture);
        // The picture was queued with the old selection. Pick after its marks, as the other tools do, so
        // the new selection first appears with its silhouette instead of flashing a box for one frame.
        if (click.has_value()) {
            pick_at(context, *click, held_box_mode() != box_mode::REPLACE);
        }

        // The gizmo first: ImGuizmo starts a drag only on a frame in which no ImGui item is hovered, so the
        // input surface below leaves the mouse to it while the cursor is over a handle.
        // A click that dismisses the menu cannot also start a drag or a pick behind it.
        const bool menuWasOpen = mMenuOpen;
        const std::optional<math::vec2> mouse = kit::mouse_position();
        if (!dragging && !menuWasOpen && mCameraDrag == camera_drag::NONE && kit::window_hovered() &&
          mouse && picture.contains(*mouse) && kit::mouse_clicked(kit::mouse_button::LEFT) &&
          context.current_view_mode() != editor_context::view_mode::TWO_D &&
          has_flag(kit::modifiers_held(), platform::key_modifier_flags::ALT) && !mGizmo.lit_scale()) {
            begin_orbit(context, false);
            kit::focus_window();
        }
        const bool rightPress = kit::mouse_clicked(kit::mouse_button::RIGHT);
        if (rightPress && !dragging && mouse && picture.contains(*mouse) && kit::text_input_active() &&
          kit::window_takes_drop()) {
            // A text field can still own the active id when the pointer reaches the picture.
            kit::finish_text_input();
        }
        const bool gizmoUsed = draw_gizmo(context);
        // Over the gizmo, whose handles start at the very point a selected icon marks. The clicks stay the gizmo's.
        draw_selected_icons(context, picture);
        // A camera drag keeps the surface: a handle it passes over cannot take the left button meanwhile.
        const bool cameraDragging = mCameraDrag != camera_drag::NONE;
        const bool gizmoOwnsCursor = mGizmo.is_over() && !mGizmo.is_dragging() && !mSurfaceActive && !cameraDragging;
        bool hovered = false;
        bool active = false;
        if (gizmoOwnsCursor && !rightPress) {
            // ImGuizmo uses the left button only: the wheel, F and the camera drags stay the panel's over a handle.
            hovered = kit::window_hovered() && mouse.has_value() && picture.contains(*mouse);
        } else {
            // Submitted while the gizmo drags too: the press then lands on the surface, which keeps ImGui from
            // taking it for a click on empty window space (that would move a floating window). Every button holds
            // it, so a drag that started on it keeps the camera moving after the cursor leaves the panel.
            kit::picture_props surface = {};
            surface.backdrop = kit::picture_backdrop::NONE;
            surface.input = kit::picture_input::SURFACE;
            surface.takesPress = gizmoOwnsCursor;       // over a handle there was no surface until this press
            const kit::picture_reply reply = kit::picture(SURFACE_KEY, surface, picture);
            hovered = reply.hovered;
            active = reply.held;
        }
        mSurfaceActive = active;
        const bool gizmoBusy = gizmoUsed || mGizmo.is_over() || mGizmo.is_dragging();
        const bool lightUsed = draw_light_handles(
          context, picture, hovered && !gizmoBusy && !dragging && !menuWasOpen && !cameraDragging &&
            !mNavigationKeys && !kit::any_popup_open() && !kit::application_focus_lost()
        );
        if (lightDrag || lightUsed) {
            mRightPress.reset();
        } else {
            if (dragging || mGizmo.is_dragging()) {
                end_navigation(context);
            } else {
                handle_camera_input(context, hovered, active);
            }
            if (!mNavigationKeys && !mGameKeys) {
                handle_tool_shortcuts();
            }
            update_context_menu(context, hovered);
        }
        const bool clicked = !lightDrag && !lightUsed && !menuWasOpen && !cameraDragging && !mNavigationKeys &&
          hovered && kit::mouse_clicked(kit::mouse_button::LEFT);
        if (clicked && !gizmoBusy && context.has_scene() && mouse.has_value()) {
            const math::vec2 uv = (*mouse - picture.min) / mRectSize;
            if (mGizmo.operation() == gizmo_operation::SELECT) {
                // A click or the start of a box: which, the pointer says before it is let go (update_box).
                mBox = std::make_unique<box_drag>();
                mBox->area = box_area{uv, uv};
                mBox->sceneGeneration = context.scene_generation();
            } else {
                pick_at(context, uv, held_box_mode() != box_mode::REPLACE);
            }
        }
        draw_box(picture);

        draw_overlays(context, picture, hovered);
        // The workspace checks dialogs after every panel has drawn. A drag owns its release frame too.
        mSceneKeys = kit::window_focused() && !mNavigationKeys && !dragging && !mGizmo.is_dragging() &&
          !lightUsed && mBox == nullptr && !menuWasOpen && !kit::any_popup_open();

        if (object_clipboard::shortcuts(context, mSceneKeys && !mGameKeys && !lightDrag && !cameraDragging)) {
            const auto uv = mouse && picture.contains(*mouse) ? (*mouse - picture.min) / mRectSize : math::vec2(0.5f);
            const bool twoD = context.current_view_mode() == editor_context::view_mode::TWO_D;
            const auto location = placement_position(context, uv, twoD, mGizmo);
            mRequestReveal = object_clipboard::paste(context, {.position = location.point}, twoD);
        }

        if (const auto asset = dragged_asset(); !lightDrag && !lightUsed && !mNavigationKeys && asset &&
          mouse && picture.contains(*mouse)) {
            const kit::painter outline = kit::painter::window();
            const f32 width = tokens.px(kit::metric::OVERLINE);
            if (dragging_script(context, *asset)) {
                if (context.has_scene() && context.play().is_editing() &&
                  kit::mouse_released(kit::mouse_button::LEFT)) {
                    const auto hit = pick_target(context, (*mouse - picture.min) / mRectSize);
                    if (hit && !hit->is_null()) {
                        kit::focus_window();
                        drop_script(context, *asset, *hit);
                    }
                }
            } else if (is_material(context, *asset)) {
                if (context.has_scene() && kit::mouse_released(kit::mouse_button::LEFT)) {
                    kit::focus_window();        // from Assets, whose Del would delete the material just dropped
                    drop_material(context, *asset, material_target_at(
                      context, (*mouse - picture.min) / mRectSize, mRectSize.x / std::max(mRectSize.y, 1.0f)
                    ));
                }
            } else {
                outline.stroke(picture.inset(width, width), kit::colour_token::DROP_LINE, 0.0f, width);
                if (kit::mouse_released(kit::mouse_button::LEFT)) {
                    kit::focus_window();        // from Assets, whose Del would delete the file just dropped
                    const bool twoD = context.current_view_mode() == editor_context::view_mode::TWO_D;
                    const auto position = placement_position(context, (*mouse - picture.min) / mRectSize, twoD, mGizmo);
                    place_asset(context, *asset, {
                      .position = position.point, .keepDepth = twoD, .supported = position.supported
                    });
                }
            }
        }

        // The play outline, drawn last (editor UX round 2, item 10): after the marks, the gizmo's handles and every
        // overlay, in the picture's own clip (not the marks' inset one), so its 2 px are never broken by what lies
        // under them. Popups and tooltips are other windows and stay above it.
        if (!context.play().is_editing()) {
            const kit::painter outline = kit::painter::window();
            const kit::clip_scope clip(outline, picture);
            outline.stroke(picture, kit::colour_token::PLAY, 0.0f, tokens.px(kit::metric::OVERLINE));
        }
    }

    bool viewport_panel::is_drawing_box() const noexcept {
        return mBox != nullptr && mBox->drawn;
    }

    std::optional<math::vec2> viewport_panel::update_box(editor_context &context, const kit::rect &picture) {
        if (mBox == nullptr) {
            return std::nullopt;
        }
        if (kit::key_pressed(platform::key::ESCAPE) || kit::application_focus_lost() || !context.has_scene() ||
            mBox->sceneGeneration != context.scene_generation()) {
            mBox.reset();
            return std::nullopt;
        }
        // The pointer may be anywhere, or nowhere outside the application: the box keeps to the picture.
        const std::optional<math::vec2> mouse = kit::mouse_position();
        bool begins = false;
        if (mouse.has_value()) {
            // By the distance itself: a quick drag moves and lets go in one frame, which ImGui never calls a drag.
            begins = !mBox->drawn && mBox->past_threshold(*mouse, picture.min, mRectSize);
            mBox->drawn = mBox->drawn || begins;
            mBox->area.to = glm::clamp((*mouse - picture.min) / mRectSize, math::vec2(0.0f), math::vec2(1.0f));
        }
        if (!kit::mouse_down(kit::mouse_button::LEFT)) {
            if (!mBox->drawn) {
                const math::vec2 click = mBox->area.from;
                mBox.reset();
                return click;
            }
            finish_box(context);
            return std::nullopt;
        }
        if (!mBox->drawn) {
            return std::nullopt;
        }
        // A still preview can wait for the next movement after a texture reload. Release always
        // queries the current publications, and a running game refreshes the preview every frame.
        const box_selection style = context.user_settings().boxSelection;
        const bool precise = precise_intersect(style, context.user_settings().preciseIntersect);
        const play_controller &play = context.play();
        const std::array<u64, 3> now = {context.revision(), play.state_changes(), play.simulation_frame()};
        const bool changed = begins || precise != mBox->precise || play.state() == play_state::PLAYING ||
          now != mBox->gatheredAt;
        if (changed && !precise) {
            mBox->candidates = gather_box_candidates(context.scene());
        }
        const box_view view = box_view_of(
          context.camera(), mRectSize.x / mRectSize.y, context.viewport_height()
        );
        const box_mode mode = held_box_mode();
        const selection_set &selection = context.selection();
        const u32 height = context.viewport_height();
        const auto iconScale = icon_scale_for(
          context, mRectSize.y, kit::require_kit().tokens().scale, context.editing_prefab()
        );
        if (!changed && mBox->iconScale == iconScale && !mBox->refreshAfterUpdate &&
            (!precise || height == mBox->height) && mBox->icons == context.debug_draw().icons && view == mBox->view &&
            mBox->area == mBox->found && mode == mBox->mode && style == mBox->style &&
            selection.primary() == mBox->active && std::ranges::equal(selection.guids(), mBox->before)) {
            return std::nullopt;
        }
        if (precise || changed) {
            ++mBoxGathers;
        }
        // A pause or step can finish with LateUpdate moving a target after collect(). Read it again
        // next frame, without keeping a stationary paused preview busy.
        mBox->refreshAfterUpdate = precise && changed && play.state() != play_state::EDITING;
        mBox->gatheredAt = now;
        mBox->height = height;
        mBox->precise = precise;
        mBox->view = view;
        mBox->icons = context.debug_draw().icons;
        mBox->iconScale = iconScale;
        mBox->found = mBox->area;
        mBox->mode = mode;
        mBox->style = style;
        mBox->before.assign(selection.guids().begin(), selection.guids().end());
        mBox->active = selection.primary();
        const auto taken = precise ?
          box_precision{view, mBox->area, height, context.assets(), &mBox->frames,
            context.engine_context().jobs,
              context.editing_prefab() ? nullptr : context.engine_context().spritePlaybacks}
            .select(context.scene(), mItems->targets(), mItems->marks()) :
          box_select(mBox->candidates, view, mBox->area, style, mItems->marks());
        mBox->selection = selection_after_box(selection, taken, mode);
        mBox->sortedPreview = mBox->selection;
        std::sort(mBox->sortedPreview.begin(), mBox->sortedPreview.end());
        return std::nullopt;
    }

    void viewport_panel::finish_box(editor_context &context) {
        const std::unique_ptr<box_drag> box = std::move(mBox);
        const box_mode mode = held_box_mode();
        // LateUpdate can move or remove an icon after the panel update in either mode.
        const auto &settings = context.user_settings();
        const bool precise = precise_intersect(settings.boxSelection, settings.preciseIntersect);
        mItems->collect(context, true, precise, true, true, context.editing_prefab());
        const box_view view = box_view_of(
          context.camera(), mRectSize.x / mRectSize.y, context.viewport_height()
        );
        mItems->project(view.clipFromWorld, context.debug_draw().icons,
          context.current_view_mode() == editor_context::view_mode::TWO_D, view.range,
          icon_scale_for(context, mRectSize.y, kit::require_kit().tokens().scale, context.editing_prefab()));
        ++mBoxGathers;
        std::vector<core::uuid> taken = {};
        if (precise) {
            const box_precision query = {view, box->area, context.viewport_height(), context.assets(),
              &box->frames, context.engine_context().jobs,
              context.editing_prefab() ? nullptr : context.engine_context().spritePlaybacks};
            taken = query.select(context.scene(), mItems->targets(), mItems->marks());
        } else {
            taken = box_select(gather_box_candidates(context.scene()), view, box->area, settings.boxSelection,
              mItems->marks());
        }
        context.selection().set(selection_after_box(context.selection(), taken, mode));
        context.selection().rebuild(context.scene());
    }

    void viewport_panel::draw_box(const kit::rect &picture) {
        if (!is_drawing_box()) {
            return;
        }
        const math::vec2 low = picture.min + glm::min(mBox->area.from, mBox->area.to) * mRectSize;
        const math::vec2 high = picture.min + glm::max(mBox->area.from, mBox->area.to) * mRectSize;
        const kit::layout_guard layout;
        kit::widget_scope scope(
          SELECTION_BOX_KEY,
          kit::rect{low, high},
          passive_options(kit::widget_kind::OVERLAY)
        );
        const kit::painter paint = scope.paint();
        const theme_colour &accent = paint.tokens().colour(kit::colour_token::ACCENT);
        const kit::clip_scope clip(paint, picture);
        paint.fill_colour(kit::rect{low, high}, with_opacity(accent, BOX_FILL_OPACITY));
        paint.stroke(kit::rect{low, high}, kit::colour_token::ACCENT);
    }

    bool viewport_panel::draw_gizmo(editor_context &context) {
        if (!context.debug_draw().gizmos) {
            // Gizmos off (the strip's Gizmos, view.debug_draw): none shows, so none holds a drag or the pointer. A drag
            // in progress ends with its transaction, and a draw into an empty rectangle shows nothing and forgets the
            // handle the pointer was over, so the picture picks and the camera moves as without a selection.
            if (mGizmo.is_dragging()) {
                mGizmo.end_drag(context);
            }
            (void) mGizmo.draw(context, mRectMin, math::vec2(0.0f));
            return false;
        }
        // Drawn every frame: without a scene or a selection it returns false, ends a pending drag and clears its hover
        // state, so a hover left over from the last selection cannot block the next pick. A drag's edits are the
        // gizmo's: the Persist panel's "Changed by" names it (play_edit_log.h).
        const edit_origin_scope gizmoEdits(context.play(), edit_origin::GIZMO);
        // A light's dots lie over the arrows and rings, so the pointer on one is not on the gizmo.
        bool covered = false;
        if (mLightHandles != nullptr) {
            const kit::rect picture = kit::rect::at(mRectMin, mRectSize);
            covered = mLightHandles->is_dragging() || (shows_light_handles(context) &&
              mLightHandles->is_over(context, *mItems->target(), picture, mGizmo));
        }
        return mGizmo.draw(context, mRectMin, mRectSize, mCameraDrag != camera_drag::NONE, covered);
    }

    namespace {
        // How wide the disc behind a selected icon is, in icons.
        constexpr f32 SELECTED_ICON_DISC = 1.25f;

        // How strong the shape of a light or a camera that is not selected is, next to its icon.
        constexpr f32 OBJECT_SHAPE_OPACITY = 0.45f;

        [[nodiscard]] u8 light_channel(f32 value) {
            const f32 linear = std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 0.0f;
            const f32 encoded = linear <= 0.0031308f ? linear * 12.92f :
              1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
            return static_cast<u8>(std::round(encoded * 255.0f));
        }

        [[nodiscard]] theme_colour icon_ink(
          const std::optional<math::vec3> &tint, bool active, bool selected, const kit::token_set &tokens
        ) {
            // A light keeps its own colour when it is selected: the ring and the handles say that it is.
            theme_colour ink = tokens.colour(selected ? kit::colour_token::ACCENT : kit::colour_token::BODY_TEXT);
            if (tint) {
                ink.r = light_channel(tint->x);
                ink.g = light_channel(tint->y);
                ink.b = light_channel(tint->z);
            }
            if (!active) {
                ink.a = static_cast<u8>(ink.a / 2);
            }
            return ink;
        }
    }

    bool viewport_panel::shows_light_handles(editor_context &context) const {
        return mItems->target().has_value() && context.debug_draw().icons && context.debug_draw().gizmos &&
          mBox == nullptr && context.current_view_mode() != editor_context::view_mode::TWO_D;
    }

    bool viewport_panel::draw_light_handles(editor_context &context, const kit::rect &picture, bool canPress) {
        const shape_target *target = shows_light_handles(context) ? &*mItems->target() : nullptr;
        bool showVolume = false;
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        showVolume = mLightHandles && mLightHandles->volumes.target && !mItems->volumes().empty() &&
          context.debug_draw().icons && context.debug_draw().gizmos && !mBox &&
          mGizmo.active_operation() == gizmo_operation::SELECT;
#endif
        if (!target && !showVolume) {
            if (mLightHandles != nullptr) {
                mLightHandles->end_drag(context);
            }
            return false;
        }
        if (mLightHandles == nullptr) {
            mLightHandles = std::make_unique<light_handles>();
        }
        const theme_colour ink = target ?
          icon_ink(target->shape.tint, target->shape.active, true, kit::require_kit().tokens()) : theme_colour{};
        return mLightHandles->draw(context, target, showVolume, picture, mGizmo, ink, canPress);
    }

    std::optional<core::uuid> viewport_panel::pick_target(
      editor_context &context, const math::vec2 &uv, bool projected
    ) {
        ++mPicks;
        if (context.debug_draw().icons && (projected || kit::current() != nullptr)) {
            const auto hit = mItems->hit(uv, mRectSize);
            if (hit && !context.scene().find_guid(*hit).is_null()) {
                return hit;
            }
        }
        core::json::document args = core::json::object({{"x", uv.x}, {"y", uv.y}});
        args.set("aspect", mRectSize.x / std::max(mRectSize.y, 1.0f));
        const auto result = support::run_command(context, "view.pick", std::move(args));
        if (!result.has_value()) {
            return std::nullopt;
        }
        const auto root = result.value().root();
        if (!root["hit"].as_bool(false)) {
            return core::uuid{};     // empty space, distinct from a failed pick
        }
        return core::uuid::parse(root["guid"].as_string(""));
    }

    void viewport_panel::pick_at(editor_context &context, const math::vec2 &viewportUv, bool additive) {
        const auto guid = pick_target(context, viewportUv);
        if (!guid.has_value()) {
            return;
        }
        if (guid->is_null()) {
            if (!additive) {
                context.selection().clear();
            }
            return;
        }
        const std::array<core::uuid, 1> guids = {*guid};
        if (!additive) {
            context.selection().set(guids);
        } else if (context.selection().contains(*guid)) {
            context.selection().remove(guids);
        } else {
            context.selection().add(guids);
        }
        context.selection().rebuild(context.scene());
    }

    void viewport_panel::draw_options_strip(editor_context &context, kit::rect &strip) {
        kit::toolbar_strip options(STRIP_KEY, kit::strip_size::SUB);
        strip = options.bounds();
        const auto &kit = kit::require_kit();
        const auto &tokens = kit.tokens();
        const auto &metrics = kit.metrics();
        const bool occlusion = panel_shading(context) == editor_context::shading_mode::AMBIENT_OCCLUSION;
        kit::button_props shaded = {};
        shaded.icon = occlusion ? "view.shading.occlusion" : "view.shading";
        shaded.name = occlusion ? "Shading: Ambient occlusion" : "Shading: Lit";
        shaded.emphasis = occlusion ? kit::tone::ACCENT : kit::tone::NONE;
        shaded.height = kit::control_height::SMALL;
        shaded.dropdown = true;
        shaded.open = kit::is_popup_open(SHADED_MENU_KEY);

        // Reserve all nine buttons from this frame's width. A spacer based on last frame's Speed controls can
        // push Info out of the strip for one frame when the field comes back. Close gaps before shrinking buttons.
        const auto small = kit::icon_button_size::SMALL;
        const f32 side = kit::measure(kit::toggle_props{.size = small}, metrics, tokens).x;
        const math::vec2 menu = kit::measure(shaded, metrics, tokens);
        const f32 fixed = side * 8.0f + menu.x;
        const f32 extra = std::max(0.0f, strip.width() - fixed);
        const f32 pad = std::min(tokens.px(kit::metric::PAD_SEARCH), std::floor(extra * 0.5f));
        const f32 gap = std::min(tokens.px(kit::metric::GAP_HEADER), std::floor((extra - 2.0f * pad) / 8.0f));
        const f32 width = std::min(side, std::floor(strip.width() * side / fixed));
        const f32 menuWidth = std::min(menu.x, strip.width() - 8.0f * width);
        const f32 rightGroup = strip.max.x - pad - 6.0f * width - 5.0f * gap;
        f32 cursor = strip.min.x + pad;
        const auto take = [&](f32 w, f32 h) {
            const f32 top = kit::centre_in(strip.min.y, strip.height(), h);
            const kit::rect area = kit::rect::at(math::vec2(cursor, top), math::vec2(w, h));
            cursor += w + gap;
            return area;
        };

        // A toggle's tooltip is its name, or a longer line where the name alone would not say why it is locked.
        const auto strip_toggle = [&](std::string_view key, std::string_view icon, std::string_view name, bool on,
                                      std::string_view tip = {}) {
            kit::toggle_props props = {};
            props.icon = icon;
            props.label = name;
            props.size = kit::icon_button_size::SMALL;
            props.iconSize = kit::metric::ICON;
            props.emphasis = kit::tone::ACCENT;
            props.on = on;
            const bool pressed = kit::toggle(key, props, take(width, side));
            (void) kit::tooltip(tip.empty() ? name : tip);
            return pressed;
        };
        const bool twoD = panel_mode(context) == editor_context::view_mode::TWO_D;
        {
            // Like transform space, this names the current mode. Neither mode is a pressed state.
            const kit::toggle_props view = {
              .label = twoD ? "2D" : "3D",
              .size = kit::icon_button_size::SMALL,
              .showLabel = true,
            };
            if (kit::toggle(TWO_D_KEY, view, take(width, side))) {
                if (auto *doc = context.viewed_prefab()) {
                    doc->mode = twoD ? editor_context::view_mode::THREE_D : editor_context::view_mode::TWO_D;
                    doc->camera.set_orthographic(!twoD);
                    if (!twoD) {
                        const auto target = doc->camera.target_2d();
                        doc->camera.set_look_at(target + math::vec3(0.0f, 0.0f, 10.0f), target);
                        doc->focus(doc->selected);
                    }
                } else {
                    const auto args = core::json::object({{"mode", twoD ? "3d" : "2d"}});
                    support::fire_command(context, "view.set_mode", args);
                }
            }
            (void) kit::tooltip(twoD ? "2D view" : "3D view");
        }
        {
            // The 2D view is always orthographic: view.set_mode makes it so, and its camera only pans.
            const kit::disabled_scope locked(twoD);
            const bool orthographic = panel_camera(context).is_orthographic();
            const std::string_view tip = twoD ? "Orthographic (always on in 2D)" : "Orthographic";
            if (strip_toggle(ORTHOGRAPHIC_KEY, "view.orthographic", "Orthographic", orthographic, tip)) {
                if (auto *doc = context.viewed_prefab()) {
                    doc->camera.set_orthographic(!orthographic);
                } else {
                    const auto args = core::json::object({{"orthographic", !orthographic}});
                    support::fire_command(context, "view.set_camera", args);
                }
            }
        }
        if (kit::button(SHADED_KEY, shaded, take(menuWidth, menu.y))) {
            kit::open_popup(SHADED_MENU_KEY);
        }
        (void) kit::tooltip(shaded.name);
        draw_shading_menu(context);

        const f32 fieldWidth = std::round(62.0f * tokens.scale);
        const f32 space = rightGroup - gap - cursor;
        if (!twoD && space >= fieldWidth) {
            auto &navigation = *mNavigation;
            // A field that was active as the previous project closed cannot commit into the new project.
            const kit::id_scope project(navigation.projectVersion);
            const f32 beforeGrid = std::min(std::round(20.0f * tokens.scale), rightGroup - cursor - fieldWidth);
            const f32 fieldLeft = rightGroup - beforeGrid - fieldWidth;
            if (fieldLeft >= cursor + side + gap) {
                cursor = fieldLeft - side - gap;
                {
                    kit::widget_scope mark("fly.icon", take(side, side), {.interactive = false, .focusable = false});
                    kit::require_kit().record().append_text(mark.record_index(), "Fly Speed");
                    mark.describe(kit::colour_token::CLEAR, kit::colour_token::CLEAR, kit::colour_token::MUTED,
                      kit::type_role::CONTROL);
                    if (mark.visible()) {
                        // The registry fits the longer edge in a square. The owner's 16 by 14 drawing is 16 high.
                        const f32 pixels = 16.0f * tokens.scale * (16.0f / 14.0f);
                        const math::vec2 origin = mark.bounds().centre() - math::vec2(pixels * 0.5f);
                        mark.paint().icon("view.fly_speed", origin, pixels, kit::colour_token::MUTED);
                    }
                }
                (void) kit::tooltip(FLY_SPEED_TOOLTIP);
            }
            cursor = fieldLeft;
            const kit::number_field_props props = {
              .speed = 0.05,
              .minimum = static_cast<f64>(editor_camera::MIN_SPEED),
              .maximum = static_cast<f64>(editor_camera::MAX_SPEED),
              .width = fieldWidth,
              .unit = "m/s",
            };
            const f32 height = kit::measure(props, metrics, tokens).y;
            const auto edit = kit::number_field(SPEED_KEY, navigation.speed, props, take(fieldWidth, height));
            if (edit.committed) {
                navigation.changed = true;
                navigation.save(context);
            }
            (void) kit::tooltip(FLY_SPEED_TOOLTIP);
        }
        cursor = rightGroup;

        auto &flags = panel_flags(context);
        const auto change = [&](std::string_view key, bool &flag) {
            if (context.viewed_prefab()) {
                flag = !flag;
            } else {
                support::fire_command(context, "view.debug_draw", core::json::object({{key, !flag}}));
            }
        };
        if (strip_toggle(GRID_KEY, "view.grid", "Grid", flags.grid)) {
            change("grid", flags.grid);
        }
        if (strip_toggle(BOUNDS_KEY, "view.bounds", "Bounds", flags.bounds)) {
            change("bounds", flags.bounds);
        }
        if (strip_toggle(PHYSICS_KEY, "view.physics", "Physics", flags.physics)) {
            change("physics", flags.physics);
        }
        if (strip_toggle(ICONS_KEY, "view.icons", "Icons", flags.icons)) {
            change("icons", flags.icons);
        }
        if (strip_toggle(GIZMOS_KEY, "view.gizmos", "Gizmos", flags.gizmos)) {
            change("gizmos", flags.gizmos);
        }
        // The stats card and the cursor chip (editor UX round 2, item 8), off by default.
        if (strip_toggle(INFO_KEY, "view.info", "Info", flags.info)) {
            change("info", flags.info);
        }
    }

    void viewport_panel::draw_shading_menu(editor_context &context) {
        const bool occlusion = panel_shading(context) == editor_context::shading_mode::AMBIENT_OCCLUSION;
        // Under the button (the item submitted last; the tooltip's window gives it back).
        const kit::popup_menu menu(SHADED_MENU_KEY);
        if (!menu.open()) {
            return;
        }
        const auto choose = [&](editor_context::shading_mode mode) {
            if (auto *doc = context.viewed_prefab()) {
                doc->shading = mode;
            } else {
                support::fire_command(context, "view.set_debug_view", core::json::object({{"mode", to_string(mode)}}));
            }
        };
        if (kit::menu_item(LIT_ITEM, {.label = LIT_ITEM, .checked = !occlusion})) {
            const editor_context::shading_mode lit = editor_context::shading_mode::LIT;
            choose(lit);
        }
        if (kit::menu_item(AMBIENT_OCCLUSION_ITEM, {.label = AMBIENT_OCCLUSION_ITEM, .checked = occlusion})) {
            const editor_context::shading_mode chosen = editor_context::shading_mode::AMBIENT_OCCLUSION;
            choose(chosen);
        }
        kit::menu_separator();
        if (context.viewed_prefab()) {
            (void) kit::menu_item("match_exposure", {.label = "Match game exposure", .enabled = false});
            (void) kit::tooltip("Choose Back to match the Game camera in the scene.");
            return;
        }
        const bool match = context.user_settings().matchGameExposure;
        if (!kit::menu_item("match_exposure", {.label = "Match game exposure", .checked = match})) {
            return;
        }
        context.user_settings().matchGameExposure = !match;
        if (!context.keeps_column_widths()) {
            return;
        }
        const auto &folder = context.user_config_directory();
        const auto written = update_user_settings(folder, [match](editor_user_settings &state) {
            state.matchGameExposure = !match;
        });
        if (!written.has_value() && !folder.empty() && !std::exchange(mExposureSaveWarned, true)) {
            CONJURE_LOG_WARN(
              LOG_EDITOR, "{}",
              support::failure_text(
                "Couldn't save the Scene exposure.",
                written.get_error().message(),
                support::SESSION_CHOICE
              )
            );
        }
    }

    void viewport_panel::draw_grid(editor_context &context, const kit::rect &picture) {
        // The Grid (3.16.12): the theme's grid and gridMajor lines on the 2D view's XY plane or the 3D view's ground,
        // painted between the backdrop and the picture, so the scene covers it. An editor mark: no grid without a
        // scene, where the picture says that none is open.
        mGridLines = 0;
        if (!panel_flags(context).grid || (!context.has_scene() && !context.viewed_prefab())) {
            return;
        }
        const kit::painter paint = kit::painter::window();
        const bool twoD = panel_mode(context) == editor_context::view_mode::TWO_D;
        const std::optional<grid_layout> layout = arrange_grid(panel_camera(context), twoD, picture, paint.tokens());
        if (!layout.has_value()) {
            return;
        }
        const theme &colours = shown_theme(context);
        const math::mat4 clipFromWorld = editor_clip_from_world(panel_camera(context), mRectSize);
        const view_range range = view_range_of(panel_camera(context));
        const kit::clip_scope clip(paint, picture);
        const theme_colour &minor = colours.chrome.grid;
        const theme_colour &major = colours.chrome.gridMajor;
        mGridLines += paint_grid_level(paint, *layout, layout->minor, true, minor, clipFromWorld, range, picture);
        mGridLines += paint_grid_level(paint, *layout, layout->major, false, major, clipFromWorld, range, picture);
    }

    void viewport_panel::draw_scene_marks(editor_context &context, const kit::rect &picture) {
        mOutlines = 0;
        mOutlineVisits = 0;
        mBoundsDrawn = 0;
        mCollidersDrawn = 0;
        mBoundsPartial = false;
        mCollidersPartial = false;
        mObjectShapesDrawn = 0;
        mObjectShapesPartial = false;
        mSelectedMarks.clear();
        mRinged.clear();
        mCameraFrame = false;
        mCameraLabelLength = 0;
        if (!context.has_scene() && !context.viewed_prefab()) {
            return;
        }
        const kit::painter paint = kit::painter::window();
        // The marks belong to the picture: an outline or a frame that reaches past it ends at its edge, and while the
        // play border frames the picture, at the border's inner edge, so no mark is painted over it (at 100 % the game
        // camera's frame lies on the picture's top and bottom edges). The camera's frame is a gizmo (Gizmos hides it);
        // the selection outline shows whatever the flag.
        const f32 border = context.play().is_editing() ? 0.0f : paint.tokens().px(kit::metric::OVERLINE);
        const kit::clip_scope clip(paint, picture.inset(border));
        draw_editor_overlays(context, picture);
        draw_object_shapes(context, picture);
        const bool single = !mDropHit.is_null() && !context.selection().contains(mDropHit);
        const auto placements = mItems->placements();
        for (usize mark = 0; mark < placements.size(); ++mark) {
            const auto &place = placements[mark];
            if (single ? place.guid == mDropHit : shows_selected(context, place.guid)) {
                mSelectedMarks.push_back(mark);
                mRinged.push_back(place.guid);
            } else if (mark < mItems->marks().size()) {
                draw_scene_icon(picture, mark, false, true);
            }
        }
        std::sort(mRinged.begin(), mRinged.end());
        if (context.viewed_prefab() && !context.editing_prefab()) {
            return;     // The read-only picture supplies its own outline.
        }
        if (!context.viewed_prefab() && panel_flags(context).gizmos) {
            draw_camera_frame(context, picture);
        }

        // A ring follows the icon, including during a box preview. Mesh and sprite silhouettes still draw.
        // The metre-wide pick targets are never outlines. Undrawn meshes and sprites keep their box.
        const std::span<const core::uuid> outlined = single ? std::span<const core::uuid>(&mDropHit, 1) :
          is_drawing_box() ? std::span<const core::uuid>(mBox->selection) : context.selection().guids();
        if (outlined.empty()) {
            return;
        }
        const math::mat4 clipFromWorld = editor_clip_from_world(panel_camera(context), mRectSize);
        const kit::token_set &tokens = paint.tokens();
        const scene::scene &scene = context.scene();
        const pick_components pickable = overlay_pick_components(scene);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        const bool silhouettes = !is_drawing_box() && mPicture->shown_texture() != 0;
#endif
        for (const core::uuid &guid : outlined) {
            if (mOutlines >= MAX_SELECTION_OUTLINES || mOutlineVisits >= MAX_SELECTION_VISITS) {
                break;
            }
            ++mOutlineVisits;
            if (std::binary_search(mRinged.begin(), mRinged.end(), guid)) {
                continue;
            }
            const ecs::entity entity = scene.find_guid(guid);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            if (silhouettes && mSelection->marked(entity)) {
                continue;
            }
#endif
            const auto box = find_pick_box(scene, pickable, entity);
            if (!box || !box->drawn) {
                continue;
            }
            const std::optional<kit::rect> covered = screen_bounds(world_box(*box), clipFromWorld, picture);
            if (!covered.has_value()) {
                continue;
            }
            const selection_outline outline = outline_around(*covered, tokens);
            const auto ink = mDropHit.is_null() ? kit::colour_token::ACCENT : kit::colour_token::DROP_LINE;
            paint.stroke(outline.area, ink, outline.radius, outline.thickness);
            ++mOutlines;
        }
    }

    void viewport_panel::draw_editor_overlays(editor_context &context, const kit::rect &picture) {
        // Use the camera fitted when the panel collected its Bounds. Paint those boxes first so a
        // coincident collider stays visible. Joints share the Physics walk and its line budget.
        const editor_context::debug_draw_flags &flags = panel_flags(context);
        if (!flags.bounds && !flags.physics) {
            return;
        }
        const kit::painter paint = kit::painter::window();
        const math::mat4 clipFromWorld = editor_clip_from_world(panel_camera(context), mRectSize);
        const view_range range = view_range_of(panel_camera(context));
        if (flags.bounds) {
            // draw_bounds asks the range itself, by what each object draws and not by the upright box around it.
            overlay_painter bounds(paint, clipFromWorld, view_range{}, picture);
            const auto *preview = context.viewed_prefab();
            const auto &selection = preview ? preview->selection : context.selection();
            const overlay_walk walk = mItems->draw_bounds(selection, bounds, range);
            mBoundsDrawn = walk.shapes;
            mBoundsPartial = !walk.complete;
        }
        if (flags.physics) {
            overlay_painter colliders(paint, clipFromWorld, range, picture);
            mHulls->begin_frame();
            const auto *simulation = context.play().is_editing() ? nullptr : context.physics();
            auto *preview = context.viewed_prefab();
            auto &source = preview ? preview->scene : context.scene();
            const overlay_walk walk = emit_colliders(source, *mHulls, colliders, simulation);
            mCollidersDrawn = walk.shapes;
            mCollidersPartial = !walk.complete;
        }
    }

    void viewport_panel::draw_scene_icon(const kit::rect &picture, usize mark, bool selected, bool show) const {
        const kit::painter paint = kit::painter::window();
        const scene_mark &place = mItems->placements()[mark];
        const scene_icon &icon = mItems->icons()[place.index];
        const f32 size = place.diameter;
        const math::vec2 centre = picture.min + place.uv * mRectSize;
        if (selected) {
            // The middle of the gizmo lies under it and would show between the icon's lines.
            const f32 disc = size * SELECTED_ICON_DISC;
            const f32 width = paint.tokens().px(kit::metric::OVERLINE);
            const auto ink = mDropHit.is_null() ? kit::colour_token::ACCENT : kit::colour_token::DROP_LINE;
            paint.circle(centre, disc + 2.0f * width, ink, width);
            if (!show) {
                return;
            }
            paint.dot(centre, disc, kit::colour_token::OVERLAY);
        }
        (void) kit::require_kit().icons().draw(
          *paint.draw_list(), icon.name, centre - math::vec2(size * 0.5f), size,
          icon_ink(icon.tint, icon.active, selected, paint.tokens()),
          paint.tokens(), kit::icon_tint::CALLER
        );
    }

    void viewport_panel::draw_selected_icons(editor_context &context, const kit::rect &picture) {
        const kit::painter paint = kit::painter::window();
        const f32 border = context.play().is_editing() ? 0.0f : paint.tokens().px(kit::metric::OVERLINE);
        const kit::clip_scope clip(paint, picture.inset(border));
        for (const usize mark : mSelectedMarks) {
            draw_scene_icon(picture, mark, true, mark < mItems->marks().size());
        }
    }

    bool viewport_panel::shows_selected(editor_context &context, const core::uuid &guid) const {
        if (const auto *preview = context.viewed_prefab(); preview && !context.editing_prefab()) {
            return preview->selection.contains(guid);
        }
        return is_drawing_box() ?
          std::binary_search(mBox->sortedPreview.begin(), mBox->sortedPreview.end(), guid) :
          context.selection().contains(guid);
    }

    void viewport_panel::draw_object_shapes(editor_context &context, const kit::rect &picture) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        const bool previewOnly = context.viewed_prefab() && !context.editing_prefab();
        if (!previewOnly && !mItems->volumes().empty() && !picture.empty()) {
            if (!mLightHandles) {
                mLightHandles = std::make_unique<light_handles>();
            }
            const auto selected = is_drawing_box() ?
              std::span<const core::uuid>(mBox->sortedPreview) : context.selection().guids();
            const auto primary = is_drawing_box() ? core::uuid{} : context.selection().primary();
            mObjectShapesPartial = !mLightHandles->volumes.draw(
              context, picture, mItems->volumes(), selected, primary, mLightHandles->held_pin()
            );
        }
        const std::span<const object_shape> shapes = mItems->shapes();
        const auto &flags = panel_flags(context);
        if (!flags.icons || (previewOnly && !flags.gizmos) || shapes.empty()) {
            return;
        }
        // The marks reach past the view's far limit, which fits the scene's objects and not a camera's view: without a
        // range, and with a depth in the middle everywhere, only the picture's sides and the eye cut them.
        math::mat4 clipFromWorld = editor_clip_from_world(panel_camera(context), mRectSize);
        for (i32 column = 0; column < 4; ++column) {
            clipFromWorld[column][2] = clipFromWorld[column][3] * 0.5f;
        }
        const bool twoD = panel_mode(context) == editor_context::view_mode::TWO_D;
        const f32 aspect = game_aspect(context);
        const kit::painter paint = kit::painter::window();
        overlay_painter lines(paint, clipFromWorld, view_range{}, picture);
        // The selected ones first, so none of them is among those a crowded view leaves out.
        for (const bool selected : {true, false}) {
            for (const object_shape &shape : shapes) {
                // Seen straight on, a camera's box is the frame draw_camera_frame shows.
                if ((twoD && shape.kind == object_shape_kind::BOX) ||
                  (!selected && shows_only_selected(shape.kind)) ||
                  shows_selected(context, shape.guid) != selected) {
                    continue;
                }
                const theme_colour ink = icon_ink(shape.tint, shape.active, selected, paint.tokens());
                lines.set_ink(selected ? ink : with_opacity(ink, OBJECT_SHAPE_OPACITY));
                const auto &target = mItems->target();
                const auto *axes = selected && target && target->shape.guid == shape.guid ? &target->axes : nullptr;
                if (!emit_object_shape(shape, aspect, selected, lines, axes)) {
                    mObjectShapesPartial = true;
                    return;
                }
                ++mObjectShapesDrawn;
            }
        }
#else
        (void) context;
        (void) picture;
#endif
    }

    void viewport_panel::draw_camera_frame(editor_context &context, const kit::rect &picture) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        // The frame of what the Game view shows (3.16.3: dashed 1 px in frame), for an orthographic camera, whose view
        // is a box: a perspective camera's is a frustum, which no rectangle in the picture stands for.
        // Looked up without an error when there is none (a scene without a camera is no failure here), so the
        // frame allocates nothing.
        const std::optional<resolved_camera> chosen = game_camera(context, {});
        if (!chosen.has_value()) {
            return;
        }
        if (chosen->view.cameraData.projection != renderer::projection_type::ORTHOGRAPHIC) {
            return;
        }
        const renderer::render_view &view = chosen->view;
        const renderer::camera &camera = view.cameraData;
        const f32 aspect = game_aspect(context);
        if (!usable_orthographic(camera, aspect)) {
            // Its planes or height make no box (far at or before near, set in the Inspector, by an agent or a
            // script): clip_from_view would assert, and the Game view shows no picture of it either.
            return;
        }
        const math::mat4 cameraClipFromWorld = renderer::clip_from_view(camera, aspect) * view.viewFromWorld;
        const std::optional<std::array<math::vec2, 4>> corners = camera_frame(
          glm::inverse(cameraClipFromWorld),
          editor_clip_from_world(context.camera(), mRectSize),
          picture
        );
        if (!corners.has_value()) {
            return;
        }
        const kit::painter paint = kit::painter::window();
        const kit::token_set &tokens = paint.tokens();
        const f32 dash = tokens.px(kit::metric::DASH);
        const std::optional<kit::rect> frame = axis_aligned_frame(std::span<const math::vec2, 4>(*corners));
        // The corners its label goes by, in camera_frame's order: the upright rectangle's seen straight on (a camera
        // rolled a quarter turn in 2D has its label where any other has), else those of the quadrilateral the
        // projection turned it into (a 3D view off the camera's axis, a camera rolled in 2D).
        mCameraFrameCorners = *corners;
        if (frame.has_value()) {
            paint.dashed(*frame, kit::colour_token::FRAME, dash, dash);
            mCameraFrameCorners = {
                math::vec2(frame->min.x, frame->max.y),
                frame->max,
                math::vec2(frame->max.x, frame->min.y),
                frame->min,
            };
        } else {
            // Turned by the projection: its four edges, dashed one by one.
            for (usize index = 0; index < corners->size(); ++index) {
                const math::vec2 &from = (*corners)[index];
                const math::vec2 &to = (*corners)[(index + 1) % corners->size()];
                paint.dashed_line(from, to, kit::colour_token::FRAME, dash, dash);
            }
        }
        mCameraFrame = true;

        // Its label in CAPTION: which camera, by its name alone (editor UX round 2, item 9: its entity's name, or its
        // short guid when it has none, as the Hierarchy reads it). It is placed once the overlays have claimed their
        // room (draw_camera_label), so neither covers the other.
        const scene::scene &scene = context.scene();
        std::array<char, display::SHORT_GUID_TEXT> guidText = {};
        std::string_view name = scene.name_of(chosen->entity).view();
        if (name.empty()) {
            const std::optional<core::uuid> guid = scene.guid_of(chosen->entity);
            name = guid.has_value() ? display::short_guid(guidText, *guid) : UNNAMED_CAMERA;
        }
        mCameraLabelLength = format_camera_label(mCameraLabel, name).size();
#else
        (void) context;
        (void) picture;
#endif
    }

    void viewport_panel::draw_camera_label(const kit::rect &picture, std::span<const kit::rect> taken) {
        if (!mCameraFrame || mCameraLabelLength == 0) {
            return;
        }
        kit::kit_context &kit = kit::require_kit();
        const std::string_view label(mCameraLabel.data(), mCameraLabelLength);
        const math::vec2 size = kit.metrics().measure(kit::type_role::CAPTION, label);
        const f32 gap = kit.tokens().px(kit::metric::GAP_ICON_TEXT);
        const std::optional<kit::rect> area = place_frame_label(mCameraFrameCorners, size, gap, taken, picture);
        if (!area.has_value()) {
            return;
        }
        const kit::layout_guard layout;
        kit::widget_scope scope(CAMERA_FRAME_KEY, *area, passive_options(kit::widget_kind::LABEL));
        scope.describe(
          kit::colour_token::CLEAR,
          kit::colour_token::FRAME,
          kit::colour_token::FRAME,
          kit::type_role::CAPTION
        );
        (void) scope.paint().text(kit::type_role::CAPTION, area->min, kit::colour_token::FRAME, label);
    }

    void viewport_panel::draw_overlays(editor_context &context, const kit::rect &picture, bool hovered) {
        kit::kit_context &kit = kit::require_kit();
        const kit::token_set &tokens = kit.tokens();
        const kit::text_metrics &metrics = kit.metrics();
        const play_controller &play = context.play();

        // Each overlay's spans and the room it would take (3.16.3 Scene overlays); what does not fit or meets one that
        // claims the room first is left out this frame.
        std::array<char, OVERLAY_TEXT_CAPACITY> simulationText = {};
        std::array<char, OVERLAY_TEXT_CAPACITY> cpuText = {};
        std::array<char, OVERLAY_TEXT_CAPACITY> gpuText = {};
        std::array<char, OVERLAY_TEXT_CAPACITY> drawCallsText = {};
        std::array<char, OVERLAY_TEXT_CAPACITY> spritesText = {};
        std::array<char, OVERLAY_TEXT_CAPACITY> entitiesText = {};
        std::array<char, OVERLAY_TEXT_CAPACITY> cursorText = {};
        std::array<char, OVERLAY_TEXT_CAPACITY> zoomText = {};
        // With Info on (editor UX round 2, item 8: off by default), the mockup's four lines: the session's frame and
        // time; cpu and gpu; draw calls and sprites; entities. A value that is not known is left out, and a line
        // without any is not drawn. Info off, none of them is built (no CPU average, no renderer numbers are read). A
        // fifth while the Bounds or Physics overlay leaves shapes out (more than one frame draws), with Info off too,
        // then alone on the card: a missing box or collider is never silent.
        const bool info = panel_flags(context).info;
        std::array<kit::overlay_span, 7> stats = {};
        usize statsCount = 0;
        bool lineStarted = false;
        const auto add_stat = [&stats, &statsCount, &lineStarted](std::string_view text) {
            stats[statsCount] = kit::overlay_span{.text = text, .lineBreak = statsCount > 0 && !lineStarted};
            ++statsCount;
            lineStarted = true;
        };
        const auto end_line = [&lineStarted]() {
            lineStarted = false;
        };
        if (info) {
            // The play session's frame and time while it runs; outside it they would be the last session's.
            if (!play.is_editing()) {
                add_stat(format_simulation(simulationText, play.simulation_frame(), play.simulation_time()));
                end_line();
            }
            const std::optional<f32> cpu = cpu_milliseconds(context.engine().stats(), CPU_FRAMES);
            if (cpu.has_value()) {
                add_stat(format_cpu(cpuText, *cpu));
            }
            // The renderer's own numbers for this view (02_renderer.md render_stats::views): its passes' GPU time
            // where a GPU timed them, its draw calls where it drew the picture; none headless.
            const picture_frame_stats rendered = picture_numbers(context, mPicture->target_id());
            if (rendered.gpuMilliseconds.has_value()) {
                add_stat(format_gpu(gpuText, *rendered.gpuMilliseconds));
            }
            end_line();
            if (rendered.drawCalls.has_value()) {
                add_stat(format_count(drawCallsText, "draw calls", *rendered.drawCalls));
            }
            if (context.viewed_prefab() || context.has_scene()) {
                const auto *preview = context.viewed_prefab();
                const auto &scene = preview ? preview->scene : context.scene();
                const ecs::world &world = scene.world();
                // The renderer registers the sprite component; a build without it has no sprites to count. Looked up
                // by a name hashed at compile time, so the steady frame allocates nothing.
                const ecs::component_id sprite = overlay_pick_components(scene).sprite;
                if (sprite.is_valid()) {
                    add_stat(format_count(spritesText, "sprites", world.instance_count(sprite)));
                }
                end_line();
                // The scene's entities, as the Hierarchy's footer counts them: the raw entities a script makes in play
                // carry no guid, are in no scene file and are listed nowhere.
                add_stat(format_count(entitiesText, "entities", scene.guids().size()));
                end_line();
            }
        }
        if (context.viewed_prefab() || context.has_scene()) {
            const std::string_view partial = partial_overlays_text(
              mBoundsPartial, mCollidersPartial, mObjectShapesPartial
            );
            if (!partial.empty()) {
                add_stat(partial);
            }
        }

        mCursorPoint = std::nullopt;
        const std::optional<math::vec2> mouse = kit::mouse_position();
        const bool twoD = panel_mode(context) == editor_context::view_mode::TWO_D;
        if (info && hovered && mouse.has_value()) {
            const editor_camera &camera = panel_camera(context);
            const math::ray ray = camera.screen_ray((*mouse - picture.min) / mRectSize, mRectSize.x / mRectSize.y);
            // The 2D view's plane faces its camera through the target; the 3D view's is the ground.
            mCursorPoint = twoD ? ray_plane_point(ray, camera.target(), math::vec3(0.0f, 0.0f, 1.0f))
                                : ray_plane_point(ray, math::vec3(0.0f), math::vec3(0.0f, 1.0f, 0.0f));
        }
        // The point, and in 2D the view's zoom after it in muted ("zoom 100 %", the mockup's with the house style's
        // space); 3D has no zoom level.
        std::array<kit::overlay_span, 2> cursor = {};
        usize cursorCount = 0;
        if (!twoD && mNavigation->chipSeconds > 0.0f) {
            const auto digits = std::to_chars(
              cursorText.data(), cursorText.data() + cursorText.size() - 4,
              mNavigation->speed, std::chars_format::general, 5
            );
            const auto end = std::copy_n(" m/s", 4, digits.ptr);
            cursor[0] = kit::overlay_span{.text = std::string_view(cursorText.data(), end)};
            cursorCount = 1;
        } else if (mCursorPoint.has_value()) {
            cursor[0] = kit::overlay_span{.text = format_cursor(cursorText, *mCursorPoint, twoD)};
            cursorCount = 1;
            const std::string_view zoom = twoD ? format_zoom(zoomText, panel_camera(context).orthographic_zoom()) :
              std::string_view();
            if (!zoom.empty()) {
                cursor[1] = kit::overlay_span{.text = zoom, .colour = kit::colour_token::MUTED};
                cursorCount = 2;
            }
        }

        const kit::overlay_anchor statsAnchor = {
          picture,
          kit::overlay_corner::TOP_LEFT,
          math::vec2(SCENE_OVERLAY_INSET, SCENE_OVERLAY_INSET),
        };
        const kit::overlay_anchor cursorAnchor = {
          picture,
          kit::overlay_corner::BOTTOM_LEFT,
          math::vec2(SCENE_OVERLAY_INSET, SCENE_OVERLAY_BOTTOM_INSET),
        };
        std::array<std::optional<kit::rect>, SCENE_OVERLAY_COUNT> wanted = {};
        wanted[static_cast<usize>(scene_overlay::VIEW_AXES)] = arrange_view_axes(
          panel_camera(context).view_matrix(),
          picture,
          tokens
        ).disc;
        if (statsCount > 0) {
            wanted[static_cast<usize>(scene_overlay::STATS)] = overlay_bounds(
              std::span(stats.data(), statsCount),
              overlay_px(CARD_PADDING, tokens),
              std::round(kit::OVERLAY_LINE_GAP * tokens.scale),
              statsAnchor,
              metrics,
              tokens
            );
        }
        if (cursorCount > 0) {
            wanted[static_cast<usize>(scene_overlay::CURSOR)] = overlay_bounds(
              std::span(cursor.data(), cursorCount),
              overlay_px(CHIP_PADDING, tokens),
              0.0f,
              cursorAnchor,
              metrics,
              tokens
            );
        }
        const std::array<bool, SCENE_OVERLAY_COUNT> shown = choose_overlays(wanted, picture);

        // The camera frame's label keeps clear of every overlay shown (the real window's stats chip, a line wider with
        // its GPU time, ran over it).
        std::array<kit::rect, SCENE_OVERLAY_COUNT> taken = {};
        usize takenCount = 0;
        for (usize index = 0; index < SCENE_OVERLAY_COUNT; ++index) {
            if (shown[index] && wanted[index].has_value()) {
                taken[takenCount] = *wanted[index];
                ++takenCount;
            }
        }
        draw_camera_label(picture, std::span<const kit::rect>(taken.data(), takenCount));

        if (shown[static_cast<usize>(scene_overlay::STATS)]) {
            kit::overlay_card card(STATS_KEY, {.anchor = statsAnchor, .look = kit::overlay_look::CARD});
            for (usize index = 0; index < statsCount; ++index) {
                card.span(stats[index]);
            }
        }
        if (shown[static_cast<usize>(scene_overlay::VIEW_AXES)]) {
            draw_view_axes(context, picture);
        }
        if (shown[static_cast<usize>(scene_overlay::CURSOR)]) {
            kit::overlay_card chip(CURSOR_KEY, {.anchor = cursorAnchor, .look = kit::overlay_look::CHIP});
            for (usize index = 0; index < cursorCount; ++index) {
                chip.span(cursor[index]);
            }
        }
        if (!context.viewed_prefab() && !context.has_scene()) {
            (void) kit::empty_state(NO_SCENE_KEY, {.icon = "entity.scene", .text = "No scene is open"}, picture);
        }
    }

    void viewport_panel::draw_view_options(editor_context &context, const kit::rect &disc, bool twoD) {
        auto &uiKit = kit::require_kit();
        const auto &tokens = uiKit.tokens();
        const auto px = [&](f32 logical) { return std::round(logical * tokens.scale); };
        constexpr std::string_view MENU = "axis.options.menu";
        constexpr std::string_view NAME = "View Options";
        // The diagonal is the closest a ball can come to this corner. Keep its whole hit square free.
        const f32 reach = VIEW_AXES_REACH * (disc.width() / VIEW_AXES_DIAMETER);
        const f32 away = std::ceil(reach / std::sqrt(2.0f) + px(VIEW_AXES_BALL) * 0.5f);
        const auto target = kit::rect::at(disc.centre() + math::vec2(away), math::vec2(std::max(16.0f, px(16.0f))));
        {
            kit::widget_scope arrow("axis.options", target, {.kind = kit::widget_kind::BUTTON, .focusable = false});
            kit::detail::pointer_cursor(arrow);
            uiKit.record().append_text(arrow.record_index(), NAME);
            if (arrow.pressed()) {
                mNavigation->optionsMoment = context.moment();
                if (!context.viewed_prefab()) {
                    mNavigation->optionsCamera = view_placement::alignment_target(context);
                    const auto choice = play_placement::choose(context);
                    mNavigation->optionsStart = choice.has_value() ? choice.value() : play_placement::target{};
                }
                kit::open_popup(MENU);
            }
            const auto edge = kit::is_popup_open(MENU) ? kit::colour_token::ACCENT :
              arrow.hovered() || arrow.held() ? kit::colour_token::STRONG : kit::colour_token::LINE;
            arrow.describe(kit::colour_token::OVERLAY, edge, kit::colour_token::CLEAR, kit::type_role::BODY);
            if (arrow.visible()) {
                const auto corner = disc.max - math::vec2(px(2.0f));
                const std::array<math::vec2, 3> points = {
                    corner - math::vec2(0.0f, px(9.0f)), corner, corner - math::vec2(px(9.0f), 0.0f),
                };
                arrow.paint().polygon(points, kit::colour_token::OVERLAY, edge);
            }
        }
        (void) kit::tooltip(NAME);
        const auto right = disc.max + math::vec2(0.0f, px(5.0f));
        const kit::rect anchor{math::vec2(right.x - px(260.0f), disc.min.y), right};
        const kit::popup_menu popup(MENU, {.anchor = anchor, .alignRight = true});
        auto &settings = panel_settings(context);
        if (!popup.open()) {
            if (mNavigation->sizeBeforeDrag) {
                settings.sceneIconSize = *mNavigation->sizeBeforeDrag;
                mNavigation->sizeBeforeDrag.reset();
            }
            return;
        }
        const auto save = [&](auto field) {
            if (context.viewed_prefab() || !context.keeps_column_widths()) {
                return;
            }
            const auto &folder = context.user_config_directory();
            const auto written = update_user_settings(folder, [&](editor_user_settings &state) {
                state.*field = settings.*field;
            });
            if (!written.has_value() && !folder.empty() && !std::exchange(mOptionsSaveWarned, true)) {
                CONJURE_LOG_WARN(LOG_EDITOR, "{}", support::failure_text(
                  "Couldn't save View Options.", written.get_error().message(), support::SESSION_CHOICE
                ));
            }
        };
        const auto toggle = [&](std::string_view key, std::string_view label, bool editor_user_settings::*field) {
            if (kit::menu_item(key, {.label = label, .checked = settings.*field})) {
                settings.*field = !(settings.*field);
                save(field);
            }
        };
        // Use the menu items' inset for the headings, labels and right edges of both fields.
        const auto row = [&](f32 height) {
            const f32 inset = tokens.px(kit::metric::PAD_CONTROL);
            return kit::rect::at(kit::layout_cursor(), math::vec2(px(252.0f), px(height))).inset(inset, 0.0f);
        };
        const auto caption = [&](std::string_view title, kit::rect area) {
            area.max.x = area.min.x + px(100.0f);
            kit::label({.text = title, .role = kit::type_role::CONTROL}, area);
        };
        const auto heading = [&](std::string_view title) {
            kit::label({.text = title, .role = kit::type_role::CAPTION, .colour = kit::colour_token::MUTED},
              row(20.0f));
        };
        const auto field = [&](const kit::rect &area, f32 width) {
            const f32 height = tokens.px(kit::metric::CONTROL_TINY);
            const f32 y = kit::centre_in(area.min.y, area.height(), height);
            return kit::rect::at(math::vec2(area.max.x - px(width), y), math::vec2(px(width), height));
        };
        heading("Scene View");
        {
            const kit::disabled_scope locked(twoD);
            toggle("axis.smooth", "Smooth View Change", &editor_user_settings::smoothViewChange);
            toggle("axis.ortho", "Ortho on Axis Select", &editor_user_settings::orthoOnAxisSelect);
            const auto area = row(28.0f);
            caption("Field of View", area);
            const kit::layout_guard keep;
            f32 angle = math::degrees(panel_camera(context).vertical_fov());
            const auto edit = kit::number_field("axis.fov", angle, {
                .speed = 0.25, .minimum = 1.0, .maximum = 179.0, .unit = "°", .rounded = true,
              }, field(area, 62.0f));
            if (!twoD && (edit.changed || edit.cancelled || edit.committed)) {
                if (auto *view = context.viewed_prefab()) {
                    view->camera.set_vertical_fov(math::radians(angle));
                } else {
                    support::fire_command(context, "view.set_camera", core::json::object({{"fov", angle}}));
                }
            }
        }
        if (context.viewed_prefab()) {
            (void) kit::menu_item("camera_to_view", {.label = "Set Game Camera to This View", .enabled = false});
            (void) kit::tooltip(prefab_panel_notice(context));
            (void) kit::menu_item("play_from_here", {.label = "Play from Here", .enabled = false});
            (void) kit::tooltip(prefab_panel_notice(context));
        } else if (context.moment() == mNavigation->optionsMoment) {
            entity_menu::draw_camera_action(context, mNavigation->optionsCamera,
              view_placement::alignment_target(context));
            const auto choice = play_placement::choose(context);
            const bool same = choice.has_value() && choice.value() == mNavigation->optionsStart;
            const bool play = kit::menu_item("play_from_here", {.label = "Play from Here", .enabled = same});
            if (!choice.has_value()) {
                (void) kit::tooltip(choice.get_error().message());
            } else if (!same) {
                (void) kit::tooltip("The start object changed. Open the menu again.");
            } else {
                (void) kit::tooltip(std::format("Places {} for this Play. Scripts can move it.",
                  play_placement::name_of(context, choice.value())));
                if (play) {
                    support::start_play_from_here(context);
                }
            }
        } else {
            kit::close_current_popup();
        }
        kit::menu_separator();
        heading("Icons");
        toggle("axis.fixed", "Same Size at Any Distance", &editor_user_settings::sameSizeIcons);
        const auto area = row(28.0f);
        caption("Icon Size", area);
        const kit::layout_guard keep;
        const auto number = field(area, 58.0f);
        const auto end = number.min.x - px(12.0f);
        const auto start = end - px(54.0f);
        const kit::rect track{math::vec2(start - px(6.0f), number.min.y), math::vec2(end + px(6.0f), number.max.y)};
        if (slide_icon_size(settings.sceneIconSize, track, start, end)) {
            save(&editor_user_settings::sceneIconSize);
        }
        i32 size = static_cast<i32>(settings.sceneIconSize);
        const auto edit = kit::number_field("axis.size", size, {
            .speed = 1.0, .minimum = 25.0, .maximum = 300.0, .unit = "%",
          }, number);
        if (edit.changed || edit.cancelled || edit.committed) {
            settings.sceneIconSize = static_cast<u32>(size);
            if (edit.committed) {
                save(&editor_user_settings::sceneIconSize);
            }
        }
    }

    bool viewport_panel::slide_icon_size(u32 &size, const kit::rect &track, f32 start, f32 end) {
        kit::widget_scope slider("axis.slider", track, {.focusable = false});
        kit::detail::pointer_cursor(slider);
        kit::require_kit().record().append_text(slider.record_index(), "Icon Size");
        auto &original = mNavigation->sizeBeforeDrag;
        bool commit = false;
        if (kit::application_focus_lost() || kit::key_pressed(platform::key::ESCAPE)) {
            if (original) {
                size = *original;
                original.reset();
            }
        } else if (original || (slider.held() && kit::mouse_clicked(kit::mouse_button::LEFT))) {
            if (!original) {
                original = size;
            }
            if (const auto mouse = kit::mouse_position()) {
                const f32 ratio = std::clamp((mouse->x - start) / (end - start), 0.0f, 1.0f);
                size = static_cast<u32>(std::round(25.0f + 275.0f * ratio));
            }
            if (!slider.held()) {
                commit = *original != size;
                original.reset();
            }
        }
        if (slider.visible()) {
            const auto paint = slider.paint();
            const f32 scale = paint.tokens().scale;
            const f32 y = track.centre().y;
            const f32 fraction = (static_cast<f32>(size) - 25.0f) / 275.0f;
            const math::vec2 knob(start + (end - start) * fraction, y);
            paint.line({start, y}, {end, y}, kit::colour_token::CONTROL_LINE, 4.0f * scale);
            paint.line({start, y}, knob, kit::colour_token::ACCENT, 4.0f * scale);
            paint.dot(knob, 12.0f * scale, kit::colour_token::STRONG);
        }
        return commit;
    }

    void viewport_panel::draw_view_axes(editor_context &context, const kit::rect &picture) {
        kit::kit_context &kit = kit::require_kit();
        const kit::token_set &tokens = kit.tokens();
        const editor_camera &camera = panel_camera(context);
        const view_axes_layout layout = arrange_view_axes(camera.view_matrix(), picture, tokens);
        // The disc's balls turn the 3D camera to look along their axis; the 2D view's camera only looks down Z.
        const bool snaps = panel_mode(context) == editor_context::view_mode::THREE_D;
        const kit::layout_guard layoutState;
        {
            kit::widget_scope disc(VIEW_AXES_KEY, layout.disc, passive_options(kit::widget_kind::OVERLAY));
            disc.describe(
              kit::colour_token::OVERLAY,
              kit::colour_token::LINE,
              kit::colour_token::AXIS_WIDGET_TEXT,
              kit::type_role::AXIS
            );
            if (disc.visible()) {
                const kit::painter paint = disc.paint();
                const f32 diameter = layout.disc.width();
                paint.dot(layout.centre, diameter, kit::colour_token::OVERLAY);
                // An edge in line keeps the disc apart from an empty backdrop of its colour (High contrast's black).
                paint.circle(layout.centre, diameter, kit::colour_token::LINE);
                // The letters are drawn, not recorded: a ball's accessible name is its action.
                const kit::painter letters = kit::painter::window();
                for (const u8 index : layout.drawOrder) {
                    const view_axis &axis = layout.axes[index];
                    const kit::colour_token colour = axis_token(axis.axis);
                    if (axis.endOn) {
                        paint.dot(layout.centre, layout.endDot, colour);
                        continue;
                    }
                    paint.line(layout.centre, axis.tip, colour, layout.line);
                    paint.dot(axis.tip, layout.ball, colour);
                    const kit::rect ball = ball_area(axis, layout);
                    letters.text_in(
                      kit::type_role::AXIS,
                      ball,
                      kit::colour_token::AXIS_WIDGET_TEXT,
                      axis_letter(axis.axis),
                      kit::text_align::CENTRE
                    );
                }
            }
        }
        draw_view_options(context, layout.disc, !snaps);
        if (!snaps) {
            return;
        }
        // The balls take the pointer nearest first: where two overlap, ImGui hovers the item submitted first, which
        // must be the ball drawn on top (drawOrder is farthest first).
        for (auto order = layout.drawOrder.rbegin(); order != layout.drawOrder.rend(); ++order) {
            const view_axis &axis = layout.axes[*order];
            const std::string_view key = axis.endOn ? "axis.flip" : axis_key(axis.axis);
            const std::string_view name = axis.endOn ? "View from the opposite side" : axis_name(axis.axis);
            const kit::rect ball = ball_area(axis, layout);
            kit::widget_options options = {};
            options.kind = kit::widget_kind::BUTTON;
            options.focusable = false;
            bool pressed = false;
            {
                kit::widget_scope scope(key, ball, options);
                kit::detail::pointer_cursor(scope);
                kit.record().append_text(scope.record_index(), name);
                scope.describe(
                  axis_token(axis.axis),
                  scope.held() ? kit::colour_token::STRONG : kit::colour_token::CLEAR,
                  kit::colour_token::AXIS_WIDGET_TEXT,
                  kit::type_role::AXIS
                );
                // Under the pointer a ring in strong, wider while held: the ball itself keeps its axis's colour.
                if (scope.visible() && (scope.shows(kit::item_state_flags::HOVERED) || scope.held())) {
                    const kit::metric width = scope.held() ? kit::metric::OVERLINE : kit::metric::LINE_WIDTH;
                    const f32 ring = tokens.px(width);
                    scope.paint().circle(
                      axis.tip, axis.endOn ? layout.endDot : layout.ball, kit::colour_token::STRONG, ring
                    );
                }
                pressed = scope.pressed();
            }
            (void) kit::tooltip(name);
            if (pressed) {
                const auto &settings = panel_settings(context);
                panel_camera(context).start_axis_turn(
                  axis_direction(axis.axis), axis.endOn, settings.smoothViewChange, settings.orthoOnAxisSelect
                );
            }
        }
    }

    std::optional<math::vec2> viewport_panel::context_click(editor_context &context, bool hovered) {
        constexpr auto RIGHT = kit::mouse_button::RIGHT;
        const auto mouse = kit::mouse_position();
        if (mCameraDrag == camera_drag::ORBIT || !mouse || !context.has_scene() ||
          (mNavigation->flying && (mNavigation->moved || mNavigation->consumed)) ||
          kit::application_focus_lost() || kit::any_modal_open() ||
          kit::key_pressed(platform::key::ESCAPE) || mBox != nullptr || mGizmo.is_dragging()) {
            mRightPress.reset();
            return std::nullopt;
        }
        // A menu blocks normal hover until dismissal. Check the uncovered window now, since the
        // pointer might already have left the picture by the first frame of a drag.
        if (kit::mouse_clicked(RIGHT)) {
            const bool behindPopup = kit::any_popup_open() && (!mMenuOpen || context.moment() == mMenuMoment) &&
              kit::rect::at(mRectMin, mRectSize).contains(*mouse) && kit::window_hovered_for_context_press();
            if (mCameraDrag != camera_drag::RIGHT_BUTTON && !behindPopup) {
                mRightPress.reset();
                return std::nullopt;
            }
            mRightPress = right_press{.point = *mouse, .closesPopup = behindPopup};
            mMenuMoment = context.moment();
        } else if (kit::any_popup_open()) {
            mRightPress.reset();
        }
        if (!mRightPress.has_value()) {
            return std::nullopt;
        }
        // Test the release position too. A press can move and release between two draws, or drag back to
        // where it began. Once a drag has won the gesture it cannot turn back into a click.
        if (context.moment() != mMenuMoment || kit::mouse_dragging(RIGHT) ||
          glm::distance(*mouse, mRightPress->point) >= kit::mouse_drag_threshold()) {
            mRightPress.reset();
        } else if (!kit::mouse_down(RIGHT)) {
            const bool released = kit::mouse_released(RIGHT) || mRightPress->released;
            if (released && !hovered && mRightPress->closesPopup && !mRightPress->released) {
                // The popup the press closed kept the hover from the picture until this frame. A button let go
                // this soon asks once more in the next one, when what lies under the pointer is known.
                mRightPress->released = true;
                return std::nullopt;
            }
            mRightPress.reset();
            if (hovered && released) {
                return mouse;
            }
        }
        return std::nullopt;
    }

    void viewport_panel::update_context_menu(editor_context &context, bool hovered) {
        constexpr std::string_view MENU = "scene_context";
        if (const auto click = context_click(context, hovered)) {
            const auto uv = (*click - mRectMin) / mRectSize;
            const auto hit = pick_target(context, uv);
            if (hit.has_value()) {
                mMenuTarget = *hit;
                mNavigation->menuUv = uv;
                mNavigation->menuClipboard = object_clipboard::menu_clipboard(context);
                const bool twoD = context.current_view_mode() == editor_context::view_mode::TWO_D;
                const auto location = placement_position(context, uv, twoD, mGizmo);
                mMenuPosition = location.point;
                mMenuSupported = location.supported;
                if (!hit->is_null() && !context.selection().contains(*hit)) {
                    context.selection().set(std::array{*hit});
                    context.selection().rebuild(context.scene());
                }
                mNavigation->menuCamera = hit->is_null() ? ecs::entity{} : context.scene().find_guid(*hit);
                mMenuAnchor = kit::rect{*click, *click};
                // The press may have closed a menu of another panel, which left the keyboard there. The Scene keeps it
                // after this menu, never Assets.
                kit::focus_window();
                kit::open_popup(MENU);
            }
        }
        const kit::popup_menu menu(MENU, {.anchor = mMenuAnchor});
        mMenuOpen = menu.open();
        if (!mMenuOpen) {
            return;
        }
        bool paste = false;
        const auto clipboard = mNavigation->menuClipboard;
        if (!context.has_scene() || context.moment() != mMenuMoment || kit::application_focus_lost()) {
            kit::close_current_popup();
        } else if (mMenuTarget.is_null()) {
            if (kit::menu_item("create_empty", {.label = "Create empty"})) {
                mRequestReveal = entity_menu::create(context, {}, mMenuPosition);
            }
            if (entity_menu::draw_kinds(context, {}, mMenuPosition, mMenuSupported)) {
                mRequestReveal = true;
            }
            paste = object_clipboard::draw_menu(context, clipboard);
        } else {
            const auto result = entity_menu::draw(
              context, mMenuTarget, mNavigation->menuCamera, clipboard, mMenuPosition, mMenuSupported
            );
            mRequestRename = result.rename;
            mRequestReveal = result.created;
            paste = result.paste;
        }
        if (paste) {
            // Recheck the surface under the original click. Unlike Create, Paste places the pivot on the hit.
            const bool twoD = context.current_view_mode() == editor_context::view_mode::TWO_D;
            const auto location = placement_position(context, mNavigation->menuUv, twoD, mGizmo);
            mRequestReveal = object_clipboard::paste(context, {.position = location.point}, twoD, clipboard);
        }
    }

    void viewport_panel::handle_tool_shortcuts() {
        // Q, W, E and R pick the gizmo operation (Select, Move, Rotate, Scale; editor UX round 2, item 1 added Q) while
        // the panel is focused or under the cursor, unless a text field has the keyboard (typing a name in the
        // inspector must not switch tools). Not during a gizmo drag or a box: each keeps the tool it began with, and
        // the key pressed with the button down is a slip. With a modifier the key is someone else's shortcut.
        if (mGizmo.is_dragging() || mBox != nullptr) {
            return;
        }
        if ((!kit::window_focused() && !kit::window_hovered()) || kit::text_input_active()) {
            return;
        }
        if (kit::key_chord_pressed(platform::key::Q)) {
            mGizmo.set_operation(gizmo_operation::SELECT);
        }
        if (kit::key_chord_pressed(platform::key::W)) {
            mGizmo.set_operation(gizmo_operation::TRANSLATE);
        }
        if (kit::key_chord_pressed(platform::key::E)) {
            mGizmo.set_operation(gizmo_operation::ROTATE);
        }
        if (kit::key_chord_pressed(platform::key::R)) {
            mGizmo.set_operation(gizmo_operation::SCALE);
        }
    }

    void viewport_panel::begin_orbit(editor_context &context, bool right) {
        mCameraDrag = camera_drag::ORBIT;
        mNavigation->moment = context.moment();
        mNavigation->rightOrbit = right;
        panel_camera(context).cancel_axis_turn();
        const f32 aspect = context.viewed_prefab() ? mRectSize.x / mRectSize.y : context.viewport_aspect();
        mNavigation->pivot = panel_camera(context).orbit_pivot(aspect);
        mRightPress.reset();
        kit::claim_alt_drag();
    }

    void viewport_panel::end_navigation(editor_context &context) {
        // Also called when a hidden panel or a closing workspace will no longer see a release.
        if (mLightHandles != nullptr) {
            mLightHandles->end_drag(context);
        }
        mCameraDrag = camera_drag::NONE;
        if (std::exchange(mNavigation->flying, false)) {
            context.set_scene_flying(false);
            mNavigation->release(context);
            mNavigation->save(context);
        }
    }

    void viewport_panel::handle_camera_input(editor_context &context, bool hovered, bool surfaceActive) {
        using kit::mouse_button;
        using platform::key_modifier_flags;
        auto &nav = *mNavigation;
        auto &camera = panel_camera(context);
        const bool twoD = panel_mode(context) == editor_context::view_mode::TWO_D;
        const auto *window = context.engine_context().window;
        // Game can change the platform mode between any two input samples. A refused lock still
        // leaves us flying with a visible pointer, but a mode change hands it back to Game.
        const auto expected = nav.captured ? platform::cursor_mode::DISABLED : platform::cursor_mode::NORMAL;
        const bool lost = nav.flying && window != nullptr && window->current_cursor_mode() != expected;
        const bool cancel = lost || kit::application_focus_lost() || kit::key_pressed(platform::key::ESCAPE) ||
          kit::any_popup_open() || (window != nullptr && !window->is_focused());
        const bool held = kit::mouse_down(mouse_button::RIGHT);
        const math::vec2 delta = kit::mouse_delta();
        const auto modifiers = kit::modifiers_held();
        nav.chipSeconds = std::max(nav.chipSeconds - kit::frame_seconds(), 0.0f);
        if (mCameraDrag == camera_drag::ORBIT) {
            const auto button = nav.rightOrbit ? mouse_button::RIGHT : mouse_button::LEFT;
            if (cancel || twoD || !kit::mouse_down(button)) {
                end_navigation(context);
            } else if (kit::mouse_dragging(button)) {
                camera.orbit_around(
                  nav.pivot, -delta.x * ORBIT_RADIANS_PER_PIXEL, delta.y * ORBIT_RADIANS_PER_PIXEL
                );
            }
            return;
        }
        // A field drawn before the press can request text input for one more frame.
        const bool text = kit::text_input_active();
        nav.leavingText = nav.leavingText && text;
        if (nav.flying && (cancel || !held || !kit::window_focused() || (text && !nav.leavingText))) {
            if (held || cancel) {
                mRightPress.reset();
            }
            end_navigation(context);
            return;
        }
        if ((mCameraDrag == camera_drag::RIGHT_BUTTON && !held) ||
          (mCameraDrag == camera_drag::MIDDLE_BUTTON && !kit::mouse_down(mouse_button::MIDDLE))) {
            mCameraDrag = camera_drag::NONE;
        }
        if (mCameraDrag == camera_drag::NONE && !cancel) {
            // A press dismissing a popup may first move outside the picture. context_click verified
            // the actual window under that press while the popup still blocked ordinary hover.
            const bool afterMenu = mRightPress && context.moment() == mMenuMoment && held;
            const bool rightPress = hovered && kit::mouse_clicked(mouse_button::RIGHT);
            if ((rightPress || afterMenu) && !dragged_asset().has_value()) {
                if (twoD) {
                    mCameraDrag = camera_drag::RIGHT_BUTTON;
                } else if ((window == nullptr || window->current_cursor_mode() == platform::cursor_mode::NORMAL) &&
                  (context.play().is_editing() || kit::window_focused())) {
                    kit::focus_window();
                    if (has_flag(modifiers, key_modifier_flags::ALT)) {
                        begin_orbit(context, true);
                        return;
                    }
                    camera.cancel_axis_turn();
                    mCameraDrag = camera_drag::RIGHT_BUTTON;
                    nav.flying = true;
                    nav.leavingText = text;
                    nav.moved = false;
                    nav.consumed = false;
                    nav.press = afterMenu ? mRightPress->point : kit::mouse_position().value_or(mRectMin);
                    nav.moment = context.moment();
                    context.set_scene_flying(true);
                    for (usize i = 0; i < nav.KEYS.size(); ++i) {
                        nav.blocked[i] = kit::key_down(nav.KEYS[i]) && !kit::key_pressed(nav.KEYS[i]);
                    }
                }
            } else if (hovered && kit::mouse_clicked(mouse_button::MIDDLE)) {
                camera.cancel_axis_turn();
                mCameraDrag = camera_drag::MIDDLE_BUTTON;
            }
        }
        if (nav.flying) {
            kit::capture_input();
            mNavigationKeys = true;
            std::array<f32, scene_navigation::KEYS.size()> axes = {};
            for (usize i = 0; i < nav.KEYS.size(); ++i) {
                const bool down = kit::key_down(nav.KEYS[i]);
                nav.blocked[i] = nav.blocked[i] && down && !kit::key_pressed(nav.KEYS[i]);
                if (down && !nav.blocked[i]) {
                    nav.consumed = true;
                    axes[i] = 1.0f;
                }
            }
            const f32 notches = kit::mouse_wheel();
            if (notches != 0.0f) {
                const auto speed = editor_camera::wheel_speed(nav.speed, notches);
                nav.changed = nav.changed || speed != nav.speed;
                nav.speed = speed;
                nav.chipSeconds = 1.0f;
                nav.consumed = true;
            }
            if (has_flag(modifiers, key_modifier_flags::CONTROL) || has_flag(modifiers, key_modifier_flags::ALT) ||
              has_flag(modifiers, key_modifier_flags::SUPER)) {
                return;
            }
            editor_camera::flight motion = {};
            if (kit::mouse_dragging(mouse_button::RIGHT)) {
                motion.look = math::vec2(delta.x, -delta.y) * ORBIT_RADIANS_PER_PIXEL;
            }
            motion.axes = math::vec3(axes[0] - axes[1], axes[2] - axes[3], axes[4] - axes[5]);
            motion.speed = nav.speed;
            motion.seconds = kit::frame_seconds();
            motion.boost = has_flag(modifiers, key_modifier_flags::SHIFT);
            if (motion.axes != math::vec3(0.0f) || motion.look != math::vec2(0.0f)) {
                nav.capture(context);
                camera.fly(motion);
            }
            return;
        }
        if (!hovered && !surfaceActive && mCameraDrag == camera_drag::NONE) {
            return;
        }
        const f32 unitsPerPixel = camera.world_units_per_pixel(mRectSize.y);
        if (twoD && mCameraDrag == camera_drag::RIGHT_BUTTON && kit::mouse_dragging(mouse_button::RIGHT)) {
            camera.pan(math::vec2(-delta.x * unitsPerPixel, delta.y * unitsPerPixel));
        }
        if (mCameraDrag == camera_drag::MIDDLE_BUTTON && kit::mouse_dragging(kit::mouse_button::MIDDLE)) {
            camera.pan(math::vec2(-delta.x * unitsPerPixel, delta.y * unitsPerPixel));
        }
        const f32 wheel = kit::mouse_wheel();
        if (std::abs(wheel) > 0.0f) {
            camera.zoom(std::pow(ZOOM_PER_WHEEL_TICK, wheel));
        }
        // F frames the selection unless a text field has the keyboard (an F typed into the inspector is a letter).
        if (context.viewed_prefab()) {
            return;
        }
        if (!mWorkspaceShortcuts && kit::key_pressed(platform::key::F, true) && !kit::text_input_active() &&
          !kit::any_modal_open() && context.has_scene()) {
            support::fire_command(context, "view.focus", core::json::document::object());
        }
    }
}
