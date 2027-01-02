#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/log_capture.h"

#include "conjure/core/jobs/job_system.h"
#include "conjure/core/log.h"
#include "conjure/editor/console_buffer.h"
#include "conjure/editor/log_category.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// console_buffer.h: the fixed ring the console panel and the log event read from.

using namespace conjure;
using namespace conjure::editor;

namespace {
    constexpr std::chrono::system_clock::time_point LOGGED_AT(std::chrono::milliseconds(1'700'000'000'118));
}

TEST_SUITE("editor/console_buffer") {

    TEST_CASE("console_buffer - push assigns increasing sequence numbers and read returns them in order") {
        console_buffer buffer(16, 1024);
        buffer.set_frame(7);
        buffer.push(core::log_level::INFO, "editor", "one");
        buffer.push(core::log_level::WARN, "scene", "two");
        CHECK(buffer.size() == 2);
        CHECK(buffer.last_seq() == 2);
        const std::vector<console_record> records = buffer.read({});
        REQUIRE(records.size() == 2);
        CHECK(records[0].seq == 1);
        CHECK(records[0].frame == 7);
        CHECK(records[0].category == "editor");
        CHECK(records[0].text == "one");
        CHECK(records[1].level == core::log_level::WARN);
        CHECK(records[1].category == "scene");
    }

    TEST_CASE("console_buffer - a line keeps what it is about") {
        console_buffer buffer(16, 1024);
        const core::log_subject subject = {core::uuid::generate()};
        buffer.push(core::log_level::INFO, "scene", "about", LOGGED_AT, subject);
        buffer.push(core::log_level::INFO, "scene", "alone");
        const std::vector<console_record> records = buffer.read({});
        REQUIRE(records.size() == 2);
        CHECK(records[0].subject == subject);
        CHECK(records[1].subject.object.is_null());
        console_record one = {};
        REQUIRE(buffer.read_one(1, one));
        CHECK(one.subject == subject);
        REQUIRE(buffer.read_one(2, one));
        CHECK(one.subject.object.is_null());
    }

    TEST_CASE("console_buffer - the entry ring wraps and keeps the newest entries") {
        console_buffer buffer(4, 4096);
        for (int index = 0; index < 10; ++index) {
            buffer.push(core::log_level::INFO, "t", std::to_string(index));
        }
        CHECK(buffer.size() == 4);
        const std::vector<console_record> records = buffer.read({});
        REQUIRE(records.size() == 4);
        CHECK(records.front().text == "6");
        CHECK(records.back().text == "9");
        CHECK(buffer.entry_capacity() == 4);
    }

    TEST_CASE("console_buffer - the text ring wraps and drops entries whose text was overwritten") {
        console_buffer buffer(64, 64);
        // The ring may round its capacity up; size the chunks so six of them cannot fit whatever it chose.
        const std::string chunk(buffer.text_capacity() / 4 + 1, 'x');
        for (int index = 0; index < 6; ++index) {
            buffer.push(core::log_level::INFO, "c", chunk);
        }
        const std::vector<console_record> records = buffer.read({});
        CHECK(records.size() < 6);
        CHECK_FALSE(records.empty());
        for (const console_record &record : records) {
            CHECK(record.text == chunk);
            CHECK(record.category == "c");
        }
        CHECK(buffer.text_capacity() >= 64);
    }

    TEST_CASE("regression - F095 console_buffer laps of mixed-size records never return text that is not theirs") {
        // Uneven records leave the previous lap's leftovers at the end of the text ring when it wraps; a second
        // wrap must drop them before the records the new lap overwrites at the start. Every seventh record is
        // empty, which must neither stop the eviction nor lose its own place.
        console_buffer buffer(4096, 4096);
        constexpr usize PUSHES = 5000;
        const auto expectedText = [](usize index) {
            if (index % 7 == 0) {
                return std::string();
            }
            const char letter = static_cast<char>('a' + index % 26);
            return std::format("{}:", index) + std::string(10 + index * 37 % 190, letter);
        };
        usize largest = 0;
        for (usize index = 0; index < PUSHES; ++index) {
            const std::string text = expectedText(index);
            const std::string_view category = index % 7 == 0 ? "" : "c";
            largest = std::max<usize>(largest, std::max<usize>(category.size() + text.size(), 1));
            buffer.push(core::log_level::INFO, category, text);
        }
        console_query everything = {};
        everything.limit = PUSHES;
        const std::vector<console_record> records = buffer.read(everything);
        REQUIRE_FALSE(records.empty());
        CHECK(records.back().seq == PUSHES);
        usize held = 0;
        for (usize position = 0; position < records.size(); ++position) {
            const console_record &record = records[position];
            CAPTURE(record.seq);
            const usize index = static_cast<usize>(record.seq - 1);
            CHECK(record.text == expectedText(index));
            CHECK(record.category == (index % 7 == 0 ? "" : "c"));
            if (position > 0) {
                CHECK(record.seq == records[position - 1].seq + 1);
            }
            held += std::max<usize>(record.category.size() + record.text.size(), 1);
        }
        // Nor may it drop more than it overwrote: the current lap plus the previous lap's survivors span the ring
        // but for the record that did not fit at the end of that lap and the one cut at the write position.
        CHECK(held > buffer.text_capacity() - 2 * largest);
    }

    TEST_CASE("console_buffer - read with sinceSeq after the ring wrapped returns exactly the newer entries") {
        console_buffer buffer(4, 4096);
        for (int index = 0; index < 10; ++index) {
            buffer.push(core::log_level::INFO, "t", std::to_string(index));
        }
        const auto seqsSince = [&buffer](u64 sinceSeq) {
            console_query query = {};
            query.sinceSeq = sinceSeq;
            std::vector<u64> seqs = {};
            for (const console_record &record : buffer.read(query)) {
                seqs.push_back(record.seq);
            }
            return seqs;
        };
        CHECK(seqsSince(7) == std::vector<u64>{8, 9, 10});
        CHECK(seqsSince(2) == std::vector<u64>{7, 8, 9, 10});
        CHECK(seqsSince(0) == std::vector<u64>{7, 8, 9, 10});
        CHECK(seqsSince(10).empty());
        CHECK(seqsSince(100).empty());
        buffer.clear();
        CHECK(seqsSince(0).empty());
        buffer.push(core::log_level::INFO, "t", "after");
        buffer.push(core::log_level::INFO, "t", "clear");
        CHECK(seqsSince(0) == std::vector<u64>{11, 12});
        CHECK(seqsSince(11) == std::vector<u64>{12});
    }

    TEST_CASE("console_buffer - read filters by sequence, level and category, and honours the limit") {
        console_buffer buffer{};
        buffer.push(core::log_level::DEBUG, "a", "debug a");
        buffer.push(core::log_level::INFO, "b", "info b");
        buffer.push(core::log_level::ERR, "a", "error a");
        buffer.push(core::log_level::WARN, "b", "warn b");
        console_query since = {};
        since.sinceSeq = 2;
        CHECK(buffer.read(since).size() == 2);
        console_query level = {};
        level.minLevel = core::log_level::WARN;
        const std::vector<console_record> warnings = buffer.read(level);
        REQUIRE(warnings.size() == 2);
        CHECK(warnings[0].text == "error a");
        console_query category = {};
        category.category = "a";
        CHECK(buffer.read(category).size() == 2);
        console_query limit = {};
        limit.limit = 1;
        REQUIRE(buffer.read(limit).size() == 1);
        CHECK(buffer.read(limit)[0].text == "debug a");
    }

    TEST_CASE("regression - code sweep F531 console_buffer finds a part of a category only when the query asks") {
        console_buffer buffer(16, 1024);
        buffer.push(core::log_level::INFO, "Scripting", "one");
        buffer.push(core::log_level::INFO, "scene", "two");
        buffer.push(core::log_level::INFO, "", "three");
        const auto found = [&buffer](std::string_view category, bool part) {
            console_query query = {};
            query.category = std::string(category);
            query.categoryPart = part;
            std::vector<u64> matched = {};
            CHECK(buffer.match(query, matched) == 3);
            std::vector<u64> readSeqs = {};
            for (const console_record &record : buffer.read(query)) {
                readSeqs.push_back(record.seq);
            }
            // The two ways to ask agree.
            CHECK(readSeqs == matched);
            return matched;
        };
        // The whole name, exactly: what console.read asks for.
        CHECK(found("Scripting", false) == std::vector<u64>{1});
        CHECK(found("scripting", false).empty());
        CHECK(found("Script", false).empty());
        // A part, in any letter case; "" is every category, the nameless one too.
        CHECK(found("scripting", true) == std::vector<u64>{1});
        CHECK(found("SCR", true) == std::vector<u64>{1});
        CHECK(found("s", true) == std::vector<u64>{1, 2});
        CHECK(found("scenes", true).empty());
        CHECK(found("", true) == std::vector<u64>{1, 2, 3});
    }

    TEST_CASE("regression - F110 console_buffer a newest read keeps the latest matching entries oldest first") {
        console_buffer buffer{};
        for (int index = 1; index <= 10; ++index) {
            buffer.push(index % 2 == 0 ? core::log_level::WARN : core::log_level::INFO, "t", std::to_string(index));
        }
        const auto seqsOf = [&buffer](const console_query &query) {
            std::vector<u64> seqs = {};
            for (const console_record &record : buffer.read(query)) {
                seqs.push_back(record.seq);
            }
            return seqs;
        };
        console_query oldest = {};
        oldest.limit = 3;
        CHECK(seqsOf(oldest) == std::vector<u64>{1, 2, 3});
        console_query newest = oldest;
        newest.newest = true;
        CHECK(seqsOf(newest) == std::vector<u64>{8, 9, 10});
        // The filters and sinceSeq still apply: the newest three warnings, then only those after seq 7.
        newest.minLevel = core::log_level::WARN;
        CHECK(seqsOf(newest) == std::vector<u64>{6, 8, 10});
        newest.sinceSeq = 7;
        CHECK(seqsOf(newest) == std::vector<u64>{8, 10});
        newest.sinceSeq = 10;
        CHECK(seqsOf(newest).empty());
        // A limit above the matches returns every match.
        console_query all = {};
        all.newest = true;
        CHECK(seqsOf(all).size() == 10);
        CHECK(buffer.read(all).back().text == "10");
    }

    TEST_CASE("console_buffer - warning_count counts warnings and errors since the last clear, overwritten ones too") {
        console_buffer buffer(4, 4096);
        CHECK(buffer.warning_count() == 0);
        for (const core::log_level level : {core::log_level::TRACE, core::log_level::DEBUG, core::log_level::INFO}) {
            buffer.push(level, "x", "quiet");
        }
        CHECK(buffer.warning_count() == 0);
        buffer.push(core::log_level::WARN, "x", "warned");
        buffer.push(core::log_level::ERR, "x", "failed");
        buffer.push(core::log_level::FATAL, "x", "died");
        CHECK(buffer.warning_count() == 3);
        // The ring holds four entries: the warnings it overwrites still count until a clear.
        for (int index = 0; index < 8; ++index) {
            buffer.push(core::log_level::INFO, "x", "filler");
        }
        CHECK(buffer.size() == 4);
        CHECK(buffer.warning_count() == 3);
        buffer.clear();
        CHECK(buffer.warning_count() == 0);
        buffer.push(core::log_level::WARN, "x", "again");
        CHECK(buffer.warning_count() == 1);
    }

    TEST_CASE("console_buffer - clear empties the ring and keeps sequence numbers increasing") {
        console_buffer buffer{};
        buffer.push(core::log_level::INFO, "x", "1");
        buffer.clear();
        CHECK(buffer.size() == 0);
        buffer.push(core::log_level::INFO, "x", "2");
        CHECK(buffer.read({}).front().seq == 2);
    }

    TEST_CASE("console_buffer - the installed sink captures log messages from any thread") {
        testing::log_capture quiet = {};
        console_buffer buffer{};
        buffer.install_sink();
        buffer.install_sink();
        CONJURE_LOG_INFO(LOG_EDITOR, "from the main thread {}", 1);
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 2;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        std::atomic<int> done = 0;
        jobs.parallel_for(32, 1, [&done](usize begin, usize end) {
            for (usize index = begin; index < end; ++index) {
                CONJURE_LOG_INFO(LOG_EDITOR, "from a worker {}", index);
                ++done;
            }
        });
        CHECK(done.load() == 32);
        jobs.stop();
        console_query query = {};
        query.category = "editor";
        const std::vector<console_record> records = buffer.read(query);
        CHECK(records.size() == 33);
        buffer.remove_sink();
        CONJURE_LOG_INFO(LOG_EDITOR, "after removal");
        CHECK(buffer.read(query).size() == 33);
    }

    TEST_CASE("console_buffer - match appends the numbers of the matching entries after sinceSeq, oldest first") {
        console_buffer buffer(16, 1024);
        buffer.push(core::log_level::INFO, "editor", "one");
        buffer.push(core::log_level::WARN, "scene", "two");
        buffer.push(core::log_level::ERR, "editor", "three");
        buffer.push(core::log_level::DEBUG, "editor", "four");
        std::vector<u64> seqs = {};
        console_query query = {};
        // Everything, then by level, then by category: appended, never cleared.
        CHECK(buffer.match(query, seqs) == 4);
        CHECK(seqs == std::vector<u64>{1, 2, 3, 4});
        seqs.clear();
        query.minLevel = core::log_level::WARN;
        CHECK(buffer.match(query, seqs) == 4);
        CHECK(seqs == std::vector<u64>{2, 3});
        query.category = "editor";
        CHECK(buffer.match(query, seqs) == 4);
        CHECK(seqs == std::vector<u64>{2, 3, 3});
        // Only the entries after sinceSeq are walked; the newest number looked at comes back.
        seqs.clear();
        query = {};
        query.sinceSeq = 2;
        CHECK(buffer.match(query, seqs) == 4);
        CHECK(seqs == std::vector<u64>{3, 4});
        // Nothing newer: sinceSeq back, nothing appended.
        seqs.clear();
        query.sinceSeq = 4;
        CHECK(buffer.match(query, seqs) == 4);
        CHECK(seqs.empty());
        query.sinceSeq = 10;
        CHECK(buffer.match(query, seqs) == 10);
        CHECK(seqs.empty());
        // limit and newest are read()'s, not match()'s.
        query = {};
        query.limit = 1;
        query.newest = true;
        CHECK(buffer.match(query, seqs) == 4);
        CHECK(seqs.size() == 4);
    }

    TEST_CASE("console_buffer - read_one copies an entry by number into a reused record, none once it is gone") {
        console_buffer buffer(4, 1024);
        buffer.set_frame(3);
        buffer.push(core::log_level::WARN, "scene", "a warning");
        console_record record = {};
        REQUIRE(buffer.read_one(1, record));
        CHECK(record.seq == 1);
        CHECK(record.frame == 3);
        CHECK(record.level == core::log_level::WARN);
        CHECK(record.category == "scene");
        CHECK(record.text == "a warning");
        // Numbers not handed out yet, and 0, are refused, the record left as it is.
        CHECK_FALSE(buffer.read_one(2, record));
        CHECK_FALSE(buffer.read_one(0, record));
        CHECK(record.text == "a warning");
        // The ring overwrites the oldest: its number is refused, the newest read.
        for (int index = 0; index < 4; ++index) {
            buffer.push(core::log_level::INFO, "editor", std::format("line {}", index));
        }
        CHECK(buffer.first_seq() == 2);
        CHECK_FALSE(buffer.read_one(1, record));
        REQUIRE(buffer.read_one(5, record));
        CHECK(record.text == "line 3");
        CHECK(record.category == "editor");
        // A clear lets every entry go; numbers keep counting.
        buffer.clear();
        CHECK(buffer.first_seq() == buffer.last_seq() + 1);
        CHECK_FALSE(buffer.read_one(5, record));
    }

    TEST_CASE("console_buffer - a reused record reads its lines again without allocating") {
        console_buffer buffer(8, 1024);
        buffer.push(core::log_level::INFO, "editor", "a longer line of the console");
        buffer.push(core::log_level::INFO, "ai", "short");
        console_record record = {};
        std::vector<u64> seqs = {};
        seqs.reserve(8);
        REQUIRE(buffer.read_one(1, record));
        REQUIRE(buffer.read_one(2, record));
        // What the console panel does every steady frame: the visible lines read again, nothing new matched.
        console_query query = {};
        query.sinceSeq = buffer.last_seq();
        CONJURE_CHECK_NO_ALLOCATIONS([&] {
            (void) buffer.match(query, seqs);
            (void) buffer.read_one(1, record);
            (void) buffer.read_one(2, record);
            (void) buffer.first_seq();
        }());
        CHECK(record.text == "short");
    }

    TEST_CASE("console_buffer - first_seq is the oldest number held, last_seq + 1 while empty") {
        console_buffer buffer(2, 1024);
        CHECK(buffer.first_seq() == 1);
        CHECK(buffer.last_seq() == 0);
        buffer.push(core::log_level::INFO, "a", "1");
        buffer.push(core::log_level::INFO, "a", "2");
        buffer.push(core::log_level::INFO, "a", "3");
        CHECK(buffer.first_seq() == 2);
        CHECK(buffer.last_seq() == 3);
    }

    TEST_CASE("console_buffer - a line keeps the time it was logged at through read, read_one and an overwrite") {
        using std::chrono::milliseconds;
        using std::chrono::system_clock;
        const system_clock::time_point first(milliseconds(1'700'000'000'118));
        const system_clock::time_point second(milliseconds(1'700'000'002'402));
        console_buffer buffer(2, 1024);
        buffer.push(core::log_level::INFO, "editor", "first", first);
        buffer.push(core::log_level::WARN, "audio", "second", second);
        const std::vector<console_record> records = buffer.read({});
        REQUIRE(records.size() == 2);
        CHECK(records[0].time == first);
        CHECK(records[1].time == second);
        console_record record = {};
        REQUIRE(buffer.read_one(2, record));
        CHECK(record.time == second);
        // A slot the ring reuses takes the new line's time, never keeps the old one.
        const system_clock::time_point third(milliseconds(1'700'000'004'000));
        buffer.push(core::log_level::INFO, "editor", "third", third);
        REQUIRE(buffer.read_one(3, record));
        CHECK(record.time == third);
        CHECK(buffer.read({})[0].time == second);
    }

    TEST_CASE("console_buffer - the installed sink stamps a line with its log message's own time") {
        testing::log_capture quiet = {};
        console_buffer buffer{};
        buffer.install_sink();
        // A second sink sees the same message object, so it reads the timestamp the logger gave it.
        std::vector<std::chrono::system_clock::time_point> stamps = {};
        const std::shared_ptr<core::callback_log_sink> witness = std::make_shared<core::callback_log_sink>(
          [&stamps](const core::log_message &message) {
              if (message.text == "a stamped line") {
                  stamps.push_back(message.timestamp);
              }
          }
        );
        core::log::add_sink(witness);
        CONJURE_LOG_INFO(LOG_EDITOR, "a stamped line");
        core::log::remove_sink(witness);
        buffer.remove_sink();
        REQUIRE(stamps.size() == 1);
        console_query query = {};
        query.category = "editor";
        const std::vector<console_record> records = buffer.read(query);
        REQUIRE(records.size() == 1);
        CHECK(records[0].text == "a stamped line");
        CHECK(records[0].time == stamps[0]);
    }

    TEST_CASE("console_buffer - console_time_ms is the whole milliseconds since the epoch, floored") {
        using std::chrono::microseconds;
        using std::chrono::system_clock;
        console_record record = {};
        CHECK(console_time_ms(record) == 0);
        record.time = system_clock::time_point(std::chrono::milliseconds(1'700'000'000'118));
        CHECK(console_time_ms(record) == 1'700'000'000'118);
        record.time = system_clock::time_point(std::chrono::duration_cast<system_clock::duration>(microseconds(1500)));
        CHECK(console_time_ms(record) == 1);
        record.time = system_clock::time_point(std::chrono::duration_cast<system_clock::duration>(microseconds(-1)));
        CHECK(console_time_ms(record) == -1);
    }
}
