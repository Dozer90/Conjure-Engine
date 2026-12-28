#include "conjure/platform/motion.h"

// POSIX backend of motion.h: every desktop keeps its own setting, and none is asked.

using namespace conjure;

namespace conjure::platform {
    bool reduced_motion() noexcept {
        return false;
    }
}
