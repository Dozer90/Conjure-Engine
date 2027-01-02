#include "conjure/core/log.h"
#include "conjure/core/native_path.h"

#include "core/foundation/console_output.h"
#include "core/foundation/local_time.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iterator>
#include <mutex>
#include <system_error>
#include <utility>

using namespace conjure::core;

/*===========================================================================*/
/*===========================================================================*/
// Levels

namespace {
    constexpr std::array<std::string_view, 7> LEVEL_NAMES = {
        "TRACE", "DEBUG", "INFO", "WARN", "ERROR", "FATAL", "OFF",
    };
}

std::string_view conjure::core::to_string(log_level level) noexcept {
    const conjure::usize index = static_cast<conjure::usize>(level);
    if (index >= LEVEL_NAMES.size()) {
        return "UNKNOWN";
    }
    return LEVEL_NAMES[index];
}

std::optional<log_level> conjure::core::parse_log_level(std::string_view name) noexcept {
    for (conjure::usize index = 0; index < LEVEL_NAMES.size(); ++index) {
        const std::string_view candidate = LEVEL_NAMES[index];
        if (candidate.size() != name.size()) {
            continue;
        }

        bool matches = true;
        for (conjure::usize character = 0; character < name.size(); ++character) {
            const int lhs = std::toupper(static_cast<unsigned char>(name[character]));
            const int rhs = static_cast<unsigned char>(candidate[character]);
            if (lhs != rhs) {
                matches = false;
                break;
            }
        }

        if (matches) {
            return static_cast<log_level>(index);
        }
    }
    return std::nullopt;
}


/*===========================================================================*/
/*===========================================================================*/
// Logger state

namespace {
    /// <summary>
    /// A file log::hold_log_file was asked for in this process. The entry stays after the last hold ends, so a
    /// later hold appends to the file instead of emptying it once a sink of the entry has opened it.
    /// </summary>
    struct log_file_entry {
        std::filesystem::path path = {};                    // absolute and normal
        std::shared_ptr<file_log_sink> sink = nullptr;      // while held
        std::weak_ptr<file_log_sink> lastSink = {};         // after the last hold, while a write still uses it
        conjure::usize holds = 0;
        bool opened = false;                                // a sink of the entry opened the file: append from now
    };

    using sink_list = std::vector<std::shared_ptr<log_sink>>;

    struct logger_state {
        std::mutex mutex = {};
        std::shared_ptr<const sink_list> sinks = std::make_shared<const sink_list>();
        std::vector<log_category *> categories = {};
        std::shared_ptr<console_log_sink> console = nullptr;
        std::atomic<bool> consoleEnabled = true;
        std::atomic<log_level> globalLevel = log_level::TRACE;

        // The files of hold_log_file. A lock of their own, taken before 'mutex', so opening a file never blocks
        // the threads that log meanwhile.
        std::mutex fileMutex = {};
        std::vector<log_file_entry> logFiles = {};
    };

    // Function-local static so the logger is usable from the constructors of global categories,
    // whatever translation unit they live in.
    logger_state &state() {
        static logger_state instance = {};
        return instance;
    }

    struct sink_snapshot {
        std::shared_ptr<console_log_sink> console = nullptr;
        std::shared_ptr<const sink_list> sinks = nullptr;
    };

    // A change publishes a new list. Each write and flush keeps the old list alive without copying it,
    // so the sinks still run unlocked and may themselves log, add or remove sinks.
    sink_snapshot snapshot_sinks(logger_state &logger) {
        sink_snapshot snapshot = {};
        const std::scoped_lock lock(logger.mutex);
        if (logger.consoleEnabled.load(std::memory_order_relaxed)) {
            if (!logger.console) {
                logger.console = std::make_shared<console_log_sink>();
            }
            snapshot.console = logger.console;
        }
        snapshot.sinks = logger.sinks;
        return snapshot;
    }

    /// <summary>
    /// The form a log file path is compared in: absolute and normal (normal only when the working directory
    /// cannot be read).
    /// </summary>
    std::filesystem::path log_file_key(const std::filesystem::path &path) {
        std::error_code failure = {};
        const std::filesystem::path absolute = std::filesystem::absolute(path, failure);
        if (failure) {
            return path.lexically_normal();
        }
        return absolute.lexically_normal();
    }

    /// <summary>
    /// True when two keys name one file: the same text, or the same file on disk (another spelling on a
    /// case-insensitive volume, a hard link, a symbolic link, all of which std::filesystem::equivalent resolves).
    /// A file that does not exist matches by text only.
    /// </summary>
    bool is_same_log_file(const std::filesystem::path &lhs, const std::filesystem::path &rhs) {
        if (lhs == rhs) {
            return true;
        }
        std::error_code failure = {};
        const bool sameFile = std::filesystem::equivalent(native_path(lhs), native_path(rhs), failure);
        return !failure && sameFile;
    }

    // A held file is installed just once. Explicit add_sink calls keep their registration order and duplicates.
    void install_sink(logger_state &logger, std::shared_ptr<log_sink> sink, bool onlyIfAbsent) {
        const std::scoped_lock lock(logger.mutex);
        const sink_list &current = *logger.sinks;
        if (onlyIfAbsent && std::find(current.begin(), current.end(), sink) != current.end()) {
            return;
        }
        auto updated = std::make_shared<sink_list>();
        updated->reserve(current.size() + 1);
        updated->insert(updated->end(), current.begin(), current.end());
        updated->push_back(std::move(sink));
        logger.sinks = std::move(updated);
    }
}


/*===========================================================================*/
/*===========================================================================*/
// log_category

log_category::log_category(const char *name, log_level level) :
    mName(name),
    mLevel(level) {
    logger_state &logger = state();
    const std::scoped_lock lock(logger.mutex);
    logger.categories.push_back(this);
}

log_category::~log_category() {
    logger_state &logger = state();
    const std::scoped_lock lock(logger.mutex);
    std::erase(logger.categories, this);
}

log_category conjure::core::LOG_CORE("core");


/*===========================================================================*/
/*===========================================================================*/
// Formatting

std::string conjure::core::format_log_line(const log_message &message) {
    std::array<char, LOG_TIME_LENGTH> time = {};
    const conjure::usize written = format_log_time(message.timestamp, time);
    return std::format(
      "{} [{:5}] [{}] {}",
      std::string_view(time.data(), written),
      to_string(message.level),
      message.category,
      message.text
    );
}

conjure::usize conjure::core::format_log_time(
  std::chrono::system_clock::time_point timestamp,
  std::span<char> out
) noexcept {
    if (out.size() < LOG_TIME_LENGTH) {
        return 0;
    }
    // Local wall-clock time without std::chrono time zones, which Apple's libc++ lacks. The second is floored, so a
    // time before the epoch keeps its milliseconds in 0..999 and its second below it.
    const auto second = std::chrono::floor<std::chrono::seconds>(timestamp);
    const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(timestamp - second).count();
    std::tm local = {};
    if (!detail::local_time_of(std::chrono::system_clock::to_time_t(second), local)) {
        // A time the C library cannot convert (the Windows runtime refuses one before the epoch): its UTC time of
        // day, which the floored second spells for any time.
        constexpr long long SECONDS_PER_DAY = 24 * 60 * 60;
        const long long sinceEpoch = second.time_since_epoch().count();
        const long long ofDay = ((sinceEpoch % SECONDS_PER_DAY) + SECONDS_PER_DAY) % SECONDS_PER_DAY;
        local.tm_hour = static_cast<int>(ofDay / 3600);
        local.tm_min = static_cast<int>(ofDay / 60 % 60);
        local.tm_sec = static_cast<int>(ofDay % 60);
    }

    // Two or three digits each, written by hand: std::format would build a string.
    const auto put = [&out](conjure::usize at, long long value, conjure::usize digits) {
        for (conjure::usize index = digits; index > 0; --index) {
            out[at + index - 1] = static_cast<char>('0' + value % 10);
            value /= 10;
        }
    };
    put(0, local.tm_hour, 2);
    out[2] = ':';
    put(3, local.tm_min, 2);
    out[5] = ':';
    put(6, local.tm_sec, 2);
    out[8] = '.';
    put(9, milliseconds, 3);
    return LOG_TIME_LENGTH;
}


/*===========================================================================*/
/*===========================================================================*/
// log_sink

log_sink::log_sink() {}

log_sink::~log_sink() {}


/*===========================================================================*/
/*===========================================================================*/
// console_log_sink

namespace {
    const char *colour_for(log_level level) {
        switch (level) {
            case log_level::TRACE: {
                return "\x1b[90m";
            }
            case log_level::DEBUG: {
                return "\x1b[36m";
            }
            case log_level::INFO: {
                return "\x1b[0m";
            }
            case log_level::WARN: {
                return "\x1b[33m";
            }
            case log_level::ERR: {
                return "\x1b[31m";
            }
            case log_level::FATAL: {
                return "\x1b[1;41m";
            }
            case log_level::OFF: {
                return "\x1b[0m";
            }
        }
        return "\x1b[0m";
    }
}

std::FILE *conjure::core::detail::console_stream_for(log_level level) noexcept {
    return level >= log_level::WARN ? stderr : stdout;
}

void conjure::core::detail::write_console_line(std::FILE *stream, const log_message &message, bool useColour) {
    const std::string line = format_log_line(message);
    if (useColour) {
        std::fprintf(stream, "%s%s\x1b[0m\n", colour_for(message.level), line.c_str());
    } else {
        std::fprintf(stream, "%s\n", line.c_str());
    }

    std::fflush(stream);
}

console_log_sink::console_log_sink() {
    if (!detail::acquire_console_colour()) {
        mUseColour = false;
    }
}

console_log_sink::console_log_sink(bool useColour) :
    log_sink(),
    mUseColour(useColour) {}

console_log_sink::~console_log_sink() {
    if (!mUseColour.has_value()) {
        detail::release_console_colour();
    }
}

void console_log_sink::write(const log_message &message) {
    std::FILE *stream = detail::console_stream_for(message.level);
    const bool useColour = mUseColour.has_value() ? *mUseColour : detail::supports_console_colour(stream);
    detail::write_console_line(stream, message, useColour);
}

void console_log_sink::flush() {
    std::fflush(stdout);
    std::fflush(stderr);
}


/*===========================================================================*/
/*===========================================================================*/
// file_log_sink

struct file_log_sink::state {
    std::mutex mutex = {};
    std::ofstream stream = {};
};

file_log_sink::file_log_sink(const std::filesystem::path &path, bool truncate) :
    log_sink(),
    mState(std::make_unique<state>()) {
    std::error_code ignored = {};
    if (path.has_parent_path()) {
        std::filesystem::create_directories(native_path(path.parent_path()), ignored);
    }

    if (truncate) {
        std::ofstream emptied(native_path(path), std::ios::out | std::ios::trunc);
    }
    // Append mode either way, as a safeguard: inside one process log::hold_log_file keeps one sink per file, so
    // only a sink built by hand or another process writes beside this one. Between two handles lines can still
    // tear, and on Windows overwrite each other (the C runtime seeks to the end before each write, which is not
    // atomic); POSIX O_APPEND puts each write at the end atomically.
    mState->stream.open(native_path(path), std::ios::out | std::ios::app);
}

file_log_sink::~file_log_sink() {
    const std::scoped_lock lock(mState->mutex);
    if (mState->stream.is_open()) {
        mState->stream.flush();
    }
}

bool file_log_sink::is_open() const noexcept {
    return mState->stream.is_open();
}

void file_log_sink::write(const log_message &message) {
    std::string line = format_log_line(message);
    line.push_back('\n');

    const std::scoped_lock lock(mState->mutex);
    if (!mState->stream.is_open()) {
        return;
    }
    // One write and a flush per line: a process that ends without a shutdown (a crash, a kill) keeps every
    // complete line, and a reader of the file while the process runs never waits for a buffer to fill.
    mState->stream.write(line.data(), static_cast<std::streamsize>(line.size()));
    mState->stream.flush();
}

void file_log_sink::flush() {
    const std::scoped_lock lock(mState->mutex);
    if (mState->stream.is_open()) {
        mState->stream.flush();
    }
}


/*===========================================================================*/
/*===========================================================================*/
// callback_log_sink

callback_log_sink::callback_log_sink(std::function<void(const log_message &)> callback) :
    log_sink(),
    mCallback(std::move(callback)) {}

callback_log_sink::~callback_log_sink() {}

void callback_log_sink::write(const log_message &message) {
    if (mCallback) {
        mCallback(message);
    }
}


/*===========================================================================*/
/*===========================================================================*/
// log namespace

void log::add_sink(std::shared_ptr<log_sink> sink) {
    if (!sink) {
        return;
    }
    install_sink(state(), std::move(sink), false);
}

void log::remove_sink(const std::shared_ptr<log_sink> &sink) {
    logger_state &logger = state();
    std::shared_ptr<const sink_list> previous = nullptr;
    const std::scoped_lock lock(logger.mutex);
    const sink_list &current = *logger.sinks;
    if (std::find(current.begin(), current.end(), sink) == current.end()) {
        return;
    }
    auto updated = std::make_shared<sink_list>(current);
    std::erase(*updated, sink);
    previous = std::exchange(logger.sinks, std::move(updated));
}

void log::clear_sinks() {
    logger_state &logger = state();
    // Release the old list after unlocking. This can run a sink's destructor.
    std::shared_ptr<const sink_list> empty = std::make_shared<const sink_list>();
    const std::scoped_lock lock(logger.mutex);
    logger.sinks.swap(empty);
}

std::shared_ptr<file_log_sink> log::hold_log_file(const std::filesystem::path &path) {
    if (path.empty()) {
        return nullptr;
    }
    const std::filesystem::path key = log_file_key(path);
    logger_state &logger = state();
    const std::scoped_lock fileLock(logger.fileMutex);
    auto found = std::find_if(
      logger.logFiles.begin(),
      logger.logFiles.end(),
      [&key](const log_file_entry &entry) {
          return is_same_log_file(entry.path, key);
      }
    );
    if (found == logger.logFiles.end()) {
        log_file_entry created = {};
        created.path = key;
        logger.logFiles.push_back(std::move(created));
        found = std::prev(logger.logFiles.end());
    }

    log_file_entry &entry = *found;
    if (entry.holds == 0) {
        // The previous sink is taken back while a write in progress still uses it, so a new sink opens the file
        // only once the old one is out of use. A closed one is not: the file may open now.
        std::shared_ptr<file_log_sink> previous = entry.lastSink.lock();
        entry.lastSink.reset();
        if (previous != nullptr && previous->is_open()) {
            entry.sink = std::move(previous);
        } else {
            // Emptied only by the first sink that opens the file; once one did, every later one appends.
            entry.sink = std::make_shared<file_log_sink>(entry.path, !entry.opened);
            entry.opened = entry.opened || entry.sink->is_open();
        }
    }
    ++entry.holds;
    // Installed again on every hold: clear_sinks() may have taken it out of the log meanwhile.
    install_sink(logger, entry.sink, true);
    return entry.sink;
}

void log::release_log_file(const std::shared_ptr<log_sink> &sink) {
    if (sink == nullptr) {
        return;
    }
    logger_state &logger = state();
    std::shared_ptr<file_log_sink> released = nullptr;
    {
        const std::scoped_lock fileLock(logger.fileMutex);
        const auto found = std::find_if(
          logger.logFiles.begin(),
          logger.logFiles.end(),
          [&sink](const log_file_entry &entry) {
              return entry.holds > 0 && entry.sink == sink;
          }
        );
        if (found == logger.logFiles.end()) {
            return;
        }
        --found->holds;
        if (found->holds > 0) {
            return;
        }
        released = std::move(found->sink);
        found->sink = nullptr;
        found->lastSink = released;
        remove_sink(released);
    }
    released->flush();
}

void log::set_console_enabled(bool enabled) {
    state().consoleEnabled.store(enabled, std::memory_order_relaxed);
}

bool log::console_enabled() noexcept {
    return state().consoleEnabled.load(std::memory_order_relaxed);
}

void log::set_global_level(log_level level) noexcept {
    state().globalLevel.store(level, std::memory_order_relaxed);
}

log_level log::global_level() noexcept {
    return state().globalLevel.load(std::memory_order_relaxed);
}

bool log::is_enabled(const log_category &category, log_level level) noexcept {
    if (level == log_level::OFF) {
        return false;
    }
    if (level < state().globalLevel.load(std::memory_order_relaxed)) {
        return false;
    }
    return category.is_enabled(level);
}

void log::write(
  const log_category &category,
  log_level level,
  const char *file,
  int line,
  std::string_view text,
  const log_subject &subject
) {
    log_message message = {};
    message.level = level;
    message.category = category.name();
    message.text = text;
    message.timestamp = std::chrono::system_clock::now();
    message.threadId = std::this_thread::get_id();
    message.file = file;
    message.line = line;
    message.subject = subject;

    const sink_snapshot sinks = snapshot_sinks(state());
    if (sinks.console) {
        sinks.console->write(message);
    }
    for (const std::shared_ptr<log_sink> &sink : *sinks.sinks) {
        sink->write(message);
    }
}

void log::flush() {
    const sink_snapshot sinks = snapshot_sinks(state());
    if (sinks.console) {
        sinks.console->flush();
    }
    for (const std::shared_ptr<log_sink> &sink : *sinks.sinks) {
        sink->flush();
    }
}

std::vector<log_category *> log::categories() {
    logger_state &logger = state();
    const std::scoped_lock lock(logger.mutex);
    return logger.categories;
}

log_category *log::find_category(std::string_view name) {
    logger_state &logger = state();
    const std::scoped_lock lock(logger.mutex);
    for (log_category *category : logger.categories) {
        if (name == category->name()) {
            return category;
        }
    }
    return nullptr;
}

bool log::set_category_level(std::string_view name, log_level level) {
    log_category *category = find_category(name);
    if (category == nullptr) {
        return false;
    }
    category->set_level(level);
    return true;
}
