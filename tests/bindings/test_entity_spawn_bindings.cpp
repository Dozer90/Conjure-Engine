#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/log_capture.h"
#include "bindings_test_support.h"

#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_source.h"
#include "conjure/assets/asset_types.h"
#include "conjure/assets/assets_error.h"
#include "conjure/assets/binary_asset.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/bindings/bindings_error.h"
#include "conjure/core/error.h"
#include "conjure/core/reflect/reflect.h"
#include "conjure/core/reflect/type_id.h"
#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/archetype.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/world.h"
#include "conjure/ecs/world_hash.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"
#include "conjure/scripting/native_api.h"
#include "conjure/scripting/script_component.h"
#include "conjure/scripting/script_runtime.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// entity_spawn (wave 3 GAP-CSHARP 2.3, 8 L2) over a bare_fixture: the result equals its reference sequence by
// world_hash on every path (bare in and out of a query scope, scene entities in and out of one), also after later
// requests on the reserved ids of a scope, ADDED observers see the caller's values, the refusals come before
// anything is created or bound, asset references are bound in a staged copy (one bind per run of equal uuids) and
// a spawn of 1000 entities allocates nothing once warm, in a scope with its flush included.

namespace spawn_test {

    struct speed {
        conjure::f32 value = 0.0f;
    };

    /// <summary>
    /// A component whose registered default is not zero.
    /// </summary>
    struct vitality {
        conjure::i32 value = 100;
        conjure::i32 maximum = 100;
    };

    struct marker {};

    struct textured {
        conjure::assets::asset_ref<conjure::assets::binary_asset> texture = {};
        conjure::f32 tint = 1.0f;
        conjure::u32 frame = 0;
    };

    /// <summary>
    /// Not trivially copyable: spawn refuses a value of it.
    /// </summary>
    struct label {
        std::string text = {};
    };
}

CONJURE_REFLECT_STRUCT(spawn_test::speed, "test.spawn.speed", CONJURE_FIELD(value));
CONJURE_REFLECT_STRUCT(spawn_test::vitality, "test.spawn.vitality", CONJURE_FIELD(value), CONJURE_FIELD(maximum));
CONJURE_REFLECT_STRUCT(spawn_test::textured, "test.spawn.textured",
    CONJURE_FIELD(texture),
    CONJURE_FIELD(tint),
    CONJURE_FIELD(frame));
CONJURE_REFLECT_STRUCT(spawn_test::label, "test.spawn.label", CONJURE_FIELD(text));

CONJURE_COMPONENT(spawn_test::speed, "test.spawn.speed");
CONJURE_COMPONENT(spawn_test::vitality, "test.spawn.vitality");
CONJURE_COMPONENT(spawn_test::marker, "test.spawn.marker");
CONJURE_COMPONENT(spawn_test::textured, "test.spawn.textured");
CONJURE_COMPONENT(spawn_test::label, "test.spawn.label");

using namespace conjure;
using namespace conjure::bindings;
using namespace conjure::testing;
using namespace bindings_test;
using namespace spawn_test;

namespace {

    /// <summary>
    /// A secondary asset source that knows no asset and records every uuid it is asked about (contains). The
    /// manager asks its sources on each untyped bind of a uuid none of them can type (asset_manager.h), so the
    /// records count the bind_slot calls of those uuids.
    /// </summary>
    class counting_source final : public assets::asset_source {
        private:
            std::vector<assets::asset_id> *mQueried = nullptr;

        public:
            explicit counting_source(std::vector<assets::asset_id> &queried) :
                mQueried(&queried) {}

        public:
            [[nodiscard]] bool contains(const assets::asset_id &id) const noexcept override {
                mQueried->push_back(id);
                return false;
            }

            [[nodiscard]] std::optional<assets::asset_type_id> type_of(const assets::asset_id &) const noexcept
              override {
                return std::nullopt;
            }

            [[nodiscard]] std::optional<assets::asset_id> find_by_path(std::string_view) const override {
                return std::nullopt;
            }

            [[nodiscard]] core::result<assets::cooked_blob> read(const assets::asset_id &) const override {
                return core::make_error(assets::assets_error::NOT_FOUND, "the counting source holds no asset");
            }
    };

    /// <summary>
    /// How many times 'queried' holds 'id'.
    /// </summary>
    [[nodiscard]] usize binds_of(const std::vector<assets::asset_id> &queried, const assets::asset_id &id) {
        return static_cast<usize>(std::count(queried.begin(), queried.end(), id));
    }

    /// <summary>
    /// A bare_fixture with the spawn test components registered in a fixed order, so two fixtures agree on the
    /// ids and their worlds can be compared by world_hash.
    /// </summary>
    struct spawn_fixture {
        bare_fixture base;

        // Implicit on purpose: fixtures are written `spawn_fixture f = {};`, as bare_fixture ones are.
        spawn_fixture(const bare_fixture_options &options = {}) :
            base(options) {
            CONJURE_REQUIRE_OK(base.registry.register_component<speed>());
            CONJURE_REQUIRE_OK(base.registry.register_component<vitality>());
            CONJURE_REQUIRE_OK(base.registry.register_component<marker>());
            CONJURE_REQUIRE_OK(base.registry.register_component<textured>());
            CONJURE_REQUIRE_OK(base.registry.register_component<label>());
        }

        spawn_fixture(const spawn_fixture &) = delete;
        spawn_fixture &operator=(const spawn_fixture &) = delete;

        template <typename ComponentType>
        [[nodiscard]] u32 type_of() const noexcept {
            return base.registry.id_of<ComponentType>().value;
        }

        [[nodiscard]] const scene::scene_component_ids &ids() noexcept {
            return base.active().ids();
        }

        /// <summary>
        /// world_hash with every scene guid replaced by one derived from its entity: scene entities draw random
        /// guids, which two equal worlds never share.
        /// </summary>
        [[nodiscard]] u64 stable_hash() {
            base.world.view<scene::guid>().for_each([](ecs::entity owner, scene::guid &identity) {
                identity.value = core::uuid(0x5EED000000000000ull + owner.index, owner.generation);
            });
            return ecs::world_hash(base.world);
        }
    };

    /// <summary>
    /// One component of a request, as the caller gives it.
    /// </summary>
    struct part {
        u32 type = 0;
        u32 stride = 0;
        const void *data = nullptr;
    };

    /// <summary>
    /// The caller's values as an array of structs: each spawned component reads its field at a stride of the
    /// whole struct, larger than the component.
    /// </summary>
    struct interleaved {
        scene::local_transform transform = {};
        speed motion = {};
        textured skin = {};
    };

    /// <summary>
    /// The engine's spawn limit (entity_spawn refuses more entities per call; Entity.MaxSpawnCount in C#).
    /// </summary>
    constexpr u32 SPAWN_LIMIT = 65536;

    /// <summary>
    /// Calls entity_spawn with 'parts' (at most eight) for out.size() entities; allocates nothing itself.
    /// </summary>
    [[nodiscard]] int32_t spawn(
      conjure_native_api &api,
      std::span<const part> parts,
      std::span<uint64_t> out,
      conjure_spawn_flags flags = conjure_spawn_flags::NONE,
      uint64_t parent = 0
    ) {
        std::array<conjure_spawn_component, static_cast<usize>(scripting::QUERY_MAX_COMPONENTS)> components = {};
        REQUIRE(parts.size() <= components.size());
        for (usize index = 0; index < parts.size(); ++index) {
            components[index].type_id = parts[index].type;
            components[index].stride = parts[index].stride;
            components[index].data = parts[index].data;
        }
        conjure_spawn_desc desc = {};
        desc.components = components.data();
        desc.component_count = static_cast<int32_t>(parts.size());
        desc.count = static_cast<int32_t>(out.size());
        desc.parent = parent;
        desc.flags = static_cast<uint32_t>(flags);
        return api.entity_spawn(&desc, out.data());
    }

    /// <summary>
    /// The value entity 'index' gets from a part (nullptr: the default value).
    /// </summary>
    [[nodiscard]] const void *value_at(const part &given, usize index) noexcept {
        if (given.data == nullptr) {
            return nullptr;
        }
        return static_cast<const std::byte *>(given.data) + static_cast<usize>(given.stride) * index;
    }

    /// <summary>
    /// The bare reference: per entity entity_create(""), then component_add of every part in order.
    /// </summary>
    void reference_bare(conjure_native_api &api, std::span<const part> parts, std::span<uint64_t> out) {
        for (usize index = 0; index < out.size(); ++index) {
            out[index] = api.entity_create(nullptr, 0);
            REQUIRE(out[index] != 0);
            for (const part &given : parts) {
                REQUIRE(api.component_add(out[index], given.type, value_at(given, index)) == 1);
            }
        }
    }

    /// <summary>
    /// The scene reference: entity_create_many(count, parent), then per entity component_set of a given
    /// local_transform value and component_add of every other part in order.
    /// </summary>
    void reference_scene(
      conjure_native_api &api,
      std::span<const part> parts,
      std::span<uint64_t> out,
      u32 localTransform,
      uint64_t parent
    ) {
        REQUIRE(api.entity_create_many(static_cast<int32_t>(out.size()), parent, out.data()) ==
          static_cast<int32_t>(out.size()));
        for (usize index = 0; index < out.size(); ++index) {
            for (const part &given : parts) {
                if (given.type != localTransform) {
                    REQUIRE(api.component_add(out[index], given.type, value_at(given, index)) == 1);
                } else if (given.data != nullptr) {
                    REQUIRE(api.component_set(out[index], given.type, value_at(given, index)) == 1);
                }
            }
        }
    }

    /// <summary>
    /// How a world is filled for one side of an equivalence check.
    /// </summary>
    enum class route : u8 {
        BARE,
        BARE_IN_SCOPE,
        SCENE,
        SCENE_IN_SCOPE
    };

    /// <summary>
    /// The parts every equivalence case uses, built on the fixture's ids. Values live in the struct, so the
    /// pointers stay valid while it does.
    /// </summary>
    struct sample_values {
        std::array<scene::local_transform, 4> transforms = {};
        std::array<speed, 4> speeds = {};
        vitality wounded = {7, 100};
        scene::render_world_transform drawn = {};
    };

    [[nodiscard]] sample_values make_samples() {
        sample_values values = {};
        for (usize index = 0; index < values.transforms.size(); ++index) {
            values.transforms[index].position = math::vec3(static_cast<f32>(index) + 1.0f, 2.0f, 3.0f);
            values.speeds[index].value = 10.0f * static_cast<f32>(index + 1);
        }
        values.drawn.matrix[3][0] = 5.0f;
        return values;
    }

    /// <summary>
    /// Which parts a case spawns.
    /// </summary>
    enum class shape : u8 {
        TRANSFORM_SPEED_VITALITY_MARKER,    // local_transform strided, speed strided, vitality broadcast, a tag
        SPEED_AND_DEFAULT,                  // speed strided, vitality with null data
        DRAWN_WITHOUT_TRANSFORM,            // render_world_transform broadcast, speed strided: no local_transform
        DEFAULT_TRANSFORM_AND_SPEED         // local_transform with null data, speed broadcast
    };

    [[nodiscard]] std::vector<part> parts_of(spawn_fixture &fixture, const sample_values &values, shape chosen) {
        const u32 transformStride = static_cast<u32>(sizeof(scene::local_transform));
        const u32 speedStride = static_cast<u32>(sizeof(speed));
        switch (chosen) {
            case shape::TRANSFORM_SPEED_VITALITY_MARKER:
                return {
                    part{fixture.type_of<scene::local_transform>(), transformStride, values.transforms.data()},
                    part{fixture.type_of<speed>(), speedStride, values.speeds.data()},
                    part{fixture.type_of<vitality>(), 0, &values.wounded},
                    part{fixture.type_of<marker>(), 0, nullptr},
                };
            case shape::SPEED_AND_DEFAULT:
                return {
                    part{fixture.type_of<speed>(), speedStride, values.speeds.data()},
                    part{fixture.type_of<vitality>(), 0, nullptr},
                };
            case shape::DRAWN_WITHOUT_TRANSFORM:
                return {
                    part{fixture.type_of<scene::render_world_transform>(), 0, &values.drawn},
                    part{fixture.type_of<speed>(), speedStride, values.speeds.data()},
                };
            case shape::DEFAULT_TRANSFORM_AND_SPEED:
                return {
                    part{fixture.type_of<scene::local_transform>(), 0, nullptr},
                    part{fixture.type_of<speed>(), 0, &values.speeds[2]},
                };
        }
        return {};
    }

    /// <summary>
    /// What a case does to the first created id after the spawn (or the reference sequence), inside the same
    /// query scope: the request is recorded on the reserved id behind everything the spawn recorded.
    /// </summary>
    enum class edit : u8 {
        NONE,
        REMOVE_LOCAL_TRANSFORM,    // component_remove of local_transform
        SET_WORLD_TRANSFORM        // component_set of world_transform, a companion the scene adds
    };

    /// <summary>
    /// Fills a fresh fixture by spawning (or by the reference sequence) four entities of 'chosen' through 'path',
    /// under a parent entity created first when 'withParent', applies 'change' to the first one in the same
    /// scope, and returns the stable hash. The fixtures live one at a time: the bindings context and the active
    /// script runtime are process-wide.
    /// </summary>
    [[nodiscard]] u64 build_world(route path, shape chosen, bool withParent, bool reference, edit change = edit::NONE) {
        spawn_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        const sample_values values = make_samples();
        const std::vector<part> parts = parts_of(fixture, values, chosen);
        const uint64_t parent = withParent ? fixture.base.create("parent").to_u64() : 0;
        const bool sceneEntities = path == route::SCENE || path == route::SCENE_IN_SCOPE;
        const conjure_spawn_flags flags =
          sceneEntities ? conjure_spawn_flags::SCENE_ENTITIES : conjure_spawn_flags::NONE;
        std::array<uint64_t, 4> created = {};
        scene::world_transform moved = {};
        moved.matrix[3][1] = 4.0f;
        const auto fill = [&]() {
            if (!reference) {
                CHECK(spawn(api, parts, created, flags, parent) == 4);
            } else if (sceneEntities) {
                reference_scene(api, parts, created, fixture.type_of<scene::local_transform>(), parent);
            } else {
                reference_bare(api, parts, created);
            }
            if (change == edit::REMOVE_LOCAL_TRANSFORM) {
                CHECK(api.component_remove(created[0], fixture.type_of<scene::local_transform>()) == 1);
            } else if (change == edit::SET_WORLD_TRANSFORM) {
                CHECK(api.component_set(created[0], fixture.type_of<scene::world_transform>(), &moved) == 1);
            }
        };
        if (path == route::BARE_IN_SCOPE || path == route::SCENE_IN_SCOPE) {
            fixture.base.inside_scope([&](const conjure_query_scope &) {
                fill();
            });
        } else {
            fill();
        }
        for (const uint64_t id : created) {
            CAPTURE(id);
            CHECK(fixture.base.world.is_alive(ecs::entity::from_u64(id)));
        }
        return fixture.stable_hash();
    }
}

TEST_SUITE("bindings/entity_spawn") {

    TEST_CASE("entity_spawn - bare entities equal entity_create and component_add by world_hash") {
        log_capture logs = {};
        route path = route::BARE;
        SUBCASE("outside a query scope") {
            path = route::BARE;
        }
        SUBCASE("inside a query scope") {
            path = route::BARE_IN_SCOPE;
        }
        for (const shape chosen : {shape::TRANSFORM_SPEED_VITALITY_MARKER, shape::SPEED_AND_DEFAULT,
               shape::DRAWN_WITHOUT_TRANSFORM, shape::DEFAULT_TRANSFORM_AND_SPEED}) {
            CAPTURE(static_cast<u32>(chosen));
            CHECK(build_world(path, chosen, false, false) == build_world(path, chosen, false, true));
        }
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("entity_spawn - scene entities equal entity_create_many, the transform set and component_add") {
        log_capture logs = {};
        route path = route::SCENE;
        bool withParent = false;
        SUBCASE("outside a query scope, scene roots") {
            path = route::SCENE;
        }
        SUBCASE("outside a query scope, under a parent") {
            path = route::SCENE;
            withParent = true;
        }
        SUBCASE("inside a query scope, scene roots") {
            path = route::SCENE_IN_SCOPE;
        }
        SUBCASE("inside a query scope, under a parent") {
            path = route::SCENE_IN_SCOPE;
            withParent = true;
        }
        CAPTURE(withParent);
        for (const shape chosen : {shape::TRANSFORM_SPEED_VITALITY_MARKER, shape::SPEED_AND_DEFAULT,
               shape::DEFAULT_TRANSFORM_AND_SPEED}) {
            CAPTURE(static_cast<u32>(chosen));
            CHECK(build_world(path, chosen, withParent, false) == build_world(path, chosen, withParent, true));
        }
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("regression - code sweep W3-CS-L2 edits of reserved spawned ids in the scope equal the reference") {
        // Inside a scope only the requested components are recorded: the scene's observer adds the transform
        // companions at the flush, as for the reference sequence, so removing the local transform of a reserved
        // id leaves no companion behind and a set of a companion lands (or not) exactly as on the reference.
        const log_capture logs = {};
        route path = route::BARE_IN_SCOPE;
        edit change = edit::REMOVE_LOCAL_TRANSFORM;
        SUBCASE("bare, local_transform removed") {
            path = route::BARE_IN_SCOPE;
            change = edit::REMOVE_LOCAL_TRANSFORM;
        }
        SUBCASE("bare, world_transform set") {
            path = route::BARE_IN_SCOPE;
            change = edit::SET_WORLD_TRANSFORM;
        }
        SUBCASE("scene entities, local_transform removed") {
            path = route::SCENE_IN_SCOPE;
            change = edit::REMOVE_LOCAL_TRANSFORM;
        }
        SUBCASE("scene entities, world_transform set") {
            path = route::SCENE_IN_SCOPE;
            change = edit::SET_WORLD_TRANSFORM;
        }
        for (const shape chosen : {shape::TRANSFORM_SPEED_VITALITY_MARKER, shape::DEFAULT_TRANSFORM_AND_SPEED}) {
            CAPTURE(static_cast<u32>(chosen));
            CHECK(build_world(path, chosen, false, false, change) == build_world(path, chosen, false, true, change));
        }
    }

    TEST_CASE("entity_spawn - the values land per entity, broadcast and strided, with defaults and companions") {
        spawn_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        ecs::world &world = fixture.base.world;
        const sample_values values = make_samples();
        const std::vector<part> parts = parts_of(fixture, values, shape::TRANSFORM_SPEED_VITALITY_MARKER);
        std::array<uint64_t, 4> created = {};
        CHECK(spawn(api, parts, created) == 4);
        for (usize index = 0; index < created.size(); ++index) {
            CAPTURE(index);
            const ecs::entity entity = ecs::entity::from_u64(created[index]);
            REQUIRE(world.is_alive(entity));
            CHECK(world.get<const scene::local_transform>(entity)->position == values.transforms[index].position);
            CHECK(world.get<const speed>(entity)->value == values.speeds[index].value);
            CHECK(world.get<const vitality>(entity)->value == 7);
            CHECK(world.has<marker>(entity));
            // The companions come with the local transform; a bare entity stays outside the hierarchy.
            CHECK(world.has<scene::world_transform>(entity));
            CHECK(world.has<scene::render_world_transform>(entity));
            CHECK(world.has<scene::transform_state>(entity));
            CHECK(world.has<scene::transform_dirty>(entity));
            CHECK_FALSE(world.has<scene::guid>(entity));
            CHECK_FALSE(world.has<scene::parent>(entity));
        }

        // A null 'data' is the registered default; a tag ignores its data and stride.
        const std::array<part, 2> defaults = {
            part{fixture.type_of<vitality>(), 0, nullptr},
            part{fixture.type_of<marker>(), 3, &values.wounded},
        };
        std::array<uint64_t, 2> plain = {};
        CHECK(spawn(api, defaults, plain) == 2);
        CHECK(world.get<const vitality>(ecs::entity::from_u64(plain[1]))->value == 100);
        CHECK(world.has<marker>(ecs::entity::from_u64(plain[1])));

        // Without a local transform the companions are ordinary components and nothing else is added.
        const std::vector<part> drawn = parts_of(fixture, values, shape::DRAWN_WITHOUT_TRANSFORM);
        std::array<uint64_t, 3> sprites = {};
        CHECK(spawn(api, drawn, sprites) == 3);
        const ecs::entity sprite = ecs::entity::from_u64(sprites[2]);
        CHECK(world.get<const scene::render_world_transform>(sprite)->matrix[3][0] == 5.0f);
        CHECK_FALSE(world.has<scene::local_transform>(sprite));
        CHECK_FALSE(world.has<scene::world_transform>(sprite));

        // No component at all: a bare entity, as entity_create makes.
        std::array<uint64_t, 1> empty = {};
        CHECK(spawn(api, {}, empty) == 1);
        CHECK(world.mask_of(ecs::entity::from_u64(empty[0])).count() == 0);
    }

    TEST_CASE("entity_spawn - a stride larger than the component reads interleaved values on every path") {
        spawn_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        ecs::world &world = fixture.base.world;
        route path = route::BARE;
        SUBCASE("bare, outside a query scope") {
            path = route::BARE;
        }
        SUBCASE("bare, inside a query scope") {
            path = route::BARE_IN_SCOPE;
        }
        SUBCASE("scene entities, outside a query scope") {
            path = route::SCENE;
        }
        SUBCASE("scene entities, inside a query scope") {
            path = route::SCENE_IN_SCOPE;
        }
        std::array<interleaved, 3> rows = {};
        for (usize index = 0; index < rows.size(); ++index) {
            rows[index].transform.position = math::vec3(static_cast<f32>(index) + 1.0f, 0.0f, 0.0f);
            rows[index].motion.value = 5.0f * static_cast<f32>(index + 1);
            rows[index].skin.texture = assets::asset_ref<assets::binary_asset>(test_uuid(80 + index % 2));
            rows[index].skin.frame = static_cast<u32>(10 + index);
        }
        const u32 stride = static_cast<u32>(sizeof(interleaved));
        const std::array<part, 3> parts = {
            part{fixture.type_of<scene::local_transform>(), stride, &rows[0].transform},
            part{fixture.type_of<speed>(), stride, &rows[0].motion},
            part{fixture.type_of<textured>(), stride, &rows[0].skin},
        };
        const bool sceneEntities = path == route::SCENE || path == route::SCENE_IN_SCOPE;
        const conjure_spawn_flags flags =
          sceneEntities ? conjure_spawn_flags::SCENE_ENTITIES : conjure_spawn_flags::NONE;
        std::array<uint64_t, 3> created = {};
        if (path == route::BARE_IN_SCOPE || path == route::SCENE_IN_SCOPE) {
            fixture.base.inside_scope([&](const conjure_query_scope &) {
                CHECK(spawn(api, parts, created, flags) == 3);
            });
        } else {
            CHECK(spawn(api, parts, created, flags) == 3);
        }
        for (usize index = 0; index < created.size(); ++index) {
            CAPTURE(index);
            const ecs::entity entity = ecs::entity::from_u64(created[index]);
            REQUIRE(world.is_alive(entity));
            CHECK(world.get<const scene::local_transform>(entity)->position == rows[index].transform.position);
            CHECK(world.get<const speed>(entity)->value == rows[index].motion.value);
            const textured *stored = world.get<const textured>(entity);
            REQUIRE(stored != nullptr);
            CHECK(stored->frame == rows[index].skin.frame);
            CHECK(stored->texture.slot() == fixture.base.assets.find_slot(test_uuid(80 + index % 2)));
            CHECK(stored->texture.slot() != nullptr);
        }
    }

    TEST_CASE("regression - code sweep W3-CS-L2 ADDED observers of a spawn see the caller's values") {
        spawn_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        ecs::world &world = fixture.base.world;
        std::vector<f32> seenSpeeds = {};
        std::vector<bool> seenBound = {};
        CHECK(world.observe(fixture.base.registry.id_of<speed>(), ecs::component_event::ADDED,
          [&seenSpeeds](ecs::world &owner, ecs::entity added, ecs::component_id, ecs::command_buffer &) {
              seenSpeeds.push_back(owner.get<const speed>(added)->value);
          }).is_valid());
        CHECK(world.observe(fixture.base.registry.id_of<textured>(), ecs::component_event::ADDED,
          [&seenBound](ecs::world &owner, ecs::entity added, ecs::component_id, ecs::command_buffer &) {
              seenBound.push_back(owner.get<const textured>(added)->texture.is_bound());
          }).is_valid());
        const std::array<speed, 2> speeds = {speed{3.0f}, speed{4.0f}};
        textured skin = {};
        skin.texture = assets::asset_ref<assets::binary_asset>(test_uuid(40));
        const std::array<part, 2> parts = {
            part{fixture.type_of<speed>(), static_cast<u32>(sizeof(speed)), speeds.data()},
            part{fixture.type_of<textured>(), 0, &skin},
        };
        std::array<uint64_t, 2> created = {};
        SUBCASE("bare, outside a query scope") {
            CHECK(spawn(api, parts, created) == 2);
        }
        SUBCASE("bare, inside a query scope") {
            fixture.base.inside_scope([&](const conjure_query_scope &) {
                CHECK(spawn(api, parts, created) == 2);
                CHECK(seenSpeeds.empty());
            });
        }
        SUBCASE("scene entities, outside a query scope") {
            CHECK(spawn(api, parts, created, conjure_spawn_flags::SCENE_ENTITIES) == 2);
        }
        SUBCASE("scene entities, inside a query scope") {
            fixture.base.inside_scope([&](const conjure_query_scope &) {
                CHECK(spawn(api, parts, created, conjure_spawn_flags::SCENE_ENTITIES) == 2);
            });
        }
        CHECK(seenSpeeds == std::vector<f32>{3.0f, 4.0f});
        CHECK(seenBound == std::vector<bool>{true, true});
        CHECK(world.get<const textured>(ecs::entity::from_u64(created[1]))->texture.is_bound());
    }

    TEST_CASE("entity_spawn - asset references are bound in a staged copy, once per run of equal uuids") {
        spawn_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        ecs::world &world = fixture.base.world;
        std::vector<assets::asset_id> queried = {};
        fixture.base.assets.add_source(std::make_unique<counting_source>(queried));
        const u32 slotsBefore = fixture.base.assets.stats().slots;
        // A run of 50, a run of 51 that a null uuid does not break (the field remembers its last uuid), then 50
        // again: three binds, two of 50 and one of 51.
        std::array<textured, 6> skins = {};
        const std::array<u64, 6> uuidIndices = {50, 50, 51, 0, 51, 50};
        for (usize index = 0; index < skins.size(); ++index) {
            if (uuidIndices[index] != 0) {
                skins[index].texture = assets::asset_ref<assets::binary_asset>(test_uuid(uuidIndices[index]));
            }
            skins[index].frame = static_cast<u32>(index);
        }
        std::array<std::byte, sizeof(skins)> before = {};
        std::memcpy(before.data(), skins.data(), sizeof(skins));
        const std::array<part, 1> parts = {part{fixture.type_of<textured>(), static_cast<u32>(sizeof(textured)),
          skins.data()}};
        std::array<uint64_t, 6> created = {};
        CHECK(spawn(api, parts, created) == 6);
        CHECK(binds_of(queried, test_uuid(50)) == 2);
        CHECK(binds_of(queried, test_uuid(51)) == 1);
        CHECK(queried.size() == 3);
        // Two distinct uuids: two permanent slots, and the null uuid stays unbound.
        CHECK(fixture.base.assets.stats().slots == slotsBefore + 2);
        for (usize index = 0; index < created.size(); ++index) {
            CAPTURE(index);
            const textured *stored = world.get<const textured>(ecs::entity::from_u64(created[index]));
            REQUIRE(stored != nullptr);
            CHECK(stored->frame == index);
            CHECK(stored->texture.is_bound() == (uuidIndices[index] != 0));
            if (uuidIndices[index] != 0) {
                CHECK(stored->texture.slot() == fixture.base.assets.find_slot(test_uuid(uuidIndices[index])));
            }
        }
        // The caller's memory is never written: its references stay unbound.
        CHECK(std::memcmp(before.data(), skins.data(), sizeof(skins)) == 0);

        // A broadcast binds its one value once, whatever the count.
        queried.clear();
        const std::array<part, 1> broadcast = {part{fixture.type_of<textured>(), 0, &skins[2]}};
        std::array<uint64_t, 3> more = {};
        CHECK(spawn(api, broadcast, more) == 3);
        CHECK(binds_of(queried, test_uuid(51)) == 1);
        CHECK(queried.size() == 1);
        CHECK(fixture.base.assets.stats().slots == slotsBefore + 2);
        CHECK(world.get<const textured>(ecs::entity::from_u64(more[2]))->texture.is_bound());
    }

    TEST_CASE("regression - code sweep F591 a bad transform refuses the whole spawn before binding any assets") {
        spawn_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        textured skin = {};
        skin.texture = assets::asset_ref<assets::binary_asset>(test_uuid(60));
        const u32 slots = fixture.base.assets.stats().slots;
        const u32 count = fixture.base.world.entity_count();
        std::array<scene::local_transform, 2> values = {};
        values[1].rotation = math::quat(0.0f, 0.0f, 0.0f, 0.0f);
        std::array<part, 2> parts = {
            part{fixture.type_of<textured>(), 0, &skin},
            part{fixture.ids().localTransform.value, static_cast<u32>(sizeof(values[0])), values.data()},
        };
        std::array<uint64_t, 2> created = {};
        const auto attempt = [&]() {
            CHECK(spawn(api, parts, created) == to_status(bindings_error::INVALID_ARGUMENT));
            CHECK(last_error_message().starts_with("entity_spawn: components[1]: rotation (0, 0, 0, 0)"));
        };
        SUBCASE("broadcast") {
            parts[1].data = &values[1];
            parts[1].stride = 0;
            attempt();
        }
        SUBCASE("second element") {
            attempt();
        }
        SUBCASE("second element in a query scope") {
            fixture.base.inside_scope([&](const conjure_query_scope &) { attempt(); });
        }
        CHECK(fixture.base.world.entity_count() == count);
        CHECK(fixture.base.assets.stats().slots == slots);
        CHECK(created == std::array<uint64_t, 2>{});
    }

    TEST_CASE("regression - code sweep F591 deferred spawn handles a 41-byte stride across a repaired row") {
        spawn_fixture fixture = {};
        constexpr u32 STRIDE = 41;
        static_assert(sizeof(scene::local_transform) + 1 == STRIDE);
        std::array<std::byte, 3 * STRIDE> bytes = {};
        for (usize index = 0; index < 3; ++index) {
            scene::local_transform local = {};
            local.position.x = static_cast<f32>(index + 1);
            local.rotation.w = index == 1 ? 2.0f : 1.0f;
            std::memcpy(bytes.data() + index * STRIDE, &local, sizeof(local));
        }
        const auto original = bytes;
        std::array<part, 1> parts = {part{fixture.ids().localTransform.value, STRIDE, bytes.data()}};
        std::array<uint64_t, 3> created = {};
        fixture.base.inside_scope([&](const conjure_query_scope &) {
            REQUIRE(spawn(fixture.base.api(), parts, created) == 3);
            CHECK(bytes == original);
            bytes.fill(std::byte{});
        });
        for (usize index = 0; index < created.size(); ++index) {
            const ecs::entity entity = ecs::entity::from_u64(created[index]);
            const auto &local = CONJURE_REQUIRE_NOT_NULL(fixture.base.world.get<const scene::local_transform>(entity));
            CHECK(local.position.x == static_cast<f32>(index + 1));
            CHECK(local.rotation == math::quat(1.0f, 0.0f, 0.0f, 0.0f));
        }
    }

    TEST_CASE("regression - code sweep F591 spawn normalises strided or shared poses without changing caller data") {
        spawn_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        std::array<interleaved, 2> rows = {};
        rows[0].transform.rotation = math::quat(2.0f, 0.0f, 0.0f, 0.0f);
        rows[1].transform.rotation = math::quat(0.0f, 3.0f, 0.0f, 0.0f);
        rows[1].transform.position.y = 7.0f;
        std::array<part, 1> parts = {
            part{fixture.ids().localTransform.value, static_cast<u32>(sizeof(interleaved)), &rows[0].transform},
        };
        std::array<uint64_t, 2> created = {};
        SUBCASE("strided scene entities") {
            REQUIRE(spawn(api, parts, created, conjure_spawn_flags::SCENE_ENTITIES) == 2);
        }
        SUBCASE("deferred broadcast") {
            parts[0].stride = 0;
            fixture.base.inside_scope([&](const conjure_query_scope &) {
                REQUIRE(spawn(api, parts, created) == 2);
            });
        }
        const auto read = [&](usize index) {
            const ecs::entity entity = ecs::entity::from_u64(created[index]);
            return CONJURE_REQUIRE_NOT_NULL(fixture.base.world.get<const scene::local_transform>(entity));
        };
        CHECK(read(0).rotation.w == 1.0f);
        if (parts[0].stride == 0) {
            CHECK(read(1) == read(0));
        } else {
            CHECK(read(1).rotation.x == 1.0f);
            CHECK(read(1).position.y == 7.0f);
        }
        CHECK(rows[0].transform.rotation.w == 2.0f);
        CHECK(rows[1].transform.rotation.x == 3.0f);
    }

    TEST_CASE("entity_spawn - malformed requests are refused before anything is created or bound") {
        log_capture logs = {};
        spawn_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        ecs::world &world = fixture.base.world;
        textured skin = {};
        skin.texture = assets::asset_ref<assets::binary_asset>(test_uuid(60));
        const speed fast = {2.0f};
        const label named = {"named"};
        const ecs::entity dead = fixture.base.create("dead");
        CONJURE_REQUIRE_OK(fixture.base.active().destroy_now(dead));
        const u32 slotsBefore = fixture.base.assets.stats().slots;
        std::array<uint64_t, 2> created = {};
        // The textured part leads every component list, so a refusal that came after the bind would leave a slot.
        std::vector<part> parts = {part{fixture.type_of<textured>(), 0, &skin}};
        conjure_spawn_flags flags = conjure_spawn_flags::NONE;
        uint64_t parent = 0;
        bindings_error expected = bindings_error::INVALID_ARGUMENT;
        std::string message = {};
        SUBCASE("type id 0") {
            parts.push_back(part{0, 0, nullptr});
            message = "entity_spawn: components[1]: type_id is not a registered component";
        }
        SUBCASE("an unregistered type id") {
            parts.push_back(part{ecs::MAX_COMPONENTS - 1, 0, nullptr});
            message = "entity_spawn: components[1]: type_id is not a registered component";
        }
        SUBCASE("a type id past every component") {
            parts.push_back(part{ecs::MAX_COMPONENTS + 7, 0, nullptr});
            message = "entity_spawn: components[1]: type_id is not a registered component";
        }
        SUBCASE("a repeated type") {
            parts.push_back(part{fixture.type_of<speed>(), 0, &fast});
            parts.push_back(part{fixture.type_of<speed>(), 0, &fast});
            message = "entity_spawn: components[2]: the component is listed twice";
        }
        SUBCASE("a stride below the component size") {
            parts.push_back(part{fixture.type_of<speed>(), static_cast<u32>(sizeof(speed)) - 1, &fast});
            message = "entity_spawn: components[1]: stride must be 0 or at least the component size";
        }
        SUBCASE("a value of a component that is not blittable") {
            parts.push_back(part{fixture.type_of<label>(), 0, &named});
            message = "entity_spawn: components[1]: a value of a component that is not blittable";
        }
        SUBCASE("a parent without SCENE_ENTITIES") {
            parent = fixture.base.create("parent").to_u64();
            message = "entity_spawn: parent needs SCENE_ENTITIES";
        }
        SUBCASE("unknown flag bits") {
            flags = static_cast<conjure_spawn_flags>(6u);
            message = "entity_spawn: flags";
        }
        SUBCASE("a dead parent") {
            flags = conjure_spawn_flags::SCENE_ENTITIES;
            parent = dead.to_u64();
            expected = bindings_error::ENTITY_NOT_ALIVE;
        }
        CAPTURE(message);
        const u32 entitiesNow = world.entity_count();
        CHECK(spawn(api, parts, created, flags, parent) == to_status(expected));
        CHECK(last_error_code() == expected);
        if (!message.empty()) {
            CHECK(last_error_message() == message);
        }
        CHECK(world.entity_count() == entitiesNow);
        CHECK(fixture.base.assets.stats().slots == slotsBefore);
        CHECK(created == std::array<uint64_t, 2>{});
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("entity_spawn - the components the scene or the script runtime maintain are refused") {
        spawn_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        const scene::scene_component_ids &ids = fixture.ids();
        const u32 script = fixture.base.registry.id_of<scripting::script_component>().value;
        const std::array<u32, 9> maintained = {ids.parent.value, ids.children.value, ids.depth[1].value,
          ids.depth[31].value, ids.inactive.value, ids.guid.value, ids.prefabInstance.value, ids.prefabLink.value,
          script};
        const u32 entitiesBefore = fixture.base.world.entity_count();
        for (const u32 type : maintained) {
            CAPTURE(type);
            for (const conjure_spawn_flags flags : {conjure_spawn_flags::NONE, conjure_spawn_flags::SCENE_ENTITIES}) {
                CAPTURE(static_cast<u32>(flags));
                const std::array<part, 1> parts = {part{type, 0, nullptr}};
                std::array<uint64_t, 1> created = {};
                CHECK(spawn(api, parts, created, flags) == to_status(bindings_error::INVALID_ARGUMENT));
                CHECK(last_error_message() ==
                  "entity_spawn: components[0]: the scene or the script runtime maintains this component");
            }
        }
        CHECK(fixture.base.world.entity_count() == entitiesBefore);
    }

    TEST_CASE("entity_spawn - the transform companions are refused beside a local transform and on scene entities") {
        spawn_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        const scene::scene_component_ids &ids = fixture.ids();
        const u32 entitiesBefore = fixture.base.world.entity_count();
        for (const ecs::component_id companion :
          {ids.worldTransform, ids.renderWorldTransform, ids.transformState, ids.transformDirty}) {
            CAPTURE(companion.value);
            const std::array<part, 2> besideTransform = {
                part{fixture.type_of<scene::local_transform>(), 0, nullptr},
                part{companion.value, 0, nullptr},
            };
            std::array<uint64_t, 2> created = {};
            CHECK(spawn(api, besideTransform, created) == to_status(bindings_error::INVALID_ARGUMENT));
            CHECK(last_error_message() ==
              "entity_spawn: components[1]: a transform companion is added with local_transform");
            const std::array<part, 1> alone = {part{companion.value, 0, nullptr}};
            CHECK(spawn(api, alone, created, conjure_spawn_flags::SCENE_ENTITIES) ==
              to_status(bindings_error::INVALID_ARGUMENT));
            CHECK(last_error_message() ==
              "entity_spawn: components[0]: a transform companion is added with local_transform");
            // Bare and without a local transform it is an ordinary component.
            CHECK(spawn(api, alone, created) == 2);
        }
        CHECK(fixture.base.world.entity_count() == entitiesBefore + 8);
    }

    TEST_CASE("entity_spawn - the descriptor bounds are checked") {
        spawn_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        const u32 entitiesBefore = fixture.base.world.entity_count();
        std::vector<uint64_t> created(SPAWN_LIMIT + 1);
        conjure_spawn_desc desc = {};
        desc.count = 1;
        std::string message = {};
        conjure_spawn_desc *given = &desc;
        uint64_t *out = created.data();
        SUBCASE("a null descriptor") {
            given = nullptr;
            message = "entity_spawn: desc";
        }
        SUBCASE("a null output") {
            out = nullptr;
            message = "entity_spawn: outEntities";
        }
        SUBCASE("no entity") {
            desc.count = 0;
            message = "entity_spawn: count must be 1..65536";
        }
        SUBCASE("a negative count") {
            desc.count = -1;
            message = "entity_spawn: count must be 1..65536";
        }
        SUBCASE("one entity past the limit") {
            desc.count = static_cast<int32_t>(SPAWN_LIMIT) + 1;
            message = "entity_spawn: count must be 1..65536";
        }
        SUBCASE("a negative component count") {
            desc.component_count = -1;
            message = "entity_spawn: component_count must be 0..8";
        }
        SUBCASE("nine components") {
            desc.component_count = 9;
            message = "entity_spawn: component_count must be 0..8";
        }
        SUBCASE("components missing") {
            desc.component_count = 1;
            message = "entity_spawn: components";
        }
        CAPTURE(message);
        CHECK(api.entity_spawn(given, out) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(last_error_message() == message);
        CHECK(fixture.base.world.entity_count() == entitiesBefore);
    }

    TEST_CASE("entity_spawn - the largest request is accepted") {
        spawn_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        const speed fast = {2.0f};
        const std::array<part, 1> parts = {part{fixture.type_of<speed>(), 0, &fast}};
        std::vector<uint64_t> created(SPAWN_LIMIT);
        const u32 entitiesBefore = fixture.base.world.entity_count();
        CHECK(spawn(api, parts, created) == static_cast<int32_t>(SPAWN_LIMIT));
        CHECK(fixture.base.world.entity_count() == entitiesBefore + SPAWN_LIMIT);
        CHECK(fixture.base.world.is_alive(ecs::entity::from_u64(created.back())));
    }

    TEST_CASE("entity_spawn - a failure after validation leaves no entity behind") {
        // The bare path running out of chunks after its ids were reserved is the next case.
        spawn_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        ecs::world &world = fixture.base.world;
        // Four components of the largest size cannot share a chunk row with anything: the archetype is too large.
        std::vector<part> huge = {};
        const std::array<std::string_view, 4> names = {"test.spawn.huge0", "test.spawn.huge1", "test.spawn.huge2",
          "test.spawn.huge3"};
        const std::array<ecs::dynamic_field_desc, 1> field = {
            ecs::dynamic_field_desc{core::string_id("value"), core::reflect::type_id_of<u8>(), 0},
        };
        for (const std::string_view name : names) {
            ecs::dynamic_component_desc desc = {};
            desc.name = core::string_id(name);
            desc.fields = field;
            desc.size = ecs::MAX_COMPONENT_SIZE;
            desc.alignment = 4;
            const core::result<ecs::component_id> registered = fixture.base.registry.register_dynamic(desc);
            REQUIRE(registered.has_value());
            huge.push_back(part{registered.value().value, 0, nullptr});
        }
        const std::array<speed, 3> speeds = {speed{1.0f}, speed{2.0f}, speed{3.0f}};
        std::vector<part> parts = huge;
        conjure_spawn_flags flags = conjure_spawn_flags::NONE;
        std::string_view expected = "ARCHETYPE_TOO_LARGE";
        bool destroyFirst = false;
        SUBCASE("bare: the placement fails before any row") {
            flags = conjure_spawn_flags::NONE;
        }
        SUBCASE("scene entities: the pre-check fails and the created entities are destroyed again") {
            flags = conjure_spawn_flags::SCENE_ENTITIES;
        }
        SUBCASE("scene entities: the flush skips a command and the created entities are destroyed again") {
            // An observer destroys the first entity once the scene creates the second, so the flush of the
            // components finds it dead and skips its command, as it does when the pool runs out mid-flush.
            flags = conjure_spawn_flags::SCENE_ENTITIES;
            parts = {part{fixture.type_of<speed>(), static_cast<u32>(sizeof(speed)), speeds.data()}};
            expected = "the components could not be added";
            destroyFirst = true;
        }
        std::vector<ecs::entity> worldTransformsAdded = {};
        if (destroyFirst) {
            CHECK(world.observe(fixture.ids().worldTransform, ecs::component_event::ADDED,
              [&worldTransformsAdded](ecs::world &, ecs::entity added, ecs::component_id, ecs::command_buffer &later) {
                  worldTransformsAdded.push_back(added);
                  if (worldTransformsAdded.size() == 2) {
                      later.destroy_entity(worldTransformsAdded.front());
                  }
              }).is_valid());
        }
        // Live roots only: the observer's destroy runs inside the scene's own create, where the scene skips its
        // root bookkeeping (scene::on_entity_destroyed), so its list keeps that dead entry.
        const auto liveRoots = [&]() {
            usize live = 0;
            for (const scene::root_entry &root : fixture.base.active().roots()) {
                live += world.is_alive(root.entity) ? 1u : 0u;
            }
            return live;
        };
        log_capture logs = {};
        const u32 entitiesBefore = world.entity_count();
        const usize rootsBefore = liveRoots();
        std::array<uint64_t, 3> created = {};
        const int32_t status = spawn(api, parts, created, flags);
        CAPTURE(expected);
        CHECK(status < 0);
        CHECK(std::string(last_error_message()).find(expected) != std::string::npos);
        CHECK(world.entity_count() == entitiesBefore);
        CHECK(liveRoots() == rootsBefore);
        CHECK(created == std::array<uint64_t, 3>{});
        CHECK(logs.count(core::log_level::ERR) == 0);
        CONJURE_CHECK_OK(world.validate());
        if (destroyFirst) {
            CHECK(worldTransformsAdded.size() == 3);
        }
    }

    TEST_CASE("regression - code sweep W3-CS-L2 a spawn the chunk pool runs out of mid-placement leaves no entity") {
        // One chunk per slab and 16 slabs: the batch needs 20 chunks of its archetype, so world::create_entities
        // fails in place_rows after reserving the ids and placing the rows of the chunks the pool gave.
        bare_fixture_options options = {};
        options.worldDesc.chunksPerSlab = 1;
        options.worldDesc.maxChunkSlabs = 16;
        spawn_fixture fixture(options);
        conjure_native_api &api = fixture.base.api();
        ecs::world &world = fixture.base.world;
        u32 fired = 0;
        CHECK(world.observe(fixture.base.registry.id_of<speed>(), ecs::component_event::ADDED,
          [&fired](ecs::world &, ecs::entity, ecs::component_id, ecs::command_buffer &) {
              ++fired;
          }).is_valid());
        ecs::component_mask mask = {};
        mask.set(fixture.base.registry.id_of<speed>());
        const core::result<ecs::chunk_layout> layout = ecs::chunk_layout::compute(mask, fixture.base.registry);
        CONJURE_REQUIRE_OK(layout);
        const usize perChunk = static_cast<usize>(layout.value().capacity);
        const speed fast = {2.0f};
        const std::array<part, 1> parts = {part{fixture.type_of<speed>(), 0, &fast}};
        std::vector<uint64_t> created(std::min<usize>(perChunk * 20, SPAWN_LIMIT));
        REQUIRE(created.size() > perChunk * 16);
        const u32 entitiesBefore = world.entity_count();
        CHECK(spawn(api, parts, created) < 0);
        CHECK(std::string(last_error_message()).find("OUT_OF_MEMORY") != std::string::npos);
        CHECK(world.entity_count() == entitiesBefore);
        CHECK(fired == 0);
        CHECK(std::all_of(created.begin(), created.end(), [](uint64_t id) { return id == 0; }));
        CONJURE_CHECK_OK(world.validate());
        // The undo left the pool usable: a batch of one chunk is placed with its values.
        std::vector<uint64_t> fitting(perChunk);
        CHECK(spawn(api, parts, fitting) == static_cast<int32_t>(perChunk));
        CHECK(fired == static_cast<u32>(perChunk));
        CHECK(world.get<const speed>(ecs::entity::from_u64(fitting.back()))->value == 2.0f);
        CONJURE_CHECK_OK(world.validate());
    }

    TEST_CASE("entity_spawn - ids reserved in a scope accept component_set and entity_destroy") {
        spawn_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        ecs::world &world = fixture.base.world;
        const std::array<speed, 3> speeds = {speed{1.0f}, speed{2.0f}, speed{3.0f}};
        const std::array<part, 1> parts = {part{fixture.type_of<speed>(), static_cast<u32>(sizeof(speed)),
          speeds.data()}};
        std::array<uint64_t, 3> created = {};
        const speed changed = {9.0f};
        fixture.base.inside_scope([&](const conjure_query_scope &) {
            REQUIRE(spawn(api, parts, created) == 3);
            CHECK(api.entity_is_alive(created[0]) == 0);
            CHECK(api.component_set(created[0], fixture.type_of<speed>(), &changed) == 1);
            CHECK(api.entity_destroy(created[1]) == 1);
        });
        CHECK(world.get<const speed>(ecs::entity::from_u64(created[0]))->value == 9.0f);
        CHECK_FALSE(world.is_alive(ecs::entity::from_u64(created[1])));
        CHECK(world.get<const speed>(ecs::entity::from_u64(created[2]))->value == 3.0f);
    }

    TEST_CASE("entity_spawn - a locked world without a runtime refuses with STRUCTURE_LOCKED") {
        bare_fixture_options options = {};
        options.scripting = false;
        spawn_fixture fixture(options);
        conjure_native_api &api = fixture.base.api();
        const speed fast = {2.0f};
        const std::array<part, 1> parts = {part{fixture.type_of<speed>(), 0, &fast}};
        std::array<uint64_t, 1> created = {};
        const u32 entitiesBefore = fixture.base.world.entity_count();
        {
            const ecs::iteration_scope lock = fixture.base.world.lock_iteration();
            CHECK(spawn(api, parts, created) == to_status(bindings_error::STRUCTURE_LOCKED));
            CHECK(last_error_message() == "entity_spawn: no deferred command buffer");
        }
        CHECK(fixture.base.world.entity_count() == entitiesBefore);
    }

    TEST_CASE("entity_spawn - 1000 entities with three components allocate nothing once warm") {
        spawn_fixture fixture = {};
        conjure_native_api &api = fixture.base.api();
        ecs::world &world = fixture.base.world;
        std::vector<scene::local_transform> transforms(1000);
        std::vector<speed> speeds(1000);
        const vitality wounded = {5, 100};
        textured skin = {};
        skin.texture = assets::asset_ref<assets::binary_asset>(test_uuid(70));
        std::vector<part> parts = {
            part{fixture.type_of<scene::local_transform>(), static_cast<u32>(sizeof(scene::local_transform)),
              transforms.data()},
            part{fixture.type_of<speed>(), static_cast<u32>(sizeof(speed)), speeds.data()},
        };
        bool inScope = false;
        SUBCASE("bare, three plain components") {
            parts.push_back(part{fixture.type_of<vitality>(), 0, &wounded});
        }
        SUBCASE("bare, a broadcast asset reference staged and bound") {
            parts.push_back(part{fixture.type_of<textured>(), 0, &skin});
        }
        SUBCASE("inside a query scope, three plain components") {
            parts.push_back(part{fixture.type_of<vitality>(), 0, &wounded});
            inScope = true;
        }
        CAPTURE(inScope);
        std::vector<uint64_t> created(1000);
        // Inside a scope the spawn and the query_end that flushes it are counted apart: query_end also runs the
        // scene observers that add the transform companions and the runtime's bookkeeping of the reserved ids.
        u64 spawnAllocations = 0;
        u64 endAllocations = 0;
        int32_t spawned = 0;
        const auto spawnRound = [&]() {
            if (!inScope) {
                const allocation_scope scope = {};
                spawned = spawn(api, parts, created);
                spawnAllocations = scope.allocation_count();
                return;
            }
            fixture.base.inside_scope(
              [&](const conjure_query_scope &opened) {
                  allocation_scope scope = {};
                  spawned = spawn(api, parts, created);
                  spawnAllocations = scope.allocation_count();
                  scope.reset();
                  api.query_end(opened.scope_id);
                  endAllocations = scope.allocation_count();
                  CHECK_FALSE(world.is_locked());
              },
              false
            );
        };
        // Four warm-up rounds: the archetypes, their chunks, the scratch lists, the deferred buffers, the runtime's
        // reservation table and the staging buffer reach their size. The world's two observer buffers take turns
        // (the companions the scene adds at the flush go through them), so each records in every second round.
        for (u32 warm = 0; warm < 4; ++warm) {
            CAPTURE(warm);
            spawnRound();
            REQUIRE(spawned == 1000);
            for (const uint64_t id : created) {
                CAPTURE(id);
                CONJURE_REQUIRE_OK(world.destroy_entity(ecs::entity::from_u64(id)));
            }
        }
        spawnRound();
        CHECK(spawned == 1000);
        CHECK(spawnAllocations == 0);
        CHECK(endAllocations == 0);
    }
}
