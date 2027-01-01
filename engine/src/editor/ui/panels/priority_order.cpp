#include "editor/ui/panels/priority_order.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

#include "engine/subsystems/renderer_components.h"
#include "engine/volume_settings.h"
#include "renderer/render_order.h"

#include "conjure/core/reflect/json_conversion.h"
#include "conjure/ecs/archetype.h"
#include "conjure/ecs/world.h"
#include "conjure/editor/editor_context.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/main_camera.h"
#include "conjure/renderer/sprite_batch.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace conjure::editor::ui::priorities {
    namespace {
        using layer = renderer::render_settings_group;
        using scene_candidate = renderer::scene_settings_candidate;
        using scene_settings = renderer::render_settings_component;
        using camera = renderer::camera_component;
        using overrides = renderer::post_process_component;
        using volume = renderer::post_process_volume_component;
        using picture = renderer::sprite_component;
        using line = renderer::line_component;
        using trail = renderer::trail_component;

        constexpr setting OPTIONS[] = {
            {"Priority only"},
            {"Bloom intensity", layer::POST_PROCESS, "bloomIntensity", "bloomIntensity"},
            {"Bloom enabled", layer::POST_PROCESS, "bloomEnabled", "bloomEnabled"},
            {"Exposure mode", layer::POST_PROCESS, "exposure", "exposure"},
            {"EV100", layer::POST_PROCESS, "manualEv100", "manualEv100"},
            {"Exposure compensation", layer::POST_PROCESS, "exposureCompensation", "exposureCompensation"},
            {"Minimum EV100", layer::POST_PROCESS, "minEv100", "minEv100"},
            {"Maximum EV100", layer::POST_PROCESS, "maxEv100", "maxEv100"},
            {"Speed up", layer::POST_PROCESS, "adaptationSpeedUp", "adaptationSpeedUp"},
            {"Speed down", layer::POST_PROCESS, "adaptationSpeedDown", "adaptationSpeedDown"},
            {"Tone mapping", layer::POST_PROCESS, "tonemap", "tonemap"},
            {"AgX look", layer::POST_PROCESS, "agxLook", "agxLook"},
            {"White point", layer::POST_PROCESS, "reinhardWhitePoint", "reinhardWhitePoint"},
            {"Ambient occlusion", layer::SSAO, "enabled", "ssaoEnabled"},
            {"AO radius", layer::SSAO, "radius", "ssaoRadius"},
            {"AO intensity", layer::SSAO, "intensity", "ssaoIntensity"},
            {"AO thickness", layer::SSAO, "thickness", "ssaoThickness"},
            {"Shadows", layer::SHADOWS, "enabled"},
            {"Shadow distance", layer::SHADOWS, "distance"},
            {"Split lambda", layer::SHADOWS, "splitLambda"},
            {"Caster padding", layer::SHADOWS, "casterPadding"},
            {"PCF radius", layer::SHADOWS, "pcfRadiusTexels"},
            {"Normal offset", layer::SHADOWS, "normalOffsetTexels"},
            {"Cascade count", layer::SHADOWS, "cascadeCount"},
            {"Shadow filter", layer::SHADOWS, "defaultFilter"},
            {"MSAA samples", layer::ANTI_ALIASING, "msaaSampleCount"},
            {"Post anti-aliasing", layer::ANTI_ALIASING, "post"},
            {"FXAA subpixel", layer::ANTI_ALIASING, "fxaaSubpixel"},
        };
        constexpr std::array<std::string_view, 4> GROUP_NAMES = {"postProcess", "shadows", "ssao", "antiAliasing"};
        constexpr std::array<std::string_view, 7> TYPES = {
          "conjure.renderer.post_process_volume", "conjure.renderer.post_process", "conjure.renderer.camera",
          "conjure.renderer.render_settings", "conjure.renderer.sprite", "conjure.renderer.line",
          "conjure.renderer.trail",
        };

        // Observe only relevant columns. Scene edits bump the revision, runtime writes stamp their own chunk.
        // A camera or volume can be below a moving parent that has no renderer components itself.
        void observe(editor_context &context, group selected, usize index, std::vector<u64> &versions) {
            const auto &world = context.world();
            const auto &registry = world.registry();
            const auto *defaults = context.engine_context().renderDefaults;
            const auto now = context.moment();
            versions.clear();
            versions.insert(versions.end(), {
              now.generation, now.playStateChanges, context.revision(), context.scene().structure_version(),
              static_cast<u64>(selected), index, defaults != nullptr ? defaults->revision() : 0,
            });
            const std::array ids = {
              registry.id_of<camera>(), registry.id_of<scene_settings>(), registry.id_of<overrides>(),
              registry.id_of<volume>(), registry.id_of<scene::local_transform>(), registry.id_of<scene::parent>(),
              registry.id_of<picture>(), registry.id_of<line>(), registry.id_of<trail>(),
            };
            const usize start = selected == group::DRAWING ? 6 : selected == group::SCENE ? 1 : 0;
            const usize end = selected == group::DRAWING ? 9 : selected == group::POST ? 6 :
              selected == group::SCENE ? 2 : 1;
            for (const auto *type : world.archetypes()) {
                for (usize i = start; i < end; ++i) {
                    const auto id = ids[i];
                    if (!type->has(id)) {
                        continue;
                    }
                    versions.push_back(reinterpret_cast<std::uintptr_t>(type));
                    versions.push_back(id.value);
                    for (u32 chunk = 0; chunk < type->chunk_count(); ++chunk) {
                        const auto entities = type->chunk_entities(chunk);
                        versions.push_back(entities.size());
                        versions.push_back(type->chunk_column_version(chunk, id));
                        versions.push_back(type->chunk_column_version(chunk, context.scene().ids().guid));
                        if (selected == group::POST && !type->has(ids[4]) && (i == 0 || i == 3)) {
                            const auto pose = registry.id_of<scene::render_world_transform>();
                            versions.push_back(type->chunk_column_version(chunk, pose));
                        }
                    }
                }
            }
        }

        template <typename Component, typename Visit>
        void visit(const ecs::world &world, kind type, Visit inspect) {
            const auto id = world.registry().id_of<Component>();
            if (!id.is_valid()) {
                return;
            }
            for (const auto *table : world.archetypes()) {
                if (!table->has(id)) {
                    continue;
                }
                for (u32 chunk = 0; chunk < table->chunk_count(); ++chunk) {
                    const auto entities = table->chunk_entities(chunk);
                    const auto *data = static_cast<const Component *>(table->chunk_column(chunk, id));
                    for (usize i = 0; i < entities.size(); ++i) {
                        const auto entity = entities[i];
                        const auto *guid = world.get<scene::guid>(entity);
                        entry item{.entity = entity, .guid = guid ? guid->value : core::uuid{}, .type = type};
                        if (!table->is_enabled(id) || world.has<scene::disabled>(entity)) {
                            item.exclude("Switched off");
                        } else if (world.has<scene::inactive>(entity)) {
                            item.exclude("Inactive parent");
                        } else if (type != kind::SETTINGS && type != kind::OVERRIDE && type != kind::VOLUME &&
                          !world.has<scene::render_world_transform>(entity)) {
                            item.exclude("No transform");
                        }
                        inspect(item, data[i]);
                    }
                }
            }
        }

        [[nodiscard]] bool front_first(const entry &a, const entry &b) {
            if (a.screen != b.screen) {
                return a.screen;
            }
            if (a.type == kind::SPRITE && b.type == kind::SPRITE) {
                return a.spriteKey != b.spriteKey ? a.spriteKey > b.spriteKey : a.sequence > b.sequence;
            }
            if (a.type == kind::SPRITE) {
                return renderer::ribbon_before_sprite(b.layer, b.order, a.layer, a.order);
            }
            if (b.type == kind::SPRITE) {
                return !renderer::ribbon_before_sprite(a.layer, a.order, b.layer, b.order);
            }
            return std::tie(a.layer, a.order, a.sequence) > std::tie(b.layer, b.order, b.sequence);
        }

        void drawing(const ecs::world &world, std::vector<entry> &rows) {
            // The extraction appends sprites, then lines, then trails. Stable equal keys draw last input on top.
            const auto add = [&](entry &item, const auto &data) {
                item.sequence = rows.size();
                item.layer = data.layer;
                item.order = data.order;
                rows.push_back(std::move(item));
            };
            visit<picture>(world, kind::SPRITE, [&](entry &item, const picture &sprite) {
                renderer::sprite key = {};
                key.space = sprite.space;
                key.textureKey = renderer::sprite_texture_key(sprite.texture.id().hash());
                key.layer = sprite.layer;
                key.order = sprite.order;
                item.spriteKey = renderer::sprite_batcher::sort_key(key);
                item.screen = sprite.space == renderer::sprite_space::SCREEN;
                add(item, sprite);
            });
            visit<line>(world, kind::LINE, add);
            visit<trail>(world, kind::TRAIL, [&](entry &item, const trail &data) {
                if (data.lifetime <= 0.0f) {
                    item.exclude("Zero lifetime");
                }
                add(item, data);
            });
            std::ranges::sort(rows, front_first);
            bool front = true;
            for (auto &item : rows) {
                if (!item.excluded) {
                    item.winner = front;
                    item.result = front ? "Winner · Drawn last" : "Drawn earlier";
                    front = false;
                }
            }
        }

        void cameras(const ecs::world &world, ecs::entity eye, std::vector<entry> &rows) {
            visit<camera>(world, kind::CAMERA, [&](entry &item, const camera &data) {
                item.sequence = rows.size();
                item.priority = data.priority;
                item.main = data.isMain;
                item.winner = item.entity == eye;
                if (!item.excluded) {
                    const auto *best = eye.is_null() ? nullptr : world.get<camera>(eye);
                    item.result = item.winner ? "Winner" :
                      best && best->isMain != data.isMain ? "Is Main not ticked" :
                      best && best->priority == data.priority ? "Tied · Later in world" : "Lower priority";
                }
                rows.push_back(std::move(item));
            });
            std::ranges::sort(rows, [](const entry &a, const entry &b) {
                if (a.main == b.main && a.priority == b.priority) {
                    return a.sequence < b.sequence;
                }
                return renderer::prefer_camera(a.main, a.priority, b.main, b.priority);
            });
        }

        [[nodiscard]] bool strongest_first(const entry &a, const entry &b) {
            if (a.priority != b.priority) {
                return a.priority > b.priority;
            }
            if (a.type != b.type) {
                return a.type == kind::OVERRIDE;
            }
            return renderer::wins_tie({nullptr, a.guid, a.entity.index}, {nullptr, b.guid, b.entity.index});
        }

        void scene_rows(
          const ecs::world &world,
          const renderer::scene_settings_choice &choice,
          std::span<const scene_candidate> candidates,
          setting value,
          std::vector<entry> &rows
        ) {
            visit<scene_settings>(world, kind::SETTINGS, [&](entry &item, const scene_settings &data) {
                item.priority = data.priority;
                bool any = false;
                bool tied = false;
                for (usize i = 0; i < choice.winner.size(); ++i) {
                    if ((!value.field.empty() && i != static_cast<usize>(value.layer)) ||
                      !renderer::overrides_group(data, i)) {
                        continue;
                    }
                    any = true;
                    const auto best = choice.winner[i];
                    if (best < candidates.size()) {
                        item.winner |= candidates[best].entityIndex == item.entity.index;
                        tied |= candidates[best].component->priority == item.priority && choice.ambiguous[i];
                    }
                }
                if (!any) {
                    item.exclude("Override not ticked");
                }
                if (!item.excluded) {
                    item.result = item.winner ? (tied ? "Winner · Lower ID" : "Winner") :
                      tied ? "Tied · Higher ID" : "Lower priority";
                }
                rows.push_back(std::move(item));
            });
            std::ranges::sort(rows, strongest_first);
        }

        // In the game's trace a partial layer leaves some of the earlier layers in the picture. Walk it
        // backwards, attributing the remaining fraction to the camera or the underlying scene.
        struct contribution {
            f32 fraction = 0.0f;
            bool present = false;
            bool top = false;
        };

        void post_rows(
          const ecs::world &world,
          ecs::entity eye,
          renderer::resolved_render_settings resolved,
          setting value,
          std::vector<entry> &rows,
          std::string &blend
        ) {
            const auto *view = eye.is_null() ? nullptr : world.get<camera>(eye);
            const auto *own = eye.is_null() ? nullptr : world.get_enabled<overrides>(eye);
            std::vector<engine::volume_setting> layers = {};
            std::unordered_map<u64, contribution> local = {};
            contribution lens = {};
            if (view != nullptr && view->postProcess) {
                resolved = renderer::resolve_camera_settings(resolved, *view, own);
                const auto sources = resolved.source;
                engine::apply_volume_settings(world, eye, resolved, &layers);
                for (const auto &option : settings(group::POST)) {
                    if (option.local.empty() || (!value.local.empty() && option.local != value.local)) {
                        continue;
                    }
                    const bool replaces = sources[static_cast<usize>(option.layer)] ==
                      renderer::render_settings_source::CAMERA;
                    f32 remaining = 1.0f;
                    f32 strongest = 0.0f;
                    const auto take = [&](contribution &part, f32 weight) {
                        part.present = true;
                        if (remaining == 1.0f) {
                            part.top = true;
                            strongest = weight;
                        }
                        part.fraction = std::max(part.fraction, remaining * weight);
                        remaining *= 1.0f - weight;
                    };
                    for (auto it = layers.rbegin(); it != layers.rend(); ++it) {
                        if (it->field != option.local) {
                            continue;
                        }
                        auto &item = local[it->entity.to_u64()];
                        item.present = true;
                        if (!replaces || it->afterCamera) {
                            take(item, it->weight);
                        }
                    }
                    if (replaces) {
                        take(lens, 1.0f);
                    }
                    if (!value.field.empty() && strongest > 0.0f && strongest < 1.0f) {
                        const auto final = core::reflect::to_json_document(resolved.settings);
                        if (final.has_value()) {
                            const auto path = pointer(kind::OVERRIDE, value);
                            const auto result = final.value().root().at_pointer(path).as_f32();
                            blend = std::format("Blend · {:.3g}% over {:.3g}% · Result {:.4g}",
                              strongest * 100.0f, (1.0f - strongest) * 100.0f, result);
                        }
                    }
                }
            }
            const auto add = [&](entry &item, contribution part, bool ticked, bool discrete) {
                if (view == nullptr) {
                    item.exclude("No game camera");
                } else if (!view->postProcess) {
                    item.exclude("Post processing off");
                } else if (!ticked) {
                    item.exclude("Override not ticked");
                } else if (!part.present) {
                    item.exclude(discrete ? "Outside or below half fade" : "Outside the volume");
                }
                item.winner = part.top && !item.excluded;
                item.weight = part.fraction;
                rows.push_back(std::move(item));
            };
            visit<volume>(world, kind::VOLUME, [&](entry &item, const volume &data) {
                item.priority = data.priority;
                bool ticked = false;
                bool discrete = true;
                if (const auto region = renderer::make_post_process_region(data, math::mat4(1.0f))) {
                    region->visit_settings(1.0f, [&](std::string_view field, auto, auto settingValue, f32) {
                        if (value.local.empty() || field == value.local) {
                            ticked = true;
                            discrete &= !std::is_same_v<decltype(settingValue), f32>;
                        }
                    });
                }
                add(item, local[item.entity.to_u64()], ticked, discrete);
            });
            visit<overrides>(world, kind::OVERRIDE, [&](entry &item, const overrides &data) {
                item.priority = data.priority;
                if (item.entity != eye && view != nullptr) {
                    item.exclude(world.has<camera>(item.entity) ? "Not the game camera" : "No camera");
                }
                add(item, lens, lens.present, false);
            });
            std::ranges::sort(rows, strongest_first);
            const auto best = std::ranges::find(rows, true, &entry::winner);
            for (auto &item : rows) {
                if (item.excluded || best == rows.end()) {
                    continue;
                }
                const bool tied = item.priority == best->priority;
                if (!blend.empty() && item.weight > 0.0f) {
                    item.result = std::format("Blends · {:.3g}%", item.weight * 100.0f);
                } else if (item.winner) {
                    item.result = "Winner";
                } else if (tied) {
                    item.result = std::format("Tied with {}", world.has<scene::name>(best->entity) ?
                      world.get<scene::name>(best->entity)->value.view() : "Unnamed");
                    if (blend.empty()) {
                        best->result = best->type == kind::OVERRIDE ? "Winner · Camera wins ties" : "Winner · Lower ID";
                    }
                } else {
                    item.result = "Lower priority";
                }
            }
        }
    }

    std::span<const setting> settings(group selected) noexcept {
        if (selected == group::SCENE) {
            return OPTIONS;
        }
        return std::span<const setting>(OPTIONS).first(selected == group::POST ? 17 : 1);
    }

    std::string_view component(kind type) noexcept {
        return TYPES[static_cast<usize>(type)];
    }

    std::string pointer(kind type, setting value) {
        if (type == kind::CAMERA) {
            return "/isMain";
        }
        if (type >= kind::SPRITE) {
            return "/order";
        }
        if (value.field.empty()) {
            return "/priority";
        }
        if (type == kind::VOLUME) {
            return std::format("/{}", value.local);
        }
        return std::format("/{}/{}", GROUP_NAMES[static_cast<usize>(value.layer)], value.field);
    }

    std::string override_pointer(kind type, setting value) {
        if (value.field.empty()) {
            return {};
        }
        const auto name = type == kind::VOLUME ? value.local : GROUP_NAMES[static_cast<usize>(value.layer)];
        auto result = std::format("/override{}", name);
        result[9] = static_cast<char>(result[9] - 'a' + 'A');
        return result;
    }

    void entry::exclude(std::string_view reason) {
        if (!excluded) {
            result = reason;
            excluded = true;
        }
    }

    order_list::order_list() = default;
    order_list::~order_list() = default;

    bool order_list::refresh(editor_context &context, group selected, usize index) {
        observe(context, selected, index, mProbe);
        if (mVersions == mProbe) {
            return false;
        }
        mVersions = mProbe;
        mRows.clear();
        mBlend.clear();
        const auto &world = context.world();
        mCamera = engine::find_main_camera(world);
        if (selected == group::CAMERAS) {
            cameras(world, mCamera, mRows);
        } else if (selected == group::DRAWING) {
            drawing(world, mRows);
        } else {
            const auto options = settings(selected);
            const setting value = options[index < options.size() ? index : 0];
            std::vector<scene_candidate> candidates = {};
            visit<scene_settings>(world, kind::SETTINGS, [&](const entry &item, const scene_settings &data) {
                if (!item.excluded) {
                    candidates.push_back({&data, item.guid, item.entity.index});
                }
            });
            const auto choice = renderer::choose_scene_settings(candidates);
            if (selected == group::SCENE) {
                scene_rows(world, choice, candidates, value, mRows);
            } else {
                const auto *defaults = context.engine_context().renderDefaults;
                const auto resolved = renderer::resolve_scene_settings(
                  defaults != nullptr ? defaults->get() : renderer::render_settings{}, candidates, choice
                );
                post_rows(world, mCamera, resolved, value, mRows, mBlend);
            }
        }
        return true;
    }
}

#endif
