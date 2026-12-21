#include "conjure/testing/doctest.h"

#include "conjure/testing/spin.h"

#include "conjure/core/types.h"

using namespace conjure;
using namespace conjure::testing;

TEST_SUITE("testing/spin") {

    TEST_CASE("spin_until_polls - stops on the first signal including the last allowed poll") {
        u32 polls = 0;
        const auto ready = [&] { return ++polls == 3; };
        CHECK(spin_until_polls(ready));
        CHECK(polls == 3);
        polls = 0;
        CHECK(spin_until_polls(ready, 3));
        CHECK(polls == 3);
    }

    TEST_CASE("spin_until_polls - a missing signal uses exactly the given budget including zero") {
        u32 polls = 0;
        const auto missing = [&] {
            ++polls;
            return false;
        };
        CHECK_FALSE(spin_until_polls(missing, 0));
        CHECK(polls == 0);
        CHECK_FALSE(spin_until_polls(missing, 3));
        CHECK(polls == 3);
    }
}
