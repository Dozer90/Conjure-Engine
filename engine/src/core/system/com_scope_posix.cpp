// core::com_scope outside Windows: there is no COM, so the scope does nothing.

#include "conjure/core/com_scope.h"

using namespace conjure::core;

com_scope::com_scope() noexcept {}

com_scope::~com_scope() {}

bool com_scope::entered() const noexcept {
    return mEntered;
}
