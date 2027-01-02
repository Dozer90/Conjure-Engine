#pragma once

#include "conjure/core/api.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

// Logging.
//
//   CONJURE_DECLARE_LOG_CATEGORY(LOG_RENDERER);                     // in <module>/log_category.h
//   CONJURE_DEFINE_LOG_CATEGORY(LOG_RENDERER, "renderer");          // in one .cpp
//
//   CONJURE_LOG_INFO(LOG_RENDERER, "Created device {} ({} MiB)", name, megabytes);
//
// Messages are formatted with std::format only when the category and global levels allow them.
// Sinks receive fully formatted messages; the built-in sinks are console, file and callback.
// TRACE and DEBUG calls compile out of Distribution builds.
//
// An argument of type log_label (scene::label_of) also tells the sinks what the message is about.

namespace conjure::core {

    enum class log_level : u8 {
        TRACE = 0,
        DEBUG,
        INFO,
        WARN,
        ERR,        // "ERROR" is a Windows macro (wingdi.h); ERR keeps the enum usable everywhere
        FATAL,
        OFF
    };

    /// <summary>
    /// Returns the upper-case name of a level ("INFO").
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(log_level level) noexcept;

    /// <summary>
    /// Parses a level name case-insensitively ("warn", "ERROR", "Off"). The names are the ones to_string
    /// returns, so OFF parses to log_level::OFF. An unknown or empty name returns std::nullopt.
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<log_level> parse_log_level(std::string_view name) noexcept;

    /// <summary>
    /// A named channel with its own minimum level. Instances are global and register themselves
    /// so tools can list and adjust categories at runtime.
    /// </summary>
    class CONJURE_API log_category {
        private:
            const char *mName = "";
            std::atomic<log_level> mLevel = log_level::TRACE;   // read by every logging thread

        public:
            explicit log_category(const char *name, log_level level = log_level::TRACE);
            ~log_category();

            log_category(const log_category &) = delete;
            log_category &operator=(const log_category &) = delete;

        public:
            /// <summary>
            /// The display name used in log lines and for lookup by name.
            /// </summary>
            [[nodiscard]] const char *name() const noexcept {
                return mName;
            }

            /// <summary>
            /// Minimum level that passes this category's filter.
            /// </summary>
            [[nodiscard]] log_level level() const noexcept {
                return mLevel.load(std::memory_order_relaxed);
            }

            /// <summary>
            /// Changes the minimum level. Safe to call from any thread.
            /// </summary>
            void set_level(log_level level) noexcept {
                mLevel.store(level, std::memory_order_relaxed);
            }

            /// <summary>
            /// True when a message at 'level' passes this category's filter.
            /// </summary>
            [[nodiscard]] bool is_enabled(log_level level) const noexcept {
                return level >= mLevel.load(std::memory_order_relaxed);
            }
    };

    /// <summary>
    /// What a message is about, so that whoever shows it can lead there (the editor's Console). A message about a
    /// file has none: its text names the path.
    /// </summary>
    struct log_subject {
        uuid object = {};                           // the scene id of an entity: it outlives the entity's number

        [[nodiscard]] bool operator==(const log_subject &) const = default;
    };

    /// <summary>
    /// How a message names its subject, with the subject itself. Formats as its text.
    /// </summary>
    struct log_label {
        std::string text = "";
        log_subject subject = {};
    };

    /// <summary>
    /// A formatted message delivered to sinks. Views are valid only during the write call.
    /// </summary>
    struct log_message {
        log_level level = log_level::INFO;
        std::string_view category = {};
        std::string_view text = {};
        std::chrono::system_clock::time_point timestamp = {};
        std::thread::id threadId = {};
        const char *file = "";
        int line = 0;
        log_subject subject = {};
    };

    /// <summary>
    /// Destination for log messages. The logger calls write() from any thread, possibly
    /// concurrently, and without holding its own lock, so a sink must synchronise itself and
    /// may safely log or add/remove sinks from inside write().
    /// </summary>
    class CONJURE_API log_sink {
        public:
            log_sink();
            virtual ~log_sink();

            log_sink(const log_sink &) = delete;
            log_sink &operator=(const log_sink &) = delete;

        public:
            virtual void write(const log_message &message) = 0;

            virtual void flush() {}
    };

    /// <summary>
    /// Writes to stdout (below WARN) and stderr (WARN and above), flushing each complete line.
    /// By default only a terminal can get ANSI colours, and NO_COLOR disables them on both streams.
    /// On Windows the last automatic sink restores the console modes changed to enable colours.
    /// </summary>
    class CONJURE_API console_log_sink final : public log_sink {
        private:
            std::optional<bool> mUseColour = std::nullopt;

        public:
            /// <summary>
            /// Chooses colour separately for each stream, respecting NO_COLOR and the terminal's capabilities.
            /// </summary>
            console_log_sink();

            /// <summary>
            /// Forces colour on or off, even when the stream is redirected.
            /// </summary>
            explicit console_log_sink(bool useColour);
            ~console_log_sink() override;

        public:
            void write(const log_message &message) override;
            void flush() override;
    };

    /// <summary>
    /// Writes to a file, created (with parent directories) on construction: emptied first, or appended to when
    /// truncate is false. Every line is flushed as it is written, so the file holds each complete line written so
    /// far even when the process ends without a shutdown (a crash, a kill); only a line still being written then
    /// can be cut short. Writes go to the end of the file, but two sinks over one file can tear or overwrite each
    /// other's lines (on Windows the C runtime seeks to the end before each write): a file that several owners
    /// share in a process goes through log::hold_log_file. A flush per line costs one operating-system write per
    /// line.
    /// </summary>
    class CONJURE_API file_log_sink final : public log_sink {
        private:
            struct state;
            std::unique_ptr<state> mState{};           // owns the stream and its mutex

        public:
            explicit file_log_sink(const std::filesystem::path &path, bool truncate = true);
            ~file_log_sink() override;

        public:
            /// <summary>
            /// False when the file could not be opened; messages are then dropped silently.
            /// </summary>
            [[nodiscard]] bool is_open() const noexcept;

            void write(const log_message &message) override;
            void flush() override;
    };

    /// <summary>
    /// Forwards every message to a callable. Used by the editor console and by tests. The
    /// callable is invoked from the logging thread and must be thread-safe.
    /// </summary>
    class CONJURE_API callback_log_sink final : public log_sink {
        private:
            std::function<void(const log_message &)> mCallback = {};

        public:
            explicit callback_log_sink(std::function<void(const log_message &)> callback);
            ~callback_log_sink() override;

        public:
            void write(const log_message &message) override;
    };

    /// <summary>
    /// Formats a message the way the console and file sinks do:
    /// "HH:MM:SS.mmm [LEVEL] [category] text".
    /// </summary>
    [[nodiscard]] CONJURE_API std::string format_log_line(const log_message &message);

    /// <summary>
    /// How many characters format_log_time writes: "HH:MM:SS.mmm".
    /// </summary>
    inline constexpr usize LOG_TIME_LENGTH = 12;

    /// <summary>
    /// Writes the local wall-clock time of 'timestamp' as format_log_line begins a line, "HH:MM:SS.mmm"
    /// (LOG_TIME_LENGTH characters, not terminated), into the front of 'out' and returns how many it wrote:
    /// LOG_TIME_LENGTH, or 0 when 'out' is shorter. A time before the epoch is taken to the millisecond
    /// below it; one the C library cannot convert to local time (the Windows runtime refuses a time
    /// before the epoch) is written as its UTC time of day. Allocates nothing, so a view that shows a
    /// message's time every frame (the editor's console) stays free of allocations.
    /// </summary>
    [[nodiscard]] CONJURE_API usize format_log_time(
      std::chrono::system_clock::time_point timestamp,
      std::span<char> out
    ) noexcept;

    namespace log {
        /// <summary>
        /// Adds a sink. Sinks are shared so the caller may keep a reference for later removal.
        /// </summary>
        CONJURE_API void add_sink(std::shared_ptr<log_sink> sink);

        /// <summary>
        /// Removes a previously added sink. Unknown sinks are ignored.
        /// </summary>
        CONJURE_API void remove_sink(const std::shared_ptr<log_sink> &sink);

        /// <summary>
        /// Removes every sink. A log file held with hold_log_file stays open for its holders; the next
        /// hold_log_file of it installs it again.
        /// </summary>
        CONJURE_API void clear_sinks();

        /// <summary>
        /// Takes a hold on the process's sink for the log file at 'path', installs it and returns it. Every
        /// holder of one file shares one file_log_sink, and a new sink is opened only once the previous one is no
        /// longer in use, so two sinks of hold_log_file do not write the file at the same time. One file is the
        /// same path once made absolute and normal or, once the file exists, the same file on disk (two spellings
        /// on a case-insensitive volume, a hard link, a symbolic link); two spellings of a file that does not
        /// exist yet are two files until it does. The file is emptied only the first time the process opens it;
        /// a hold after every hold was given back appends, so one process run leaves one file however often its
        /// holders come and go (each engine the editor starts holds --log-file for its own run). Every hold is
        /// given back with release_log_file. An empty path takes no hold and returns nullptr. A file that cannot
        /// be opened still yields a sink, whose is_open() is false and which drops messages while it is held; the
        /// next hold after every hold was given back tries to open the file again (and empties it if it opens
        /// for the first time).
        /// </summary>
        CONJURE_API std::shared_ptr<file_log_sink> hold_log_file(const std::filesystem::path &path);

        /// <summary>
        /// Gives back one hold on the sink hold_log_file returned (by the sink, not by path, so a working
        /// directory that changed in between does not matter). The last hold removes the sink from the log and
        /// flushes it; the file closes once nothing keeps the sink any more (a copy the caller kept, a write in
        /// progress on another thread). A sink without a hold, and nullptr, are ignored.
        /// </summary>
        CONJURE_API void release_log_file(const std::shared_ptr<log_sink> &sink);

        /// <summary>
        /// The console sink that exists until disabled. On by default so early messages are
        /// never lost; tests turn it off.
        /// </summary>
        CONJURE_API void set_console_enabled(bool enabled);
        [[nodiscard]] CONJURE_API bool console_enabled() noexcept;

        /// <summary>
        /// Messages below this level are dropped regardless of category.
        /// </summary>
        CONJURE_API void set_global_level(log_level level) noexcept;
        [[nodiscard]] CONJURE_API log_level global_level() noexcept;

        /// <summary>
        /// True when a message at 'level' for 'category' would reach the sinks.
        /// </summary>
        [[nodiscard]] CONJURE_API bool is_enabled(const log_category &category, log_level level) noexcept;

        /// <summary>
        /// Delivers an already formatted message to every sink.
        /// </summary>
        CONJURE_API void write(
          const log_category &category,
          log_level level,
          const char *file,
          int line,
          std::string_view text,
          const log_subject &subject = {}
        );

        /// <summary>
        /// The subject of the first log_label among the arguments of a message; none without one.
        /// </summary>
        template <typename... Args>
        [[nodiscard]] log_subject subject_among(const Args &...args) noexcept {
            log_subject found = {};
            [[maybe_unused]] const auto take = [&found](const auto &argument) {
                if constexpr (std::is_same_v<std::remove_cvref_t<decltype(argument)>, log_label>) {
                    found = argument.subject;
                    return true;
                } else {
                    return false;
                }
            };
            static_cast<void>((take(args) || ...));
            return found;
        }

        /// <summary>
        /// Formats a message and delivers it with the subject its arguments name (CONJURE_LOG).
        /// </summary>
        template <typename... Args>
        void write_formatted(
          const log_category &category,
          log_level level,
          const char *file,
          int line,
          std::format_string<Args...> text,
          Args &&...args
        ) {
            const log_subject subject = subject_among(args...);
            write(category, level, file, line, std::format(text, std::forward<Args>(args)...), subject);
        }

        /// <summary>
        /// Flushes every sink.
        /// </summary>
        CONJURE_API void flush();

        /// <summary>
        /// Every registered category, in registration order.
        /// </summary>
        [[nodiscard]] CONJURE_API std::vector<log_category *> categories();

        /// <summary>
        /// Finds a category by name, or nullptr.
        /// </summary>
        [[nodiscard]] CONJURE_API log_category *find_category(std::string_view name);

        /// <summary>
        /// Sets a category's level by name. Returns false when the category does not exist.
        /// </summary>
        [[nodiscard]] CONJURE_API bool set_category_level(std::string_view name, log_level level);
    }

    /// <summary>
    /// Category used by core itself and by code that has no better home.
    /// </summary>
    extern CONJURE_API log_category LOG_CORE;
}

template <>
struct std::formatter<conjure::core::log_label> : std::formatter<std::string_view> {
    auto format(const conjure::core::log_label &label, std::format_context &context) const {
        return std::formatter<std::string_view>::format(label.text, context);
    }
};

// CONJURE_DECLARE_LOG_CATEGORY declares a category defined by the same binary (a game module, a
// test). CONJURE_DECLARE_ENGINE_LOG_CATEGORY is for the engine modules' public log_category.h headers:
// their categories live in conjure_shared and carry CONJURE_API so plugins can log through them.
#define CONJURE_DECLARE_LOG_CATEGORY(name) extern ::conjure::core::log_category name
#define CONJURE_DECLARE_ENGINE_LOG_CATEGORY(name) extern CONJURE_API ::conjure::core::log_category name
#define CONJURE_DEFINE_LOG_CATEGORY(name, displayName) ::conjure::core::log_category name(displayName)

#define CONJURE_LOG(category, level, ...)                                                                   \
    do {                                                                                                    \
        if (::conjure::core::log::is_enabled(category, level)) {                                            \
            ::conjure::core::log::write_formatted(category, level, __FILE__, __LINE__, __VA_ARGS__);        \
        }                                                                                                   \
    } while (false)

#if CONJURE_DISTRIBUTION
    // Keep the arguments in an unevaluated operand so they stay type-checked and never unused.
    #define CONJURE_LOG_TRACE(category, ...) static_cast<void>(sizeof(std::format(__VA_ARGS__)))
    #define CONJURE_LOG_DEBUG(category, ...) static_cast<void>(sizeof(std::format(__VA_ARGS__)))
#else
    #define CONJURE_LOG_TRACE(category, ...) CONJURE_LOG(category, ::conjure::core::log_level::TRACE, __VA_ARGS__)
    #define CONJURE_LOG_DEBUG(category, ...) CONJURE_LOG(category, ::conjure::core::log_level::DEBUG, __VA_ARGS__)
#endif

#define CONJURE_LOG_INFO(category, ...) CONJURE_LOG(category, ::conjure::core::log_level::INFO, __VA_ARGS__)
#define CONJURE_LOG_WARN(category, ...) CONJURE_LOG(category, ::conjure::core::log_level::WARN, __VA_ARGS__)
#define CONJURE_LOG_ERROR(category, ...) CONJURE_LOG(category, ::conjure::core::log_level::ERR, __VA_ARGS__)
#define CONJURE_LOG_FATAL(category, ...) CONJURE_LOG(category, ::conjure::core::log_level::FATAL, __VA_ARGS__)
