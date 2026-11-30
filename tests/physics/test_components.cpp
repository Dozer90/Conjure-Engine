#include "conjure/testing/doctest.h"
#include "physics_test_fixture.h"

#include "conjure/assets/asset_ref.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/reflect/type_info.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/ecs_error.h"
#include "conjure/ecs/serialization.h"
#include "conjure/ecs/world.h"
#include "conjure/ecs/world_hash.h"
#include "conjure/physics/collision_mesh_asset.h"
#include "conjure/physics/components.h"
#include "conjure/physics/register.h"

#include <cstddef>
#include <string>
#include <type_traits>

using namespace conjure;
using namespace physics_test;

namespace {

    template <typename ComponentType>
    void check_field(std::string_view name, usize offset) {
        const core::reflect::type_info *info = core::reflect::type_info_of<ComponentType>();
        REQUIRE(info != nullptr);
        const core::reflect::field_info *field = info->find_field(name);
        REQUIRE_MESSAGE(field != nullptr, std::string(name));
        CHECK(field->offset == offset);
    }
}

TEST_SUITE("physics/components") {

    TEST_CASE("components - registration of all eight types succeeds and is idempotent") {
        ecs::component_registry registry = {};
        CONJURE_REQUIRE_OK(physics::register_components(registry));
        const u32 count = registry.count();
        CONJURE_REQUIRE_OK(physics::register_components(registry));
        CHECK(registry.count() == count);
        CHECK(registry.id_of<physics::rigid_body>().is_valid());
        CHECK(registry.id_of<physics::box_collider>().is_valid());
        CHECK(registry.id_of<physics::sphere_collider>().is_valid());
        CHECK(registry.id_of<physics::capsule_collider>().is_valid());
        CHECK(registry.id_of<physics::convex_collider>().is_valid());
        CHECK(registry.id_of<physics::mesh_collider>().is_valid());
        CHECK(registry.id_of<physics::physics_material>().is_valid());
        CHECK(registry.id_of<physics::character_controller>().is_valid());
        CHECK(registry.find(core::string_id("conjure.physics.rigid_body")) == registry.id_of<physics::rigid_body>());
        const ecs::component_id materialId = registry.id_of<physics::physics_material>();
        CHECK(registry.find(core::string_id("conjure.physics.physics_material")) == materialId);
        const ecs::component_info &info = registry.info(registry.id_of<physics::convex_collider>());
        REQUIRE(info.assetRefFieldOffsets.size() == 1);
        CHECK(info.assetRefFieldOffsets[0] == offsetof(physics::convex_collider, mesh));
        CHECK(registry.info(registry.id_of<physics::mesh_collider>()).assetRefFieldOffsets.size() == 1);
    }

    TEST_CASE("regression - sweep-2026-11-12 F629: physics_material registers under its struct name") {
        ecs::component_registry registry = {};
        CONJURE_REQUIRE_OK(physics::register_components(registry));
        const ecs::component_id materialId = registry.id_of<physics::physics_material>();
        REQUIRE(materialId.is_valid());
        CHECK(registry.info(materialId).name == core::string_id("conjure.physics.physics_material"));
        CHECK_FALSE(registry.find(core::string_id("conjure.physics.material")).is_valid());
        const core::reflect::type_info *reflected = core::reflect::type_info_of<physics::physics_material>();
        REQUIRE(reflected != nullptr);
        CHECK(reflected->name == "conjure.physics.physics_material");
        CHECK(
          registry.info(registry.id_of<physics::box_collider>()).name == core::string_id("conjure.physics.box_collider")
        );
        CHECK(
          registry.info(registry.id_of<physics::character_controller>()).name ==
          core::string_id("conjure.physics.character_controller")
        );
    }

    TEST_CASE("components - registration fails cleanly on a conflicting registry") {
        ecs::component_registry registry = {};
        ecs::dynamic_component_desc impostor = {};
        impostor.name = core::string_id("conjure.physics.physics_material");
        impostor.size = 16;
        impostor.alignment = 8;
        const std::array<ecs::dynamic_field_desc, 1> fields = {
            ecs::dynamic_field_desc{core::string_id("a"), core::reflect::type_id_of<u64>(), 0},
        };
        impostor.fields = fields;
        CONJURE_REQUIRE_OK(registry.register_dynamic(impostor));
        CONJURE_CHECK_ERROR(physics::register_components(registry), ecs::ecs_error::NAME_CONFLICT);
    }

    TEST_CASE("components - reflection offsets match offsetof") {
        check_field<physics::rigid_body>("motionType", offsetof(physics::rigid_body, motionType));
        check_field<physics::rigid_body>("layer", offsetof(physics::rigid_body, layer));
        check_field<physics::rigid_body>("flags", offsetof(physics::rigid_body, flags));
        check_field<physics::rigid_body>("mass", offsetof(physics::rigid_body, mass));
        check_field<physics::rigid_body>("linearDamping", offsetof(physics::rigid_body, linearDamping));
        check_field<physics::rigid_body>("angularDamping", offsetof(physics::rigid_body, angularDamping));
        check_field<physics::rigid_body>("gravityFactor", offsetof(physics::rigid_body, gravityFactor));
        check_field<physics::rigid_body>("maxLinearVelocity", offsetof(physics::rigid_body, maxLinearVelocity));
        check_field<physics::rigid_body>("linearVelocity", offsetof(physics::rigid_body, linearVelocity));
        check_field<physics::rigid_body>("angularVelocity", offsetof(physics::rigid_body, angularVelocity));
        check_field<physics::rigid_body>("isSleeping", offsetof(physics::rigid_body, isSleeping));
        check_field<physics::box_collider>("halfExtents", offsetof(physics::box_collider, halfExtents));
        check_field<physics::box_collider>("rotation", offsetof(physics::box_collider, rotation));
        check_field<physics::box_collider>("isTrigger", offsetof(physics::box_collider, isTrigger));
        check_field<physics::sphere_collider>("radius", offsetof(physics::sphere_collider, radius));
        check_field<physics::capsule_collider>("halfHeight", offsetof(physics::capsule_collider, halfHeight));
        check_field<physics::convex_collider>("mesh", offsetof(physics::convex_collider, mesh));
        check_field<physics::convex_collider>("convexRadius", offsetof(physics::convex_collider, convexRadius));
        check_field<physics::mesh_collider>("mesh", offsetof(physics::mesh_collider, mesh));
        check_field<physics::physics_material>("restitution", offsetof(physics::physics_material, restitution));

        const core::reflect::type_info *body = core::reflect::type_info_of<physics::rigid_body>();
        REQUIRE(body != nullptr);
        CHECK(body->size == sizeof(physics::rigid_body));
        CHECK(body->fields.size() == 11);
        CHECK(body->find_field("linearVelocity")->attributes.readOnly);
        CHECK(body->find_field("isSleeping")->attributes.readOnly);
        CHECK_FALSE(body->find_field("mass")->attributes.readOnly);
        CHECK(body->find_field("flags")->kind == core::reflect::field_kind::ENUM);
        CHECK(body->find_field("flags")->enumType->isFlags);
        CHECK(body->find_field("motionType")->enumType->find_value("KINEMATIC") == 1);
    }

    TEST_CASE("components - rigid_body is 52 bytes and trivially copyable") {
        static_assert(sizeof(physics::rigid_body) == 52);
        static_assert(alignof(physics::rigid_body) == 4);
        static_assert(std::is_trivially_copyable_v<physics::rigid_body>);
        static_assert(sizeof(physics::box_collider) == 44);
        static_assert(sizeof(physics::sphere_collider) == 20);
        static_assert(sizeof(physics::capsule_collider) == 40);
        static_assert(sizeof(physics::convex_collider) == 64);
        static_assert(sizeof(physics::mesh_collider) == 32);
        const physics::rigid_body body = {};
        CHECK(body.motionType == physics::motion_type::DYNAMIC);
        CHECK(body.flags == physics::rigid_body_flags::ALLOW_SLEEPING);
        CHECK(body.mass == 1.0f);
        CHECK(body.maxLinearVelocity == 500.0f);
        CHECK_FALSE(body.isSleeping);
    }

    TEST_CASE("rigid_body_flags - flag operators compose and test") {
        using physics::rigid_body_flags;
        rigid_body_flags flags = rigid_body_flags::ALLOW_SLEEPING | rigid_body_flags::LOCK_ROTATION;
        CHECK(has_flag(flags, rigid_body_flags::ALLOW_SLEEPING));
        CHECK(has_flag(flags, rigid_body_flags::LOCK_ROTATION));
        CHECK_FALSE(has_flag(flags, rigid_body_flags::START_ASLEEP));
        flags |= rigid_body_flags::START_ASLEEP;
        CHECK(has_flag(flags, rigid_body_flags::START_ASLEEP));
        flags &= ~rigid_body_flags::ALLOW_SLEEPING;
        CHECK_FALSE(has_flag(flags, rigid_body_flags::ALLOW_SLEEPING));
        CHECK(to_underlying(rigid_body_flags::USE_GYROSCOPIC_FORCE) == (1u << 11));
        CHECK(to_underlying(rigid_body_flags::NONE) == 0u);
    }

    TEST_CASE("components - component_to_json and from_json round trip including asset_ref uuids") {
        ecs::component_registry registry = {};
        register_physics_test_components(registry);
        ecs::world world(registry);
        const core::result<ecs::entity> created = world.create_entity();
        REQUIRE(created.has_value());
        const ecs::entity entity = created.value();

        physics::rigid_body body = {};
        body.motionType = physics::motion_type::KINEMATIC;
        body.layer = 3;
        body.flags = physics::rigid_body_flags::LOCK_ROTATION | physics::rigid_body_flags::CONTINUOUS_COLLISION;
        body.mass = 2.5f;
        body.linearVelocity = math::vec3(1.0f, 2.0f, 3.0f);
        body.isSleeping = true;
        CONJURE_REQUIRE_OK(world.add<physics::rigid_body>(entity, body));
        physics::convex_collider convex = {};
        convex.mesh = assets::asset_ref<physics::collision_mesh_asset>(core::uuid(
          0x1122334455667788ull,
          0x99AABBCCDDEEFF00ull
        ));
        convex.convexRadius = 0.1f;
        convex.isTrigger = true;
        CONJURE_REQUIRE_OK(world.add<physics::convex_collider>(entity, convex));

        core::json::writer out = {};
        CONJURE_REQUIRE_OK(ecs::component_to_json(world, entity, registry.id_of<physics::rigid_body>(), out));
        const std::string bodyText = out.finish();
        CHECK(bodyText.find("\"motionType\":\"KINEMATIC\"") != std::string::npos);
        CHECK(bodyText.find("CONTINUOUS_COLLISION|LOCK_ROTATION") != std::string::npos);
        CHECK(bodyText.find("\"isSleeping\":true") != std::string::npos);

        core::json::writer convexOut = {};
        CONJURE_REQUIRE_OK(ecs::component_to_json(
          world,
          entity,
          registry.id_of<physics::convex_collider>(),
          convexOut
        ));
        const std::string convexText = convexOut.finish();
        CHECK(convexText.find("\"mesh\":\"11223344-5566-7788-99aa-bbccddeeff00\"") != std::string::npos);

        // Read into a second entity.
        const core::result<ecs::entity> other = world.create_entity();
        REQUIRE(other.has_value());
        CONJURE_REQUIRE_OK(world.add<physics::rigid_body>(other.value()));
        CONJURE_REQUIRE_OK(world.add<physics::convex_collider>(other.value()));
        const core::result<core::json::document> bodyDocument = core::json::document::parse(bodyText);
        CONJURE_REQUIRE_OK(bodyDocument);
        CONJURE_REQUIRE_OK(ecs::component_from_json(
          world,
          other.value(),
          registry.id_of<physics::rigid_body>(),
          bodyDocument.value().root()
        ));
        const physics::rigid_body *restored = world.get<physics::rigid_body>(other.value());
        REQUIRE(restored != nullptr);
        CHECK(*restored == body);

        const core::result<core::json::document> convexDocument = core::json::document::parse(convexText);
        CONJURE_REQUIRE_OK(convexDocument);
        CONJURE_REQUIRE_OK(ecs::component_from_json(
          world,
          other.value(),
          registry.id_of<physics::convex_collider>(),
          convexDocument.value().root()
        ));
        const physics::convex_collider *restoredConvex = world.get<physics::convex_collider>(other.value());
        REQUIRE(restoredConvex != nullptr);
        CHECK(restoredConvex->mesh.id() == convex.mesh.id());
        CHECK_FALSE(restoredConvex->mesh.is_bound());
        CHECK(restoredConvex->convexRadius == doctest::Approx(0.1f));
        CHECK(restoredConvex->isTrigger);
        CONJURE_CHECK_OK(world.validate());
    }

    TEST_CASE("components - world_hash changes when mass changes") {
        ecs::component_registry registry = {};
        register_physics_test_components(registry);
        ecs::world world(registry);
        const core::result<ecs::entity> created = world.create_entity();
        REQUIRE(created.has_value());
        CONJURE_REQUIRE_OK(world.add<physics::rigid_body>(created.value()));
        const u64 before = ecs::world_hash(world);
        physics::rigid_body *body = world.get<physics::rigid_body>(created.value());
        REQUIRE(body != nullptr);
        body->mass = 7.0f;
        CHECK(ecs::world_hash(world) != before);
        body->mass = 1.0f;
        CHECK(ecs::world_hash(world) == before);
    }

    TEST_CASE("plan_collider_body - the colliders a body keeps, a pending mesh, the trigger flag of all of them") {
        using physics::collider_body_plan;
        using physics::motion_type;
        const math::vec3 unit(1.0f);
        // No collider, no body.
        CHECK_FALSE(physics::plan_collider_body({}, motion_type::STATIC, unit).builds());
        CHECK(physics::plan_collider_body({}, motion_type::STATIC, unit) == collider_body_plan{});
        // Each kind kept, the plan building a body of them.
        const physics::box_collider box = {};
        const physics::sphere_collider sphere = {};
        physics::capsule_collider capsule = {};
        physics::collider_set set = {.box = &box, .sphere = &sphere, .capsule = &capsule};
        collider_body_plan plan = physics::plan_collider_body(set, motion_type::DYNAMIC, unit);
        CHECK(plan.builds());
        CHECK(plan.box);
        CHECK(plan.sphere);
        CHECK(plan.capsule);
        CHECK_FALSE(plan.convex);
        CHECK_FALSE(plan.mesh);
        CHECK_FALSE(plan.isTrigger);
        CHECK(plan.scaled);
        // Mixed trigger flags make no trigger; every collider a trigger makes one.
        capsule.isTrigger = true;
        CHECK_FALSE(physics::plan_collider_body(set, motion_type::DYNAMIC, unit).isTrigger);
        const physics::collider_set alone = {.capsule = &capsule};
        CHECK(physics::plan_collider_body(alone, motion_type::DYNAMIC, unit).isTrigger);

        // A convex or mesh collider without a mesh is left out; one whose mesh is not loaded makes the body wait,
        // nothing built, except a mesh collider on a DYNAMIC body, which is dropped and waits for nothing.
        const assets::asset_ref<physics::collision_mesh_asset> unloaded(core::uuid(7, 9));
        physics::convex_collider convex = {};
        physics::mesh_collider mesh = {};
        const physics::collider_set withConvex = {.box = &box, .convex = &convex};
        plan = physics::plan_collider_body(withConvex, motion_type::DYNAMIC, unit);
        CHECK(plan.builds());
        CHECK_FALSE(plan.convex);
        convex.mesh = unloaded;
        plan = physics::plan_collider_body(withConvex, motion_type::DYNAMIC, unit);
        CHECK(plan.pending);
        CHECK_FALSE(plan.builds());
        const physics::collider_set withMesh = {.box = &box, .mesh = &mesh};
        CHECK_FALSE(physics::plan_collider_body(withMesh, motion_type::STATIC, unit).mesh);
        mesh.mesh = unloaded;
        CHECK(physics::plan_collider_body(withMesh, motion_type::STATIC, unit).pending);
        CHECK(physics::plan_collider_body(withMesh, motion_type::KINEMATIC, unit).pending);
        plan = physics::plan_collider_body(withMesh, motion_type::DYNAMIC, unit);
        CHECK_FALSE(plan.pending);
        CHECK_FALSE(plan.mesh);
        CHECK(plan.box);
        CHECK(plan.builds());
        const physics::collider_set meshAlone = {.mesh = &mesh};
        CHECK_FALSE(physics::plan_collider_body(meshAlone, motion_type::DYNAMIC, unit).builds());
    }

    TEST_CASE("plan_collider_body - a scale applies where every collider can carry it, as Jolt's shapes take one") {
        using physics::motion_type;
        const auto scaled = [](const physics::collider_set &set, const math::vec3 &scale) {
            return physics::plan_collider_body(set, motion_type::STATIC, scale).scaled;
        };
        const physics::box_collider box = {};
        const physics::sphere_collider sphere = {};
        const physics::capsule_collider capsule = {};
        const math::vec3 stretched(2.0f, 1.0f, 1.0f);
        // Alone at the body's origin: a box takes any scale but a zero one, a sphere and a capsule a uniform one only
        // (its sign aside).
        CHECK(scaled({.box = &box}, stretched));
        CHECK(scaled({.box = &box}, math::vec3(-1.0f, 2.0f, 3.0f)));
        CHECK_FALSE(scaled({.box = &box}, math::vec3(1.0f, 0.0f, 1.0f)));
        CHECK_FALSE(scaled({.sphere = &sphere}, stretched));
        CHECK(scaled({.sphere = &sphere}, math::vec3(2.0f)));
        CHECK(scaled({.sphere = &sphere}, math::vec3(-2.0f, 2.0f, 2.0f)));
        CHECK_FALSE(scaled({.capsule = &capsule}, math::vec3(1.0f, 2.0f, 1.0f)));
        CHECK(scaled({.capsule = &capsule}, math::vec3(3.0f)));
        // A unit scale always applies, whatever the colliders.
        CHECK(scaled({.sphere = &sphere, .capsule = &capsule}, math::vec3(1.0f)));
        // Together (a compound): every collider must take it.
        CHECK_FALSE(scaled({.box = &box, .sphere = &sphere}, stretched));
        CHECK(scaled({.box = &box, .sphere = &sphere}, math::vec3(2.0f)));
        // A box turned in the body takes a scale its turn keeps axis-aligned (a quarter turn about y swaps x and z),
        // not one it would shear (an eighth of a turn).
        physics::box_collider quarter = {};
        quarter.rotation = glm::angleAxis(math::radians(90.0f), math::vec3(0.0f, 1.0f, 0.0f));
        physics::box_collider eighth = {};
        eighth.rotation = glm::angleAxis(math::radians(45.0f), math::vec3(0.0f, 1.0f, 0.0f));
        CHECK(scaled({.box = &quarter}, stretched));
        CHECK_FALSE(scaled({.box = &eighth}, stretched));
        CHECK(scaled({.box = &eighth}, math::vec3(1.0f, 3.0f, 1.0f)));
        CHECK(scaled({.box = &eighth}, math::vec3(2.0f)));
        // A capsule turned a quarter about z lies along x: the scale turned into its space must be uniform too.
        physics::capsule_collider lying = {};
        lying.rotation = glm::angleAxis(math::radians(90.0f), math::vec3(0.0f, 0.0f, 1.0f));
        CHECK_FALSE(scaled({.box = &box, .capsule = &lying}, stretched));
        CHECK(scaled({.box = &box, .capsule = &lying}, math::vec3(2.0f)));
    }

    TEST_CASE("physics_material - defaults combine as the design states") {
        const physics::physics_material material = {};
        CHECK(material.friction == doctest::Approx(0.5f));
        CHECK(material.restitution == doctest::Approx(0.0f));
        static_assert(sizeof(physics::physics_material) == 8);
    }
}
