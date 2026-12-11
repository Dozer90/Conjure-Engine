# core/time - clocks, random numbers, events, delegates and the engine-wide event bus.
#
# steady_clock's sleep has one backend per operating system, selected here rather than with preprocessor
# guards so each file is a plain translation unit of one system. The Windows one links winmm for
# timeBeginPeriod, the fallback where the high-resolution waitable timer is missing (F230).

set(CONJURE_CORE_TIME_PLATFORM_SOURCES clock_posix.cpp)
set(CONJURE_CORE_TIME_PLATFORM_DEPS "")
if(WIN32)
    set(CONJURE_CORE_TIME_PLATFORM_SOURCES clock_windows.cpp)
    set(CONJURE_CORE_TIME_PLATFORM_DEPS winmm)
endif()

conjure_add_core_area(time
    PUBLIC_HEADERS
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/core/clock.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/core/delegate.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/core/event.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/core/event_bus.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/core/random.h
    SOURCES
        clock.cpp
        clock_platform.h
        event.cpp
        event_bus.cpp
        random.cpp
        ${CONJURE_CORE_TIME_PLATFORM_SOURCES}
    PUBLIC_DEPS
        conjure::core_foundation
    PRIVATE_DEPS
        ${CONJURE_CORE_TIME_PLATFORM_DEPS}
)

# A unity build compiles this source alone: it includes <windows.h> (see conjure_apply_build_speed_options).
set_source_files_properties(clock_windows.cpp PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
