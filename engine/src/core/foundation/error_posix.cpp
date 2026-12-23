#include "conjure/core/error.h"

std::string conjure::core::system_error_message(const std::error_code &code) {
    return code.message();
}
