#include "conjure/testing/doctest.h"

#include "ecs_test_fixture.h"

#include "conjure/testing/assert_capture.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/memory_guard.h"

#include "conjure/core/event.h"
#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/core/reflect/field_info.h"
#include "conjure/core/reflect/reflect.h"
#include "conjure/core/string_id.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/component_type_desc.h"
#include "conjure/ecs/ecs_error.h"
#include "conjure/ecs/serialization.h"
#include "conjure/ecs/world.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::ecs;
using namespace ecs_test;

namespace registry_test {

    struct odd_handle {
        u8 bytes[3] = {};
    };

    struct with_odd_handle {
        odd_handle handle = {};
        u8 pad = 0;
    };

    struct same_name_other_layout {
        f32 x = 0.0f;
        f32 y = 0.0f;
    };

    struct same_layout_twin {
        f32 x = 0.0f;
        f32 y = 0.0f;
        f32 z = 0.0f;
    };

    struct oversized {
        std::array<u8, 4097> bytes = {};
    };

    struct alignas(128) over_aligned {
        std::array<f32, 32> values = {};
    };

    // Padded by hand to a multiple of the alignment so MSVC does not warn (C4324) about padding.
    struct alignas(32) non_trivial_aligned {
        std::string text = {};
        std::array<u8, 32 - sizeof(std::string) % 32> values = {};
    };

    /// <summary>
    /// A module's non-trivial component (code sweep A14-3): its ops are the module binary's code.
    /// </summary>
    struct module_text {
        std::string text = "module default";
    };
}

template <>
struct conjure::core::reflect::reflect_kind_override<registry_test::odd_handle> {
    static constexpr conjure::core::reflect::field_kind KIND = conjure::core::reflect::field_kind::ENTITY;
    static constexpr std::string_view NAME = "test.odd_handle";
};

CONJURE_REFLECT_STRUCT(registry_test::with_odd_handle, "test.with_odd_handle",
    CONJURE_FIELD(handle),
    CONJURE_FIELD(pad));
CONJURE_REFLECT_STRUCT(registry_test::same_name_other_layout, "test.same_name_other_layout",
    CONJURE_FIELD(x),
    CONJURE_FIELD(y));
CONJURE_REFLECT_STRUCT(registry_test::same_layout_twin, "test.same_layout_twin",
    CONJURE_FIELD(x),
    CONJURE_FIELD(y),
    CONJURE_FIELD(z));
CONJURE_REFLECT_STRUCT(registry_test::oversized, "test.oversized", CONJURE_FIELD(bytes));
CONJURE_REFLECT_STRUCT(registry_test::over_aligned, "test.over_aligned", CONJURE_FIELD(values));
CONJURE_REFLECT_STRUCT(registry_test::non_trivial_aligned, "test.non_trivial_aligned",
    CONJURE_FIELD(values),
    CONJURE_FIELD(text));

CONJURE_COMPONENT(registry_test::with_odd_handle, "test.with_odd_handle");
CONJURE_COMPONENT(registry_test::same_name_other_layout, "test.position");
CONJURE_COMPONENT(registry_test::same_layout_twin, "test.position");
CONJURE_COMPONENT(registry_test::oversized, "test.oversized");
CONJURE_COMPONENT(registry_test::over_aligned, "test.over_aligned");
CONJURE_COMPONENT(registry_test::non_trivial_aligned, "test.non_trivial_aligned");
CONJURE_REFLECT_STRUCT(registry_test::module_text, "test.module_text", CONJURE_FIELD(text));
CONJURE_COMPONENT(registry_test::module_text, "test.module_text");

namespace {
    dynamic_component_desc make_dynamic(
      std::string_view name,
      std::span<const dynamic_field_desc> fields,
      u32 size,
      u32 alignment
    ) {
        dynamic_component_desc desc = {};
        desc.name = core::string_id(name);
        desc.fields = fields;
        desc.size = size;
        desc.alignment = alignment;
        return desc;
    }

    /// <summary>
    /// The calls each "binary" of module_text's ops received: index 0 for the first, 1 for the rebuilt one.
    /// </summary>
    std::array<u32, 2> sBinaryOpsCalls = {};

    /// <summary>
    /// The ops of module_text as one binary of its module compiled them: counted per binary, then the real
    /// lifecycle, so values stay valid whichever binary built them (the layout is the same).
    /// </summary>
    template <usize Binary>
    struct binary_ops {
        static void construct(void *destination, u32 count) {
            ++sBinaryOpsCalls[Binary];
            make_component_ops<registry_test::module_text>().constructDefault(destination, count);
        }

        static void destruct(void *object, u32 count) {
            ++sBinaryOpsCalls[Binary];
            make_component_ops<registry_test::module_text>().destruct(object, count);
        }

        static void relocate(void *destination, void *source, u32 count) {
            ++sBinaryOpsCalls[Binary];
            make_component_ops<registry_test::module_text>().relocate(destination, source, count);
        }

        static void copy(void *destination, const void *source, u32 count) {
            ++sBinaryOpsCalls[Binary];
            make_component_ops<registry_test::module_text>().copy(destination, source, count);
        }

        [[nodiscard]] static component_type_desc desc() {
            component_type_desc described = describe_component<registry_test::module_text>();
            described.ops = component_ops{&construct, &destruct, &relocate, &copy};
            return described;
        }
    };
}

TEST_SUITE("ecs/component_registry") {

    TEST_CASE("component_registry - rebind_ops replaces the ops of a matching layout and refuses a different one") {
        component_registry registry = {};
        const core::result<component_id> id = registry.register_described(binary_ops<0>::desc());
        CONJURE_REQUIRE_OK(id);
        world world(registry);
        sBinaryOpsCalls = {};

        // The rebuilt binary registers the name again: the registry keeps the first binary's ops.
        CHECK(registry.register_described(binary_ops<1>::desc()).value() == id.value());
        CHECK(registry.info(id.value()).ops.constructDefault == &binary_ops<0>::construct);

        u32 redefinitions = 0;
        const core::event_subscription token = registry.on_redefined().subscribe([&](const component_info &) {
            ++redefinitions;
        });
        CONJURE_REQUIRE_OK(registry.rebind_ops(id.value(), binary_ops<1>::desc()));
        CHECK(redefinitions == 1);
        CHECK(registry.info(id.value()).ops.constructDefault == &binary_ops<1>::construct);
        CHECK(registry.info(id.value()).reflection != nullptr);
        CHECK(registry.is_available(id.value()));

        const core::result<entity> created = world.create_entity();
        CONJURE_REQUIRE_OK(created);
        CONJURE_REQUIRE_OK(world.add_raw(created.value(), id.value()));
        CHECK(sBinaryOpsCalls[0] == 0);
        CHECK(sBinaryOpsCalls[1] == 1);
        CONJURE_REQUIRE_OK(world.destroy_entity(created.value()));
        CHECK(sBinaryOpsCalls[0] == 0);

        // A different layout, another name, an unknown id, a dynamic type and unresolved_components are refused.
        component_type_desc wider = binary_ops<1>::desc();
        wider.size += 8;
        CONJURE_CHECK_ERROR(registry.rebind_ops(id.value(), wider), ecs_error::NAME_CONFLICT);
        component_type_desc flagged = binary_ops<1>::desc();
        flagged.flags |= component_flags::TRANSIENT;
        CONJURE_CHECK_ERROR(registry.rebind_ops(id.value(), flagged), ecs_error::NAME_CONFLICT);
        component_type_desc renamed = binary_ops<1>::desc();
        renamed.name = "test.other_text";
        CONJURE_CHECK_ERROR(registry.rebind_ops(id.value(), renamed), ecs_error::NAME_CONFLICT);
        CONJURE_CHECK_ERROR(
          registry.rebind_ops(component_id{200}, binary_ops<1>::desc()),
          ecs_error::UNKNOWN_COMPONENT
        );
        CONJURE_CHECK_ERROR(registry.rebind_ops(component_id{0}, binary_ops<1>::desc()), ecs_error::UNKNOWN_COMPONENT);
        const std::array<dynamic_field_desc, 1> fields = {
            dynamic_field_desc{core::string_id("value"), core::reflect::type_id_of<f32>(), 0},
        };
        const core::result<component_id> dynamic = registry.register_dynamic(make_dynamic("dyn.rebind", fields, 4, 4));
        CONJURE_REQUIRE_OK(dynamic);
        CONJURE_CHECK_ERROR(registry.rebind_ops(dynamic.value(), binary_ops<1>::desc()), ecs_error::UNKNOWN_COMPONENT);
        CHECK(registry.info(id.value()).ops.constructDefault == &binary_ops<1>::construct);
        CHECK(redefinitions == 1);
    }

    TEST_CASE("regression - code sweep A14-3 detach_ops leaves a type without code until rebind_ops supplies it") {
        component_registry registry = {};
        const core::result<component_id> id = registry.register_described(binary_ops<0>::desc());
        CONJURE_REQUIRE_OK(id);
        world world(registry);
        sBinaryOpsCalls = {};
        component_mask textMask = {};
        textMask.set(id.value());

        // A live instance of a non-trivial type holds the module's code: it is stripped first. Adding it to an
        // empty entity caches the archetype and the empty archetype's edge to it.
        const core::result<entity> holder = world.create_entity();
        CONJURE_REQUIRE_OK(holder);
        CONJURE_REQUIRE_OK(world.add_raw(holder.value(), id.value()));
        CONJURE_CHECK_ERROR(registry.detach_ops(id.value()), ecs_error::COMPONENT_IN_USE);
        CHECK(registry.is_available(id.value()));
        CONJURE_REQUIRE_OK(world.destroy_entity(holder.value()));

        // The module's binary is about to close: nothing may call its code afterwards.
        CONJURE_REQUIRE_OK(registry.detach_ops(id.value()));
        CONJURE_REQUIRE_OK(registry.detach_ops(id.value()));
        CHECK_FALSE(registry.is_available(id.value()));
        CHECK(registry.first_unavailable(textMask) == id.value());
        CHECK_FALSE(registry.first_unavailable(component_mask{}).is_valid());
        const component_info &detached = registry.info(id.value());
        CHECK(detached.ops.constructDefault == nullptr);
        CHECK(detached.ops.destruct == nullptr);
        CHECK(detached.ops.copy == nullptr);
        CHECK(detached.ops.relocate == nullptr);
        CHECK(detached.reflection != nullptr);
        CHECK(registry.find(core::string_id("test.module_text")) == id.value());

        // The world refuses every new instance, through the cached archetype and edge too, and runs no code.
        const u32 callsBefore = sBinaryOpsCalls[0];
        const core::result<entity> plain = world.create_entity();
        CONJURE_REQUIRE_OK(plain);
        CONJURE_CHECK_ERROR(world.add_raw(plain.value(), id.value()), ecs_error::UNKNOWN_COMPONENT);
        CONJURE_CHECK_ERROR(world.create_entity(textMask), ecs_error::UNKNOWN_COMPONENT);
        CHECK(sBinaryOpsCalls[0] == callsBefore);
        CHECK(world.instance_count(id.value()) == 0);

        // The rebuilt binary's code makes the type available again.
        CONJURE_REQUIRE_OK(registry.rebind_ops(id.value(), binary_ops<1>::desc()));
        CHECK(registry.is_available(id.value()));
        CHECK_FALSE(registry.first_unavailable(textMask).is_valid());
        CONJURE_REQUIRE_OK(world.add_raw(plain.value(), id.value()));
        CHECK(sBinaryOpsCalls[0] == callsBefore);
        CHECK(sBinaryOpsCalls[1] == 1);
        CONJURE_REQUIRE_OK(world.destroy_entity(plain.value()));

        // Unknown ids, unresolved_components and dynamic types are not module code.
        CONJURE_CHECK_ERROR(registry.detach_ops(component_id{200}), ecs_error::UNKNOWN_COMPONENT);
        CONJURE_CHECK_ERROR(registry.detach_ops(component_id{0}), ecs_error::UNKNOWN_COMPONENT);
        CHECK_FALSE(registry.is_available(component_id{200}));
    }

    TEST_CASE("regression - code sweep A14-3 an entity keeping an unavailable trivial type still moves") {
        // A trivially copyable type keeps its columns when its code is taken out (a reload whose rebind was
        // refused leaves it so). A move refuses only an unavailable type it adds: whether the edge to the
        // destination is cached must not decide if the entity can gain or lose other types.
        component_registry registry = {};
        const core::result<component_id> kept = registry.register_component<position>();
        const core::result<component_id> other = registry.register_component<velocity>();
        const core::result<component_id> extra = registry.register_component<health>();
        CONJURE_REQUIRE_OK(kept);
        CONJURE_REQUIRE_OK(other);
        CONJURE_REQUIRE_OK(extra);
        world world(registry);
        component_mask both = {};
        both.set(kept.value());
        both.set(other.value());
        const core::result<entity> holder = world.create_entity(both);
        CONJURE_REQUIRE_OK(holder);

        CONJURE_REQUIRE_OK(registry.detach_ops(kept.value()));
        CHECK_FALSE(registry.is_available(kept.value()));

        // No edge out of {kept, other} is cached yet.
        CONJURE_REQUIRE_OK(world.remove_raw(holder.value(), other.value()));
        CONJURE_REQUIRE_OK(world.add_raw(holder.value(), extra.value()));
        CHECK(world.has_raw(holder.value(), kept.value()));
        CHECK_FALSE(world.has_raw(holder.value(), other.value()));
        CHECK(world.has_raw(holder.value(), extra.value()));
        CHECK(world.instance_count(kept.value()) == 1);

        // A new instance of the unavailable type is still refused, by an add and by a creation.
        const core::result<entity> fresh = world.create_entity();
        CONJURE_REQUIRE_OK(fresh);
        CONJURE_CHECK_ERROR(world.add_raw(fresh.value(), kept.value()), ecs_error::UNKNOWN_COMPONENT);
        CONJURE_CHECK_ERROR(world.create_entity(both), ecs_error::UNKNOWN_COMPONENT);
        CHECK(world.instance_count(kept.value()) == 1);
    }

    TEST_CASE("component_registry - holds_redefinition names the holding thread only") {
        // A managed redefinition inside a module reload the application holds checks this instead of taking a
        // second hold, which is refused even on the holding thread.
        component_registry registry = {};
        CHECK_FALSE(registry.holds_redefinition());
        core::result<registry_redefinition_scope> held = registry.hold_for_redefinition();
        CONJURE_REQUIRE_OK(held);
        CHECK(registry.holds_redefinition());
        CONJURE_CHECK_ERROR(registry.hold_for_redefinition(), ecs_error::REGISTRY_BUSY);
        std::atomic<bool> heldElsewhere = true;
        core::jobs::dedicated_thread("hold probe", [&](std::stop_token) {
            heldElsewhere.store(registry.holds_redefinition(), std::memory_order_release);
        }).join();
        CHECK_FALSE(heldElsewhere.load(std::memory_order_acquire));
        held.value().release();
        CHECK_FALSE(registry.holds_redefinition());
    }

    TEST_CASE("component_registry - detach_ops and rebind_ops wait for a quiescent registry") {
        component_registry registry = {};
        const core::result<component_id> id = registry.register_described(binary_ops<0>::desc());
        CONJURE_REQUIRE_OK(id);
        world world(registry);

        std::atomic<bool> opened = false;
        core::jobs::dedicated_thread reader("registry reader", [&](std::stop_token stop) {
            const registry_read_scope reading(registry);
            opened.store(true, std::memory_order_release);
            while (!stop.stop_requested()) {
                std::this_thread::yield();
            }
        });
        while (!opened.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        CONJURE_CHECK_ERROR(registry.detach_ops(id.value()), ecs_error::REGISTRY_BUSY);
        CHECK(registry.is_available(id.value()));
        CONJURE_CHECK_ERROR(registry.rebind_ops(id.value(), binary_ops<1>::desc()), ecs_error::REGISTRY_BUSY);
        CHECK(registry.info(id.value()).ops.constructDefault == &binary_ops<0>::construct);
        reader.request_stop();
        reader.join();

        CONJURE_REQUIRE_OK(registry.detach_ops(id.value()));
        CONJURE_REQUIRE_OK(registry.rebind_ops(id.value(), binary_ops<1>::desc()));
        CHECK(registry.info(id.value()).ops.constructDefault == &binary_ops<1>::construct);
    }

    TEST_CASE("component_registry - Add Component groups survive a reload without changing a component's identity") {
        component_registry registry = {};
        const auto custom = registry.register_component<position>(component_flags::NONE, "Gameplay", "Point");
        CONJURE_REQUIRE_OK(custom);
        const auto again = registry.register_component<position>();
        CONJURE_REQUIRE_OK(again);
        CHECK(custom.value() == again.value());
        CHECK(registry.info(custom.value()).menuGroup.view() == "Gameplay");
        CHECK(registry.info(custom.value()).menuTitle.view() == "Point");

        const auto plugin = registry.register_described(binary_ops<0>::desc());
        CONJURE_REQUIRE_OK(plugin);
        CHECK(registry.info(plugin.value()).menuGroup.view() == "Plugin");
        CONJURE_REQUIRE_OK(registry.detach_ops(plugin.value()));
        CONJURE_REQUIRE_OK(registry.rebind_ops(plugin.value(), binary_ops<1>::desc()));
        CHECK(registry.info(plugin.value()).menuGroup.view() == "Plugin");

        const std::array fields = {dynamic_field_desc{core::string_id("hits"), core::reflect::type_id_of<i32>(), 0}};
        const auto script = registry.register_dynamic(make_dynamic("game.Health", fields, 4, 4));
        CONJURE_REQUIRE_OK(script);
        CHECK(registry.info(script.value()).menuGroup.view() == "C# Components");
    }

    TEST_CASE("component_registry - register trivial non trivial and tag") {
        component_registry registry = {};
        CHECK(registry.count() == 1);

        const core::result<component_id> trivial = registry.register_component<position>();
        CONJURE_REQUIRE_OK(trivial);
        const component_info &positionInfo = registry.info(trivial.value());
        CHECK(positionInfo.size == sizeof(position));
        CHECK(positionInfo.alignment == alignof(position));
        CHECK(positionInfo.is_trivial());
        CHECK_FALSE(positionInfo.is_tag());
        CHECK(positionInfo.ops.constructDefault == nullptr);
        CHECK(positionInfo.reflection != nullptr);
        CHECK(positionInfo.serializer.writeJson != nullptr);
        CHECK(positionInfo.name == core::string_id("test.position"));
        CHECK(positionInfo.name.view() == "test.position");

        const core::result<component_id> nonTrivial = registry.register_component<name_component>();
        CONJURE_REQUIRE_OK(nonTrivial);
        const component_info &nameInfo = registry.info(nonTrivial.value());
        CHECK_FALSE(nameInfo.is_trivial());
        CHECK(nameInfo.ops.constructDefault != nullptr);
        CHECK(nameInfo.ops.destruct != nullptr);
        CHECK(nameInfo.ops.relocate != nullptr);
        CHECK(nameInfo.ops.copy != nullptr);

        const core::result<component_id> tag = registry.register_component<player_tag>();
        CONJURE_REQUIRE_OK(tag);
        const component_info &tagInfo = registry.info(tag.value());
        CHECK(tagInfo.is_tag());
        CHECK(tagInfo.size == 0);
        CHECK(tagInfo.reflection == nullptr);

        const core::result<component_id> defaults = registry.register_component<health>();
        CONJURE_REQUIRE_OK(defaults);
        CHECK(registry.info(defaults.value()).defaultValue.size() == sizeof(health));

        CHECK(registry.count() == 5);
        CHECK(trivial.value().value == 1);
        CHECK(nonTrivial.value().value == 2);
        CHECK(tag.value().value == 3);
        CHECK(registry.types().size() == 5);
        CHECK(registry.types()[3].is_tag());
    }

    TEST_CASE("component_registry - same name same layout returns same id") {
        component_registry registry = {};
        CONJURE_REQUIRE_OK(registry.register_component<position>());
        const component_id first = registry.id_of<position>();
        const core::result<component_id> again = registry.register_component<position>();
        CONJURE_REQUIRE_OK(again);
        CHECK(again.value() == first);

        // A different C++ type with the same name, size, alignment and flags shares the id.
        const core::result<component_id> twin = registry.register_component<registry_test::same_layout_twin>();
        CONJURE_REQUIRE_OK(twin);
        CHECK(twin.value() == first);
        CHECK(registry.count() == 2);
    }

    TEST_CASE("component_registry - same name different layout is NAME_CONFLICT") {
        component_registry registry = {};
        CONJURE_REQUIRE_OK(registry.register_component<position>());
        CONJURE_CHECK_ERROR(
          registry.register_component<registry_test::same_name_other_layout>(),
          ecs_error::NAME_CONFLICT
        );
        CONJURE_CHECK_ERROR(
          registry.register_component<position>(component_flags::TRANSIENT),
          ecs_error::NAME_CONFLICT
        );
        CHECK(registry.count() == 2);
    }

    TEST_CASE("component_registry - find by name") {
        component_registry registry = {};
        CONJURE_REQUIRE_OK(registry.register_component<position>());
        CONJURE_REQUIRE_OK(registry.register_component<velocity>());
        CHECK(registry.find(core::string_id("test.velocity")) == registry.id_of<velocity>());
        CHECK(registry.find(core::string_id("test.position")) == registry.id_of<position>());
        CHECK_FALSE(registry.find(core::string_id("test.missing")).is_valid());
        CHECK_FALSE(registry.find(core::string_id()).is_valid());
        CHECK(registry.find(core::string_id(UNRESOLVED_COMPONENTS_NAME)) == component_id{0});
    }

    TEST_CASE("component_registry - id_of cache follows registry serial") {
        component_registry first = {};
        component_registry second = {};
        CHECK(first.serial() != second.serial());
        CHECK(first.serial() != 0);

        CONJURE_REQUIRE_OK(first.register_component<velocity>());
        CONJURE_REQUIRE_OK(first.register_component<position>());
        CONJURE_REQUIRE_OK(second.register_component<position>());

        CHECK(first.id_of<position>().value == 2);
        CHECK(second.id_of<position>().value == 1);
        CHECK(first.id_of<position>().value == 2);
        CHECK_FALSE(second.id_of<velocity>().is_valid());

        // A miss is not cached: registering afterwards is seen.
        CONJURE_REQUIRE_OK(second.register_component<velocity>());
        CHECK(second.id_of<velocity>().value == 2);
    }

    TEST_CASE("component_registry - register_dynamic happy path") {
        component_registry registry = {};
        const std::array<dynamic_field_desc, 3> fields = {
            dynamic_field_desc{core::string_id("speed"), core::reflect::type_id_of<f32>(), 0},
            dynamic_field_desc{core::string_id("hits"), core::reflect::type_id_of<i32>(), 4},
            dynamic_field_desc{core::string_id("target"), core::reflect::type_id_of<entity>(), 8},
        };
        const std::array<std::byte, 16> defaults = {
            std::byte{0}, std::byte{0}, std::byte{0x80}, std::byte{0x3F},     // 1.0f
            std::byte{3}, std::byte{0}, std::byte{0}, std::byte{0},           // 3
            std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0},
            std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0},
        };
        dynamic_component_desc desc = make_dynamic("script.mover", fields, 16, 8);
        desc.defaultValue = defaults;

        const core::result<component_id> registered = registry.register_dynamic(desc);
        CONJURE_REQUIRE_OK(registered);
        const component_info &info = registry.info(registered.value());
        CHECK(has_flag(info.flags, component_flags::DYNAMIC));
        CHECK(has_flag(info.flags, component_flags::TRIVIAL));
        CHECK(info.size == 16);
        CHECK(info.alignment == 8);
        REQUIRE(info.reflection != nullptr);
        CHECK(info.reflection->fields.size() == 3);
        CHECK(info.reflection->fields[2].kind == core::reflect::field_kind::ENTITY);
        CHECK(info.entityFieldOffsets == std::vector<u32>{8});
        CHECK(info.defaultValue.size() == 16);
        CHECK(info.serializer.writeJson == nullptr);
        CHECK(registry.find(core::string_id("script.mover")) == registered.value());
    }

    TEST_CASE("component_registry - rejects bad alignment oversize and limit") {
        component_registry registry = {};
        CONJURE_CHECK_ERROR(registry.register_component<registry_test::oversized>(), ecs_error::COMPONENT_TOO_LARGE);
        CONJURE_CHECK_ERROR(registry.register_component<registry_test::over_aligned>(), ecs_error::BAD_ALIGNMENT);
        CONJURE_CHECK_ERROR(
          registry.register_component<registry_test::non_trivial_aligned>(),
          ecs_error::BAD_ALIGNMENT
        );

        const std::array<dynamic_field_desc, 1> fields = {
            dynamic_field_desc{core::string_id("value"), core::reflect::type_id_of<f32>(), 0},
        };
        CONJURE_CHECK_ERROR(registry.register_dynamic(make_dynamic("dyn.a", fields, 4, 3)), ecs_error::BAD_ALIGNMENT);
        CONJURE_CHECK_ERROR(registry.register_dynamic(make_dynamic("dyn.b", fields, 4, 32)), ecs_error::BAD_ALIGNMENT);
        CONJURE_CHECK_ERROR(
          registry.register_dynamic(make_dynamic("dyn.c", fields, 8192, 4)),
          ecs_error::COMPONENT_TOO_LARGE
        );

        // Fill the registry: 1023 more names bring it to MAX_COMPONENTS.
        for (u32 index = registry.count(); index < MAX_COMPONENTS; ++index) {
            const std::string name = "dyn.fill." + std::to_string(index);
            CONJURE_REQUIRE_OK(registry.register_dynamic(make_dynamic(name, fields, 4, 4)));
        }
        CHECK(registry.count() == MAX_COMPONENTS);
        CONJURE_CHECK_ERROR(
          registry.register_dynamic(make_dynamic("dyn.one_too_many", fields, 4, 4)),
          ecs_error::COMPONENT_LIMIT_REACHED
        );
        CONJURE_CHECK_ERROR(registry.register_component<position>(), ecs_error::COMPONENT_LIMIT_REACHED);
    }

    TEST_CASE("component_registry - redefine_dynamic refused while instances exist") {
        component_registry registry = {};
        const std::array<dynamic_field_desc, 1> fields = {
            dynamic_field_desc{core::string_id("value"), core::reflect::type_id_of<f32>(), 0},
        };
        const core::result<component_id> id = registry.register_dynamic(make_dynamic("dyn.live", fields, 4, 4));
        CONJURE_REQUIRE_OK(id);
        CHECK_FALSE(registry.has_instances(id.value()));
        {
            world world(registry);
            const core::result<entity> created = world.create_entity();
            CONJURE_REQUIRE_OK(created);
            CONJURE_REQUIRE_OK(world.add_raw(created.value(), id.value()));
            CHECK(registry.has_instances(id.value()));

            const std::array<dynamic_field_desc, 1> wider = {
                dynamic_field_desc{core::string_id("value"), core::reflect::type_id_of<f64>(), 0},
            };
            CONJURE_CHECK_ERROR(
              registry.redefine_dynamic(id.value(), make_dynamic("dyn.live", wider, 8, 8)),
              ecs_error::COMPONENT_IN_USE
            );
            CHECK(registry.info(id.value()).size == 4);

            CONJURE_REQUIRE_OK(world.remove_from_all(id.value()));
            CHECK_FALSE(registry.has_instances(id.value()));
            CONJURE_REQUIRE_OK(registry.redefine_dynamic(id.value(), make_dynamic("dyn.live", wider, 8, 8)));
            CHECK(registry.info(id.value()).size == 8);

            // The archetype that held the old layout is reusable with the new one.
            CONJURE_REQUIRE_OK(world.add_raw(created.value(), id.value()));
            CHECK(world.has_raw(created.value(), id.value()));
            CONJURE_CHECK_OK(world.validate());
        }
        CHECK_FALSE(registry.has_instances(id.value()));
    }

    TEST_CASE("component_registry - redefine_dynamic keeps id") {
        component_registry registry = {};
        const std::array<dynamic_field_desc, 1> fields = {
            dynamic_field_desc{core::string_id("value"), core::reflect::type_id_of<f32>(), 0},
        };
        const core::result<component_id> id = registry.register_dynamic(make_dynamic("dyn.keep", fields, 4, 4));
        CONJURE_REQUIRE_OK(id);

        const std::array<dynamic_field_desc, 2> more = {
            dynamic_field_desc{core::string_id("value"), core::reflect::type_id_of<f32>(), 0},
            dynamic_field_desc{core::string_id("other"), core::reflect::type_id_of<u32>(), 4},
        };
        CONJURE_REQUIRE_OK(registry.redefine_dynamic(id.value(), make_dynamic("dyn.keep", more, 8, 4)));
        CHECK(registry.find(core::string_id("dyn.keep")) == id.value());
        CHECK(registry.info(id.value()).size == 8);
        CHECK(registry.info(id.value()).reflection->fields.size() == 2);
        CHECK(registry.count() == 2);

        CONJURE_CHECK_ERROR(
          registry.redefine_dynamic(id.value(), make_dynamic("dyn.renamed", more, 8, 4)),
          ecs_error::NAME_CONFLICT
        );
        CONJURE_CHECK_ERROR(
          registry.redefine_dynamic(component_id{0}, make_dynamic("", more, 8, 4)),
          ecs_error::UNKNOWN_COMPONENT
        );
        CONJURE_CHECK_ERROR(
          registry.redefine_dynamic(component_id{77}, make_dynamic("", more, 8, 4)),
          ecs_error::UNKNOWN_COMPONENT
        );
        CONJURE_CHECK_ERROR(
          registry.redefine_dynamic(id.value(), make_dynamic("dyn.keep", more, 8, 3)),
          ecs_error::BAD_ALIGNMENT
        );
    }

    TEST_CASE("component_registry - redefine_dynamic fires on_redefined after the swap") {
        // The event fires once per successful redefinition, after the registry lock is released (the
        // handler may call back into the registry) and with the new description in place.
        component_registry registry = {};
        const std::array<dynamic_field_desc, 1> fields = {
            dynamic_field_desc{core::string_id("value"), core::reflect::type_id_of<f32>(), 0},
        };
        const core::result<component_id> id = registry.register_dynamic(make_dynamic("dyn.event", fields, 4, 4));
        CONJURE_REQUIRE_OK(id);
        world world(registry);
        u32 fired = 0;
        const core::event_subscription token = registry.on_redefined().subscribe([&](const component_info &info) {
            ++fired;
            CHECK(info.id == id.value());
            CHECK(info.size == 8);
            CHECK(registry.find(core::string_id("dyn.event")) == id.value());
            CHECK(&registry.info(id.value()) == &info);
            CHECK(registry.is_quiescent());
        });

        const std::array<dynamic_field_desc, 2> more = {
            dynamic_field_desc{core::string_id("value"), core::reflect::type_id_of<f32>(), 0},
            dynamic_field_desc{core::string_id("other"), core::reflect::type_id_of<u32>(), 4},
        };
        CONJURE_CHECK_ERROR(
          registry.redefine_dynamic(id.value(), make_dynamic("dyn.event", more, 8, 3)),
          ecs_error::BAD_ALIGNMENT
        );
        {
            const iteration_scope scope = world.lock_iteration();
            CONJURE_CHECK_ERROR(
              registry.redefine_dynamic(id.value(), make_dynamic("dyn.event", more, 8, 4)),
              ecs_error::REGISTRY_BUSY
            );
        }
        CHECK(fired == 0);
        CONJURE_REQUIRE_OK(registry.redefine_dynamic(id.value(), make_dynamic("dyn.event", more, 8, 4)));
        CHECK(fired == 1);
        // Registering the same layout again is no redefinition.
        CONJURE_REQUIRE_OK(registry.register_dynamic(make_dynamic("dyn.event", more, 8, 4)));
        CHECK(fired == 1);
    }

    TEST_CASE("component_registry - the superseded description of a redefined type stays valid") {
        // Archives, inspector caches and script mirrors may keep the reflection pointer of the old layout:
        // it is kept for the registry's lifetime, never freed by the swap. (Retained behaviour, pinned with
        // the F257 contract; the F257 regression itself is in test_dynamic_components.cpp.)
        component_registry registry = {};
        CHECK(registry.is_quiescent());
        const std::array<dynamic_field_desc, 1> fields = {
            dynamic_field_desc{core::string_id("value"), core::reflect::type_id_of<f32>(), 0},
        };
        const core::result<component_id> id = registry.register_dynamic(make_dynamic("dyn.old", fields, 4, 4));
        CONJURE_REQUIRE_OK(id);
        const core::reflect::type_info &old = CONJURE_REQUIRE_NOT_NULL(registry.info(id.value()).reflection);

        const std::array<dynamic_field_desc, 2> more = {
            dynamic_field_desc{core::string_id("value"), core::reflect::type_id_of<f32>(), 0},
            dynamic_field_desc{core::string_id("other"), core::reflect::type_id_of<u32>(), 4},
        };
        CONJURE_REQUIRE_OK(registry.redefine_dynamic(id.value(), make_dynamic("dyn.old", more, 8, 4)));
        CONJURE_REQUIRE_OK(registry.redefine_dynamic(id.value(), make_dynamic("dyn.old", fields, 4, 4)));
        CHECK(registry.info(id.value()).reflection != &old);
        CHECK(old.size == 4);
        REQUIRE(old.fields.size() == 1);
        CHECK(old.fields[0].name == "value");
    }

    TEST_CASE("regression - F257 an open read scope refuses redefine_dynamic until it closes") {
        // An asset loader decoding scene JSON on a job thread reads component descriptions while every world
        // is unlocked and owned by the main thread: its registry_read_scope keeps redefine_dynamic from
        // replacing the description under it.
        component_registry registry = {};
        const std::array<dynamic_field_desc, 1> fields = {
            dynamic_field_desc{core::string_id("value"), core::reflect::type_id_of<f32>(), 0},
        };
        const core::result<component_id> id = registry.register_dynamic(make_dynamic("dyn.read", fields, 4, 4));
        CONJURE_REQUIRE_OK(id);
        world world(registry);
        const std::array<dynamic_field_desc, 2> more = {
            dynamic_field_desc{core::string_id("value"), core::reflect::type_id_of<f32>(), 0},
            dynamic_field_desc{core::string_id("other"), core::reflect::type_id_of<u32>(), 4},
        };
        CHECK(registry.is_quiescent());

        std::atomic<bool> opened = false;
        core::jobs::dedicated_thread reader("registry reader", [&](std::stop_token stop) {
            const registry_read_scope reading(registry);
            opened.store(true, std::memory_order_release);
            while (!stop.stop_requested()) {
                std::this_thread::yield();
            }
        });
        while (!opened.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        CHECK_FALSE(registry.is_quiescent());
        CONJURE_CHECK_ERROR(
          registry.redefine_dynamic(id.value(), make_dynamic("dyn.read", more, 8, 4)),
          ecs_error::REGISTRY_BUSY
        );
        CONJURE_CHECK_ERROR(registry.hold_for_redefinition(), ecs_error::REGISTRY_BUSY);
        CHECK(registry.info(id.value()).size == 4);
        reader.request_stop();
        reader.join();

        CHECK(registry.is_quiescent());
        CONJURE_REQUIRE_OK(registry.redefine_dynamic(id.value(), make_dynamic("dyn.read", more, 8, 4)));
        CHECK(registry.info(id.value()).size == 8);
    }

    TEST_CASE("component_registry - a held redefinition makes new readers on other threads wait") {
        // Scripting empties a type, redefines it and adds the instances back: while it holds the registry, a
        // loader that starts reading waits, so the redefinition cannot be refused halfway, and then reads the
        // new description.
        component_registry registry = {};
        const std::array<dynamic_field_desc, 1> fields = {
            dynamic_field_desc{core::string_id("value"), core::reflect::type_id_of<f32>(), 0},
        };
        const core::result<component_id> id = registry.register_dynamic(make_dynamic("dyn.hold", fields, 4, 4));
        CONJURE_REQUIRE_OK(id);
        world world(registry);
        const std::array<dynamic_field_desc, 2> more = {
            dynamic_field_desc{core::string_id("value"), core::reflect::type_id_of<f32>(), 0},
            dynamic_field_desc{core::string_id("other"), core::reflect::type_id_of<u32>(), 4},
        };

        core::result<registry_redefinition_scope> held = registry.hold_for_redefinition();
        CONJURE_REQUIRE_OK(held);
        CHECK(held.value().is_active());
        CHECK(registry.is_quiescent());
        // One hold at a time, even on the holding thread.
        CONJURE_CHECK_ERROR(registry.hold_for_redefinition(), ecs_error::REGISTRY_BUSY);

        std::atomic<bool> started = false;
        std::atomic<bool> entered = false;
        std::atomic<u32> sizeSeen = 0;
        core::jobs::dedicated_thread reader("registry reader", [&](std::stop_token) {
            started.store(true, std::memory_order_release);
            const registry_read_scope reading(registry);
            entered.store(true, std::memory_order_release);
            sizeSeen.store(registry.info(id.value()).size, std::memory_order_release);
        });
        while (!started.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        // A bounded spin gives the reader the chance to get past the hold if it could; it must not.
        for (u32 spin = 0; spin < 10000 && !entered.load(std::memory_order_acquire); ++spin) {
            std::this_thread::yield();
        }
        CHECK_FALSE(entered.load(std::memory_order_acquire));
        // Another thread sees the hold as not quiescent; the holder redefines freely.
        std::atomic<bool> quiescentElsewhere = true;
        core::jobs::dedicated_thread("quiescence probe", [&](std::stop_token) {
            quiescentElsewhere.store(registry.is_quiescent(), std::memory_order_release);
        }).join();
        CHECK_FALSE(quiescentElsewhere.load(std::memory_order_acquire));
        CONJURE_REQUIRE_OK(registry.redefine_dynamic(id.value(), make_dynamic("dyn.hold", more, 8, 4)));
        CHECK_FALSE(entered.load(std::memory_order_acquire));

        held.value().release();
        CHECK_FALSE(held.value().is_active());
        reader.join();
        CHECK(entered.load(std::memory_order_acquire));
        CHECK(sizeSeen.load(std::memory_order_acquire) == 8);

        // A hold is refused while a world is locked, and a reader on the holding thread does not wait.
        {
            const iteration_scope scope = world.lock_iteration();
            CONJURE_CHECK_ERROR(registry.hold_for_redefinition(), ecs_error::REGISTRY_BUSY);
        }
        core::result<registry_redefinition_scope> again = registry.hold_for_redefinition();
        CONJURE_REQUIRE_OK(again);
        {
            const registry_read_scope reading(registry);
            CONJURE_CHECK_ERROR(
              registry.redefine_dynamic(id.value(), make_dynamic("dyn.hold", fields, 4, 4)),
              ecs_error::REGISTRY_BUSY
            );
        }
        registry_redefinition_scope moved = std::move(again.value());
        CHECK_FALSE(again.value().is_active());
        CHECK(moved.is_active());
        CONJURE_REQUIRE_OK(registry.redefine_dynamic(id.value(), make_dynamic("dyn.hold", fields, 4, 4)));
    }

    TEST_CASE("component_registry - same dynamic name and size with different fields is NAME_CONFLICT") {
        // A C# struct whose fields were reordered, renamed or retyped keeps its size and alignment; the
        // registry must not hand back the old id with the old description (scripting then redefines it).
        component_registry registry = {};
        const std::array<dynamic_field_desc, 2> original = {
            dynamic_field_desc{core::string_id("speed"), core::reflect::type_id_of<f32>(), 0},
            dynamic_field_desc{core::string_id("hits"), core::reflect::type_id_of<i32>(), 4},
        };
        const core::result<component_id> id = registry.register_dynamic(make_dynamic("dyn.swap", original, 8, 4));
        CONJURE_REQUIRE_OK(id);

        const std::array<dynamic_field_desc, 2> swapped = {
            dynamic_field_desc{core::string_id("hits"), core::reflect::type_id_of<i32>(), 0},
            dynamic_field_desc{core::string_id("speed"), core::reflect::type_id_of<f32>(), 4},
        };
        CONJURE_CHECK_ERROR(
          registry.register_dynamic(make_dynamic("dyn.swap", swapped, 8, 4)),
          ecs_error::NAME_CONFLICT
        );
        const std::array<dynamic_field_desc, 2> renamed = {
            dynamic_field_desc{core::string_id("velocity"), core::reflect::type_id_of<f32>(), 0},
            dynamic_field_desc{core::string_id("hits"), core::reflect::type_id_of<i32>(), 4},
        };
        CONJURE_CHECK_ERROR(
          registry.register_dynamic(make_dynamic("dyn.swap", renamed, 8, 4)),
          ecs_error::NAME_CONFLICT
        );
        const std::array<dynamic_field_desc, 2> retyped = {
            dynamic_field_desc{core::string_id("speed"), core::reflect::type_id_of<u32>(), 0},
            dynamic_field_desc{core::string_id("hits"), core::reflect::type_id_of<i32>(), 4},
        };
        CONJURE_CHECK_ERROR(
          registry.register_dynamic(make_dynamic("dyn.swap", retyped, 8, 4)),
          ecs_error::NAME_CONFLICT
        );
        const std::array<dynamic_field_desc, 1> fewer = {
            dynamic_field_desc{core::string_id("speed"), core::reflect::type_id_of<f32>(), 0},
        };
        CONJURE_CHECK_ERROR(registry.register_dynamic(make_dynamic("dyn.swap", fewer, 8, 4)), ecs_error::NAME_CONFLICT);
        REQUIRE(registry.info(id.value()).reflection != nullptr);
        CHECK(registry.info(id.value()).reflection->fields[0].name == "speed");

        // Identical fields are the same type and the same id.
        const core::result<component_id> again = registry.register_dynamic(make_dynamic("dyn.swap", original, 8, 4));
        CONJURE_REQUIRE_OK(again);
        CHECK(again.value() == id.value());
        CHECK(registry.count() == 2);

        CONJURE_REQUIRE_OK(registry.redefine_dynamic(id.value(), make_dynamic("dyn.swap", swapped, 8, 4)));
        REQUIRE(registry.info(id.value()).reflection != nullptr);
        CHECK(registry.info(id.value()).reflection->fields[0].name == "hits");
        const core::result<component_id> redefined = registry.register_dynamic(make_dynamic("dyn.swap", swapped, 8, 4));
        CONJURE_REQUIRE_OK(redefined);
        CHECK(redefined.value() == id.value());
    }

    TEST_CASE("component_registry - unsupported field fails registration") {
        component_registry registry = {};
        CONJURE_CHECK_ERROR(
          registry.register_component<registry_test::with_odd_handle>(),
          ecs_error::UNSUPPORTED_FIELD
        );
        CONJURE_CHECK_ERROR(registry.register_component<unreflected_component>(), ecs_error::UNSUPPORTED_FIELD);
        // Without serialisation the missing reflection is fine.
        CONJURE_REQUIRE_OK(registry.register_component<unreflected_component>(component_flags::TRANSIENT));

        const std::array<dynamic_field_desc, 1> bad = {
            dynamic_field_desc{core::string_id("value"), core::reflect::type_id::from_name("no.such.type"), 0},
        };
        CONJURE_CHECK_ERROR(
          registry.register_dynamic(make_dynamic("dyn.bad", bad, 4, 4)),
          ecs_error::UNSUPPORTED_FIELD
        );
        const std::array<dynamic_field_desc, 1> misaligned = {
            dynamic_field_desc{core::string_id("value"), core::reflect::type_id_of<f32>(), 1},
        };
        CONJURE_CHECK_ERROR(
          registry.register_dynamic(make_dynamic("dyn.misaligned", misaligned, 8, 4)),
          ecs_error::UNSUPPORTED_FIELD
        );
        CHECK(registry.count() == 2);
    }

    TEST_CASE("component_registry - on_registered fires once") {
        component_registry registry = {};
        std::vector<std::string> names = {};
        const core::event_subscription token = registry.on_registered().subscribe([&](const component_info &info) {
            names.push_back(std::string(info.name.view()));
        });
        CONJURE_REQUIRE_OK(registry.register_component<position>());
        CONJURE_REQUIRE_OK(registry.register_component<position>());
        CONJURE_REQUIRE_OK(registry.register_component<player_tag>());
        CHECK(names == std::vector<std::string>{"test.position", "test.player_tag"});
    }

    TEST_CASE("component_registry - unresolved_components is id zero") {
        component_registry registry = {};
        const component_info &info = registry.info(component_id{0});
        CHECK(info.id == component_id{0});
        CHECK(info.name == core::string_id(UNRESOLVED_COMPONENTS_NAME));
        CHECK(has_flag(info.flags, component_flags::EDITOR_HIDDEN));
        CHECK_FALSE(info.is_trivial());
        CHECK(info.ops.destruct != nullptr);
        CHECK(info.serializer.writeJson != nullptr);
        CHECK(info.serializer.readJson != nullptr);
        CHECK(info.size == sizeof(unresolved_components));
    }

    TEST_CASE("component_registry - info of an unregistered id asserts") {
        component_registry registry = {};
        CHECK_FALSE(registry.is_registered(component_id{5}));
        CHECK_FALSE(registry.is_registered(component_id{}));
        CONJURE_CHECK_ASSERTS(static_cast<void>(registry.info(component_id{5})));
    }

    TEST_CASE("component_registry - register_described copies the reflection") {
        component_registry registry = {};
        const component_type_desc desc = describe_component<velocity>();
        const core::result<component_id> registered = registry.register_described(desc);
        CONJURE_REQUIRE_OK(registered);
        const component_info &info = registry.info(registered.value());
        CHECK(info.size == sizeof(velocity));
        CHECK(info.reflection != desc.reflection);
        REQUIRE(info.reflection != nullptr);
        CHECK(info.reflection->fields.size() == 3);
        CHECK(registry.id_of<velocity>() == registered.value());

        component_type_desc nameless = desc;
        nameless.name = nullptr;
        CHECK_FALSE(registry.register_described(nameless).has_value());
    }

    TEST_CASE("regression - review 11 register_described deep-copies nested descriptions") {
        component_registry registry = {};
        const component_type_desc desc = describe_component<nested_component>();
        REQUIRE(desc.reflection != nullptr);
        const core::result<component_id> registered = registry.register_described(desc);
        CONJURE_REQUIRE_OK(registered);
        const component_info &info = registry.info(registered.value());
        REQUIRE(info.reflection != nullptr);
        CHECK(info.reflection != desc.reflection);
        REQUIRE(info.reflection->fields.size() == desc.reflection->fields.size());

        // The nested struct description is a private copy too, with the same content.
        const core::reflect::field_info &part = info.reflection->fields[0];
        const core::reflect::field_info &sourcePart = desc.reflection->fields[0];
        REQUIRE(part.kind == core::reflect::field_kind::STRUCT);
        REQUIRE(part.structType != nullptr);
        CHECK(part.structType != sourcePart.structType);
        CHECK(part.structType->name == sourcePart.structType->name);
        CHECK(part.structType->fields.size() == 3);
        CHECK(part.structType->has_same_layout(*sourcePart.structType));
        CHECK(info.entityFieldOffsets.size() == 3);

        // A refused registration keeps no copy: the registry is back at its baseline afterwards.
        CONJURE_REQUIRE_OK(registry.register_component<position>());
        component_type_desc conflicting = describe_component<health>();
        conflicting.name = "test.position";
        testing::memory_guard guard = {};
        CONJURE_CHECK_ERROR(registry.register_described(conflicting), ecs_error::NAME_CONFLICT);
        guard.check();
        CHECK(registry.count() == 3);
    }

    TEST_CASE("component_registry - has_instances sums over live worlds") {
        ecs_fixture fixture = {};
        world second(fixture.registry);
        const component_id id = fixture.id<position>();
        CHECK_FALSE(fixture.registry.has_instances(id));

        const core::result<entity> created = second.create_entity(fixture.mask<position>());
        CONJURE_REQUIRE_OK(created);
        CHECK(fixture.registry.has_instances(id));
        CONJURE_REQUIRE_OK(second.destroy_entity(created.value()));
        CHECK_FALSE(fixture.registry.has_instances(id));
        CHECK_FALSE(fixture.registry.has_instances(component_id{}));
    }
}
