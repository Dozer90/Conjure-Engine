#include "conjure/testing/doctest.h"

#include "ecs_test_fixture.h"

#include "conjure/testing/log_capture.h"

#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/log.h"
#include "conjure/core/string_id.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/component_type_desc.h"
#include "conjure/ecs/ecs_error.h"
#include "conjure/ecs/entity_archive.h"
#include "conjure/ecs/serialization.h"
#include "conjure/ecs/system.h"
#include "conjure/ecs/world.h"

#include <array>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::ecs;
using namespace ecs_test;

namespace type_desc_test {

    /// <summary>
    /// A module's component with member initialisers. It is trivially copyable, so it has no constructor
    /// hook and its starting values travel as bytes in the record.
    /// </summary>
    struct spinner {
        f32 speed = 1.0f;
        f32 scale = 2.0f;

        [[nodiscard]] bool operator==(const spinner &) const = default;
    };

    /// <summary>
    /// A trivially copyable component that cannot be default constructed.
    /// </summary>
    struct no_default {
        f32 speed;

        explicit no_default(f32 value) noexcept :
            speed(value) {}
    };
}

CONJURE_REFLECT_STRUCT(type_desc_test::spinner, "test.spinner", CONJURE_FIELD(speed), CONJURE_FIELD(scale));
CONJURE_COMPONENT(type_desc_test::spinner, "test.spinner");
CONJURE_COMPONENT(type_desc_test::no_default, "test.no_default");

namespace {
    using type_desc_test::spinner;

    void run_nothing(system_context &) {}

    /// <summary>
    /// The bytes of a spinner, as a module would hold the starting values of its record.
    /// </summary>
    std::vector<std::byte> spinner_bytes(const spinner &value) {
        std::vector<std::byte> bytes(sizeof(spinner));
        std::memcpy(bytes.data(), &value, sizeof(spinner));
        return bytes;
    }

    /// <summary>
    /// A fresh entity with the component added: what a new component of the type starts as.
    /// </summary>
    spinner added_spinner(world &target, component_id id) {
        const core::result<entity> owner = target.create_entity();
        CONJURE_REQUIRE_OK(owner);
        const core::result<void *> added = target.add_raw(owner.value(), id);
        CONJURE_REQUIRE_OK(added);
        return *static_cast<const spinner *>(added.value());
    }
}

TEST_SUITE("ecs/component_type_desc") {

    TEST_CASE("component_type_desc - trivially copyable with the extension point") {
        static_assert(std::is_trivially_copyable_v<component_type_desc>);
        static_assert(std::is_trivially_copyable_v<system_extension_desc>);
        CHECK(component_type_desc::EXTENSION_POINT == core::string_id("ecs.component"));
        CHECK(system_extension_desc::EXTENSION_POINT == core::string_id("ecs.system"));
        const component_type_desc defaults = {};
        CHECK(defaults.name == nullptr);
        CHECK(defaults.size == 0);
        CHECK(defaults.alignment == 1);
        CHECK(defaults.reflection == nullptr);
        CHECK(defaults.serializer.writeJson == nullptr);
        CHECK(defaults.serializer.readJson == nullptr);
        CHECK(defaults.serializer.remapEntities == nullptr);
        CHECK(defaults.defaultValue == nullptr);
        CHECK(defaults.defaultValueSize == 0);
    }

    TEST_CASE("describe_component - trivial tag and non trivial types") {
        const component_type_desc positionDesc = describe_component<position>();
        CHECK(std::string_view(positionDesc.name) == "test.position");
        CHECK(positionDesc.size == sizeof(position));
        CHECK(positionDesc.alignment == alignof(position));
        CHECK(has_flag(positionDesc.flags, component_flags::TRIVIAL));
        CHECK_FALSE(has_flag(positionDesc.flags, component_flags::TAG));
        CHECK(positionDesc.ops.constructDefault == nullptr);
        REQUIRE(positionDesc.reflection != nullptr);
        CHECK(positionDesc.reflection->fields.size() == 3);

        // The described path carries no C++ serializer hooks: the registry's reflection walker over its
        // deep copy serves the type, so nothing in the record points into the module's code.
        CHECK(positionDesc.serializer.writeJson == nullptr);
        CHECK(positionDesc.serializer.readJson == nullptr);
        CHECK(positionDesc.serializer.remapEntities == nullptr);

        const component_type_desc tagDesc = describe_component<player_tag>(component_flags::TRANSIENT);
        CHECK(tagDesc.size == 0);
        CHECK(has_flag(tagDesc.flags, component_flags::TAG));
        CHECK(has_flag(tagDesc.flags, component_flags::TRANSIENT));
        CHECK(tagDesc.reflection == nullptr);
        CHECK(tagDesc.serializer.writeJson == nullptr);

        const component_type_desc nameDesc = describe_component<name_component>();
        CHECK_FALSE(has_flag(nameDesc.flags, component_flags::TRIVIAL));
        CHECK(nameDesc.ops.constructDefault != nullptr);
        CHECK(nameDesc.ops.destruct != nullptr);
        CHECK(nameDesc.ops.relocate != nullptr);
        CHECK(nameDesc.ops.copy != nullptr);
        CHECK(nameDesc.reflection != nullptr);

        const component_type_desc unreflected = describe_component<unreflected_component>(component_flags::TRANSIENT);
        CHECK(unreflected.reflection == nullptr);
    }

    TEST_CASE("component_type_desc - registers like the C++ type") {
        component_registry fromDesc = {};
        component_registry fromType = {};
        const core::result<component_id> viaDesc = fromDesc.register_described(describe_component<health>());
        const core::result<component_id> viaType = fromType.register_component<health>();
        CONJURE_REQUIRE_OK(viaDesc);
        CONJURE_REQUIRE_OK(viaType);
        const component_info &a = fromDesc.info(viaDesc.value());
        const component_info &b = fromType.info(viaType.value());
        CHECK(a.name == b.name);
        CHECK(a.size == b.size);
        CHECK(a.alignment == b.alignment);
        CHECK(a.flags == b.flags);
        CHECK(a.reflection->layout_hash() == b.reflection->layout_hash());
        // health has member initialisers: both paths start a new component from them.
        CHECK_FALSE(b.defaultValue.empty());
        CHECK(a.defaultValue == b.defaultValue);
        // The described path carries no C++ serializer hooks; reflection drives it instead.
        CHECK(a.serializer.writeJson == nullptr);
        CHECK(a.serializer.readJson == nullptr);
        CHECK(a.serializer.remapEntities == nullptr);
        CHECK(b.serializer.writeJson != nullptr);
        // Registering the C++ type afterwards on the same registry returns the described id.
        const core::result<component_id> again = fromDesc.register_component<health>();
        CONJURE_REQUIRE_OK(again);
        CHECK(again.value() == viaDesc.value());
    }

    TEST_CASE("regression - code sweep F008 member initialisers survive registration from a module record") {
        component_registry registry = {};
        const core::result<component_id> id = registry.register_described(describe_component<spinner>());
        CONJURE_REQUIRE_OK(id);
        const component_info &info = registry.info(id.value());
        // The values travel as bytes: no constructor hook, so no code of the module is needed for them.
        CHECK(info.ops.constructDefault == nullptr);
        CHECK_FALSE(info.defaultValue.empty());
        CHECK(info.defaultValue == default_component_bytes<spinner>());

        world world(registry);
        component_mask mask = {};
        mask.set(id.value());
        const core::result<entity> created = world.create_entity(mask);
        CONJURE_REQUIRE_OK(created);
        const void *made = std::as_const(world).get_raw(created.value(), id.value());
        REQUIRE(made != nullptr);
        CHECK(*static_cast<const spinner *>(made) == spinner{1.0f, 2.0f});
        CHECK(added_spinner(world, id.value()) == spinner{1.0f, 2.0f});

        // A file that names one member starts from the same values for the others.
        const core::result<core::json::document> parsed =
          core::json::document::parse(R"({"entities":[{"components":{"test.spinner":{"speed":5.0}}}]})");
        CONJURE_REQUIRE_OK(parsed);
        const core::result<entity_archive> loaded = read_archive_json(parsed.value().root(), registry);
        CONJURE_REQUIRE_OK(loaded);
        spinner fromFile = {};
        const std::span<const std::byte> fileBytes = loaded.value().component_bytes(0, id.value());
        REQUIRE(fileBytes.size() == sizeof(spinner));
        std::memcpy(&fromFile, fileBytes.data(), sizeof(spinner));
        CHECK(fromFile == spinner{5.0f, 2.0f});

        // The C++ registration of the same type on another registry starts from the same bytes.
        component_registry fromType = {};
        const core::result<component_id> typed = fromType.register_component<spinner>();
        CONJURE_REQUIRE_OK(typed);
        CHECK(fromType.info(typed.value()).defaultValue == info.defaultValue);
    }

    TEST_CASE("regression - code sweep F008 describe_component carries the starting values of the type") {
        const component_type_desc described = describe_component<spinner>();
        REQUIRE(described.defaultValue != nullptr);
        CHECK(described.defaultValueSize == sizeof(spinner));
        spinner starting = {0.0f, 0.0f};
        std::memcpy(&starting, described.defaultValue, sizeof(spinner));
        CHECK(starting == spinner{1.0f, 2.0f});
        // One image per type: a second record points at the same bytes, which live as long as the binary.
        CHECK(describe_component<spinner>().defaultValue == described.defaultValue);

        // Nothing to carry: a type whose starting values are all zero, a tag, and a type with a constructor
        // hook (it builds its own).
        const component_type_desc zeroed = describe_component<position>();
        CHECK(zeroed.defaultValue == nullptr);
        CHECK(zeroed.defaultValueSize == 0);
        CHECK(describe_component<player_tag>().defaultValue == nullptr);
        const component_type_desc named = describe_component<name_component>();
        CHECK(named.ops.constructDefault != nullptr);
        CHECK(named.defaultValue == nullptr);
        CHECK(named.defaultValueSize == 0);
    }

    TEST_CASE("regression - code sweep F008 the starting values are copied and outlive the module's memory") {
        component_registry registry = {};
        component_id id = {};
        {
            std::vector<std::byte> moduleMemory = spinner_bytes(spinner{3.0f, 4.0f});
            component_type_desc desc = describe_component<spinner>();
            desc.defaultValue = moduleMemory.data();
            desc.defaultValueSize = static_cast<u32>(moduleMemory.size());
            const core::result<component_id> registered = registry.register_described(desc);
            CONJURE_REQUIRE_OK(registered);
            id = registered.value();
            // The module unloads: what its record pointed at is overwritten, then gone.
            std::memset(moduleMemory.data(), 0xCD, moduleMemory.size());
        }
        CHECK(registry.info(id).defaultValue == spinner_bytes(spinner{3.0f, 4.0f}));
        world world(registry);
        CHECK(added_spinner(world, id) == spinner{3.0f, 4.0f});

        // detach_ops, which takes the module's code out of the type, leaves the registry's copy alone.
        CONJURE_REQUIRE_OK(registry.detach_ops(id));
        CHECK(registry.info(id).defaultValue == spinner_bytes(spinner{3.0f, 4.0f}));
    }

    TEST_CASE("regression - code sweep F008 a record with inconsistent starting values is refused") {
        component_registry registry = {};
        const std::vector<std::byte> bytes = spinner_bytes(spinner{3.0f, 4.0f});
        const auto refused = [&](const component_type_desc &desc, std::string_view expected) {
            const core::result<component_id> registered = registry.register_described(desc);
            CONJURE_CHECK_ERROR(registered, core::error_code::INVALID_ARGUMENT);
            if (registered.has_value()) {
                return;
            }
            const std::string message = registered.get_error().message();
            CHECK_MESSAGE(message.find(expected) != std::string::npos, message);
            CHECK_MESSAGE(message.find("test.spinner") != std::string::npos, message);
        };

        component_type_desc shorter = describe_component<spinner>();
        shorter.defaultValue = bytes.data();
        shorter.defaultValueSize = sizeof(spinner) - 4;
        refused(shorter, "size");
        component_type_desc noBytes = describe_component<spinner>();
        noBytes.defaultValue = nullptr;
        noBytes.defaultValueSize = sizeof(spinner);
        refused(noBytes, "size");
        component_type_desc noSize = describe_component<spinner>();
        noSize.defaultValue = bytes.data();
        noSize.defaultValueSize = 0;
        refused(noSize, "size");

        // Values beside a constructor hook would never be used: the hook builds the component.
        component_type_desc both = describe_component<spinner>();
        both.flags = component_flags::NONE;
        both.ops = make_component_ops<name_component>();
        both.defaultValue = bytes.data();
        both.defaultValueSize = sizeof(spinner);
        refused(both, "constructDefault");
        CHECK(registry.count() == 1);      // unresolved_components only

        // A consistent record registers, and rebind_ops refuses the same mistakes and changes nothing.
        const core::result<component_id> id = registry.register_described(describe_component<spinner>());
        CONJURE_REQUIRE_OK(id);
        CONJURE_CHECK_ERROR(registry.rebind_ops(id.value(), shorter), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(registry.rebind_ops(id.value(), noBytes), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(registry.rebind_ops(id.value(), noSize), core::error_code::INVALID_ARGUMENT);
        CHECK(registry.info(id.value()).defaultValue == default_component_bytes<spinner>());
    }

    TEST_CASE("regression - code sweep F008 a name registered again with other starting values keeps the first") {
        component_registry registry = {};
        const core::result<component_id> id = registry.register_described(describe_component<spinner>());
        CONJURE_REQUIRE_OK(id);
        const std::vector<std::byte> otherBytes = spinner_bytes(spinner{3.0f, 4.0f});
        component_type_desc other = describe_component<spinner>();
        other.defaultValue = otherBytes.data();
        other.defaultValueSize = static_cast<u32>(otherBytes.size());

        {
            // Same name, same layout, other values: the type keeps the values it was registered with, and
            // the log says so instead of dropping the difference.
            testing::log_capture logs = {};
            const core::result<component_id> again = registry.register_described(other);
            CONJURE_REQUIRE_OK(again);
            CHECK(again.value() == id.value());
            CHECK(logs.count(core::log_level::WARN) == 1);
            CHECK(logs.contains(core::log_level::WARN, "test.spinner"));
            CHECK(logs.contains(core::log_level::WARN, "starting values"));
            CHECK(registry.info(id.value()).defaultValue == default_component_bytes<spinner>());
            world world(registry);
            CHECK(added_spinner(world, id.value()) == spinner{1.0f, 2.0f});
        }
        {
            // The same values again, through either path: nothing to say.
            testing::log_capture logs = {};
            CHECK(registry.register_described(describe_component<spinner>()).value() == id.value());
            CHECK(registry.register_component<spinner>().value() == id.value());
            CHECK(logs.count(core::log_level::WARN) == 0);
        }
        {
            // No values and values that are all zero are the same starting values.
            testing::log_capture logs = {};
            const core::result<component_id> zeroed = registry.register_described(describe_component<position>());
            CONJURE_REQUIRE_OK(zeroed);
            const std::vector<std::byte> zeroBytes(sizeof(position), std::byte{0});
            component_type_desc explicitZero = describe_component<position>();
            explicitZero.defaultValue = zeroBytes.data();
            explicitZero.defaultValueSize = static_cast<u32>(zeroBytes.size());
            CHECK(registry.register_described(explicitZero).value() == zeroed.value());
            CHECK(logs.count(core::log_level::WARN) == 0);
        }
        {
            // A runtime-described type goes through the same check.
            const std::array<dynamic_field_desc, 1> fields = {
                dynamic_field_desc{core::string_id("value"), core::reflect::type_id_of<f32>(), 0},
            };
            const f32 first = 1.5f;
            const f32 second = 2.5f;
            dynamic_component_desc dynamic = {};
            dynamic.name = core::string_id("dyn.starting");
            dynamic.fields = fields;
            dynamic.size = 4;
            dynamic.alignment = 4;
            dynamic.defaultValue = std::as_bytes(std::span<const f32>(&first, 1));
            const core::result<component_id> registered = registry.register_dynamic(dynamic);
            CONJURE_REQUIRE_OK(registered);
            testing::log_capture logs = {};
            dynamic.defaultValue = std::as_bytes(std::span<const f32>(&second, 1));
            CHECK(registry.register_dynamic(dynamic).value() == registered.value());
            CHECK(logs.count(core::log_level::WARN) == 1);
            CHECK(logs.contains(core::log_level::WARN, "dyn.starting"));
            f32 kept = 0.0f;
            std::memcpy(&kept, registry.info(registered.value()).defaultValue.data(), sizeof(f32));
            CHECK(kept == 1.5f);
        }
    }

    TEST_CASE("regression - code sweep F008 rebind_ops takes the starting values of the binary that takes over") {
        component_registry registry = {};
        const core::result<component_id> registered = registry.register_described(describe_component<spinner>());
        CONJURE_REQUIRE_OK(registered);
        const component_id id = registered.value();
        world world(registry);
        const core::result<entity> early = world.create_entity();
        CONJURE_REQUIRE_OK(early);
        CONJURE_REQUIRE_OK(world.add_raw(early.value(), id));

        // The module is rebuilt with other member initialisers and loaded again: its binary closes
        // (detach_ops), the new one brings its record (rebind_ops).
        static const std::vector<std::byte> sRebuiltBytes = spinner_bytes(spinner{3.0f, 4.0f});
        component_type_desc rebuilt = describe_component<spinner>();
        rebuilt.defaultValue = sRebuiltBytes.data();
        rebuilt.defaultValueSize = static_cast<u32>(sRebuiltBytes.size());
        CONJURE_REQUIRE_OK(registry.detach_ops(id));
        CONJURE_REQUIRE_OK(registry.rebind_ops(id, rebuilt));
        CHECK(registry.info(id).defaultValue == sRebuiltBytes);
        CHECK(added_spinner(world, id) == spinner{3.0f, 4.0f});
        // A component made before the reload keeps the values it has.
        CHECK(*static_cast<const spinner *>(std::as_const(world).get_raw(early.value(), id)) == spinner{1.0f, 2.0f});

        // Without a reload, too: another loaded module's record takes the type over.
        CONJURE_REQUIRE_OK(registry.rebind_ops(id, describe_component<spinner>()));
        CHECK(added_spinner(world, id) == spinner{1.0f, 2.0f});

        // A record without starting values gives a zero-filled component again.
        component_type_desc plain = describe_component<spinner>();
        plain.defaultValue = nullptr;
        plain.defaultValueSize = 0;
        CONJURE_REQUIRE_OK(registry.rebind_ops(id, plain));
        CHECK(registry.info(id).defaultValue.empty());
        CHECK(added_spinner(world, id) == spinner{0.0f, 0.0f});
    }

    TEST_CASE("regression - code sweep F008 a component without a default constructor is described without values") {
        // Such a type compiled before the record had starting values, and must go on compiling: there is no
        // default value to take, so its new components are zero-filled as they were.
        const ecs::component_type_desc described =
          ecs::describe_component<type_desc_test::no_default>(ecs::component_flags::TRANSIENT);
        CHECK(described.size == sizeof(type_desc_test::no_default));
        CHECK(described.defaultValue == nullptr);
        CHECK(described.defaultValueSize == 0);
        ecs::component_registry registry = {};
        CONJURE_CHECK_OK(registry.register_described(described));
    }

    TEST_CASE("component_type_desc - a hand-filled record without starting values is zero-filled") {
        // Scripting fills its record by hand and leaves the new members at their defaults (no bytes): the
        // type registers as before and a new component is zero bytes.
        struct handle_component {
            u32 handle = 0;
        };
        component_type_desc desc = {};
        desc.name = "test.hand_filled";
        desc.size = sizeof(handle_component);
        desc.alignment = alignof(handle_component);
        desc.flags = component_flags::NONE;
        desc.ops.copy = [](void *destination, const void *source, u32 count) {
            std::memcpy(destination, source, sizeof(handle_component) * count);
        };
        desc.ops.destruct = [](void *, u32) {};
        desc.serializer.writeJson = [](const void *, core::json::writer &out) -> core::result<void> {
            out.begin_object();
            out.end_object();
            return core::result<void>::success();
        };
        desc.serializer.readJson = [](void *, const core::json::value &) -> core::result<void> {
            return core::result<void>::success();
        };
        CHECK(desc.defaultValue == nullptr);
        CHECK(desc.defaultValueSize == 0);

        component_registry registry = {};
        const core::result<component_id> id = registry.register_described(desc);
        CONJURE_REQUIRE_OK(id);
        CHECK(registry.info(id.value()).defaultValue.empty());
        world world(registry);
        const core::result<entity> owner = world.create_entity();
        CONJURE_REQUIRE_OK(owner);
        const core::result<void *> added = world.add_raw(owner.value(), id.value());
        CONJURE_REQUIRE_OK(added);
        CHECK(static_cast<const handle_component *>(added.value())->handle == 0);
    }

    TEST_CASE("regression - review 3 described reflected type serialises through the registry copy") {
        // A module that unloads leaves nothing behind but the registry's deep copy: with the hooks null
        // the JSON path has to walk that copy and produce the same text as the C++ registration.
        component_registry fromDesc = {};
        component_registry fromType = {};
        const core::result<component_id> viaDesc = fromDesc.register_described(describe_component<health>());
        const core::result<component_id> viaType = fromType.register_component<health>();
        CONJURE_REQUIRE_OK(viaDesc);
        CONJURE_REQUIRE_OK(viaType);
        CHECK(fromDesc.info(viaDesc.value()).serializer.writeJson == nullptr);

        const auto round_trip = [](world &target, component_id id) -> std::string {
            const core::result<entity> owner = target.create_entity();
            CONJURE_REQUIRE_OK(owner);
            const core::result<void *> added = target.add_raw(owner.value(), id);
            CONJURE_REQUIRE_OK(added);
            *static_cast<health *>(added.value()) = health{42, 100};
            core::json::writer out = {};
            CONJURE_REQUIRE_OK(component_to_json(target, owner.value(), id, out));
            const std::string text = out.finish();
            const core::result<core::json::document> parsed =
              core::json::document::parse(R"({"value":7,"maximum":9})");
            CONJURE_REQUIRE_OK(parsed);
            CONJURE_REQUIRE_OK(component_from_json(target, owner.value(), id, parsed.value().root()));
            const health *restored = static_cast<const health *>(target.get_raw(owner.value(), id));
            REQUIRE(restored != nullptr);
            CHECK(restored->value == 7);
            CHECK(restored->maximum == 9);
            return text;
        };
        world describedWorld(fromDesc);
        world typedWorld(fromType);
        const std::string fromDescText = round_trip(describedWorld, viaDesc.value());
        CHECK(fromDescText == round_trip(typedWorld, viaType.value()));
        CHECK(fromDescText == R"({"value":42,"maximum":100})");
    }

    TEST_CASE("component_type_desc - custom serializer hooks register without reflection") {
        // What scripting's script_component does (R29): a handle type with its own JSON form.
        struct handle_component {
            u32 value = 0;
        };
        static constexpr auto writeHook = [](const void *component, core::json::writer &out) -> core::result<void> {
            out.begin_object();
            out.key("handle");
            out.value(static_cast<i64>(static_cast<const handle_component *>(component)->value));
            out.end_object();
            return core::result<void>::success();
        };
        static constexpr auto readHook = [](void *component, const core::json::value &in) -> core::result<void> {
            static_cast<handle_component *>(component)->value = static_cast<u32>(in["handle"].as_i64());
            return core::result<void>::success();
        };
        component_type_desc desc = {};
        desc.name = "test.handle";
        desc.size = sizeof(handle_component);
        desc.alignment = alignof(handle_component);
        desc.flags = component_flags::TRIVIAL;
        desc.serializer.writeJson = writeHook;
        desc.serializer.readJson = readHook;

        component_registry registry = {};
        const core::result<component_id> id = registry.register_described(desc);
        CONJURE_REQUIRE_OK(id);
        const component_info &info = registry.info(id.value());
        CHECK(info.reflection == nullptr);
        CHECK(info.serializer.writeJson == writeHook);
        CHECK(info.serializer.readJson == readHook);
        CHECK(info.serializer.remapEntities == nullptr);

        // The hooks drive the live component JSON path both ways.
        world world(registry);
        const core::result<entity> owner = world.create_entity();
        CONJURE_REQUIRE_OK(owner);
        const core::result<void *> added = world.add_raw(owner.value(), id.value());
        CONJURE_REQUIRE_OK(added);
        static_cast<handle_component *>(added.value())->value = 42;
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(component_to_json(world, owner.value(), id.value(), out));
        CHECK(out.finish() == "{\"handle\":42}");
        const core::result<core::json::document> parsed = core::json::document::parse("{\"handle\":7}");
        CONJURE_REQUIRE_OK(parsed);
        CONJURE_REQUIRE_OK(component_from_json(world, owner.value(), id.value(), parsed.value().root()));
        CHECK(static_cast<const handle_component *>(world.get_raw(owner.value(), id.value()))->value == 7);

        // Without reflection the hooks are mandatory.
        component_type_desc bare = desc;
        bare.name = "test.bare_handle";
        bare.serializer = {};
        CONJURE_CHECK_ERROR(registry.register_described(bare), ecs_error::UNSUPPORTED_FIELD);
    }

    TEST_CASE("component_type_desc - size and TAG mismatch is INVALID_ARGUMENT") {
        // A hand-filled record whose size and TAG flag disagree is a bad argument, not an alignment
        // problem; every other check of the records passes (TRANSIENT, so no serializer is needed).
        component_registry registry = {};
        component_type_desc sizedTag = {};
        sizedTag.name = "test.sized_tag";
        sizedTag.size = 4;
        sizedTag.alignment = 4;
        sizedTag.flags = component_flags::TAG | component_flags::TRIVIAL | component_flags::TRANSIENT;
        const core::result<component_id> tagged = registry.register_described(sizedTag);
        CONJURE_CHECK_ERROR(tagged, core::error_code::INVALID_ARGUMENT);
        CHECK(tagged.get_error().message().find("TAG") != std::string::npos);

        component_type_desc emptyValue = {};
        emptyValue.name = "test.empty_value";
        emptyValue.size = 0;
        emptyValue.alignment = 1;
        emptyValue.flags = component_flags::TRIVIAL | component_flags::TRANSIENT;
        CONJURE_CHECK_ERROR(registry.register_described(emptyValue), core::error_code::INVALID_ARGUMENT);
        CHECK(registry.count() == 1);

        // The consistent forms register.
        sizedTag.size = 0;
        sizedTag.alignment = 1;
        CONJURE_CHECK_OK(registry.register_described(sizedTag));
        emptyValue.size = 4;
        emptyValue.alignment = 4;
        CONJURE_CHECK_OK(registry.register_described(emptyValue));
        CHECK(registry.count() == 3);
    }

    TEST_CASE("system_extension_desc - carries name lists by pointer") {
        const std::array<core::string_id, 2> reads = {
            core::string_id("test.position"),
            core::string_id("test.velocity"),
        };
        const std::array<core::string_id, 1> writes = {core::string_id("test.health")};
        const std::array<core::string_id, 1> after = {core::string_id("physics.step")};
        system_extension_desc desc = {};
        desc.name = "game.spin";
        desc.phase = system_phase::LATE_UPDATE;
        desc.flags = system_flags::MAIN_THREAD;
        desc.reads = reads.data();
        desc.readCount = static_cast<u32>(reads.size());
        desc.writes = writes.data();
        desc.writeCount = static_cast<u32>(writes.size());
        desc.after = after.data();
        desc.afterCount = 1;
        desc.run = &run_nothing;

        const system_extension_desc copy = desc;
        CHECK(std::string_view(copy.name) == "game.spin");
        CHECK(copy.phase == system_phase::LATE_UPDATE);
        CHECK(copy.flags == system_flags::MAIN_THREAD);
        CHECK(copy.readCount == 2);
        CHECK(copy.reads[1] == core::string_id("test.velocity"));
        CHECK(copy.writes[0] == core::string_id("test.health"));
        CHECK(copy.after[0] == core::string_id("physics.step"));
        CHECK(copy.beforeCount == 0);
        CHECK(copy.before == nullptr);
        CHECK(copy.run == &run_nothing);
    }
}
