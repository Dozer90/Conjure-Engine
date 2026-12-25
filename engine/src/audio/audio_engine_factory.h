#pragma once

#include "conjure/audio/audio_engine.h"
#include "conjure/audio/null_backend.h"

#include <memory>
#include <optional>
#include <utility>

namespace conjure::audio::detail {

    /// <summary>
    /// Resolve the output before starting the mixer. An unsupported backend falls back permanently,
    /// while a backend that exists but fails to start stays with the engine for device recovery.
    /// </summary>
    struct audio_engine_factory {
        template <typename CreateBackend>
        [[nodiscard]] static audio_engine make(audio_settings settings, CreateBackend create) {
            const auto validated = settings.validate();
            if (!validated.has_value()) {
                return audio_engine(std::move(settings), std::make_unique<null_backend>(), validated.get_error());
            }
            auto device = create(settings.backend);
            if (!device.has_value()) {
                return audio_engine(std::move(settings), std::make_unique<null_backend>(), device.get_error());
            }
            return audio_engine(std::move(settings), std::move(device).value(), std::nullopt);
        }
    };
}
