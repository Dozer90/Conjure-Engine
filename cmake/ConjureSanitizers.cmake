# Sanitizer support. AddressSanitizer and UndefinedBehaviorSanitizer are applied to every Conjure target through
# conjure::sanitizers. ThreadSanitizer is applied to every target of the build, third-party ones included (see
# below).
#
# CONJURE_ENABLE_ASAN / CONJURE_ENABLE_UBSAN are declared in the root CMakeLists.txt;
# CONJURE_ENABLE_TSAN lives here (08_testing.md 3.8). ThreadSanitizer is exclusive with
# AddressSanitizer and is a GCC/Clang feature: the nightly linux-clang-tsan preset turns it on.

option(CONJURE_ENABLE_TSAN "Enable ThreadSanitizer (GCC/Clang; exclusive with ASan)" OFF)

if(CONJURE_ENABLE_TSAN AND CONJURE_ENABLE_ASAN)
    message(FATAL_ERROR "CONJURE_ENABLE_TSAN and CONJURE_ENABLE_ASAN cannot be combined")
endif()
if(CONJURE_ENABLE_TSAN AND MSVC)
    message(FATAL_ERROR "CONJURE_ENABLE_TSAN requires GCC or Clang")
endif()

add_library(conjure_sanitizers INTERFACE)
add_library(conjure::sanitizers ALIAS conjure_sanitizers)

if(CONJURE_ENABLE_ASAN)
    if(MSVC)
        target_compile_options(conjure_sanitizers INTERFACE /fsanitize=address)
    else()
        target_compile_options(conjure_sanitizers INTERFACE -fsanitize=address -fno-omit-frame-pointer)
        target_link_options(conjure_sanitizers INTERFACE -fsanitize=address)
    endif()
endif()

if(CONJURE_ENABLE_UBSAN AND NOT MSVC)
    target_compile_options(conjure_sanitizers INTERFACE -fsanitize=undefined -fno-omit-frame-pointer)
    target_link_options(conjure_sanitizers INTERFACE -fsanitize=undefined)
endif()

# ThreadSanitizer decides which accesses are ordered from the synchronisation it watches, so it needs the whole
# program built with it. A library built without it hides its atomics and semaphores, while its memcpy and pthread
# calls are still intercepted and its header-inline functions can be linked from an instrumented object. TSan then
# reports races between accesses the library does order: Jolt's job dependencies and barrier semaphore (#304) and
# libjxl's group border hand-off (#305) were reported that way. The options are therefore set for the directory
# tree and not on conjure::sanitizers, and this file has to be included before the first add_subdirectory(), or the
# targets of that directory would be left out.
if(CONJURE_ENABLE_TSAN)
    get_property(conjureSanitizersLaterThan DIRECTORY PROPERTY SUBDIRECTORIES)
    if(conjureSanitizersLaterThan)
        message(FATAL_ERROR
            "ConjureSanitizers: include this file before the first add_subdirectory(): ThreadSanitizer has to "
            "instrument every target, and '${conjureSanitizersLaterThan}' was added without it"
        )
    endif()
    add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
    add_link_options(-fsanitize=thread)

    # Functions left uninstrumented, each with its reason in the list itself. The option is Clang's and GCC refuses
    # it, so a GCC build has no such list and reports what the list covers (Jolt's lock tracking, #304). Clang names
    # the list among the dependencies of every object it compiles, so a change to it rebuilds them all.
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        add_compile_options("-fsanitize-ignorelist=${CMAKE_CURRENT_LIST_DIR}/tsan_ignorelist.txt")
    endif()
endif()
