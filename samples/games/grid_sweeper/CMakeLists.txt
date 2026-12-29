# Play and export compile the ordinary game. Only this test assembly reports the flight records.
if(NOT CONJURE_BUILD_TESTS OR NOT TARGET conjure_managed_sdk OR NOT TARGET conjure::bindings
   OR NOT TARGET conjure_shaders OR NOT CONJURE_WITH_AUDIO OR NOT CONJURE_WITH_PHYSICS)
    return()
endif()

conjure_add_managed_project(
    NAME grid_sweeper
    PROJECT Game.csproj
    OUTPUT "${PROJECT_BINARY_DIR}/bin/samples/grid_sweeper/managed"
    PROPERTIES "ConjureManagedDir=${CONJURE_MANAGED_SDK_DIR}" "DefineConstants=GRID_SWEEPER_CHECKS"
    SOURCES
        assets/scripts/BoardView.cs
        assets/scripts/Flight.cs
        assets/scripts/FlightHints.cs
        assets/scripts/FlightSounds.cs
        assets/scripts/Survey.cs
        assets/scripts/Generated/UI/FlightHud.g.cs
        assets/scripts/Generated/UI/FlightLose.g.cs
        assets/scripts/Generated/UI/FlightPause.g.cs
        assets/scripts/Generated/UI/FlightSettings.g.cs
        assets/scripts/Generated/UI/FlightTitle.g.cs
        assets/scripts/Generated/UI/FlightWin.g.cs
        assets/scripts/Generated/UI/GlobalUsings.g.cs
        assets/scripts/Generated/UI/UiInstances.g.cs
    DEPENDS conjure_managed_sdk
)

conjure_add_test_executable(conjure_grid_sweeper_tests
    SOURCES tests/test_grid_sweeper.cpp
    DEPS conjure::test_support_engine conjure::bindings
    FOLDER "Samples"
)
target_compile_definitions(conjure_grid_sweeper_tests PRIVATE
    CONJURE_GRID_SWEEPER_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    CONJURE_GRID_SWEEPER_ASSEMBLY="${CONJURE_MANAGED_GRID_SWEEPER_OUTPUT_DIR}/Game.dll"
)
add_dependencies(conjure_grid_sweeper_tests conjure_managed_grid_sweeper)
add_test(NAME samples.games.grid_sweeper
    COMMAND conjure_grid_sweeper_tests --conjure-isolated "--test-case=*600 fixed steps*")
add_test(NAME samples.games.grid_sweeper.detour
    COMMAND conjure_grid_sweeper_tests --conjure-isolated "--test-case=*detour*")
add_test(NAME samples.games.grid_sweeper.controls
    COMMAND conjure_grid_sweeper_tests --conjure-isolated "--test-case=*mouse edges*")
set_tests_properties(samples.games.grid_sweeper samples.games.grid_sweeper.detour samples.games.grid_sweeper.controls
    PROPERTIES LABELS "slow;dotnet" TIMEOUT 300 SKIP_RETURN_CODE 77 WORKING_DIRECTORY "${PROJECT_BINARY_DIR}/bin")

if(TARGET conjure_editor AND TARGET conjure_runtime)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        set(gridEditor conjure_editor)
        if(TARGET conjure_editor_cli)
            set(gridEditor conjure_editor_cli)
        endif()
        add_test(NAME samples.games.grid_sweeper.export
            COMMAND Python3::Interpreter -I "${CMAKE_CURRENT_SOURCE_DIR}/tests/export_game.py"
                "$<TARGET_FILE:${gridEditor}>" "$<TARGET_FILE_DIR:conjure_runtime>"
        )
        set_tests_properties(samples.games.grid_sweeper.export PROPERTIES LABELS "process;dotnet" TIMEOUT 600)
    endif()
endif()
