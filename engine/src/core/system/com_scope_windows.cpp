// Windows backend of core::com_scope.

#include "conjure/core/com_scope.h"

#include <Windows.h>

#include <objbase.h>

using namespace conjure::core;

com_scope::com_scope() noexcept {
    // S_FALSE: the thread had this mode already, and the count went up all the same. RPC_E_CHANGED_MODE: it has
    // the other mode, which stays, and there is nothing to take back.
    const HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    mEntered = result == S_OK || result == S_FALSE;
}

com_scope::~com_scope() {
    if (mEntered) {
        CoUninitialize();
    }
}

bool com_scope::entered() const noexcept {
    return mEntered;
}
