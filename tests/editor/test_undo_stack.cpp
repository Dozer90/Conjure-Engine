#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/doctest.h"
#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/editor_command.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/undo_stack.h"
#include "editor/core/undo_payload_store.h"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// undo_stack.h: recording, cursor movement, transactions, coalescing, the budget and entries that cannot be redone.

using namespace conjure;
using namespace conjure::editor;

namespace {
    command_request replay_of(std::string_view name, i64 value = 0) {
        command_request request = {};
        request.name = std::string(name);
        request.args = core::json::object({{"value", value}});
        return request;
    }

    command_inverse inverse_of(std::string_view name, i64 value = 0) {
        command_inverse inverse = {};
        inverse.name = std::string(name);
        inverse.args = core::json::object({{"value", value}});
        return inverse;
    }

    void record_simple(undo_stack &stack, std::string_view label, u32 clientId = 1, u64 coalesceKey = 0) {
        stack.record(replay_of("test.set"), inverse_of("test.set"), label, clientId, coalesceKey);
    }

    /// <summary>
    /// A payload of 'use' that holds a file of 'bytes' bytes.
    /// </summary>
    std::shared_ptr<undo_payload> stored_payload(undo_payload_store &store, usize bytes, undo_payload_use use) {
        std::shared_ptr<undo_payload> payload = store.reserve(use, "assets://stone.bin");
        const std::vector<std::byte> contents(bytes);
        CONJURE_REQUIRE_OK(store.store(*payload, contents));
        return payload;
    }

    /// <summary>
    /// An entry of one command whose two directions hold 'payload', as those of a deleted file do.
    /// </summary>
    undo_entry entry_with(std::string_view label, std::shared_ptr<undo_payload> payload) {
        undo_entry entry = {};
        entry.label = std::string(label);
        entry.undo.push_back(inverse_of("test.set"));
        entry.undo.back().payloads.push_back(payload);
        entry.redo.push_back(replay_of("test.set"));
        entry.redo.back().payloads.push_back(std::move(payload));
        return entry;
    }

    /// <summary>
    /// An entry of one command that is exactly 'bytes' large, in memory alone.
    /// </summary>
    undo_entry entry_of(std::string_view label, usize bytes) {
        const auto padded = [label](usize padding) {
            undo_entry entry = {};
            entry.label = std::string(label);
            entry.clientId = 1;
            entry.undo.push_back(inverse_of("test.set"));
            const std::string text(padding, 'x');
            entry.undo.back().args.set("text", std::string_view(text));
            entry.redo.push_back(replay_of("test.set"));
            return entry;
        };
        const usize empty = undo_stack::size_of(padded(0)).memory;
        REQUIRE(bytes >= empty);
        undo_entry entry = padded(bytes - empty);
        REQUIRE(undo_stack::size_of(entry).memory == bytes);
        return entry;
    }

    /// <summary>
    /// An entry of one command per element of 'bytes', each that large.
    /// </summary>
    undo_entry group_of(std::string_view label, std::initializer_list<usize> bytes) {
        undo_entry group = {};
        group.label = std::string(label);
        group.clientId = 1;
        for (const usize size : bytes) {
            undo_entry part = entry_of("", size);
            group.undo.push_back(std::move(part.undo.front()));
            group.redo.push_back(std::move(part.redo.front()));
        }
        return group;
    }

    std::vector<std::string> labels_of(const undo_stack &stack) {
        std::vector<std::string> labels = {};
        for (const undo_entry *entry : stack.entries()) {
            labels.push_back(entry->label);
        }
        return labels;
    }

    usize undo_file_count(const std::filesystem::path &project) {
        usize count = 0;
        const std::filesystem::path root = project / ".conjure" / "undo";
        if (!std::filesystem::exists(root)) {
            return 0;
        }
        for (const std::filesystem::directory_entry &file : std::filesystem::recursive_directory_iterator(root)) {
            if (file.path().extension() == ".tmp") {
                ++count;
            }
        }
        return count;
    }

    usize recovered_file_count(const std::filesystem::path &project) {
        const std::filesystem::path root = project / ".conjure" / "recovered";
        if (!std::filesystem::exists(root)) {
            return 0;
        }
        return static_cast<usize>(std::distance(
          std::filesystem::directory_iterator(root),
          std::filesystem::directory_iterator()
        ));
    }
}

TEST_SUITE("editor/undo_stack") {
    TEST_CASE("light_handles - only one exactly restored scalar pair in the same session can be dropped") {
        const testing::temp_directory project("light_history");
        undo_payload_store store(project.path());
        undo_stack stack = {};
        constexpr u32 CLIENT = 3;
        constexpr u64 SESSION = 17;
        CONJURE_REQUIRE_OK(stack.begin_transaction("Range", CLIENT));
        command_request replay = {};
        command_inverse inverse = {};
        replay.name = "component.set";
        inverse.name = replay.name;
        const auto args = [] {
            return core::json::object({{"entity", "Lamp"}, {"path", "light.lightData.range"}, {"value", 2.0f}});
        };
        replay.args = args();
        inverse.args = args();
        u64 key = SESSION;
        bool discard = false;
        SUBCASE("exact") {
            discard = true;
        }
        SUBCASE("changed entity") {
            replay.args.set("entity", "Other");
        }
        SUBCASE("changed field") {
            replay.args.set("path", "light.lightData.innerRange");
        }
        SUBCASE("changed number") {
            replay.args.set("value", 2.01f);
        }
        SUBCASE("matching strings") {
            replay.args.set("value", "2");
            inverse.args.set("value", "2");
        }
        SUBCASE("extra arguments") {
            replay.args.set("entityRefs", true);
            inverse.args.set("entityRefs", true);
        }
        SUBCASE("other command") {
            replay.name = "entity.set_transform";
            inverse.name = replay.name;
        }
        SUBCASE("payload") {
            inverse.payloads.push_back(store.reserve(undo_payload_use::UNDO, "assets://lamp.bin"));
        }
        SUBCASE("unkeyed") {
            key = 0;
        }
        SUBCASE("another step") {
            command_request other = {};
            other.name = "component.set";
            other.args = args();
            command_inverse back = {};
            back.name = other.name;
            back.args = args();
            stack.record(std::move(other), std::move(back), "Other", CLIENT, 9);
        }
        stack.record(std::move(replay), std::move(inverse), "Range", CLIENT, key);
        CHECK_FALSE(stack.discard_restored_step(CLIENT + 1, key));
        CHECK_FALSE(stack.discard_restored_step(CLIENT, SESSION + 1));
        CHECK(stack.discard_restored_step(CLIENT, key) == discard);
        REQUIRE(stack.has_transaction(CLIENT));
        CONJURE_REQUIRE_OK(stack.end_transaction(CLIENT));
        CHECK(stack.size() == (discard ? 0 : 1));
    }

    TEST_CASE("light_handles - a volume's side is dropped only when its exact size and offset are both back") {
        constexpr u32 CLIENT = 3;
        constexpr u64 SESSION = 17;
        constexpr std::string_view SIZE = "conjure.renderer.post_process_volume.size";
        constexpr std::string_view OFFSET = "conjure.renderer.post_process_volume.offset";
        const auto item = [](std::string_view path, f32 first) {
            return core::json::object({
              {"entity", "Cave"}, {"path", path}, {"value", core::json::array({first, 2.0f, 3.0f})},
            });
        };
        // component.set_many answers with its writes in reverse order.
        core::json::document size = item(SIZE, 6.0f);
        core::json::document offset = item(OFFSET, 0.5f);
        core::json::document oldSize = item(SIZE, 6.0f);
        core::json::document oldOffset = item(OFFSET, 0.5f);
        std::string name = "component.set_many";
        bool swapped = false;
        bool third = false;
        bool extra = false;
        bool discard = false;
        SUBCASE("exact") {
            discard = true;
        }
        SUBCASE("the size moved by a little") {
            size = item(SIZE, 6.001f);
        }
        SUBCASE("the offset moved by a little") {
            offset = item(OFFSET, 0.501f);
        }
        SUBCASE("the offset of another entity") {
            offset.set("entity", "Other");
            oldOffset.set("entity", "Other");
        }
        SUBCASE("no entity") {
            for (auto *part : {&size, &offset, &oldSize, &oldOffset}) {
                part->set("entity", "");
            }
        }
        SUBCASE("another vector of the same component") {
            size.set("path", OFFSET);
            oldSize.set("path", OFFSET);
        }
        SUBCASE("another component") {
            offset.set("path", "conjure.scene.local_transform.position");
            oldOffset.set("path", "conjure.scene.local_transform.position");
        }
        SUBCASE("the writes in the other order") {
            swapped = true;
        }
        SUBCASE("a third write") {
            third = true;
        }
        SUBCASE("an argument beside the writes") {
            extra = true;
        }
        SUBCASE("an argument in a write") {
            size.set("entityRefs", true);
            oldSize.set("entityRefs", true);
        }
        SUBCASE("two numbers instead of three") {
            size.set("value", core::json::array({6.0f, 2.0f}));
            oldSize.set("value", core::json::array({6.0f, 2.0f}));
        }
        SUBCASE("text instead of a number") {
            size.set("value", core::json::array({"6", 2.0f, 3.0f}));
            oldSize.set("value", core::json::array({"6", 2.0f, 3.0f}));
        }
        SUBCASE("another command") {
            name = "component.set";
        }
        const auto arguments = [&](const core::json::document &first, const core::json::document &second) {
            core::json::document sets = core::json::document::array();
            sets.push_back(swapped ? second : first);
            sets.push_back(swapped ? first : second);
            if (third) {
                sets.push_back(item("conjure.renderer.post_process_volume.fadeDistance", 1.0f));
            }
            core::json::document result = core::json::object({{"sets", sets}});
            if (extra) {
                result.set("entityRefs", true);
            }
            return result;
        };
        undo_stack stack = {};
        CONJURE_REQUIRE_OK(stack.begin_transaction("Size X", CLIENT));
        command_request replay = {};
        replay.name = name;
        replay.args = arguments(size, offset);
        command_inverse inverse = {};
        inverse.name = name;
        inverse.args = arguments(oldOffset, oldSize);
        stack.record(std::move(replay), std::move(inverse), "Size X", CLIENT, SESSION);
        CHECK_FALSE(stack.discard_restored_step(CLIENT + 1, SESSION));
        CHECK_FALSE(stack.discard_restored_step(CLIENT, SESSION + 1));
        CHECK(stack.discard_restored_step(CLIENT, SESSION) == discard);
        CONJURE_REQUIRE_OK(stack.end_transaction(CLIENT));
        CHECK(stack.size() == (discard ? 0 : 1));
    }

    TEST_CASE("undo_stack - records entries and pops them for undo in reverse, then redo forwards") {
        undo_stack stack = {};
        CHECK_FALSE(stack.can_undo());
        CHECK_FALSE(stack.can_redo());
        record_simple(stack, "first");
        record_simple(stack, "second");
        CHECK(stack.size() == 2);
        CHECK(stack.cursor() == 2);
        CHECK(stack.can_undo());
        std::optional<undo_entry> popped = stack.pop_for_undo();
        REQUIRE(popped.has_value());
        CHECK(popped->label == "second");
        CHECK(stack.cursor() == 1);
        CHECK(stack.can_redo());
        popped = stack.pop_for_undo();
        REQUIRE(popped.has_value());
        CHECK(popped->label == "first");
        CHECK_FALSE(stack.can_undo());
        CHECK_FALSE(stack.pop_for_undo().has_value());
        popped = stack.pop_for_redo();
        REQUIRE(popped.has_value());
        CHECK(popped->label == "first");
        CHECK(stack.cursor() == 1);
    }

    TEST_CASE("undo_stack - both replay directions hold the same large entry through retry and eviction") {
        undo_stack stack = {};
        CHECK(stack.begin_replay(true) == nullptr);
        REQUIRE(stack.push(entry_of("Large", 512 * KIB)) == undo_push::RECORDED);
        const auto *original = stack.entries().front();
        const auto undo = stack.begin_replay(true);
        REQUIRE(undo.get() == original);
        CHECK(stack.cursor() == 0);
        stack.put_back_step(true);
        CHECK(stack.begin_replay(true).get() == original);
        const auto redo = stack.begin_replay(false);
        REQUIRE(redo.get() == original);
        CHECK(stack.cursor() == 1);
        CHECK(stack.begin_replay(false) == nullptr);
        stack.clear();
        CHECK(stack.byte_size() == 0);
        CHECK(undo->undo.front().args.root()["text"].as_string().size() > 500 * KIB);
        CHECK(redo->label == "Large");
    }

    TEST_CASE("undo_stack - a new record after an undo discards the redo tail") {
        undo_stack stack = {};
        record_simple(stack, "a");
        record_simple(stack, "b");
        (void) stack.pop_for_undo();
        CHECK(stack.can_redo());
        record_simple(stack, "c");
        CHECK_FALSE(stack.can_redo());
        CHECK(stack.size() == 2);
        const std::vector<const undo_entry *> entries = stack.entries();
        REQUIRE(entries.size() == 2);
        CHECK(entries[0]->label == "a");
        CHECK(entries[1]->label == "c");
    }

    TEST_CASE("undo_stack - a transaction groups records into one entry with inverses in reverse order") {
        undo_stack stack = {};
        CONJURE_REQUIRE_OK(stack.begin_transaction("Move", 1));
        CHECK(stack.has_transaction(1));
        stack.record(replay_of("test.set", 1), inverse_of("test.set", 10), "set 1", 1, 0);
        stack.record(replay_of("test.set", 2), inverse_of("test.set", 20), "set 2", 1, 0);
        CHECK(stack.size() == 0);
        CONJURE_REQUIRE_OK(stack.end_transaction(1));
        CHECK_FALSE(stack.has_transaction(1));
        REQUIRE(stack.size() == 1);
        const undo_entry *entry = stack.entries().front();
        CHECK(entry->label == "Move");
        REQUIRE(entry->undo.size() == 2);
        REQUIRE(entry->redo.size() == 2);
        // Inverses are stored in recording order; history.undo applies them from the back.
        CHECK(entry->undo[0].args.root()["value"].as_i64() == 10);
        CHECK(entry->undo[1].args.root()["value"].as_i64() == 20);
        CHECK(entry->redo[0].args.root()["value"].as_i64() == 1);
        CHECK(entry->redo[1].args.root()["value"].as_i64() == 2);
        CHECK(entry->single_command_name().empty());
    }

    TEST_CASE("undo_stack - transactions are isolated per client and misuse is INVALID_REQUEST") {
        undo_stack stack = {};
        CONJURE_REQUIRE_OK(stack.begin_transaction("one", 1));
        CONJURE_REQUIRE_OK(stack.begin_transaction("two", 2));
        CONJURE_CHECK_ERROR(stack.begin_transaction("again", 1), protocol_error_code::INVALID_REQUEST);
        record_simple(stack, "client 1 edit", 1);
        record_simple(stack, "client 3 edit", 3);
        CHECK(stack.size() == 1);
        CONJURE_REQUIRE_OK(stack.end_transaction(2));
        CHECK(stack.size() == 1);
        CONJURE_REQUIRE_OK(stack.end_transaction(1));
        CHECK(stack.size() == 2);
        CONJURE_CHECK_ERROR(stack.end_transaction(1), protocol_error_code::INVALID_REQUEST);
        CONJURE_CHECK_ERROR(stack.end_transaction(9), protocol_error_code::INVALID_REQUEST);
    }

    TEST_CASE("undo_stack - has_open_transaction reports any client's staged transaction") {
        undo_stack stack = {};
        CHECK_FALSE(stack.has_open_transaction());
        CONJURE_REQUIRE_OK(stack.begin_transaction("one", 1));
        CONJURE_REQUIRE_OK(stack.begin_transaction("two", 2));
        CHECK(stack.has_open_transaction());
        CONJURE_REQUIRE_OK(stack.end_transaction(1));
        CHECK(stack.has_open_transaction());
        CONJURE_REQUIRE_OK(stack.end_transaction(2));
        CHECK_FALSE(stack.has_open_transaction());
        CONJURE_REQUIRE_OK(stack.begin_transaction("three", 3));
        stack.clear();
        CHECK_FALSE(stack.has_open_transaction());
    }

    TEST_CASE("undo_stack - an empty transaction leaves no entry") {
        undo_stack stack = {};
        CONJURE_REQUIRE_OK(stack.begin_transaction("nothing", 1));
        CONJURE_REQUIRE_OK(stack.end_transaction(1));
        CHECK(stack.size() == 0);
    }

    TEST_CASE("undo_stack - the same coalesce key keeps the first inverse and the last replay") {
        undo_stack stack = {};
        stack.record(replay_of("test.set", 1), inverse_of("test.set", 0), "drag", 1, 77);
        stack.record(replay_of("test.set", 2), inverse_of("test.set", 1), "drag", 1, 77);
        stack.record(replay_of("test.set", 3), inverse_of("test.set", 2), "drag", 1, 77);
        REQUIRE(stack.size() == 1);
        const undo_entry *entry = stack.entries().front();
        REQUIRE(entry->undo.size() == 1);
        REQUIRE(entry->redo.size() == 1);
        CHECK(entry->undo[0].args.root()["value"].as_i64() == 0);
        CHECK(entry->redo[0].args.root()["value"].as_i64() == 3);
        CHECK(entry->single_command_name() == "test.set");
    }

    TEST_CASE("regression - records inside an open transaction coalesce by key like top-level ones") {
        undo_stack stack = {};
        CONJURE_REQUIRE_OK(stack.begin_transaction("drag", 1));
        // A gizmo drag: the same command with the same key every frame, bracketed by the transaction.
        for (i64 frame = 1; frame <= 300; ++frame) {
            stack.record(
              replay_of("component.set_many", frame),
              inverse_of("component.set_many", frame - 1),
              "",
              1,
              42
            );
        }
        // A different key or command inside the same transaction is a separate step.
        stack.record(replay_of("entity.rename", 1), inverse_of("entity.rename", 0), "", 1, 43);
        stack.record(replay_of("component.set_many", 7), inverse_of("component.set_many", 6), "", 1, 0);
        CONJURE_REQUIRE_OK(stack.end_transaction(1));
        REQUIRE(stack.size() == 1);
        const undo_entry *entry = stack.entries().front();
        CHECK(entry->label == "drag");
        REQUIRE(entry->undo.size() == 3);
        REQUIRE(entry->redo.size() == 3);
        CHECK(entry->undo[0].args.root()["value"].as_i64() == 0);
        CHECK(entry->redo[0].args.root()["value"].as_i64() == 300);
        CHECK(entry->redo[0].coalesceKey == 42);
        CHECK(entry->redo[1].name == "entity.rename");
        CHECK(entry->redo[2].coalesceKey == 0);
    }

    TEST_CASE("undo_stack - coalescing never crosses command names, clients or a zero key") {
        undo_stack stack = {};
        stack.record(replay_of("test.set"), inverse_of("test.set"), "a", 1, 5);
        stack.record(replay_of("test.other"), inverse_of("test.other"), "b", 1, 5);
        stack.record(replay_of("test.other"), inverse_of("test.other"), "c", 2, 5);
        stack.record(replay_of("test.other"), inverse_of("test.other"), "d", 2, 0);
        stack.record(replay_of("test.other"), inverse_of("test.other"), "e", 2, 0);
        CHECK(stack.size() == 5);
    }

    TEST_CASE("regression - F497 a coalesced record does not serialise its entry") {
        constexpr i64 FRAMES = 20;
        constexpr usize LARGE = 64 * KIB;
        const std::string text(LARGE, 'x');
        std::vector<command_request> replays = {};
        std::vector<command_inverse> inverses = {};
        for (i64 frame = 0; frame <= FRAMES; ++frame) {
            replays.push_back(replay_of("test.set", frame));
            replays.back().args.set("text", std::string_view(text));
            inverses.push_back(inverse_of("test.set", frame));
        }
        undo_stack stack = {};
        stack.record(std::move(replays.front()), std::move(inverses.front()), "drag", 1, 7);
        const testing::allocation_scope scope = {};
        for (usize frame = 1; frame < replays.size(); ++frame) {
            stack.record(std::move(replays[frame]), std::move(inverses[frame]), "drag", 1, 7);
        }
        CHECK(scope.allocated_bytes() < LARGE);
        CHECK(stack.size() == 1);
    }

    TEST_CASE("undo_stack - the size of a coalesced entry equals its measure") {
        undo_stack stack = {};
        record_simple(stack, "before");
        for (const usize length : {usize{10}, usize{4000}, usize{3}}) {
            command_request replay = replay_of("test.set");
            const std::string text(length, 'x');
            replay.args.set("list", core::json::array({std::string_view(text), 1.5, true, nullptr}));
            stack.record(std::move(replay), inverse_of("test.set"), "drag", 1, 7);
            REQUIRE(stack.size() == 2);
            const undo_entry &top = *stack.entries().back();
            CHECK(top.byteSize == undo_stack::measure(top));
            CHECK(top.byteSize > length);
            CHECK(stack.byte_size() == stack.entries().front()->byteSize + top.byteSize);
        }
    }

    TEST_CASE("undo_stack - the byte budget evicts the oldest entries") {
        undo_stack stack = {};
        record_simple(stack, "a");
        stack.set_byte_budget(stack.byte_size());
        record_simple(stack, "b");
        CHECK(stack.size() == 1);
        CHECK(stack.entries().front()->label == "b");
        CHECK(stack.cursor() == 1);
        CHECK(stack.byte_size() == stack.entries().front()->byteSize);
        CHECK(undo_stack::measure(*stack.entries().front()) == stack.entries().front()->byteSize);
    }

    TEST_CASE("undo_stack - an entry that cannot fit alone is not kept and the history starts again") {
        undo_stack stack = {};
        CHECK(stack.push(entry_of("small", 200)) == undo_push::RECORDED);
        stack.set_byte_budget(1000);
        CHECK(stack.fits(undo_stack::size_of(entry_of("fits", 1000))));
        CHECK_FALSE(stack.fits(undo_stack::size_of(entry_of("large", 1001))));
        CHECK(stack.push(entry_of("large", 1001)) == undo_push::TOO_LARGE);
        CHECK(stack.size() == 0);
        CHECK(stack.cursor() == 0);
        CHECK(stack.byte_size() == 0);
        // The size limit can be the lower of the two.
        stack.set_size_limit(500);
        CHECK(stack.memory_budget() == 500);
        CHECK(stack.push(entry_of("large", 501)) == undo_push::TOO_LARGE);
        CHECK(stack.push(entry_of("fits", 500)) == undo_push::RECORDED);
        CHECK(stack.size() == 1);
    }

    TEST_CASE("undo_stack - a new step drops as many of the oldest as it needs") {
        undo_stack stack = {};
        for (const std::string_view label : {"a", "b", "c", "d", "e"}) {
            stack.push(entry_of(label, 200));
        }
        stack.set_size_limit(1000);
        CHECK(stack.size() == 5);
        stack.push(entry_of("f", 600));
        CHECK(labels_of(stack) == std::vector<std::string>{"d", "e", "f"});
        stack.push(entry_of("g", 1000));
        CHECK(labels_of(stack) == std::vector<std::string>{"g"});
        CHECK(stack.cursor() == 1);
        CHECK(stack.byte_size() == 1000);
    }

    TEST_CASE("undo_stack - the redo tail is freed before any undo step is dropped") {
        undo_stack stack = {};
        stack.set_size_limit(1000);
        stack.push(entry_of("a", 200));
        stack.push(entry_of("b", 800));
        (void) stack.pop_for_undo();
        stack.push(entry_of("c", 800));
        CHECK(labels_of(stack) == std::vector<std::string>{"a", "c"});
    }

    TEST_CASE("undo_stack - a lowered limit drops undo steps first, then redo steps from the far end") {
        undo_stack stack = {};
        for (const std::string_view label : {"a", "b", "c", "d"}) {
            stack.push(entry_of(label, 200));
        }
        (void) stack.pop_for_undo();
        (void) stack.pop_for_undo();
        SUBCASE("the depth") {
            stack.set_max_depth(1);
        }
        SUBCASE("the size") {
            stack.set_size_limit(200);
        }
        SUBCASE("the memory") {
            stack.set_byte_budget(200);
        }
        CHECK(labels_of(stack) == std::vector<std::string>{"c"});
        CHECK(stack.cursor() == 0);
        const std::optional<undo_entry> next = stack.pop_for_redo();
        REQUIRE(next.has_value());
        CHECK(next->label == "c");
    }

    TEST_CASE("undo_stack - set_limits applies both limits at once") {
        undo_stack stack = {};
        for (const std::string_view label : {"a", "b", "c", "d"}) {
            stack.push(entry_of(label, 200));
        }
        stack.set_limits(3, 10 * KIB);
        CHECK(labels_of(stack) == std::vector<std::string>{"b", "c", "d"});
        stack.set_limits(3, 400);
        CHECK(labels_of(stack) == std::vector<std::string>{"c", "d"});
        stack.set_limits(0, 400);
        CHECK(stack.max_depth() == 1);
        CHECK(stack.size_limit() == 400);
        CHECK(labels_of(stack) == std::vector<std::string>{"d"});
    }

    TEST_CASE("undo_stack - a long group name keeps the recorded step and earlier Undo history") {
        undo_stack stack = {};
        stack.push(entry_of("before", 200));
        stack.set_size_limit(1000);
        CONJURE_REQUIRE_OK(stack.begin_transaction(std::string(1024, 'x'), 1));
        undo_entry group = group_of("", {600, 600});
        stack.record(std::move(group.redo[0]), std::move(group.undo[0]), "First", 1, 0);
        SUBCASE("a single command") {
            const auto ended = stack.end_transaction(1);
            CONJURE_REQUIRE_OK(ended);
            CHECK(ended.value() == undo_push::RECORDED);
            CHECK(labels_of(stack) == std::vector<std::string>{"before", "First"});
            CHECK(stack.cursor() == 2);
        }
        SUBCASE("separate names when split") {
            stack.record(std::move(group.redo[1]), std::move(group.undo[1]), "Second", 1, 0);
            const auto ended = stack.end_transaction(1);
            CONJURE_REQUIRE_OK(ended);
            CHECK(ended.value() == undo_push::SPLIT);
            CHECK(labels_of(stack) == std::vector<std::string>{"Second"});
        }
    }

    TEST_CASE("undo_stack - a group stays one step as long as it fits alone") {
        undo_stack stack = {};
        stack.push(entry_of("before", 200));
        stack.set_size_limit(1000);
        CHECK(stack.push(group_of("Move", {300, 300, 300})) == undo_push::RECORDED);
        CHECK(labels_of(stack) == std::vector<std::string>{"Move"});
    }

    TEST_CASE("undo_stack - a group too large for one step becomes one step per command") {
        undo_stack stack = {};
        stack.push(entry_of("before", 200));
        stack.set_size_limit(1000);
        SUBCASE("a complete entry") {
            CHECK(stack.push(group_of("Move", {450, 450, 450})) == undo_push::SPLIT);
        }
        SUBCASE("a transaction") {
            CONJURE_REQUIRE_OK(stack.begin_transaction("Move", 1));
            undo_entry group = group_of("", {450, 450, 450});
            for (usize index = 0; index < 3; ++index) {
                CHECK(stack.record(
                  std::move(group.redo[index]), std::move(group.undo[index]), "part", 1, 0
                ) == undo_push::RECORDED);
            }
            const core::result<undo_push> ended = stack.end_transaction(1);
            CONJURE_REQUIRE_OK(ended);
            CHECK(ended.value() == undo_push::SPLIT);
        }
        // Room for two of the three, so the first goes like any oldest step.
        CHECK(labels_of(stack) == std::vector<std::string>{"Move (2 of 3)", "Move (3 of 3)"});
        CHECK(stack.cursor() == 2);
        REQUIRE(stack.size() == 2);
        CHECK(stack.entries().front()->undo.size() == 1);
        CHECK(stack.entries().front()->redo.size() == 1);
        CHECK(stack.entries().front()->clientId == 1);
    }

    TEST_CASE("undo_stack - a group's command that cannot fit starts the history new, and those after it are kept") {
        undo_stack stack = {};
        stack.push(entry_of("before", 200));
        CONJURE_REQUIRE_OK(stack.begin_transaction("Move", 1));
        undo_entry group = group_of("", {200, 900, 200});
        for (usize index = 0; index < 3; ++index) {
            stack.record(std::move(group.redo[index]), std::move(group.undo[index]), "part", 1, 0);
        }
        // Each fitted when it ran.
        stack.set_size_limit(600);
        const core::result<undo_push> ended = stack.end_transaction(1);
        CONJURE_REQUIRE_OK(ended);
        CHECK(ended.value() == undo_push::TOO_LARGE);
        CHECK(labels_of(stack) == std::vector<std::string>{"Move (3 of 3)"});
    }

    TEST_CASE("undo_stack - a coalesced record that would not fit becomes its own step") {
        undo_stack stack = {};
        const std::string text(300, 'x');
        command_inverse firstInverse = inverse_of("test.set");
        firstInverse.args.set("text", std::string_view(text));
        CHECK(stack.record(
          replay_of("test.set"), std::move(firstInverse), "drag", 1, 7
        ) == undo_push::RECORDED);
        // Room for either text, not for an entry with the first record's undo and the second one's redo.
        stack.set_size_limit(stack.byte_size() + 50);
        command_request lastReplay = replay_of("test.set");
        lastReplay.args.set("text", std::string_view(text));
        CHECK(stack.record(
          std::move(lastReplay), inverse_of("test.set"), "drag", 1, 7
        ) == undo_push::RECORDED);
        REQUIRE(stack.size() == 1);
        CHECK_FALSE(stack.entries().front()->undo.front().args.root().contains("text"));
        CHECK(stack.entries().front()->redo.front().args.root().contains("text"));
        CHECK(stack.byte_size() <= stack.size_limit());
    }

    TEST_CASE("undo_stack - start_new empties open transactions and keeps them open, clear forgets them") {
        undo_stack stack = {};
        record_simple(stack, "before");
        CONJURE_REQUIRE_OK(stack.begin_transaction("Move", 1));
        record_simple(stack, "inside");
        REQUIRE(stack.transaction_of(1) != nullptr);
        CHECK(stack.transaction_of(1)->undo.size() == 1);
        const u64 revision = stack.revision();
        stack.start_new();
        CHECK(stack.revision() != revision);
        CHECK(stack.size() == 0);
        CHECK(stack.byte_size() == 0);
        REQUIRE(stack.has_transaction(1));
        CHECK(stack.transaction_of(1)->label == "Move");
        CHECK(stack.transaction_of(1)->undo.empty());
        record_simple(stack, "after");
        const core::result<undo_push> ended = stack.end_transaction(1);
        CONJURE_REQUIRE_OK(ended);
        CHECK(ended.value() == undo_push::RECORDED);
        REQUIRE(stack.size() == 1);
        CHECK(stack.entries().front()->undo.size() == 1);

        CONJURE_REQUIRE_OK(stack.begin_transaction("Again", 1));
        stack.clear();
        CHECK_FALSE(stack.has_transaction(1));
        CHECK(stack.transaction_of(1) == nullptr);
    }

    TEST_CASE("undo_stack - a redone entry too large for a lowered limit stays until the next one is pushed") {
        const testing::temp_directory project("undo");
        undo_payload_store store(project.path());
        undo_stack stack = {};
        record_simple(stack, "before");
        std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::UNDO, "assets://stone.bin");
        stack.push(entry_with("delete", payload));
        (void) stack.pop_for_undo();
        stack.set_size_limit(4 * KIB);
        (void) stack.pop_for_redo();
        CONJURE_REQUIRE_OK(store.store(*payload, std::vector<std::byte>(5 * KIB)));
        payload.reset();
        CHECK(stack.settle_step(false) == 0);
        // The deleted file lies in the undo folder and nowhere else.
        CHECK(labels_of(stack) == std::vector<std::string>{"delete"});
        CHECK(undo_file_count(project.path()) == 1);
        record_simple(stack, "after");
        CHECK(labels_of(stack) == std::vector<std::string>{"after"});
        CHECK(undo_file_count(project.path()) == 0);
    }

    TEST_CASE("regression - F756 a limit that is not lowered leaves a redone entry above it alone") {
        const testing::temp_directory project("undo");
        undo_payload_store store(project.path());
        undo_stack stack = {};
        std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::UNDO, "assets://stone.bin");
        stack.push(entry_with("delete", payload));
        (void) stack.pop_for_undo();
        stack.set_limits(500, 4 * KIB);
        (void) stack.pop_for_redo();
        CONJURE_REQUIRE_OK(store.store(*payload, std::vector<std::byte>(9 * KIB)));
        payload.reset();
        (void) stack.settle_step(false);
        SUBCASE("the same limits") {
            stack.set_limits(500, 4 * KIB);
        }
        SUBCASE("a higher size, still too low") {
            stack.set_limits(500, 8 * KIB);
        }
        SUBCASE("more steps") {
            stack.set_limits(1000, 4 * KIB);
        }
        SUBCASE("fewer steps, which it is within") {
            stack.set_limits(100, 4 * KIB);
        }
        CHECK(labels_of(stack) == std::vector<std::string>{"delete"});
        CHECK(undo_file_count(project.path()) == 1);
        stack.set_size_limit(2 * KIB);
        CHECK(stack.size() == 0);
        CHECK(undo_file_count(project.path()) == 0);
    }

    TEST_CASE("undo_stack - the size limit counts memory and disk together and evicts the oldest entries' files") {
        const testing::temp_directory project("undo");
        undo_payload_store store(project.path());
        undo_stack stack = {};
        stack.set_size_limit(10 * KIB);
        stack.push(entry_with("a", stored_payload(store, 4 * KIB, undo_payload_use::UNDO)));
        stack.push(entry_with("b", stored_payload(store, 4 * KIB, undo_payload_use::UNDO)));
        CHECK(stack.size() == 2);
        // Both directions hold the file: it counts once.
        CHECK(stack.entries().front()->diskBytes == 4 * KIB);
        CHECK(undo_stack::size_of(*stack.entries().front()).total() == 4 * KIB + stack.entries().front()->byteSize);
        CHECK(stack.disk_size() == 8 * KIB);
        CHECK(stack.total_size() == 8 * KIB + stack.byte_size());
        CHECK(undo_file_count(project.path()) == 2);
        stack.push(entry_with("c", stored_payload(store, 4 * KIB, undo_payload_use::UNDO)));
        CHECK(stack.size() == 2);
        CHECK(stack.entries().front()->label == "b");
        CHECK(stack.disk_size() == 8 * KIB);
        CHECK(undo_file_count(project.path()) == 2);
        stack.set_size_limit(6 * KIB);
        CHECK(stack.size() == 1);
        CHECK(undo_file_count(project.path()) == 1);
    }

    TEST_CASE("undo_stack - clear, a dropped redo tail, a discarded entry and a new one remove the files they end") {
        const testing::temp_directory project("undo");
        undo_payload_store store(project.path());
        undo_stack stack = {};
        const auto push = [&] {
            stack.push(entry_with("a", stored_payload(store, 100, undo_payload_use::UNDO)));
        };
        push();
        push();
        push();
        REQUIRE(undo_file_count(project.path()) == 3);
        (void) stack.pop_for_undo();
        CHECK(stack.drop_redo_tail() == 1);
        CHECK(undo_file_count(project.path()) == 2);
        (void) stack.pop_for_undo();
        CHECK(stack.discard_at_cursor(true));
        CHECK(undo_file_count(project.path()) == 1);
        CHECK(stack.disk_size() == 100);
        (void) stack.pop_for_undo();
        record_simple(stack, "new");
        CHECK(undo_file_count(project.path()) == 0);
        CHECK(stack.disk_size() == 0);
        push();
        stack.clear();
        CHECK(undo_file_count(project.path()) == 0);
        CHECK(stack.total_size() == 0);
    }

    TEST_CASE("undo_stack - an act that ends an entry deletes its files, any other way out rescues them") {
        const testing::temp_directory project("undo");
        undo_payload_store store(project.path());
        undo_stack stack = {};
        const auto push = [&](std::string_view label) {
            stack.push(entry_with(label, stored_payload(store, 100, undo_payload_use::UNDO)));
        };
        push("a");
        usize rescued = 0;
        SUBCASE("a new edit drops the redo tail") {
            (void) stack.pop_for_undo();
            record_simple(stack, "new");
        }
        SUBCASE("the depth cap") {
            stack.set_max_depth(1);
            record_simple(stack, "new");
        }
        SUBCASE("the size limit") {
            stack.set_size_limit(50);
        }
        SUBCASE("a redo step the limit has no room for") {
            (void) stack.pop_for_undo();
            stack.set_size_limit(50);
        }
        SUBCASE("clear") {
            stack.clear();
        }
        SUBCASE("a history that starts new") {
            stack.start_new();
        }
        SUBCASE("a history that starts new with a transaction open") {
            stack.clear();
            CONJURE_REQUIRE_OK(stack.begin_transaction("Move", 1));
            command_inverse inverse = inverse_of("test.set");
            inverse.payloads.push_back(stored_payload(store, 100, undo_payload_use::UNDO));
            stack.record(replay_of("test.set"), std::move(inverse), "inside", 1, 0);
            stack.start_new();
        }
        SUBCASE("an undo that failed") {
            (void) stack.pop_for_undo();
            CHECK(stack.discard_at_cursor(true));
            rescued = 1;
        }
        SUBCASE("a redo that failed") {
            (void) stack.pop_for_undo();
            (void) stack.pop_for_redo();
            CHECK(stack.discard_at_cursor(false));
            rescued = 1;
        }
        SUBCASE("a step that failed twice") {
            (void) stack.pop_for_undo();
            CHECK(stack.keep_failed_step(true));
            (void) stack.pop_for_undo();
            CHECK_FALSE(stack.keep_failed_step(true));
            rescued = 1;
        }
        SUBCASE("a step that cannot be redone") {
            (void) stack.pop_for_undo();
            CHECK(stack.drop_redo_tail() == 1);
            rescued = 1;
        }
        CHECK(stack.disk_size() == 0);
        CHECK(undo_file_count(project.path()) == 0);
        CHECK(recovered_file_count(project.path()) == rescued);
    }

    TEST_CASE("undo_stack - a popped copy keeps its file while the stack is cleared") {
        const testing::temp_directory project("undo");
        undo_payload_store store(project.path());
        undo_stack stack = {};
        stack.push(entry_with("a", stored_payload(store, 100, undo_payload_use::UNDO)));
        std::optional<undo_entry> popped = stack.pop_for_undo();
        REQUIRE(popped.has_value());
        stack.clear();
        CHECK(undo_file_count(project.path()) == 1);
        popped.reset();
        CHECK(undo_file_count(project.path()) == 0);
        CHECK(recovered_file_count(project.path()) == 0);
    }

    TEST_CASE("undo_stack - a drag deletes the copies of the states between its ends") {
        const testing::temp_directory project("undo");
        undo_payload_store store(project.path());
        undo_stack stack = {};
        bool grouped = false;
        SUBCASE("on its own") {
        }
        SUBCASE("in an open transaction") {
            grouped = true;
        }
        if (grouped) {
            CONJURE_REQUIRE_OK(stack.begin_transaction("Drag", 1));
        }
        for (u32 state = 0; state < 3; ++state) {
            command_inverse inverse = inverse_of("test.set");
            inverse.payloads.push_back(stored_payload(store, 100, undo_payload_use::COPY));
            stack.record(replay_of("test.set"), std::move(inverse), "drag", 1, 7);
        }
        if (grouped) {
            CONJURE_REQUIRE_OK(stack.end_transaction(1));
        }
        CHECK(stack.size() == 1);
        CHECK(undo_file_count(project.path()) == 1);
        CHECK(recovered_file_count(project.path()) == 0);
    }

    TEST_CASE("undo_stack - settle_step counts the files a step moved and lets the furthest redo steps go first") {
        const testing::temp_directory project("undo");
        undo_payload_store store(project.path());
        undo_stack stack = {};
        const std::vector<std::byte> contents(4 * KIB);
        record_simple(stack, "oldest");
        std::vector<std::shared_ptr<undo_payload>> payloads = {};
        for (const std::string_view label : {"a", "b", "c"}) {
            payloads.push_back(store.reserve(undo_payload_use::REDO, "assets://stone.bin"));
            stack.push(entry_with(label, payloads.back()));
        }
        CHECK(stack.disk_size() == 0);
        // Room for two of the files.
        stack.set_size_limit(10 * KIB);
        (void) stack.pop_for_undo();
        CONJURE_REQUIRE_OK(store.store(*payloads[2], contents));
        CHECK(stack.settle_step(true) == 0);
        CHECK(stack.disk_size() == 4 * KIB);
        (void) stack.pop_for_undo();
        CONJURE_REQUIRE_OK(store.store(*payloads[1], contents));
        CHECK(stack.settle_step(true) == 0);
        CHECK(stack.disk_size() == 8 * KIB);
        (void) stack.pop_for_undo();
        CONJURE_REQUIRE_OK(store.store(*payloads[0], contents));
        CHECK(stack.settle_step(true) == 1);
        CHECK(stack.disk_size() == 8 * KIB);
        REQUIRE(stack.size() == 3);
        CHECK(stack.entries()[0]->label == "oldest");
        CHECK(stack.entries()[2]->label == "b");
        CHECK(stack.can_undo());
        CHECK(stack.can_redo());
        // A step that needs no more room than before lets nothing go.
        (void) stack.pop_for_redo();
        stack.set_size_limit(20 * KIB);
        CHECK(stack.settle_step(false) == 0);
        CHECK(stack.size() == 3);
    }

    TEST_CASE("undo_stack - settle_step lets an undone entry itself go when its files alone pass the limit") {
        const testing::temp_directory project("undo");
        undo_payload_store store(project.path());
        undo_stack stack = {};
        record_simple(stack, "before");
        std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::REDO, "assets://stone.bin");
        stack.push(entry_with("import", payload));
        stack.set_size_limit(4 * KIB);
        (void) stack.pop_for_undo();
        CONJURE_REQUIRE_OK(store.store(*payload, std::vector<std::byte>(5 * KIB)));
        payload.reset();
        CHECK(stack.settle_step(true) == 1);
        CHECK(stack.size() == 1);
        CHECK(stack.can_undo());
        CHECK_FALSE(stack.can_redo());
        CHECK(undo_file_count(project.path()) == 0);
    }

    TEST_CASE("undo_stack - the depth cap evicts the oldest entries") {
        undo_stack stack = {};
        stack.set_max_depth(3);
        for (int index = 0; index < 5; ++index) {
            record_simple(stack, "entry");
        }
        CHECK(stack.size() == 3);
        CHECK(stack.cursor() == 3);
        CHECK(stack.max_depth() == 3);
    }

    TEST_CASE("undo_stack - a frozen stack ignores records and pushes until it thaws") {
        undo_stack stack = {};
        stack.set_frozen(true);
        CHECK(stack.frozen());
        record_simple(stack, "ignored while frozen");
        CHECK(stack.size() == 0);
        undo_entry entry = {};
        entry.label = "pushed";
        entry.undo.push_back(inverse_of("test.set"));
        entry.redo.push_back(replay_of("test.set"));
        stack.push(std::move(entry));
        CHECK(stack.size() == 0);
        stack.set_frozen(false);
        record_simple(stack, "after thaw");
        CHECK(stack.size() == 1);
        stack.clear();
        CHECK(stack.size() == 0);
        CHECK(stack.cursor() == 0);
        CHECK(stack.byte_size() == 0);
    }

    TEST_CASE("undo_stack - discard_at_cursor drops the entry a failed undo or redo left behind") {
        undo_stack stack = {};
        record_simple(stack, "a");
        record_simple(stack, "b");
        (void) stack.pop_for_undo();
        CHECK(stack.discard_at_cursor(true));
        CHECK(stack.size() == 1);
        CHECK_FALSE(stack.can_redo());
        (void) stack.pop_for_undo();
        (void) stack.pop_for_redo();
        CHECK(stack.discard_at_cursor(false));
        CHECK(stack.size() == 0);
        CHECK_FALSE(stack.discard_at_cursor(false));
    }

    TEST_CASE("undo_stack - a step that had to wait is put back however often it is tried") {
        undo_stack stack = {};
        stack.put_back_step(true);
        stack.put_back_step(false);
        CHECK(stack.cursor() == 0);
        stack.record(replay_of("test.set", 1), inverse_of("test.set", 0), "set", 1, 0);
        for (int press = 0; press < 3; ++press) {
            CAPTURE(press);
            REQUIRE(stack.pop_for_undo().has_value());
            stack.put_back_step(true);
            CHECK(stack.cursor() == 1);
        }
        // It was no failed try: the first one that fails still has its retry.
        REQUIRE(stack.pop_for_undo().has_value());
        CHECK(stack.keep_failed_step(true));
        REQUIRE(stack.pop_for_undo().has_value());
        for (int press = 0; press < 3; ++press) {
            CAPTURE(press);
            REQUIRE(stack.pop_for_redo().has_value());
            stack.put_back_step(false);
            CHECK(stack.cursor() == 0);
        }
        CHECK(stack.size() == 1);
    }

    TEST_CASE("undo_stack - a failed step gets one retry after each intervening change") {
        undo_stack stack = {};
        CHECK_FALSE(stack.keep_failed_step(true));
        CHECK_FALSE(stack.keep_failed_step(false));
        stack.record(replay_of("test.set", 1), inverse_of("test.set", 0), "drag", 1, 77);
        REQUIRE(stack.pop_for_undo().has_value());
        CHECK(stack.keep_failed_step(true));
        CHECK(stack.cursor() == 1);
        // Coalescing changes the attempt even when the size, label and cursor stay the same.
        stack.record(replay_of("test.set", 2), inverse_of("test.set", 1), "drag", 1, 77);
        REQUIRE(stack.size() == 1);
        REQUIRE(stack.pop_for_undo().has_value());
        CHECK(stack.keep_failed_step(true));
        SUBCASE("the next undo fails again") {
            REQUIRE(stack.pop_for_undo().has_value());
            CHECK_FALSE(stack.keep_failed_step(true));
        }
        SUBCASE("redo after a successful undo has its own retry") {
            REQUIRE(stack.pop_for_undo().has_value());
            REQUIRE(stack.pop_for_redo().has_value());
            CHECK(stack.keep_failed_step(false));
            CHECK(stack.cursor() == 0);
            REQUIRE(stack.pop_for_redo().has_value());
            CHECK_FALSE(stack.keep_failed_step(false));
        }
        CHECK(stack.size() == 0);
        CHECK(stack.cursor() == 0);
        CHECK_FALSE(stack.can_undo());
        CHECK_FALSE(stack.can_redo());
    }

    TEST_CASE("transaction_scope - ends the transaction when it leaves scope") {
        undo_stack stack = {};
        {
            transaction_scope scope(stack, "scoped", 4);
            CHECK(scope.active());
            record_simple(stack, "x", 4);
            CHECK(stack.size() == 0);
        }
        CHECK(stack.size() == 1);
        CHECK_FALSE(stack.has_transaction(4));
    }

    TEST_CASE("undo_stack - revision counts every change of the entries or the cursor, an eviction at the cap too") {
        undo_stack stack = {};
        u64 last = stack.revision();
        const auto changed = [&]() {
            const bool moved = stack.revision() != last;
            last = stack.revision();
            return moved;
        };
        record_simple(stack, "first");
        CHECK(changed());
        // A record coalesced into the top entry changes it.
        record_simple(stack, "drag", 1, 7);
        CHECK(changed());
        record_simple(stack, "drag", 1, 7);
        CHECK(stack.size() == 2);
        CHECK(changed());
        CHECK(stack.pop_for_undo().has_value());
        CHECK(changed());
        CHECK(stack.pop_for_redo().has_value());
        CHECK(changed());
        // Nothing to redo, a record while frozen, an open transaction's record: no change.
        CHECK_FALSE(stack.pop_for_redo().has_value());
        stack.set_frozen(true);
        record_simple(stack, "frozen");
        stack.set_frozen(false);
        CONJURE_REQUIRE_OK(stack.begin_transaction("batch", 2));
        record_simple(stack, "inside", 2);
        CHECK_FALSE(changed());
        CONJURE_REQUIRE_OK(stack.end_transaction(2));
        CHECK(changed());
        // At the depth cap an edit evicts the oldest entry: the size and the cursor stay, the revision moves.
        stack.set_max_depth(stack.size());
        CHECK_FALSE(changed());
        const usize size = stack.size();
        const usize cursor = stack.cursor();
        record_simple(stack, "at the cap");
        CHECK(stack.size() == size);
        CHECK(stack.cursor() == cursor);
        CHECK(changed());
        CHECK(stack.discard_at_cursor(false));
        CHECK(changed());
        // A lower cap evicts the oldest entries with no push.
        REQUIRE(stack.size() > 1);
        stack.set_max_depth(1);
        CHECK(stack.size() == 1);
        CHECK(changed());
        stack.clear();
        CHECK(changed());
    }

    TEST_CASE("undo_stack - drop_redo_tail removes the entries from the cursor up and what they held") {
        undo_stack stack = {};
        record_simple(stack, "a");
        record_simple(stack, "b");
        record_simple(stack, "c");
        (void) stack.pop_for_undo();
        (void) stack.pop_for_undo();
        const u64 before = stack.revision();
        CHECK(stack.drop_redo_tail() == 2);
        CHECK(stack.size() == 1);
        CHECK(stack.cursor() == 1);
        CHECK_FALSE(stack.can_redo());
        CHECK(stack.byte_size() == stack.entries().front()->byteSize);
        CHECK(stack.revision() != before);
        // Nothing above the cursor: nothing changes.
        const u64 after = stack.revision();
        CHECK(stack.drop_redo_tail() == 0);
        CHECK(stack.revision() == after);
        CHECK(stack.size() == 1);
    }

    TEST_CASE("regression - history.undo of an entry that cannot be redone drops the redo tail and says so") {
        editor_test::headless_editor editor = {};
        REQUIRE(editor.is_initialised());
        const editor_test::info_log_scope infoLines = {};
        editor_context &context = editor.context();
        (void) editor.create_entity("Before");
        // The import of a file whose undo cannot keep it for redo: a file is where the undo folder belongs.
        const std::filesystem::path project = editor.project_directory();
        std::string material = R"({"name": "dropped"})";
        material.resize(undo_payload_store::REMEMBERED_FILE_LIMIT + 1, ' ');
        std::ofstream(project / "dropped.cmat", std::ios::binary) << material;
        undo_entry big = {};
        big.label = "Import 3 files";
        command_request request = {};
        request.name = "asset.import";
        request.args = core::json::object({{"source", "dropped.cmat"}, {"destination", "dropped.cmat"}});
        CONJURE_REQUIRE_OK(context.dispatcher().run_step(request, big));
        REQUIRE(big.undo.size() == 1);
        context.undo().push(std::move(big));
        std::filesystem::create_directories(project / ".conjure");
        std::ofstream(project / ".conjure" / "undo", std::ios::binary) << "in the way";
        (void) editor.create_entity("After");
        REQUIRE(context.undo().size() == 3);

        // An ordinary entry keeps its redo.
        const core::json::document first = editor.ok("history.undo");
        CHECK(first.root()["redoDropped"].as_u64(99) == 0);
        CHECK_FALSE(first.root().contains("message"));
        CHECK(context.undo().can_redo());

        // The import's undo takes back its file and drops itself and the step undone before it.
        editor.log().clear();
        const core::json::document second = editor.ok("history.undo");
        CHECK(second.root()["applied"].as_u64() == 1);
        CHECK_FALSE(std::filesystem::exists(project / "assets" / "dropped.cmat"));
        CHECK(second.root()["redoDropped"].as_u64() == 2);
        CHECK(second.root()["canRedo"].as_bool(true) == false);
        CHECK(std::string(second.root()["message"].as_string()).find("'Import 3 files' cannot be redone") !=
              std::string::npos);
        CHECK(editor.log().contains(core::log_level::INFO, "'Import 3 files' cannot be redone"));
        CHECK(context.undo().size() == 1);
        CHECK(context.undo().cursor() == 1);
        CHECK_FALSE(context.undo().can_redo());
        CHECK(editor.ok("history.redo").root()["applied"].as_u64(99) == 0);
    }
}
