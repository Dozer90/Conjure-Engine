#include "conjure/testing/doctest.h"

#include <cstdio>

// Interleave the groups, managed first, so a single run and a native-first run visit different sequences.
// The parent reads stderr for the visits and the final verdict, independently of doctest's console output.
TEST_SUITE("testing/support_split_child") {
    TEST_CASE("split_child - managed passes [dotnet]") {
        std::fputs("ran managed pass\n", stderr);
        CHECK(true);
    }

    TEST_CASE("split_child - native passes") {
        std::fputs("ran native pass\n", stderr);
        CHECK(true);
    }

    TEST_CASE("split_child - managed fails [dotnet]") {
        std::fputs("ran managed fail\n", stderr);
        FAIL("deliberate managed failure");
    }

    TEST_CASE("split_child - native fails") {
        std::fputs("ran native fail\n", stderr);
        FAIL("deliberate native failure");
    }
}
