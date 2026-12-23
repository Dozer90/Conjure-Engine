#include "conjure/testing/doctest.h"

#include "conjure/core/com_scope.h"
#include "conjure/core/platform_detect.h"

#include "conjure/core/jobs/dedicated_thread.h"

#if CONJURE_PLATFORM_WINDOWS
    #include <Windows.h>

    #include <objbase.h>
#endif

#include <functional>
#include <stop_token>

using namespace conjure;

namespace {
    /// <summary>
    /// Runs 'body' on a thread that has never set up COM, and returns when it has finished.
    /// </summary>
    void on_fresh_thread(std::function<void()> body) {
        core::jobs::dedicated_thread thread("test.com_scope", [&body](std::stop_token) {
            body();
        });
        thread.join();
    }
}

TEST_SUITE("core/com_scope") {

#if CONJURE_PLATFORM_WINDOWS
    TEST_CASE("com_scope - a fresh thread has COM inside the scope, nested ones included, and none after it") {
        // Read here and checked on the test's own thread.
        bool before = true;
        bool inside = false;
        bool betweenScopes = false;
        bool after = true;
        APTTYPE type = APTTYPE_CURRENT;
        bool outerEntered = false;
        bool innerEntered = false;
        on_fresh_thread([&]() {
            // CoGetApartmentType also answers for a thread that only shares another thread's multithreaded
            // apartment, so the qualifier has to be read with it.
            const auto has_own_com = [](APTTYPE &found) {
                APTTYPEQUALIFIER qualifier = APTTYPEQUALIFIER_NONE;
                return CoGetApartmentType(&found, &qualifier) == S_OK && qualifier != APTTYPEQUALIFIER_IMPLICIT_MTA;
            };
            APTTYPE ignored = APTTYPE_CURRENT;
            before = has_own_com(ignored);
            {
                const core::com_scope outer;
                outerEntered = outer.entered();
                {
                    const core::com_scope inner;
                    innerEntered = inner.entered();
                    inside = has_own_com(type);
                }
                betweenScopes = has_own_com(ignored);   // the inner scope took back only its own share
            }
            after = has_own_com(ignored);
        });
        CHECK_FALSE(before);
        CHECK(outerEntered);
        CHECK(innerEntered);
        CHECK(inside);
        CHECK(type == APTTYPE_MTA);
        CHECK(betweenScopes);
        CHECK_FALSE(after);
    }

    TEST_CASE("com_scope - a thread that has the other mode keeps it, during the scope and after it") {
        HRESULT apartment = E_FAIL;
        bool entered = true;
        HRESULT inside = E_FAIL;
        HRESULT after = E_FAIL;
        APTTYPE insideType = APTTYPE_CURRENT;
        APTTYPE afterType = APTTYPE_CURRENT;
        on_fresh_thread([&]() {
            APTTYPEQUALIFIER qualifier = APTTYPEQUALIFIER_NONE;
            apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            {
                const core::com_scope scope;
                entered = scope.entered();
                inside = CoGetApartmentType(&insideType, &qualifier);
            }
            after = CoGetApartmentType(&afterType, &qualifier);
            if (apartment == S_OK) {
                CoUninitialize();
            }
        });
        REQUIRE(apartment == S_OK);
        CHECK_FALSE(entered);
        CHECK(inside == S_OK);
        CHECK(insideType != APTTYPE_MTA);
        CHECK(after == S_OK);   // the scope did not take back what it had not set up
        CHECK(afterType == insideType);
    }
#else
    TEST_CASE("com_scope - outside Windows the scope does nothing") {
        bool outerEntered = true;
        bool innerEntered = true;
        on_fresh_thread([&]() {
            const core::com_scope outer;
            const core::com_scope inner;
            outerEntered = outer.entered();
            innerEntered = inner.entered();
        });
        CHECK_FALSE(outerEntered);
        CHECK_FALSE(innerEntered);
    }
#endif
}
