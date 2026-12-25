#include "audio/miniaudio_backend.h"
#include "audio/device_notification.h"
#include "audio/device_watch.h"
#include "conjure/audio/audio_error.h"
#include "conjure/audio/log_category.h"

#include "conjure/core/com_scope.h"
#include "conjure/core/error.h"
#include "conjure/core/platform_detect.h"

#include <miniaudio.h>

#include <algorithm>
#include <array>
#include <optional>
#include <string>

// The second translation unit of the module that includes miniaudio.h.

using namespace conjure;
using namespace conjure::audio;

struct miniaudio_backend::impl {
    ma_context context = {};
    ma_device device = {};
    ma_device_id selectedId = {};
    bool contextInitialised = false;
    bool hasSelectedId = false;
};

/// <summary>
/// The two functions miniaudio calls; pUserData is the backend.
/// </summary>
struct conjure::audio::miniaudio_callbacks {
    static void data(ma_device *device, void *output, const void *input, ma_uint32 frameCount) {
        static_cast<void>(input);
        miniaudio_backend *backend = static_cast<miniaudio_backend *>(device->pUserData);
        if (backend == nullptr) {
            return;
        }
        backend->mDataCalls.fetch_add(1, std::memory_order_relaxed);
        if (backend->mDesc.callback != nullptr) {
            backend->mDesc.callback(backend->mDesc.user, static_cast<f32 *>(output), frameCount);
        }
    }

    static void notification(const ma_device_notification *notification) {
        miniaudio_backend *backend = static_cast<miniaudio_backend *>(notification->pDevice->pUserData);
        if (backend == nullptr) {
            return;
        }
        detail::device_notification reported = detail::device_notification::STOPPED;
        switch (notification->type) {
            case ma_device_notification_type_started:
                reported = detail::device_notification::STARTED;
                break;
            case ma_device_notification_type_rerouted:
            case ma_device_notification_type_interruption_ended:
            case ma_device_notification_type_unlocked:
                reported = detail::device_notification::MOVED;
                break;
            case ma_device_notification_type_stopped:
            case ma_device_notification_type_interruption_began:
                // ma_device_stop() notifies too; stop() overwrites LOST with STOPPED right after.
                break;
        }
        const bool deviceRuns = ma_device_get_state(notification->pDevice) == ma_device_state_started;
        const std::optional<device_state> after = detail::state_after(reported, deviceRuns);
        if (after.has_value()) {
            backend->mDeviceState.store(*after, std::memory_order_release);
        }
    }
};

namespace {
    // miniaudio's own order without its null backend, which it otherwise takes when the system has no audio library:
    // that one reads as a device that runs, so the engine would neither report the missing sound nor look for a
    // device (#414). The null backend that stands in then is the engine's own. miniaudio skips what the platform
    // does not have.
    constexpr std::array<ma_backend, 13> DEVICE_BACKENDS = {
      ma_backend_wasapi, ma_backend_dsound,     ma_backend_winmm, ma_backend_coreaudio, ma_backend_sndio,
      ma_backend_audio4, ma_backend_oss,        ma_backend_pulseaudio, ma_backend_alsa, ma_backend_jack,
      ma_backend_aaudio, ma_backend_opensl,     ma_backend_webaudio,
    };
    static_assert(
      DEVICE_BACKENDS.size() == static_cast<usize>(ma_backend_custom),
      "every backend of miniaudio before the custom and the null one is listed"
    );

    [[nodiscard]] core::error backend_error(audio_error code, const char *what, ma_result result) {
        return core::make_error(code, "{}: {}", what, ma_result_description(result));
    }

    [[nodiscard]] audio_device_info describe(const ma_device_info &info) {
        audio_device_info described = {};
        described.name = info.name;
        described.isDefault = info.isDefault != 0;
        for (ma_uint32 index = 0; index < info.nativeDataFormatCount; ++index) {
            const ma_uint32 sampleRate = info.nativeDataFormats[index].sampleRate;
            const ma_uint32 channels = info.nativeDataFormats[index].channels;
            if (sampleRate != 0
              && std::find(described.sampleRates.begin(), described.sampleRates.end(), sampleRate)
                == described.sampleRates.end()) {
                described.sampleRates.push_back(sampleRate);
            }
            if (channels != 0) {
                described.minChannels =
                  described.minChannels == 0 ? channels : std::min(described.minChannels, channels);
                described.maxChannels = std::max(described.maxChannels, channels);
            }
        }
        std::sort(described.sampleRates.begin(), described.sampleRates.end());
        return described;
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

miniaudio_backend::miniaudio_backend() :
    mImpl(std::make_unique<impl>()) {}

miniaudio_backend::~miniaudio_backend() {
    stop();
    drop_context();
}


/*===========================================================================*/
/*===========================================================================*/
// Public methods

bool miniaudio_backend::is_compiled() noexcept {
    return true;
}

audio_backend_kind miniaudio_backend::kind() const noexcept {
    return audio_backend_kind::MINIAUDIO;
}

core::result<void> miniaudio_backend::start(const backend_desc &desc) {
    if (desc.callback == nullptr) {
        return core::make_error(audio_error::INVALID_SETTINGS, "miniaudio backend: the mix callback is null");
    }
    if (desc.format.sampleRate < MIN_SAMPLE_RATE || desc.format.sampleRate > MAX_SAMPLE_RATE) {
        return core::make_error(
          audio_error::INVALID_SETTINGS,
          "miniaudio backend: sample rate {} outside [{}, {}]",
          desc.format.sampleRate,
          MIN_SAMPLE_RATE,
          MAX_SAMPLE_RATE
        );
    }

    stop();
    // ma_device_init creates the device enumerator of WASAPI on the thread it is called from and does not set up
    // COM there. The engine reopens a lost device on a job worker, which has no COM of its own, and whether
    // another thread keeps the multithreaded apartment alive at that moment is not ours to know (#118).
    const core::com_scope comForThisThread;
    const core::result<void> opened = open_device(desc);
    if (!opened.has_value() && mImpl->context.backend != ma_backend_wasapi) {
        // The next start gets a context of its own. PulseAudio's holds a connection to the sound server, which
        // stays dead once the server has gone, and a context made while the server was away uses another library
        // (#414). WASAPI's needs neither, and it has to go on the thread that made it, which it set COM up for: a
        // search runs on a job worker, so the context of the first start, made on the main thread, stays.
        drop_context();
    }
    return opened;
}

void miniaudio_backend::stop() noexcept {
    uninit_device();
    mDeviceState.store(device_state::STOPPED, std::memory_order_release);
}

device_state miniaudio_backend::state() const noexcept {
    return mDeviceState.load(std::memory_order_acquire);
}

audio_format miniaudio_backend::output_format() const noexcept {
    return mDesc.format;
}

core::result<std::vector<audio_device_info>> miniaudio_backend::enumerate_devices() const {
    // Enumeration needs the context, which is created lazily behind mImpl.
    CONJURE_TRY(ensure_context());

    ma_device_info *playbackInfos = nullptr;
    ma_uint32 playbackCount = 0;
    const ma_result enumerated =
      ma_context_get_devices(&mImpl->context, &playbackInfos, &playbackCount, nullptr, nullptr);
    if (enumerated != MA_SUCCESS) {
        return backend_error(audio_error::DEVICE_NOT_FOUND, "ma_context_get_devices", enumerated);
    }

    std::vector<audio_device_info> devices = {};
    devices.reserve(playbackCount);
    for (ma_uint32 index = 0; index < playbackCount; ++index) {
        devices.push_back(describe(playbackInfos[index]));
    }
    return devices;
}

void miniaudio_backend::update(f32 deltaSeconds) {
    const device_state published = state();
    const f32 periodSeconds = static_cast<f32>(mDesc.periodFrames) / static_cast<f32>(mDesc.format.sampleRate);
    const u32 calls = mDataCalls.load(std::memory_order_relaxed);
    const bool silent = mWatch.fell_silent(calls, deltaSeconds, periodSeconds, published);
    if (published != device_state::RUNNING) {
        return;
    }
    // The device thread posts no notification when the system refuses to stop the device, but it does end (#414).
    const bool stopped = ma_device_get_state(&mImpl->device) == ma_device_state_stopped;
    if (!silent && !stopped) {
        return;
    }
    device_state expected = device_state::RUNNING;
    if (mDeviceState.compare_exchange_strong(expected, device_state::LOST, std::memory_order_acq_rel)) {
        CONJURE_LOG_DEBUG(
          LOG_AUDIO,
          "audio device '{}' {} without a notification",
          mImpl->device.playback.name,
          stopped ? "stopped" : "went silent"
        );
    }
}


/*===========================================================================*/
/*===========================================================================*/
// Private methods

core::result<void> miniaudio_backend::ensure_context() const {
    if (mImpl->contextInitialised) {
        return {};
    }
    ma_context_config config = ma_context_config_init();
    const ma_result initialised = ma_context_init(
      DEVICE_BACKENDS.data(),
      static_cast<ma_uint32>(DEVICE_BACKENDS.size()),
      &config,
      &mImpl->context
    );
    if (initialised != MA_SUCCESS) {
        return backend_error(audio_error::BACKEND_INIT_FAILED, "ma_context_init", initialised);
    }
    mImpl->contextInitialised = true;
    return {};
}

core::result<void> miniaudio_backend::open_device(const backend_desc &desc) {
    CONJURE_TRY(ensure_context());

    mDesc = desc;
    mDesc.format.channels = static_cast<u16>(MIX_CHANNELS);
    mDesc.format.format = sample_format::F32;

    // Resolve the requested device by name; an unknown name falls back to the default. The WARN about that waits
    // until a device runs: with none at all there is no default either, and the engine tries again and again.
    mImpl->hasSelectedId = false;
    if (!desc.deviceName.empty()) {
        ma_device_info *playbackInfos = nullptr;
        ma_uint32 playbackCount = 0;
        const ma_result enumerated =
          ma_context_get_devices(&mImpl->context, &playbackInfos, &playbackCount, nullptr, nullptr);
        if (enumerated == MA_SUCCESS) {
            for (ma_uint32 index = 0; index < playbackCount; ++index) {
                if (desc.deviceName == playbackInfos[index].name) {
                    mImpl->selectedId = playbackInfos[index].id;
                    mImpl->hasSelectedId = true;
                    break;
                }
            }
        }
    }

    ma_device_config config = ma_device_config_init(ma_device_type_playback);
    config.playback.format = ma_format_f32;
    config.playback.channels = MIX_CHANNELS;
    config.playback.pDeviceID = mImpl->hasSelectedId ? &mImpl->selectedId : nullptr;
    config.sampleRate = mDesc.format.sampleRate;
    config.periodSizeInFrames = mDesc.periodFrames;
    config.dataCallback = &miniaudio_callbacks::data;
    config.notificationCallback = &miniaudio_callbacks::notification;
    config.pUserData = this;

    mDeviceState.store(device_state::STARTING, std::memory_order_release);
    const ma_result initialised = ma_device_init(&mImpl->context, &config, &mImpl->device);
    if (initialised != MA_SUCCESS) {
#if CONJURE_PLATFORM_WINDOWS
        // miniaudio 0.11.26 closes the other events of a device that does not open and forgets this one: a handle
        // lost with every try, and the search for a device goes on for as long as the engine lives (#414). It is
        // null when the failure came before it was made. Remove this once miniaudio closes it itself.
        if (mImpl->device.stopEvent != nullptr) {
            ma_event_uninit(&mImpl->device.stopEvent);
            mImpl->device.stopEvent = nullptr;
        }
#endif
        mDeviceState.store(device_state::STOPPED, std::memory_order_release);
        return backend_error(audio_error::BACKEND_INIT_FAILED, "ma_device_init", initialised);
    }
    mDeviceInitialised = true;
    mWatch = {};

    const ma_result started = ma_device_start(&mImpl->device);
    if (started != MA_SUCCESS) {
        uninit_device();
        mDeviceState.store(device_state::STOPPED, std::memory_order_release);
        return backend_error(audio_error::DEVICE_START_FAILED, "ma_device_start", started);
    }

    // The device thread may already have reported LOST (stopped, interruption) or RUNNING (started).
    // Only a state still STARTING becomes RUNNING here, so a loss in this window reaches recover_device.
    device_state expected = device_state::STARTING;
    static_cast<void>(mDeviceState.compare_exchange_strong(expected, device_state::RUNNING, std::memory_order_acq_rel));
    CONJURE_LOG_INFO(
      LOG_AUDIO,
      "audio device '{}' started at {} Hz, {} channels, period {} frames",
      mImpl->device.playback.name,
      mDesc.format.sampleRate,
      MIX_CHANNELS,
      mImpl->device.playback.internalPeriodSizeInFrames
    );
    if (!desc.deviceName.empty() && !mImpl->hasSelectedId) {
        CONJURE_LOG_WARN(LOG_AUDIO, "audio device '{}' not found; using the default device", desc.deviceName);
    }
    return {};
}

void miniaudio_backend::drop_context() noexcept {
    if (mImpl->contextInitialised) {
        ma_context_uninit(&mImpl->context);
        mImpl->contextInitialised = false;
    }
}

void miniaudio_backend::uninit_device() noexcept {
    if (!mDeviceInitialised) {
        return;
    }
    // Stop it first: ma_device_uninit alone does not wake a device thread that waits inside ALSA or PulseAudio for an
    // output that has gone, and would wait for that thread for ever (#414). A device that has stopped already is
    // left as it is. ma_device_uninit joins the thread, so the callback is not running when this returns.
    static_cast<void>(ma_device_stop(&mImpl->device));
    ma_device_uninit(&mImpl->device);
    mDeviceInitialised = false;
}
