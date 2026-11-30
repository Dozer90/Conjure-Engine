// POSIX backend of detail::local_time_of: localtime_r.

#include "core/foundation/local_time.h"

#include <time.h>

/*===========================================================================*/
/*===========================================================================*/
// Public functions

bool conjure::core::detail::local_time_of(std::time_t seconds, std::tm &local) noexcept {
    std::tm converted = {};
    if (localtime_r(&seconds, &converted) == nullptr) {
        return false;
    }
    local = converted;
    return true;
}
