# conjure_audio_tests: one file per public header of conjure/audio plus the topic files of
# docs/design/12_audio.md 10 (test_mixer over the private mixer, test_device_watch over
# the private device_watch, test_source_listener, test_miniaudio_backend). Headless tests use the null
# backend or a silent backend driven by the test. The [audio_device] cases require
# precondition::AUDIO_DEVICE (probe in audio_test_support.cpp) and skip with exit 77 without one.

if(NOT TARGET conjure::audio)
    return()
endif()

# ole32: test_miniaudio_backend.cpp sets the COM mode of its own thread (CoInitializeEx).
set(CONJURE_AUDIO_TESTS_DEPS "")
if(WIN32)
    list(APPEND CONJURE_AUDIO_TESTS_DEPS ole32)
endif()

conjure_add_test_module(audio
    SOURCES
        audio_test_support.cpp
        audio_test_support.h
        wav_builder.cpp
        wav_builder.h
        test_audio.cpp
        test_audio_backend.cpp
        test_audio_device.cpp
        test_audio_engine.cpp
        test_audio_error.cpp
        test_audio_types.cpp
        test_clip.cpp
        test_clip_asset.cpp
        test_components.cpp
        test_decoder.cpp
        test_device_watch.cpp
        test_log_category.cpp
        test_miniaudio_backend.cpp
        test_mix_groups.cpp
        test_mixer.cpp
        test_null_backend.cpp
        test_source_listener.cpp
        test_spatialisation.cpp
        test_stream_refills.cpp
        test_stream_slot.cpp
        test_voice.cpp
    DEPS
        ${CONJURE_AUDIO_TESTS_DEPS}
)

conjure_header_check(conjure_audio)

# A disconnected producer holds the cursor forever. Bound only the four silent live-output cases,
# including setup and shutdown, after doctest has registered the individual CTest entries.
set(audioLiveTimeoutFile "${CMAKE_CURRENT_BINARY_DIR}/conjure_audio_tests_live_timeout.cmake")
file(WRITE "${audioLiveTimeoutFile}"
    "foreach(entry IN LISTS conjure_audio_tests_TESTS)\n"
    "    if(entry MATCHES \"#368 live engine \")\n"
    "        set_tests_properties(\"\${entry}\" PROPERTIES TIMEOUT 30)\n"
    "    endif()\n"
    "endforeach()\n"
)
set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES "${audioLiveTimeoutFile}")
