#include "conjure/testing/log_capture.h"

#include "conjure/testing/doctest.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <mutex>

using namespace conjure::testing;

/*===========================================================================*/
/*===========================================================================*/
// log_capture

struct log_capture::capture_sink final : public conjure::core::log_sink {
    mutable std::mutex mutex = {};
    std::vector<captured_log_entry> entries = {};

    void write(const conjure::core::log_message &message) override {
        const std::scoped_lock lock(mutex);
        entries.push_back({message.level, std::string(message.category), std::string(message.text)});
    }
};

log_capture::log_capture() :
    mSink(std::make_shared<capture_sink>()),
    mPreviousConsoleEnabled(conjure::core::log::console_enabled()) {
    conjure::core::log::set_console_enabled(false);
    conjure::core::log::add_sink(mSink);
}

log_capture::~log_capture() {
    conjure::core::log::remove_sink(mSink);
    conjure::core::log::set_console_enabled(mPreviousConsoleEnabled);

    if (mErrorsAllowed) {
        return;
    }

    // Name the first offending message so a failing fixture points at the cause.
    const std::scoped_lock lock(mSink->mutex);
    for (const captured_log_entry &entry : mSink->entries) {
        if (entry.level >= conjure::core::log_level::ERR) {
            FAIL_CHECK(
              "log_capture: unexpected " << conjure::core::to_string(entry.level) << " logged by ["
                                         << entry.category << "]: " << entry.text
                                         << " (call allow_errors() when the case provokes it)"
            );
            return;
        }
    }
}

bool log_capture::contains(conjure::core::log_level level, std::string_view substring) const {
    const std::scoped_lock lock(mSink->mutex);
    for (const captured_log_entry &entry : mSink->entries) {
        if (entry.level == level && entry.text.find(substring) != std::string::npos) {
            return true;
        }
    }
    return false;
}

bool log_capture::contains(std::string_view substring) const {
    const std::scoped_lock lock(mSink->mutex);
    for (const captured_log_entry &entry : mSink->entries) {
        if (entry.text.find(substring) != std::string::npos) {
            return true;
        }
    }
    return false;
}

conjure::u32 log_capture::count(conjure::core::log_level level) const noexcept {
    const std::scoped_lock lock(mSink->mutex);
    conjure::u32 total = 0;
    for (const captured_log_entry &entry : mSink->entries) {
        if (entry.level == level) {
            ++total;
        }
    }
    return total;
}

conjure::u32 log_capture::count() const noexcept {
    const std::scoped_lock lock(mSink->mutex);
    return static_cast<conjure::u32>(mSink->entries.size());
}

std::vector<captured_log_entry> log_capture::entries() const {
    const std::scoped_lock lock(mSink->mutex);
    return mSink->entries;
}

std::vector<std::string> log_capture::messages() const {
    const std::scoped_lock lock(mSink->mutex);
    std::vector<std::string> result = {};
    result.reserve(mSink->entries.size());
    for (const captured_log_entry &entry : mSink->entries) {
        result.push_back(entry.text);
    }
    return result;
}

std::vector<std::string> log_capture::messages(conjure::core::log_level level) const {
    const std::scoped_lock lock(mSink->mutex);
    std::vector<std::string> result = {};
    for (const captured_log_entry &entry : mSink->entries) {
        if (entry.level == level) {
            result.push_back(entry.text);
        }
    }
    return result;
}

void log_capture::allow_errors() noexcept {
    mErrorsAllowed = true;
}

void log_capture::clear() {
    const std::scoped_lock lock(mSink->mutex);
    mSink->entries.clear();
}


/*===========================================================================*/
/*===========================================================================*/
// Global ring buffer

namespace {
    // Fixed storage: the ring is written on every log call of every test, so writing must not allocate (allocation
    // gates would otherwise see the logging infrastructure). The texts share one circular byte arena instead of a
    // fixed slot per entry, so a line is kept whole however long it is (a D3D12 debug-layer message runs to several
    // hundred characters, and the dump of a failed case is where it is read) while memory stays bounded: the oldest
    // lines go when either the entries or the arena run out. Only a text longer than the whole arena is cut, to the
    // arena's size.
    constexpr conjure::usize AVERAGE_TEXT_BYTES = 256;
    constexpr conjure::usize MIN_TEXT_BYTES = conjure::usize{64} * 1024;

    struct ring_entry {
        static constexpr conjure::usize CATEGORY_LENGTH = 31;

        conjure::core::log_level level = conjure::core::log_level::TRACE;
        std::chrono::system_clock::time_point timestamp = {};
        std::array<char, CATEGORY_LENGTH + 1> category = {};
        conjure::u64 textStart = 0;     // position in the arena's byte stream (counts every byte ever written)
        conjure::usize textLength = 0;
    };

    template <conjure::usize Length>
    void copy_truncated(std::array<char, Length> &destination, std::string_view source) noexcept {
        const conjure::usize count = std::min(source.size(), Length - 1);
        std::memcpy(destination.data(), source.data(), count);
        destination[count] = '\0';
    }

    class ring_sink final : public conjure::core::log_sink {
        private:
            mutable std::mutex mMutex = {};
            std::vector<ring_entry> mEntries = {};
            std::vector<char> mText = {};
            conjure::usize mNext = 0;
            conjure::usize mCount = 0;
            conjure::u64 mTextEnd = 0;      // stream position one past the newest text

        public:
            explicit ring_sink(conjure::usize capacity) {
                mEntries.resize(std::max<conjure::usize>(capacity, 1));
                mText.resize(std::max(mEntries.size() * AVERAGE_TEXT_BYTES, MIN_TEXT_BYTES));
            }

            ~ring_sink() override = default;

        public:
            void write(const conjure::core::log_message &message) override {
                const std::scoped_lock lock(mMutex);
                const std::string_view text = message.text.substr(0, std::min(message.text.size(), mText.size()));
                ring_entry &entry = mEntries[mNext];
                entry.level = message.level;
                entry.timestamp = message.timestamp;
                copy_truncated(entry.category, message.category);
                entry.textStart = mTextEnd;
                entry.textLength = text.size();
                store_text(mTextEnd, text);
                mTextEnd += text.size();
                mNext = (mNext + 1) % mEntries.size();
                mCount = std::min(mCount + 1, mEntries.size());

                // The new text may have overwritten the oldest ones; their lines go with them. The newest line
                // always survives, since its text is never longer than the arena.
                while (mCount > 1 && overwritten(mEntries[oldest_index()])) {
                    --mCount;
                }
            }

            void clear() {
                const std::scoped_lock lock(mMutex);
                mNext = 0;
                mCount = 0;
            }

            [[nodiscard]] conjure::usize capacity() const noexcept {
                return mEntries.size();
            }

            [[nodiscard]] std::vector<std::string> lines() const {
                const std::scoped_lock lock(mMutex);
                std::vector<std::string> result = {};
                result.reserve(mCount);
                const conjure::usize first = oldest_index();
                for (conjure::usize index = 0; index < mCount; ++index) {
                    const ring_entry &entry = mEntries[(first + index) % mEntries.size()];
                    const std::string text = load_text(entry);
                    conjure::core::log_message message = {};
                    message.level = entry.level;
                    message.category = entry.category.data();
                    message.text = text;
                    message.timestamp = entry.timestamp;
                    result.push_back(conjure::core::format_log_line(message));
                }
                return result;
            }

        private:
            [[nodiscard]] conjure::usize oldest_index() const noexcept {
                return (mNext + mEntries.size() - mCount) % mEntries.size();
            }

            [[nodiscard]] bool overwritten(const ring_entry &entry) const noexcept {
                return mTextEnd - entry.textStart > mText.size();
            }

            [[nodiscard]] conjure::usize arena_offset(conjure::u64 streamPosition) const noexcept {
                return static_cast<conjure::usize>(streamPosition % mText.size());
            }

            void store_text(conjure::u64 streamPosition, std::string_view text) noexcept {
                const conjure::usize offset = arena_offset(streamPosition);
                const conjure::usize head = std::min(text.size(), mText.size() - offset);
                std::memcpy(mText.data() + offset, text.data(), head);
                std::memcpy(mText.data(), text.data() + head, text.size() - head);
            }

            [[nodiscard]] std::string load_text(const ring_entry &entry) const {
                std::string text(entry.textLength, '\0');
                const conjure::usize offset = arena_offset(entry.textStart);
                const conjure::usize head = std::min(entry.textLength, mText.size() - offset);
                std::memcpy(text.data(), mText.data() + offset, head);
                std::memcpy(text.data() + head, mText.data(), entry.textLength - head);
                return text;
            }
    };

    std::shared_ptr<ring_sink> sRing = nullptr;
}

void conjure::testing::detail::install_global_log_ring(usize capacity) {
    if (sRing == nullptr || sRing->capacity() != std::max<usize>(capacity, 1)) {
        if (sRing != nullptr) {
            conjure::core::log::remove_sink(sRing);
        }
        sRing = std::make_shared<ring_sink>(capacity);
    }

    // Exactly one registration whatever a test did to the sink list in between.
    conjure::core::log::remove_sink(sRing);
    conjure::core::log::add_sink(sRing);
}

void conjure::testing::detail::clear_global_log_ring() {
    if (sRing != nullptr) {
        sRing->clear();
    }
}

std::vector<std::string> conjure::testing::detail::global_log_ring_lines() {
    if (sRing == nullptr) {
        return {};
    }
    return sRing->lines();
}

conjure::usize conjure::testing::detail::global_log_ring_capacity() noexcept {
    return sRing == nullptr ? 0 : sRing->capacity();
}
