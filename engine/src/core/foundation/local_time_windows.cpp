// Windows backend of detail::local_time_of: the C runtime's localtime_s.

#include "core/foundation/local_time.h"

/*===========================================================================*/
/*===========================================================================*/
// Public functions

bool conjure::core::detail::local_time_of(std::time_t seconds, std::tm &local) noexcept {
    std::tm converted = {};
    if (localtime_s(&converted, &seconds) != 0) {
        return false;
    }
    local = converted;
    return true;
}
