conjure_add_test_module(core_time
    SOURCES
        test_clock.cpp
        test_delegate.cpp
        test_event.cpp
        test_event_bus.cpp
        test_random.cpp
)

# A case whose name carries the [timing] tag measures real sleeps on the steady clock (F230). It gets the label
# timing and RUN_SERIAL, so CTest runs no other case beside it: cases busy on every core would delay its wake-ups
# and the case would measure them, not the clock. doctest's discovery already registered every case; this side
# file, like tests/integration's, runs after the module's label file and adds the label to the tagged cases.
set(coreTimeTagLabelsFile "${CMAKE_CURRENT_BINARY_DIR}/conjure_core_time_tests_tag_labels.cmake")
file(WRITE "${coreTimeTagLabelsFile}"
    "if(DEFINED conjure_core_time_tests_TESTS)\n"
    "    foreach(entry IN LISTS conjure_core_time_tests_TESTS)\n"
    "        if(entry MATCHES \"\\\\[timing\\\\]\")\n"
    "            set_tests_properties(\"\${entry}\" PROPERTIES LABELS \"unit;core_time;timing\" RUN_SERIAL TRUE)\n"
    "        endif()\n"
    "    endforeach()\n"
    "endif()\n"
)
set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES "${coreTimeTagLabelsFile}")
