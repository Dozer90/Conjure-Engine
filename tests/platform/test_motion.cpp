#include "conjure/testing/doctest.h"

#include "conjure/core/platform_detect.h"
#include "conjure/platform/motion.h"

#if CONJURE_PLATFORM_WINDOWS
    #include <Windows.h>
#endif

// motion.h: the system's setting for less motion. What it is on this computer is the person's own and stays as it is:
// the answer is compared with what the system says, and a system without the setting says no.

using namespace conjure;

TEST_SUITE("platform/motion") {

    TEST_CASE("reduced_motion - the answer is the system's setting, and no where the system has none") {
#if CONJURE_PLATFORM_WINDOWS
        BOOL animated = TRUE;
        REQUIRE(SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animated, 0) != 0);
        CHECK(platform::reduced_motion() == (animated == FALSE));
#else
        CHECK_FALSE(platform::reduced_motion());
#endif
    }
}
