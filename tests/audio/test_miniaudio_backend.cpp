#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/test_environment.h"

#include "wav_builder.h"

#include "conjure/audio/audio_backend.h"
#include "conjure/audio/audio_engine.h"

#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/core/platform_detect.h"

#if CONJURE_PLATFORM_WINDOWS
    #include <Windows.h>

    #include <objbase.h>
#endif

#include <atomic>
#include <memory>
#include <vector>

// Local-only exercise of the real-device backend ([audio_device]). Every case requires
// precondition::AUDIO_DEVICE (the probe in audio_test_support.cpp opens the default device once),
// so CI without a sound card skips them with exit 77 while a developer machine verifies the device
// path; once the precondition holds, a device that fails to start is a real failure. The waits are
// bounded spins on a condition the device thread publishes (no sleeps, clocks or threads of our
// own, CONVENTIONS 6); a device that never calls back fails the CHECK after the bound instead of
// hanging.

using namespace conjure;
using namespace conjure::audio;

namespace {
    std::atomic<u32> sCallbackCalls = 0;

    void silence_callback(void *user, f32 *output, u32 frameCount) noexcept {
        static_cast<void>(user);
        sCallbackCalls.fetch_add(1, std::memory_order_relaxed);
        for (u32 sample = 0; sample < frameCount * MIX_CHANNELS; ++sample) {
            output[sample] = 0.0f;
        }
    }

    // One relaxed load per iteration: a few hundred million of them span the seconds a slow
    // device can take to start, while a healthy one answers within a single 10 ms period.
    constexpr u32 CALLBACK_SPIN_LIMIT = 400000000;
    constexpr u32 ENGINE_UPDATE_LIMIT = 5000000;
    constexpr u32 SILENT_UPDATE_LIMIT = 1000000;

#if CONJURE_PLATFORM_WINDOWS
    /// <summary>
    /// Makes the calling thread apartment-threaded for the scope, as a program's main thread is after it showed a
    /// system file dialog. entered() is false when the thread already had another COM mode.
    /// </summary>
    class apartment_thread_scope {
        private:
            HRESULT mResult = E_FAIL;

        public:
            apartment_thread_scope() noexcept :
                mResult(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)) {}

            ~apartment_thread_scope() {
                if (entered()) {
                    CoUninitialize();
                }
            }

            apartment_thread_scope(const apartment_thread_scope &) = delete;
            apartment_thread_scope &operator=(const apartment_thread_scope &) = delete;

        public:
            [[nodiscard]] bool entered() const noexcept {
                return mResult == S_OK || mResult == S_FALSE;
            }
    };
#endif
}

TEST_SUITE("audio/miniaudio_backend") {

    TEST_CASE("miniaudio_backend - [audio_device] enumerate, start, stop and output format") {
        CONJURE_TEST_REQUIRE(testing::precondition::AUDIO_DEVICE);
        testing::log_capture logs = {};
        core::result<std::unique_ptr<audio_backend>> created = create_backend(audio_backend_kind::MINIAUDIO);
        CONJURE_REQUIRE_OK(created);
        audio_backend &backend = *created.value();
        CHECK(backend.kind() == audio_backend_kind::MINIAUDIO);
        CHECK(backend.state() == device_state::STOPPED);

        const core::result<std::vector<audio_device_info>> devices = backend.enumerate_devices();
        CONJURE_REQUIRE_OK(devices);
        REQUIRE(devices.value().size() >= 1);
        for (const audio_device_info &device : devices.value()) {
            CAPTURE(device.name);
            CHECK_FALSE(device.name.empty());
        }

        backend_desc desc = {};
        desc.callback = &silence_callback;
        desc.format.sampleRate = 48000;
        sCallbackCalls.store(0, std::memory_order_relaxed);
        const core::result<void> started = backend.start(desc);
        CONJURE_REQUIRE_OK(started);
        CHECK(backend.state() == device_state::RUNNING);
        CHECK(backend.output_format().sampleRate == 48000);
        CHECK(backend.output_format().channels == MIX_CHANNELS);

        u32 spins = 0;
        while (sCallbackCalls.load(std::memory_order_relaxed) == 0 && spins < CALLBACK_SPIN_LIMIT) {
            ++spins;
        }
        CHECK(sCallbackCalls.load(std::memory_order_relaxed) > 0);
        backend.stop();
        CHECK(backend.state() == device_state::STOPPED);
        backend.stop();
    }

    TEST_CASE("miniaudio_backend - [audio_device] an unknown device name falls back to the default with a WARN") {
        CONJURE_TEST_REQUIRE(testing::precondition::AUDIO_DEVICE);
        testing::log_capture logs = {};
        core::result<std::unique_ptr<audio_backend>> created = create_backend(audio_backend_kind::MINIAUDIO);
        CONJURE_REQUIRE_OK(created);
        backend_desc desc = {};
        desc.callback = &silence_callback;
        desc.deviceName = "No Such Device 1234";
        const core::result<void> started = created.value()->start(desc);
        CONJURE_REQUIRE_OK(started);
        CHECK(logs.contains(core::log_level::WARN, "not found"));
        // #414: only once the default device runs. The engine tries again and again while no device opens, and
        // each try would write that it uses a default device there is none of.
        const std::vector<testing::captured_log_entry> entries = logs.entries();
        REQUIRE_FALSE(entries.empty());
        CHECK(entries.back().level == core::log_level::WARN);
        created.value()->stop();
    }

    TEST_CASE("regression - #414 miniaudio_backend - [audio_device] a device that goes silent counts as lost and opens "
              "again") {
        // miniaudio does not always say that a device has stopped. The updates here pass seconds between two calls of
        // a healthy device, which looks the same.
        CONJURE_TEST_REQUIRE(testing::precondition::AUDIO_DEVICE);
        testing::log_capture logs = {};
        core::result<std::unique_ptr<audio_backend>> created = create_backend(audio_backend_kind::MINIAUDIO);
        CONJURE_REQUIRE_OK(created);
        audio_backend &backend = *created.value();
        backend_desc desc = {};
        desc.callback = &silence_callback;
        CONJURE_REQUIRE_OK(backend.start(desc));
        for (u32 update = 0; update < 1000; ++update) {
            backend.update(0.0f);
        }
        CHECK(backend.state() == device_state::RUNNING);   // no time, no silence

        u32 updates = 0;
        while (backend.state() == device_state::RUNNING && updates < SILENT_UPDATE_LIMIT) {
            backend.update(1.0f);
            ++updates;
        }
        CHECK(backend.state() == device_state::LOST);
        CHECK(updates >= 12);   // an update counts for a quarter of a second at most

        CONJURE_REQUIRE_OK(backend.start(desc));
        backend.update(1.0f);
        CHECK(backend.state() == device_state::RUNNING);
        backend.stop();
        CHECK(backend.state() == device_state::STOPPED);
    }

#if CONJURE_PLATFORM_WINDOWS
    TEST_CASE("regression - #118 miniaudio_backend - [audio_device] a thread without COM of its own opens the device") {
        // The engine reopens a lost device on a job worker. miniaudio creates the device enumerator of WASAPI on the
        // thread that opens the device and does not set up COM there, so the worker leaned on another thread that
        // kept the multithreaded apartment alive. Here none does: the main thread is apartment-threaded, and the
        // first device, whose thread held that apartment, is closed before the second one is opened.
        CONJURE_TEST_REQUIRE(testing::precondition::AUDIO_DEVICE);
        testing::log_capture logs = {};
        const apartment_thread_scope apartment = {};
        REQUIRE(apartment.entered());

        core::result<std::unique_ptr<audio_backend>> created = create_backend(audio_backend_kind::MINIAUDIO);
        CONJURE_REQUIRE_OK(created);
        audio_backend &backend = *created.value();
        backend_desc desc = {};
        desc.callback = &silence_callback;
        desc.format.sampleRate = 48000;
        CONJURE_REQUIRE_OK(backend.start(desc));
        backend.stop();

        core::result<void> reopened = core::make_error(core::error_code::INVALID_STATE, "the thread did not run");
        {
            core::jobs::dedicated_thread opener("audio-reopen", [&backend, &desc, &reopened](std::stop_token) {
                reopened = backend.start(desc);
            });
            opener.join();
        }
        CONJURE_CHECK_OK(reopened);
        CHECK(backend.state() == device_state::RUNNING);
        backend.stop();
        CHECK(backend.state() == device_state::STOPPED);
    }
#endif

    TEST_CASE("miniaudio_backend - [audio_device] the engine plays a 100 ms tone through the real device") {
        CONJURE_TEST_REQUIRE(testing::precondition::AUDIO_DEVICE);
        testing::log_capture logs = {};
        audio_settings settings = {};
        settings.backend = audio_backend_kind::MINIAUDIO;
        audio_engine engine(settings);
        REQUIRE(engine.backend_kind() == audio_backend_kind::MINIAUDIO);
        CHECK(engine.null_backend_instance() == nullptr);
        CHECK(engine.output_format().sampleRate == 48000);

        play_params params = {};
        params.volume = 0.2f;
        const core::result<voice_id> voice = engine.play(testing::make_sine_pcm(440.0, 0.1), params);
        CONJURE_REQUIRE_OK(voice);
        // The device thread advances the voice; the main thread only polls through update().
        u32 updates = 0;
        while (engine.is_playing(voice.value()) && updates < ENGINE_UPDATE_LIMIT) {
            engine.update(0.0f);
            engine.end_frame();
            ++updates;
        }
        CHECK(engine.stats().renderCalls > 0);
        CHECK(engine.stats().framesRendered >= 4800);
        CHECK_FALSE(engine.is_playing(voice.value()));
    }
}
