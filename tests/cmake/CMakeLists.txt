# Configure probes of the engine's own root CMakeLists.txt, where a throwaway project cannot stand in for it.
#
#   build.renderer_off_configure   code sweep F038: a configure with CONJURE_WITH_RENDERER=OFF and the runtime or the
#                                  editor on stops with an error naming the options to switch off, before any
#                                  dependency is declared; the options of the nightly renderer-off job get past it
#                                  (renderer_off_configure.cmake)
#
# Each case configures the repository into the build tree's own scratch folder, with this tree's generator and
# compilers, and with FETCHCONTENT_FULLY_DISCONNECTED on, so it never downloads. The refused cases must stop before
# third_party/ (their cache holds no FETCHCONTENT_BASE_DIR) and the passing case must reach it. Unlike the other CTest
# entries, this one needs the compilers' environment at test time (a Visual Studio developer shell or vcvars on
# Windows; tools/build.py --test and CI set it up): without it every case fails with "the nested configure failed
# before the renderer-off check".
# Its four configures take seconds (8.1 s on a Windows Ninja tree), so it carries the label slow as well: the
# pull-request presets skip it, and the nightly jobs, the renderer-off-linux one included, run it.

set(rendererOffProbeRoot "${CMAKE_CURRENT_BINARY_DIR}/renderer_off_probe")
# A Visual Studio generator picks its compilers and MSBuild from the instance and the toolset; the others take the
# make program and the compilers of this tree.
if(CMAKE_GENERATOR MATCHES "^Visual Studio")
    set(rendererOffProbeTools
        "-DCONJURE_GENERATOR_TOOLSET=${CMAKE_GENERATOR_TOOLSET}"
        "-DCONJURE_GENERATOR_INSTANCE=${CMAKE_GENERATOR_INSTANCE}")
else()
    set(rendererOffProbeTools
        "-DCONJURE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
        "-DCONJURE_C_COMPILER=${CMAKE_C_COMPILER}"
        "-DCONJURE_CXX_COMPILER=${CMAKE_CXX_COMPILER}")
endif()
add_test(NAME build.renderer_off_configure
    COMMAND "${CMAKE_COMMAND}"
        "-DCONJURE_SOURCE_DIR=${PROJECT_SOURCE_DIR}"
        "-DCONJURE_PROBE_ROOT=${rendererOffProbeRoot}"
        "-DCONJURE_GENERATOR=${CMAKE_GENERATOR}"
        "-DCONJURE_GENERATOR_PLATFORM=${CMAKE_GENERATOR_PLATFORM}"
        ${rendererOffProbeTools}
        "-DCONJURE_BUILD_TYPE=${CMAKE_BUILD_TYPE}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/renderer_off_configure.cmake"
)
set_tests_properties(build.renderer_off_configure PROPERTIES LABELS "build;slow" TIMEOUT 300)
