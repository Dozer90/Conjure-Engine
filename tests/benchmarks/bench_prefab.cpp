// Four parts per prefab. A moved root on every copy and a child override on every tenth.
// Time just the scene work of Apply or of following a new publication, with no files or window.
#include "conjure/assets/asset_types.h"
#include "conjure/bench/benchmark.h"
#include "conjure/core/json/document.h"
#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/world.h"
#include "conjure/scene/components.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/register.h"
#include "conjure/scene/scene.h"

#include <memory>
#include <string_view>
#include <utility>

using namespace conjure;
using namespace conjure::bench;

namespace {

    constexpr u32 SMALL_COPIES = 1000;
    constexpr u32 LARGE_COPIES = 10000;
    constexpr assets::asset_id SOURCE(0x1D00000000000000ull, 10);

    enum class publication : u8 { APPLY, FOLLOW };

    [[nodiscard]] core::uuid id(u32 number) {
        return core::uuid(0x1D00000000000000ull, number);
    }

    [[nodiscard]] scene::prefab_file four_parts(std::string_view child) {
        scene::prefab_file file = {};
        file.name = "Assembly";
        for (u32 number = 1; number <= 4; ++number) {
            scene::file_entity part = {};
            part.guid = id(number);
            if (number != 1) {
                part.place.parent.ids.push_back(id(1));
                part.place.order = number * 1024;
            }
            const std::string_view name = number == 2 ? child : "Part";
            part.components = core::json::object({{"conjure.scene.name", core::json::object({{"value", name}})}});
            file.entities.push_back(std::move(part));
        }
        return file;
    }

    [[nodiscard]] scene::prefab_file moved_copies(u32 count) {
        scene::prefab_file file = {};
        file.kind = scene::prefab_file_kind::SCENE;
        file.name = "Copies";
        file.instances.reserve(count);
        for (u32 index = 0; index < count; ++index) {
            scene::file_instance copy = {};
            copy.guid = id(100 + index);
            copy.prefab = SOURCE;
            copy.name = "Copy";
            copy.place.order = (index + 1) * 1024;
            copy.transform = core::json::object({
              {"position", core::json::array({static_cast<f32>(index + 1), 0.0f, 0.0f})},
              {"rotation", core::json::array({0.0f, 0.0f, 0.0f, 1.0f})},
              {"scale", core::json::array({1.0f, 1.0f, 1.0f})}
            });
            if (index % 10 == 0) {
                scene::file_change change = {};
                change.part.ids = {copy.guid, id(2)};
                const auto name = core::json::object({{"value", index == 0 ? "Published" : "Local"}});
                change.components = core::json::object({{"conjure.scene.name", core::json::object({{"set", name}})}});
                file.changes.push_back(std::move(change));
            }
            file.instances.push_back(std::move(copy));
        }
        return file;
    }

    struct version {
        scene::prefab_file file = {};
        std::shared_ptr<const scene::joined_tree> tree = {};

        [[nodiscard]] bool publish(const ecs::component_registry &registry) {
            auto joined = scene::join(file, {}, registry);
            if (!joined.has_value()) {
                return false;
            }
            tree = std::make_shared<const scene::joined_tree>(std::move(joined->tree));
            return true;
        }

        [[nodiscard]] scene::prefab_lookup lookup() {
            return {
              [](void *user, const assets::asset_id &asset) -> std::shared_ptr<const scene::joined_tree> {
                  return asset == SOURCE ? static_cast<version *>(user)->tree : nullptr;
              },
              this
            };
        }

        [[nodiscard]] scene::prefab_texts texts() {
            return {
              [](void *user, const assets::asset_id &asset) -> const scene::prefab_file * {
                  return asset == SOURCE ? &static_cast<version *>(user)->file : nullptr;
              },
              this
            };
        }
    };

    [[nodiscard]] bool has_values(const scene::scene &level, u32 count, std::string_view inherited) {
        const auto named = [&](u32 index, std::string_view expected) {
            const auto guid = scene::derived_member_guid(id(100 + index), scene::prefab_path{{id(2)}});
            const ecs::entity part = level.find_guid(guid);
            return !part.is_null() && level.name_of(part) == core::string_id(expected);
        };
        const ecs::entity last = level.find_guid(id(100 + count - 1));
        const auto *moved = last.is_null() ? nullptr : level.world().get<const scene::local_transform>(last);
        return level.world().entity_count() == 4 * count && moved != nullptr &&
          moved->position.x == static_cast<f32>(count) && named(0, "Published") && named(1, inherited) &&
          named(10, "Local") && named(count - 1, inherited);
    }

    void measure_copies(bench_context &context, publication action, u32 count) {
        ecs::component_registry registry = {};
        if (!scene::register_components(registry).has_value()) {
            context.fail("could not register scene components");
            return;
        }
        ecs::world world(registry);
        scene::scene level(world, nullptr);
        version before = {four_parts("Before")};
        version saved = {four_parts("Published")};
        if (!before.publish(registry) || !saved.publish(registry)) {
            context.fail("could not join the four-part prefab");
            return;
        }
        const scene::prefab_file copies = moved_copies(count);
        scene::scene_text empty = {};
        empty.file.kind = scene::prefab_file_kind::SCENE;
        empty.file.name = copies.name;
        const auto initial = scene::bring_scene_to_text(level, empty, copies, before.lookup());
        if (!initial.has_value() || !has_values(level, count, "Before")) {
            context.fail("could not set up the moved copies and overrides");
            return;
        }
        const scene::scene_text &kept = initial->kept;
        context.set_items(count);
        context.measure_fastest(3, 3, [&]() {
            if (action == publication::FOLLOW) {
                if (!scene::follow_scene(level, kept, saved.lookup()).has_value()) {
                    context.fail("copies failed to follow the saved prefab");
                }
                return;
            }
            auto plan = scene::plan_scene_apply(level, kept, level.find_guid(id(100)), before.texts(), before.lookup());
            if (!plan.has_value()) {
                context.fail("could not plan Apply from the first copy");
                return;
            }
            version applied = {std::move(plan->file)};
            if (!applied.publish(registry)) {
                context.fail("could not join the result of Apply");
                return;
            }
            scene::scene_text today = {};
            today.file = std::move(plan->scene);
            today.joinedWith.push_back({SOURCE, applied.tree, false});
            if (!scene::bring_scene_to_text(level, today, today.file, applied.lookup()).has_value()) {
                context.fail("could not bring all copies to the applied text");
            }
        }, [&]() {
            // Outside the timer. The change only renames a child, so the original names and
            // GUIDs address exactly the same parts on every iteration.
            if (context.is_failed()) {
                return;
            }
            if (!has_values(level, count, "Published")) {
                context.fail("publication lost a placement, a part, an inherited change or a local override");
                return;
            }
            if (!scene::bring_scene_to_text(level, kept, copies, before.lookup()).has_value() ||
                !has_values(level, count, "Before")) {
                context.fail("could not restore the original moved copies");
            }
        });
    }

    void check_growth(bench_context &context, publication action) {
        // Each scenario runs in its own process under CTest. Always take a local baseline.
        bench_context small(context.options());
        measure_copies(small, action, SMALL_COPIES);
        if (small.is_failed() || !small.is_measured()) {
            context.fail("could not measure 1k copies for comparison");
            return;
        }
        measure_copies(context, action, LARGE_COPIES);
        if (context.is_failed() || !context.is_measured()) {
            return;
        }
        context.add_phase("1k", small.samples_milliseconds());
        const f64 baseline = compute_statistics(small.samples_milliseconds()).p50Milliseconds;
        if (compute_statistics(context.samples_milliseconds()).p50Milliseconds > 15.0 * baseline) {
            context.fail("10k copies exceeded 15 times the median time for 1k copies");
        }
    }

} // namespace

CONJURE_BENCHMARK(scene.prefab_apply_1k) {
    measure_copies(context, publication::APPLY, SMALL_COPIES);
}

CONJURE_BENCHMARK(scene.prefab_apply_10k) {
    check_growth(context, publication::APPLY);
}

CONJURE_BENCHMARK(scene.prefab_follow_1k) {
    measure_copies(context, publication::FOLLOW, SMALL_COPIES);
}

CONJURE_BENCHMARK(scene.prefab_follow_10k) {
    check_growth(context, publication::FOLLOW);
}
