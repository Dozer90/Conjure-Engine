#pragma once

#include "conjure/core/log.h"

#include <cstdio>

// The console sink's output policy and its platform-specific handling of terminal modes.

namespace conjure::core::detail {

    /// <summary>
    /// Enables automatic terminal colours unless NO_COLOR is set. Every successful call must be
    /// paired with release_console_colour so the last sink can restore any changed console modes.
    /// </summary>
    [[nodiscard]] bool acquire_console_colour() noexcept;
    void release_console_colour() noexcept;

    /// <summary>
    /// True when this stream currently goes to a terminal that can display colour escapes.
    /// </summary>
    [[nodiscard]] bool supports_console_colour(std::FILE *stream) noexcept;

    /// <summary>
    /// The stream a console line of 'level' goes to: stdout below WARN, stderr from WARN up.
    /// </summary>
    [[nodiscard]] std::FILE *console_stream_for(log_level level) noexcept;

    /// <summary>
    /// Writes format_log_line(message) and a newline to 'stream', wrapped in the level's ANSI
    /// colour and a reset when 'useColour' is set. Flushes the line even below ERR so a pipe
    /// or file has each completed message when the process ends without a shutdown.
    /// </summary>
    void write_console_line(std::FILE *stream, const log_message &message, bool useColour);
}
