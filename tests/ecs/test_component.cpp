#include "conjure/testing/doctest.h"

#include "ecs_test_fixture.h"

#include "conjure/ecs/component.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <string>
#include <type_traits>
#include <vector>

using namespace conjure;
using namespace conjure::ecs;
using namespace ecs_test;

namespace {
    // Trivially copyable shapes with member initialisers and no padding, sized like the components whose default
    // bytes GCC's lifetime dead-store elimination dropped in an optimised build (code sweep W5-LINUX-DEV-BUILD).
    // The regression case can fail against the old destroy-then-copy order only in an optimised GCC build
    // (linux-gcc-dev, linux-gcc-dist), which CI does not build today; elsewhere it passes either way and checks
    // that the bytes are correct.
    struct three_bytes {
        u8 red = 1;
        u8 green = 2;
        u8 blue = 3;
    };

    struct one_word {
        u32 value = 0xA5C3'0F81u;
    };

    struct two_words {
        u64 value = 0x0123'4567'89AB'CDEFull;
    };

    struct twelve_bytes {
        f32 x = 1.0f;
        f32 y = -2.0f;
        f32 z = 3.5f;
    };

    struct seventy_two_bytes {
        std::array<u64, 9> values = {1, 2, 3, 4, 5, 6, 7, 8, 9};
    };

    /// <summary>
    /// Checks that default_component_bytes() of the type equals the object representation of a default
    /// constructed object.
    /// </summary>
    template <typename ComponentType>
    void check_default_bytes_match_object() {
        static_assert(std::is_trivially_copyable_v<ComponentType>);
        static_assert(!std::is_trivially_default_constructible_v<ComponentType>);
        const ComponentType object = {};
        std::array<std::byte, sizeof(ComponentType)> expected = {};
        std::memcpy(expected.data(), &object, sizeof(ComponentType));

        const std::vector<std::byte> bytes = default_component_bytes<ComponentType>();
        REQUIRE(bytes.size() == sizeof(ComponentType));
        for (usize index = 0; index < bytes.size(); ++index) {
            CAPTURE(index);
            CHECK(bytes[index] == expected[index]);
        }
    }
}

TEST_SUITE("ecs/component") {

    TEST_CASE("component_id - default is invalid and comparable") {
        const component_id none = {};
        CHECK_FALSE(none.is_valid());
        CHECK(none.value == component_id::INVALID);
        CHECK(component_id{0}.is_valid());
        CHECK(component_id{static_cast<u16>(MAX_COMPONENTS - 1)}.is_valid());
        CHECK_FALSE(component_id{static_cast<u16>(MAX_COMPONENTS)}.is_valid());
        CHECK(component_id{3} == component_id{3});
        CHECK_FALSE(component_id{3} == component_id{4});
    }

    TEST_CASE("component_flags - are a flag set") {
        component_flags flags = component_flags::TAG | component_flags::TRIVIAL;
        CHECK(has_flag(flags, component_flags::TAG));
        CHECK(has_flag(flags, component_flags::TRIVIAL));
        CHECK_FALSE(has_flag(flags, component_flags::DYNAMIC));
        flags &= ~component_flags::TAG;
        CHECK_FALSE(has_flag(flags, component_flags::TAG));
        CHECK(static_cast<u32>(component_flags::NONE) == 0);
    }

    TEST_CASE("component_info - flag helpers follow the flags") {
        component_info info = {};
        CHECK_FALSE(info.is_tag());
        CHECK_FALSE(info.is_trivial());
        CHECK_FALSE(info.is_transient());
        info.flags = component_flags::TAG | component_flags::TRIVIAL | component_flags::TRANSIENT;
        CHECK(info.is_tag());
        CHECK(info.is_trivial());
        CHECK(info.is_transient());
    }

    TEST_CASE("component_name - CONJURE_COMPONENT names a type") {
        static_assert(named_component<position>);
        static_assert(!named_component<int>);
        CHECK(component_name<position>::VALUE == "test.position");
        CHECK(component_name<player_tag>::VALUE == "test.player_tag");
    }

    TEST_CASE("derive_component_flags - tag trivial and non trivial") {
        constexpr component_flags tag = derive_component_flags<player_tag>(component_flags::NONE);
        constexpr component_flags trivial = derive_component_flags<position>(component_flags::TRANSIENT);
        constexpr component_flags nonTrivial = derive_component_flags<name_component>(component_flags::NONE);
        static_assert(has_flag(tag, component_flags::TAG) && has_flag(tag, component_flags::TRIVIAL));
        static_assert(has_flag(trivial, component_flags::TRIVIAL) && has_flag(trivial, component_flags::TRANSIENT));
        static_assert(!has_flag(trivial, component_flags::TAG));
        static_assert(!has_flag(nonTrivial, component_flags::TRIVIAL));
        CHECK(has_flag(tag, component_flags::TAG));
        CHECK(has_flag(tag, component_flags::TRIVIAL));
        CHECK(has_flag(trivial, component_flags::TRIVIAL));
        CHECK(has_flag(trivial, component_flags::TRANSIENT));
        CHECK_FALSE(has_flag(trivial, component_flags::TAG));
        CHECK_FALSE(has_flag(nonTrivial, component_flags::TRIVIAL));
        CHECK_FALSE(has_flag(nonTrivial, component_flags::TAG));
    }

    TEST_CASE("make_component_ops - trivial types use the memcpy path") {
        const component_ops ops = make_component_ops<position>();
        CHECK(ops.constructDefault == nullptr);
        CHECK(ops.destruct == nullptr);
        CHECK(ops.relocate == nullptr);
        CHECK(ops.copy == nullptr);
    }

    TEST_CASE("make_component_ops - non trivial types run their special members") {
        tracked::reset_counters();
        const component_ops ops = make_component_ops<tracked>();
        REQUIRE(ops.constructDefault != nullptr);
        REQUIRE(ops.destruct != nullptr);
        REQUIRE(ops.relocate != nullptr);
        REQUIRE(ops.copy != nullptr);

        alignas(tracked) std::byte storageA[sizeof(tracked) * 2] = {};
        alignas(tracked) std::byte storageB[sizeof(tracked) * 2] = {};
        ops.constructDefault(storageA, 2);
        CHECK(tracked::sConstructed == 2);
        reinterpret_cast<tracked *>(storageA)[1].value = 42;

        ops.copy(storageB, storageA, 2);
        CHECK(tracked::sCopied == 2);
        CHECK(reinterpret_cast<tracked *>(storageB)[1].value == 42);
        ops.destruct(storageB, 2);

        ops.relocate(storageB, storageA, 2);
        CHECK(tracked::sMoved == 2);
        CHECK(reinterpret_cast<tracked *>(storageB)[1].value == 42);
        ops.destruct(storageB, 2);
        CHECK(tracked::live() == 0);
    }

    TEST_CASE("default_component_bytes - captures member initialisers of trivial types") {
        const std::vector<std::byte> none = default_component_bytes<position>();
        CHECK(none.empty());

        const std::vector<std::byte> bytes = default_component_bytes<health>();
        REQUIRE(bytes.size() == sizeof(health));
        health decoded = {};
        decoded.value = 0;
        decoded.maximum = 0;
        std::memcpy(&decoded, bytes.data(), sizeof(decoded));
        CHECK(decoded.value == 100);
        CHECK(decoded.maximum == 100);

        CHECK(default_component_bytes<name_component>().empty());
        CHECK(default_component_bytes<player_tag>().empty());
    }

    TEST_CASE("regression - review 4 default bytes of an over-aligned type") {
        // Trivially copyable, alignas(64) and exactly 64 bytes (no padding) with non-zero initialisers:
        // the default object is built in storage aligned for the type, never in the byte vector.
        struct alignas(64) aligned_defaults {
            std::array<f32, 16> values = {1.0f, 2.0f, 3.0f, 4.0f};
        };
        static_assert(std::is_trivially_copyable_v<aligned_defaults>);
        static_assert(!std::is_trivially_default_constructible_v<aligned_defaults>);
        static_assert(sizeof(aligned_defaults) == 64 && alignof(aligned_defaults) == 64);

        const std::vector<std::byte> bytes = default_component_bytes<aligned_defaults>();
        REQUIRE(bytes.size() == sizeof(aligned_defaults));
        std::array<f32, 16> decoded = {};
        std::memcpy(decoded.data(), bytes.data(), bytes.size());
        CHECK(decoded[0] == 1.0f);
        CHECK(decoded[3] == 4.0f);
        CHECK(decoded[4] == 0.0f);
        CHECK(decoded[15] == 0.0f);
        CHECK(default_component_bytes<wide_component>().empty());
    }

    TEST_CASE("regression - code sweep W5-LINUX-DEV-BUILD default bytes are copied while the object is alive") {
        SUBCASE("three bytes") {
            check_default_bytes_match_object<three_bytes>();
        }
        SUBCASE("one word") {
            check_default_bytes_match_object<one_word>();
        }
        SUBCASE("two words") {
            check_default_bytes_match_object<two_words>();
        }
        SUBCASE("twelve bytes") {
            check_default_bytes_match_object<twelve_bytes>();
        }
        SUBCASE("seventy-two bytes") {
            check_default_bytes_match_object<seventy_two_bytes>();
        }
        SUBCASE("the fixture's health component") {
            check_default_bytes_match_object<health>();
        }
    }

    TEST_CASE("component_type_cache - one atomic slot per type") {
        std::atomic<u64> &first = component_type_cache<position>::slot();
        std::atomic<u64> &again = component_type_cache<position>::slot();
        std::atomic<u64> &other = component_type_cache<velocity>::slot();
        CHECK(&first == &again);
        CHECK(&first != &other);
    }
}
