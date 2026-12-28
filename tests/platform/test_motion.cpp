#include "conjure/testing/doctest.h"

#include "conjure/core/platform_detect.h"
#include "conjure/platform/motion.h"

// motion.h: the system's setting for less motion. What it is on this computer is the person's own, so only that the
// answer stands still is checked, and that a system without the setting says no.

using namespace conjure;

TEST_SUITE("platform/motion") {

    TEST_CASE("reduced_motion - the answer is steady, and no where the system has no such setting") {
        const bool reduced = platform::reduced_motion();
        CHECK(platform::reduced_motion() == reduced);
#if !CONJURE_PLATFORM_WINDOWS
        CHECK_FALSE(reduced);
#endif
    }
}
