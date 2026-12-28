#include "conjure/platform/motion.h"

#include <Windows.h>

// Windows backend of motion.h: the switch "Animation effects" of the accessibility settings.

using namespace conjure;

namespace conjure::platform {
    bool reduced_motion() noexcept {
        BOOL animated = TRUE;
        return SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animated, 0) != 0 && animated == FALSE;
    }
}
