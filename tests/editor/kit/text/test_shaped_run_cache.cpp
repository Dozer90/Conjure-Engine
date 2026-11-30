#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"

#include "editor/kit/text/shaped_run_cache.h"

#include <string>

// shaped_run_cache.h (private): the least-recently-used cache of shaped mono runs (docs/design/04b_editor_widget_kit.md
// 3.16.2): keys by role and text hash, hits that allocate nothing, eviction order and hash collisions.

using namespace conjure;
using namespace conjure::editor::kit::text;

namespace {
    shaped_run &store(shaped_run_cache &cache, u32 role, std::string_view text, std::string_view cells) {
        shaped_run &run = cache.insert(shaped_run_cache::key_of(role, text), text);
        run.cells = std::string(cells);
        run.changed = !cells.empty();
        return run;
    }

    [[nodiscard]] const shaped_run *lookup(shaped_run_cache &cache, u32 role, std::string_view text) {
        return cache.find(shaped_run_cache::key_of(role, text), text);
    }
}

TEST_SUITE("editor/kit/text/shaped_run_cache") {
    TEST_CASE("shaped_run_cache - a new cache is empty and counts nothing") {
        const shaped_run_cache cache(8);
        CHECK(cache.size() == 0);
        CHECK(cache.capacity() == 8);
        CHECK(cache.hits() == 0);
        CHECK(cache.misses() == 0);
        CHECK(cache.evictions() == 0);
        const shaped_run_cache least(0);
        CHECK(least.capacity() == 1);
        const shaped_run_cache standard{};
        CHECK(standard.capacity() == DEFAULT_SHAPED_RUNS);
    }

    TEST_CASE("shaped_run_cache - the key depends on the role and the text") {
        CHECK(shaped_run_cache::key_of(0, "->") == shaped_run_cache::key_of(0, "->"));
        CHECK(shaped_run_cache::key_of(0, "->") != shaped_run_cache::key_of(1, "->"));
        CHECK(shaped_run_cache::key_of(0, "->") != shaped_run_cache::key_of(0, "=>"));
        CHECK(shaped_run_cache::key_of(7, "") != shaped_run_cache::key_of(8, ""));
    }

    TEST_CASE("shaped_run_cache - a miss, an insert, then hits") {
        shaped_run_cache cache(4);
        CHECK(lookup(cache, 0, "a -> b") == nullptr);
        CHECK(cache.misses() == 1);
        shaped_run &run = cache.insert(shaped_run_cache::key_of(0, "a -> b"), "a -> b");
        CHECK(run.source == "a -> b");
        CHECK(run.cells.empty());
        CHECK_FALSE(run.changed);
        run.cells = "shaped";
        run.changed = true;
        const shaped_run *found = lookup(cache, 0, "a -> b");
        REQUIRE(found != nullptr);
        CHECK(found->cells == "shaped");
        CHECK(found->changed);
        CHECK(cache.hits() == 1);
        CHECK(cache.size() == 1);
        // The same text in another role is another run.
        CHECK(lookup(cache, 1, "a -> b") == nullptr);
    }

    TEST_CASE("shaped_run_cache - a hit allocates nothing") {
        shaped_run_cache cache(4);
        (void) store(cache, 0, "if (a != b) { c => d; }", "cells");
        const shaped_run *found = nullptr;
        const u64 key = shaped_run_cache::key_of(0, "if (a != b) { c => d; }");
        CONJURE_CHECK_NO_ALLOCATIONS(found = cache.find(key, "if (a != b) { c => d; }"));
        CHECK(found != nullptr);
    }

    TEST_CASE("shaped_run_cache - the least recently used run makes room") {
        shaped_run_cache cache(3);
        (void) store(cache, 0, "one", "1");
        (void) store(cache, 0, "two", "2");
        (void) store(cache, 0, "three", "3");
        // Using "one" makes "two" the oldest.
        REQUIRE(lookup(cache, 0, "one") != nullptr);
        (void) store(cache, 0, "four", "4");
        CHECK(cache.size() == 3);
        CHECK(cache.evictions() == 1);
        CHECK(lookup(cache, 0, "two") == nullptr);
        CHECK(lookup(cache, 0, "one") != nullptr);
        CHECK(lookup(cache, 0, "three") != nullptr);
        const shaped_run *four = lookup(cache, 0, "four");
        REQUIRE(four != nullptr);
        CHECK(four->cells == "4");

        // A capacity of one keeps the last run only.
        shaped_run_cache single(1);
        (void) store(single, 0, "a", "x");
        (void) store(single, 0, "b", "y");
        CHECK(lookup(single, 0, "a") == nullptr);
        CHECK(lookup(single, 0, "b") != nullptr);
        CHECK(single.evictions() == 1);
    }

    TEST_CASE("shaped_run_cache - texts under one key stay apart (a hash collision is a miss)") {
        shaped_run_cache cache(4);
        const u64 key = 42;
        shaped_run &first = cache.insert(key, "first");
        first.cells = "1";
        shaped_run &second = cache.insert(key, "second");
        second.cells = "2";
        const shaped_run *foundFirst = cache.find(key, "first");
        const shaped_run *foundSecond = cache.find(key, "second");
        REQUIRE(foundFirst != nullptr);
        REQUIRE(foundSecond != nullptr);
        CHECK(foundFirst->cells == "1");
        CHECK(foundSecond->cells == "2");
        CHECK(cache.find(key, "third") == nullptr);
        CHECK(cache.find(43, "first") == nullptr);

        // Evicting one of them keeps the other reachable.
        shaped_run_cache pair(2);
        (void) pair.insert(key, "first");
        (void) pair.insert(key, "second");
        (void) pair.insert(7, "other");
        CHECK(pair.find(key, "first") == nullptr);
        CHECK(pair.find(key, "second") != nullptr);
    }

    TEST_CASE("shaped_run_cache - clear forgets every run and keeps the counters") {
        shaped_run_cache cache(4);
        (void) store(cache, 0, "one", "1");
        REQUIRE(lookup(cache, 0, "one") != nullptr);
        cache.clear();
        CHECK(cache.size() == 0);
        CHECK(cache.hits() == 1);
        CHECK(lookup(cache, 0, "one") == nullptr);
        (void) store(cache, 0, "two", "2");
        CHECK(lookup(cache, 0, "two") != nullptr);
    }

    TEST_CASE("shaped_run_cache - an evicted entry is reused for the new run") {
        shaped_run_cache cache(1);
        shaped_run &first = store(cache, 0, "a long run of mono text", "cells of the first run");
        const shaped_run *address = &first;
        shaped_run &second = cache.insert(shaped_run_cache::key_of(0, "b"), "b");
        CHECK(&second == address);
        CHECK(second.source == "b");
        CHECK(second.cells.empty());
        CHECK_FALSE(second.changed);
    }
}
