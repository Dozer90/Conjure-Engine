#include "conjure/testing/doctest.h"

#include "conjure/core/error.h"
#include "conjure/ui/handles.h"

#include <set>
#include <string>
#include <string_view>

using namespace conjure;
using namespace conjure::ui;

TEST_SUITE("ui/handles") {

    TEST_CASE("instance_handle - the null handle is invalid and packs to zero") {
        constexpr instance_handle none = {};
        CHECK_FALSE(none.is_valid());
        CHECK(none.to_u64() == 0);
        CHECK(none.context() == context_id::NONE);
        CHECK(instance_handle::from_u64(0) == none);
    }

    TEST_CASE("instance_handle - packs generation high and index low and round-trips") {
        const instance_handle handle = {.index = (1u << INSTANCE_SLOT_BITS) | 7u, .generation = 0xABCDu};
        CHECK(handle.is_valid());
        CHECK(handle.to_u64() == ((0xABCDull << 32) | 0x10007ull));
        CHECK(instance_handle::from_u64(handle.to_u64()) == handle);
        CHECK(handle.context() == GAME_CONTEXT);
        CHECK(handle.slot() == 7u);
    }

    TEST_CASE("instance_handle - the highest generation and slot survive the round trip") {
        const instance_handle handle = {.index = 0xFFFFFFFFu, .generation = 0xFFFFFFFFu};
        CHECK(instance_handle::from_u64(handle.to_u64()) == handle);
        CHECK(handle.slot() == 0xFFFFu);
        CHECK(static_cast<u32>(handle.context()) == 0xFFFFu);
    }

    TEST_CASE("instance_handle - handles order by index then generation") {
        const instance_handle low = {.index = 1, .generation = 9};
        const instance_handle high = {.index = 2, .generation = 1};
        CHECK(low < high);
        CHECK(low != high);
    }

    TEST_CASE("element_handle - is valid only when the instance and the element key were both issued") {
        const instance_handle instance = {.index = 1u << INSTANCE_SLOT_BITS, .generation = 1};
        const u64 issued = (1ull << 32) | 5ull;     // generation 1, slot 5
        CHECK_FALSE(element_handle{}.is_valid());
        CHECK_FALSE(element_handle{.instance = instance, .element = 0}.is_valid());
        CHECK_FALSE(element_handle{.instance = instance, .element = 5}.is_valid());
        CHECK_FALSE(element_handle{.instance = {}, .element = issued}.is_valid());
        CHECK(element_handle{.instance = instance, .element = issued}.is_valid());
    }

    TEST_CASE("subscription_handle - packs and round-trips like an instance handle") {
        const subscription_handle handle = {.index = 3, .generation = 4};
        CHECK(handle.is_valid());
        CHECK_FALSE(subscription_handle{}.is_valid());
        CHECK(subscription_handle::from_u64(handle.to_u64()) == handle);
    }

    TEST_CASE("renderer_target_ref - the null reference is the game view") {
        CHECK_FALSE(renderer_target_ref{}.is_valid());
        CHECK(renderer_target_ref{.id = 12}.is_valid());
    }

    TEST_CASE("ui_error - every code has a distinct upper-case name") {
        std::set<std::string_view> names = {};
        for (u16 code = 0; code < static_cast<u16>(ui_error::COUNT); ++code) {
            const std::string_view name = ui_error_name(static_cast<ui_error>(code));
            CHECK_FALSE(name.empty());
            for (const char character : name) {
                CHECK(((character >= 'A' && character <= 'Z') || character == '_'));
            }
            names.insert(name);
        }
        CHECK(names.size() == static_cast<usize>(ui_error::COUNT));
        CHECK(ui_error_name(ui_error::QUEUE_FULL) == "QUEUE_FULL");
        CHECK(ui_error_name(ui_error::COUNT).empty());
    }

    TEST_CASE("ui_error - errors carry the ui category and their code name") {
        const core::error failure = core::make_error(ui_error::WRONG_THREAD, "context {}", 1);
        CHECK(failure.is(ui_error::WRONG_THREAD));
        CHECK_FALSE(failure.is(ui_error::READ_ONLY));
        CHECK(failure.category_name() == "ui");
        CHECK(failure.code_name() == "WRONG_THREAD");
    }

    TEST_CASE("handles - the instance cap is 4096 and fits the slot bits") {
        CHECK(MAX_INSTANCES_PER_CONTEXT == 4096u);
        CHECK(MAX_INSTANCES_PER_CONTEXT <= (1u << INSTANCE_SLOT_BITS));
    }
}
