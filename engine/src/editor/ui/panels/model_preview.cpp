#include "editor/ui/panels/model_preview.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

#include "editor/core/overlay_shapes.h"
#include "editor/core/scene_view.h"
#include "editor/ui/scene_overlays.h"
#include "engine/subsystems/renderer_components.h"

#include "conjure/editor/editor_context.h"

#include "conjure/assets/asset_manager.h"
#include "conjure/core/image.h"
#include "conjure/renderer/material_asset.h"
#include "conjure/renderer/mesh_asset.h"
#include "conjure/renderer/render_scene.h"
#include "conjure/scene/components.h"

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/physics/collision_mesh_asset.h"
    #include "conjure/physics/components.h"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        // A model with more points than this is framed by its box, so Fit keeps up with a window being resized.
        constexpr usize MOST_FIT_POINTS = 1000000;
    }

    void model_camera::fit(const math::aabb &box, f32 aspect, std::span<const model_instance> parts) {
        const math::vec3 centre = box.center();
        const auto back = glm::normalize(math::vec3(-0.72f, 0.56f, 0.86f));
        camera.set_vertical_fov(0.7f);
        camera.set_look_at(back, math::vec3(0));
        const auto basis = math::mat3(camera.view_matrix());
        const f32 slope = std::tan(camera.vertical_fov() * 0.5f);
        f32 distance = 0.02f;
        // Every point at its own depth, including the end nearest the eye.
        const auto show = [&](const math::vec3 &point) {
            const auto local = basis * (point - centre);
            const f32 radius = std::max(std::abs(local.x) / std::max(0.001f, aspect), std::abs(local.y));
            distance = std::max(distance, local.z + 1.12f * radius / slope);
        };
        usize points = 0;
        for (const model_instance &part : parts) {
            const auto *mesh = part.surface.mesh.get();
            points += mesh ? mesh->streams().positions.size() : 0;
        }
        if (points == 0 || points > MOST_FIT_POINTS) {
            for (const auto &corner : box.corners()) {
                show(corner);
            }
        } else {
            for (const model_instance &part : parts) {
                if (const auto *mesh = part.surface.mesh.get()) {
                    for (const math::vec3 &point : mesh->streams().positions) {
                        show(math::vec3(part.matrix * math::vec4(point, 1.0f)));
                    }
                }
            }
        }
        camera.set_look_at(centre + back * distance, centre);
        camera.set_planes(std::min(0.05f, distance * 0.001f), distance * 100.0f);
        fitting = true;
    }

    void model_camera::move(math::vec2 delta, bool middle, f32 height, f32 wheel) {
        if (delta != math::vec2(0)) {
            if (middle) {
                camera.pan(math::vec2(-delta.x, delta.y) * camera.world_units_per_pixel(height));
            } else {
                camera.orbit(-delta.x * 0.005f, delta.y * 0.005f);
            }
            fitting = false;
        }
        if (wheel != 0) {
            const auto distance = glm::distance(camera.position(), camera.target());
            const f32 zoom = std::pow(0.85f, wheel);
            if (zoom < 1.0f || distance * zoom < camera.far_plane() * 0.5f) {
                camera.zoom(zoom);
                fitting = false;
            }
        }
    }

    namespace {
        [[nodiscard]] f32 model_span(const math::aabb &bounds) {
            const auto size = bounds.size();
            return std::max({size.x, size.y, size.z, 0.01f});
        }

        // The ground loses itself in the dark away from the model, and its lines in the ground, so that no far line
        // breaks up into dots. Distances from the model's centre, in its largest measure.
        constexpr f32 GROUND_NEAR = 1.0f;
        constexpr f32 GROUND_FAR = 2.6f;
        constexpr f32 GROUND_DARK = 0.45f;
        constexpr std::array<f32, 15> GROUND_CUTS = {
          -6.0f, -GROUND_FAR, -2.2f, -1.8f, -1.4f, -GROUND_NEAR, -0.5f, 0.0f,
          0.5f, GROUND_NEAR, 1.4f, 1.8f, 2.2f, GROUND_FAR, 6.0f
        };

        // The colour of the ground at a place of it, 'line' times as light where a line is.
        [[nodiscard]] math::vec4 ground_colour(f32 x, f32 z, f32 line) {
            constexpr math::vec3 GROUND_COLOUR(0.15f, 0.188f, 0.256f);
            const f32 away = glm::smoothstep(GROUND_NEAR, GROUND_FAR, std::hypot(x, z));
            return {GROUND_COLOUR * glm::mix(1.0f, GROUND_DARK, away) * glm::mix(line, 1.0f, away), 1.0f};
        }

        // Inset strips belong to the ground mesh. The model occludes them and casts
        // its shadow over them, even where the surface meets the floor.
        void model_strip(renderer::mesh_geometry &mesh, f32 left, f32 right, f32 front, f32 back, f32 line) {
            const auto first = static_cast<u32>(mesh.positions.size());
            mesh.positions.insert(mesh.positions.end(), {
              {left, 0, front}, {right, 0, front}, {right, 0, back}, {left, 0, back}
            });
            mesh.normals.insert(mesh.normals.end(), 4, math::vec3(0, 1, 0));
            mesh.colours.insert(mesh.colours.end(), {
              ground_colour(left, front, line), ground_colour(right, front, line),
              ground_colour(right, back, line), ground_colour(left, back, line)
            });
            mesh.indices.insert(mesh.indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
        }

        // Use the same edge walk and budget as Scene, including edges off screen.
        class model_edge_list final : public overlay_line_sink {
            private:
                std::vector<model_line> &mLines;

            public:
                explicit model_edge_list(std::vector<model_line> &lines) : mLines(lines) {}

                bool line(const math::vec3 &a, const math::vec3 &b, overlay_mark) override {
                    if (mLines.size() >= MAX_OVERLAY_LINES) {
                        return false;
                    }
                    mLines.push_back({a, b});
                    return true;
                }

                bool sees(const math::aabb &) const override {
                    return true;
                }
        };
    }

    model_preview::model_preview(editor_context &context) : world(context.components()) {}

    model_preview::~model_preview() {
        if (mRenderer && mGround.is_valid()) {
            mRenderer->release_mesh(mGround);
        }
    }

    void model_preview::hold(editor_context &context, assets::asset_id id) {
        auto handle = context.assets()->make_handle(id);
        const auto version = handle.version();
        mParts.push_back({std::move(handle), version});
    }

    bool model_preview::changed() const {
        return std::ranges::any_of(mParts, [](const watch &part) {
            return part.handle.version() != part.version;
        });
    }

    bool model_preview::place(const renderer::mesh_renderer_component &surface, const math::mat4 &matrix) {
        const auto entity = world.create_entity();
        return entity && world.add(*entity, surface) && world.add(*entity, scene::render_world_transform{matrix});
    }

    bool model_preview::build(editor_context &context, const renderer::model_asset &model,
      std::string_view source, std::string_view collision) {
        // The primary load brings in its declared dependencies. Retain their slots,
        // never pointers to their payloads across a publication or a hot reload.
        materials = model.materials().size();
        mWaitingMeshes.assign(model.meshes().begin(), model.meshes().end());
        mWaitingMaterials.assign(model.materials().begin(), model.materials().end());
        for (const auto id : model.materials()) {
            hold(context, id);
            if (const auto *material = mParts.back().handle.get<renderer::material_asset>()) {
                for (const auto &texture : material->desc().textures) {
                    if (!texture.id().is_null()) {
                        hold(context, texture.id());
                    }
                }
            }
        }
        for (const auto id : model.meshes()) {
            hold(context, id);
        }
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        mConvex = collision == "simplified";
        if (mConvex || collision == "exact") {
            for (usize index = 0; index < model.meshes().size(); ++index) {
                const auto path = std::format("{}#collision/{}", source, index);
                const auto part = context.asset_database()->find_by_path(path);
                auto &shape = mShapes.emplace_back();
                if (part && context.asset_database()->type_of(*part) ==
                  assets::asset_type_traits<physics::collision_mesh_asset>::id()) {
                    shape = context.assets()->load(*part);
                    hold(context, *part);
                }
            }
        }
#else
        (void) source;
        (void) collision;
#endif
        std::vector<math::mat4> matrices = {};
        matrices.reserve(model.nodes().size());
        for (const auto &node : model.nodes()) {
            const auto local = node.localTransform.to_matrix();
            matrices.push_back(node.parent == renderer::INVALID_INDEX ? local : matrices[node.parent] * local);
            if (node.mesh == renderer::INVALID_INDEX) {
                continue;
            }
            auto &part = instances.emplace_back();
            part.matrix = matrices.back();
            part.meshIndex = node.mesh;
            part.surface.mesh = context.assets()->bind<renderer::mesh_asset>(model.meshes()[node.mesh]);
            const auto *mesh = part.surface.mesh.get();
            if (!mesh) {
                return false;
            }
            for (usize slot = 0; slot < node.materials.size(); ++slot) {
                const u32 index = node.materials[slot];
                if (index != renderer::INVALID_INDEX) {
                    part.surface.materials[slot] = context.assets()->bind<renderer::material_asset>(
                      model.materials()[index]
                    );
                }
            }
            triangles += mesh->triangle_count();
            bounds.expand(mesh->bounds().transformed(part.matrix));
            if (!place(part.surface, part.matrix)) {
                return false;
            }
        }
        if (!bounds.is_valid() || !std::isfinite(glm::length(bounds.size()))) {
            return false;
        }

        // The sun from the left, and a weak blue light without shadows on the faces that are turned away from it.
        renderer::light_component sun = {};
        sun.lightData.type = renderer::light_type::DIRECTIONAL;
        sun.lightData.direction = glm::normalize(math::vec3(0.72f, -0.85f, 0.12f));
        sun.lightData.intensity = 4.5f;
        sun.lightData.castsShadows = true;
        auto fill = sun;
        fill.lightData.direction = glm::normalize(math::vec3(-0.1f, -0.35f, -0.9f));
        fill.lightData.colour = math::vec3(0.32f, 0.52f, 1.0f);
        fill.lightData.intensity = 1.8f;
        fill.lightData.castsShadows = false;
        for (const auto &light : {sun, fill}) {
            const auto lamp = world.create_entity();
            if (!lamp || !world.add(*lamp, light) || !world.add(*lamp, scene::render_world_transform{})) {
                return false;
            }
        }

        // A private GPU mirror. This id never enters the project's asset database.
        mFloor = assets::asset_id::generate();
        renderer::mesh_renderer_component floor = {};
        floor.mesh = assets::asset_ref<renderer::mesh_asset>(mFloor);
        floor.castsShadows = false;
        // With no CPU slot, extraction needs explicit bounds to keep the ground
        // in view when the model is far from the origin.
        const auto base = world.create_entity();
        const auto centre = bounds.center();
        const f32 span = model_span(bounds);
        const auto offset = math::vec3(centre.x, bounds.min.y, centre.z);
        const auto extent = math::vec3(6, 0.001f, 6) * span;
        const scene::local_bounds box = {{offset - extent, offset + extent}};
        return base && world.add(*base, floor) && world.add(*base, scene::render_world_transform{}) &&
          world.add(*base, box);
    }

    renderer::render_view model_view(const editor_camera &camera) {
        // What the ground is on screen where it ends (GROUND_DARK), so that its edge does not show.
        constexpr core::rgba8 BACKGROUND = {22, 29, 39, 255};
        constexpr f32 EXPOSURE = 1.0f;
        auto view = make_editor_camera_view(camera, {}, true);
        view.flags = renderer::view_flags::ISOLATED_SHADOWS;
        view.background = BACKGROUND;
        view.postProcess.exposure = renderer::exposure_mode::MANUAL;
        view.postProcess.exposureCompensation = EXPOSURE;
        view.settingsOverride = renderer::view_settings_override_flags::POST_PROCESS |
          renderer::view_settings_override_flags::SSAO;
        return view;
    }

    core::result<renderer::mesh_asset> model_ground(const math::aabb &bounds, bool grid) {
        renderer::mesh_geometry mesh = {};
        const f32 span = model_span(bounds);
        const auto centre = bounds.center();
        // Everything is laid out in spans round the model's centre first.
        const f32 step = std::pow(10.0f, std::floor(std::log10(span / 4))) / span;
        constexpr f32 HALF_LINE = 0.00075f;
        for (usize column = 1; column < GROUND_CUTS.size(); ++column) {
            for (usize row = 1; row < GROUND_CUTS.size(); ++row) {
                model_strip(
                  mesh, GROUND_CUTS[column - 1], GROUND_CUTS[column], GROUND_CUTS[row], GROUND_CUTS[row - 1], 1.0f
                );
            }
        }
        const usize floor = mesh.positions.size();
        const i32 lines = grid ? static_cast<i32>(GROUND_FAR / step) : -1;
        for (i32 line = -lines; line <= lines; ++line) {
            const f32 at = static_cast<f32>(line) * step;
            const f32 shade = line % 5 == 0 ? 2.1f : 1.5f;
            for (usize cut = 2; cut + 1 < GROUND_CUTS.size(); ++cut) {
                const f32 from = GROUND_CUTS[cut - 1];
                const f32 to = GROUND_CUTS[cut];
                model_strip(mesh, at - HALF_LINE, at + HALF_LINE, to, from, shade);
                model_strip(mesh, from, to, at + HALF_LINE, at - HALF_LINE, shade);
            }
        }
        for (usize index = 0; index < mesh.positions.size(); ++index) {
            const f32 gap = index < floor ? 0.0005f : 0.00025f;
            mesh.positions[index] = mesh.positions[index] * span +
              math::vec3(centre.x, bounds.min.y - span * gap, centre.z);
        }
        return renderer::mesh_asset::from_geometry(mesh, "Preview ground");
    }

    void model_preview::ground(renderer::renderer &instance, bool grid) {
        if (mGround.is_valid() && mGrid == grid) {
            return;
        }
        auto floor = model_ground(bounds, grid);
        if (floor) {
            mRenderer = &instance;
            mGround = instance.upload_mesh(mFloor, *floor);
            mWaitingMeshes.push_back(mFloor);
            mGrid = grid;
        }
    }

    bool model_preview::has_collision() const {
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        for (const auto &part : instances) {
            if (part.meshIndex < mShapes.size() && mShapes[part.meshIndex].get<physics::collision_mesh_asset>()) {
                return true;
            }
        }
#endif
        return false;
    }

    bool model_preview::uploads_changed(const renderer::renderer &instance) {
        // The manager may have published before the GPU finished. Drop each
        // settled upload from the watch, so idle tabs never poll the GPU cache.
        const auto meshes = std::erase_if(mWaitingMeshes, [&](const auto &id) {
            return instance.mesh_upload(id) != renderer::upload_state::PENDING;
        });
        const auto paints = std::erase_if(mWaitingMaterials, [&](const auto &id) {
            return instance.material_upload(id) != renderer::upload_state::PENDING;
        });
        return meshes != 0 || paints != 0;
    }

    bool model_preview::edges(bool collision, std::vector<model_line> &lines) const {
        lines.clear();
        model_edge_list sink(lines);
        for (const auto &part : instances) {
            if (!collision) {
                if (const auto *mesh = part.surface.mesh.get()) {
                    const auto &data = mesh->streams();
                    if (!emit_mesh(part.matrix, data.positions, data.indices, overlay_mark::OBJECT, sink)) {
                        return false;
                    }
                }
                continue;
            }
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
            if (part.meshIndex >= mShapes.size()) {
                continue;
            }
            const auto *shape = mShapes[part.meshIndex].get<physics::collision_mesh_asset>();
            if (!shape) {
                continue;
            }
            if (!mConvex) {
                if (!emit_mesh(part.matrix, shape->positions(), shape->indices(), overlay_mark::COLLIDER, sink)) {
                    return false;
                }
                continue;
            }
            const auto hull = physics::outline_convex_hull(*shape, physics::convex_collider{}.convexRadius);
            if (hull) {
                const auto corner = [&](u32 index) {
                    return math::vec3(part.matrix * math::vec4(hull->corners[index], 1));
                };
                for (const auto &edge : hull->edges) {
                    if (!sink.line(corner(edge[0]), corner(edge[1]), overlay_mark::COLLIDER)) {
                        return false;
                    }
                }
            }
#endif
        }
        return true;
    }
}

#endif
