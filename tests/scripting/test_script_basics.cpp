#include "conjure/testing/doctest.h"

#include "conjure/testing/folder_link.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_environment.h"
#include "scripting_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/scripting/script_runtime.h"

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

using namespace conjure;
using namespace conjure::scripting;
using namespace conjure::testing;
using namespace scripting_test;

namespace {

    constexpr std::string_view RNG_PROBE = "Conjure.TestScripts.RngProbe";
    // The high 24 bits of consecutive PCG32 results with seed 42 and sequence 54.
    constexpr i64 FIRST_PAIR = 0xA15C027B47F4;
    constexpr i64 NEXT_PAIR = 0xBA1D3383D2F2;

    constexpr std::string_view SAVE_PROBE = "Conjure.TestScripts.SaveProbe";
    thread_local std::u8string sSaveDirectory = {};
    thread_local u32 sSaveDirectoryReads = 0;

    int32_t isolated_directory(char *buffer, int32_t capacity) {
        const auto count = static_cast<int32_t>(sSaveDirectory.size());
        if (buffer != nullptr && capacity >= count) {
            ++sSaveDirectoryReads;
            std::memcpy(buffer, sSaveDirectory.data(), sSaveDirectory.size());
        }
        return count;
    }

    struct save_fixture {
        temp_directory directory = {};
        dotnet_fixture host = {};
        std::filesystem::path root = directory.file(".conjure/play-data");
        std::filesystem::path settings = root / "settings.json";

        save_fixture() {
            sSaveDirectory = root.generic_u8string();
            host.runtime.native_api().save_get_directory = &isolated_directory;
        }

        [[nodiscard]] script_entry_id add() {
            return host.add_script(host.create_entity(), SAVE_PROBE);
        }

        [[nodiscard]] script_entry_id confirm(std::string_view fields) {
            return host.add_script(host.create_entity(), "Conjure.TestScripts.SaveResultProbe", fields);
        }
    };

    [[nodiscard]] std::string saved_bytes(const std::filesystem::path &file) {
        std::ifstream stream(file, std::ios::binary);
        REQUIRE(stream.is_open());
        return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    }
}

TEST_SUITE("scripting/script_basics") {

    TEST_CASE("Rng - public calls share one repeatable stream across reload [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        dotnet_fixture fixture = {};
        const script_entry_id id = fixture.add_script(fixture.create_entity(), RNG_PROBE);
        CHECK(fixture.field_i64(id, "First") == FIRST_PAIR);
        CHECK(fixture.field_i64(id, "Samples") == 256);
        CHECK(fixture.field_i64(id, "Picked") == 4);
        CHECK(fixture.field_i64(id, "RejectedShortRemainder") == -1172491473);
        CHECK(fixture.field_string(id, "Shuffled") == "2,3,1,4");
        CHECK(
          fixture.field_string(id, "Errors")
          == "ArgumentOutOfRangeException,ArgumentOutOfRangeException,ArgumentException"
        );
        CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly(test_scripts_assembly("v2")));
        CHECK(fixture.field_i64(id, "Reloaded") == NEXT_PAIR);
    }

    TEST_CASE("Input - radial sticks preserve direction and raw axes [dotnet]" * doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        dotnet_fixture fixture = {};
        const auto id = fixture.add_script(fixture.create_entity(), "Conjure.TestScripts.StickProbe");
        auto &pad = fixture.runtime.frame_block().input.gamepads[3];
        pad.connected = 1;
        pad.axes[0] = 0.3f;
        pad.axes[1] = -0.4f;
        pad.axes[2] = 1.0f;
        pad.axes[3] = 1.0f;
        pad.axes[5] = 0.125f;
        fixture.run_frame();
        CHECK(fixture.field_f64(id, "X") == doctest::Approx(0.2));
        CHECK(fixture.field_f64(id, "Y") == doctest::Approx(-4.0 / 15.0));
        CHECK(fixture.field_f64(id, "Boundary") == 0.0);
        CHECK(fixture.field_f64(id, "RightLength") == doctest::Approx(1.0));
        CHECK(fixture.field_f64(id, "Raw") == doctest::Approx(0.3));
        CHECK(fixture.field_f64(id, "Trigger") == 0.125);
        CHECK(fixture.field_i64(id, "Refusals") == 4);
        pad.axes[2] = 0.1f;
        pad.axes[3] = 0.0f;
        fixture.run_frame();
        CHECK(fixture.field_f64(id, "RightLength") == 0.0);
        pad.connected = 0;
        fixture.run_frame();
        CHECK(fixture.field_f64(id, "X") == 0.0);
        CHECK(fixture.field_f64(id, "Y") == 0.0);
    }

    TEST_CASE("Rng - equal finite float bounds are valid but reversed bounds are not [dotnet]" *
              doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        dotnet_fixture fixture = {};
        const auto id = fixture.add_script(fixture.create_entity(), RNG_PROBE);
        fixture.run_frame();
        CHECK(fixture.field_i64(id, "RangeBounds") == 1);
    }

    TEST_CASE("Rng - Play starts fresh even with no remaining instances [dotnet]" * doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        dotnet_fixture fixture = {};
        const ecs::entity first = fixture.create_entity();
        const script_entry_id id = fixture.add_script(first, RNG_PROBE);
        const i64 initial = fixture.field_i64(id, "Before");
        fixture.runtime.request_entity_destroy(first);
        fixture.runtime.flush_pending();
        const ecs::entity second = fixture.create_entity();
        const script_entry_id other = fixture.add_script(second, RNG_PROBE);
        CHECK(fixture.field_i64(other, "Before") == NEXT_PAIR);
        fixture.runtime.request_entity_destroy(second);
        fixture.runtime.flush_pending();
        fixture.runtime.set_mode(script_mode::EDIT);
        fixture.runtime.set_mode(script_mode::PLAY);
        const script_entry_id fresh = fixture.add_script(fixture.create_entity(), RNG_PROBE);
        CHECK(fixture.field_i64(fresh, "Before") != NEXT_PAIR);
        CHECK(fixture.field_i64(fresh, "Before") != initial);
        CHECK(fixture.field_i64(fresh, "First") == FIRST_PAIR);
    }

    TEST_CASE("Timer - the two clocks, order, cancellation and repeating remainder [dotnet]" * doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        dotnet_fixture fixture = {};
        const auto id = fixture.add_script(fixture.create_entity(), "Conjure.TestScripts.TimerProbe");
        CHECK(
          fixture.field_string(id, "Errors") ==
          "ArgumentOutOfRangeException,ArgumentOutOfRangeException,ArgumentOutOfRangeException,ArgumentNullException"
        );
        fixture.runtime.frame_block().unscaled_delta_time = 0.25f;
        fixture.run_frame(0.25f);
        CHECK(fixture.field_string(id, "Trace") == "SAU");
        CHECK(fixture.field_i64(id, "Running") == 1);
        fixture.run_frame(0.0f);
        CHECK(fixture.field_string(id, "Trace") == "SAUU");
        CHECK(fixture.field_i64(id, "Real") == 1);
        CHECK(fixture.field_i64(id, "Repeats") == 0);
        fixture.run_frame(1.0f);
        CHECK(fixture.field_string(id, "Trace") == "SAUUBU");
        CHECK(fixture.field_i64(id, "Repeats") == 1);
        fixture.run_frame(0.25f);
        CHECK(fixture.field_i64(id, "Repeats") == 2);
        CHECK(fixture.field_i64(id, "Running") == 0);
        fixture.run_frame(0.5f);
        CHECK(fixture.field_i64(id, "Repeats") == 2);
    }

    TEST_CASE("Timer - sleeping owners freeze and a destroyed owner drops its call [dotnet]" * doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        dotnet_fixture fixture = {};
        use_test_activity_tags(fixture.registry, fixture.runtime);
        const auto entity = fixture.create_entity();
        const auto id = fixture.add_script(entity, "Conjure.TestScripts.DelayedProbe");
        fixture.run_frame(0.25f);
        CONJURE_REQUIRE_OK(fixture.world.add<test_velocity>(entity));
        fixture.run_frame(1.0f);
        CHECK(fixture.field_i64(id, "Calls") == 0);
        CONJURE_REQUIRE_OK(fixture.world.remove<test_velocity>(entity));
        fixture.run_frame(0.25f);
        CHECK(fixture.field_i64(id, "Calls") == 1);
        fixture.run_frame(1.0f);
        CHECK(fixture.field_i64(id, "Calls") == 1);
        const auto other = fixture.create_entity();
        (void) fixture.add_script(other, "Conjure.TestScripts.TimerProbe", R"({"Fault":true})");
        fixture.runtime.request_entity_destroy(other);
        fixture.runtime.flush_pending();
        const log_capture logs = {};
        fixture.run_frame(1.0f);
        CHECK(logs.count(core::log_level::ERR) == 0);
        CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly(test_scripts_assembly("v2")));
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("Timer - reload ends timers once and Play starts again without them [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        dotnet_fixture fixture = {};
        const auto id = fixture.add_script(fixture.create_entity(), "Conjure.TestScripts.TimerProbe");
        fixture.run_frame(0.125f);
        const auto bad = test_scripts_assembly("v1").parent_path() / "Missing.dll";
        CHECK_FALSE(fixture.runtime.reload_game_assembly(bad).has_value());
        fixture.run_frame(0.125f);
        CHECK(fixture.field_string(id, "Trace") == "SAUBU");
        const log_capture logs = {};
        CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly(test_scripts_assembly("v2")));
        CHECK(logs.contains(core::log_level::WARN, "2 timers ended"));
        CHECK(logs.contains(core::log_level::WARN, "OnReload"));
        CHECK(logs.count(core::log_level::WARN) == 1);
        fixture.run_frame(0.5f);
        CHECK(fixture.field_string(id, "Trace") == "SAUBURU");
        CHECK(fixture.field_i64(id, "Repeats") == 0);
        fixture.runtime.set_mode(script_mode::EDIT);
        fixture.runtime.set_mode(script_mode::PLAY);
        fixture.run_frame(0.5f);
        CHECK(fixture.field_i64(id, "Repeats") == 1);
    }

    TEST_CASE("Timer - Guard disables only timer callbacks after three faults [dotnet]" * doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        dotnet_fixture fixture = {};
        log_capture logs = {};
        logs.allow_errors();
        const auto id = fixture.add_script(
          fixture.create_entity(), "Conjure.TestScripts.TimerProbe", R"({"Fault":true})"
        );
        for (int frame = 0; frame < 4; ++frame) {
            fixture.run_frame(0.25f);
        }
        CHECK(fixture.field_i64(id, "Throws") == 3);
        CHECK(fixture.field_i64(id, "Updates") == 4);
        CHECK(fixture.field_i64(id, "Running") == 0);
        CHECK(logs.count(core::log_level::ERR) == 3);
        CHECK(logs.contains(core::log_level::ERR, "timer fault"));
        CHECK(logs.count(core::log_level::FATAL) == 0);
        CHECK(logs.contains(core::log_level::WARN, "TIMER of 'Conjure.TestScripts.TimerProbe' on entity"));
        CHECK(logs.contains(core::log_level::WARN, "disabled after three consecutive faults"));
        CHECK(callback_bit(script_callback::TIMER) == 0x4000);
    }

    TEST_CASE("Save - reads immediately and batches settings through Stop [dotnet]" * doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        save_fixture saves = {};
        const auto id = saves.add();
        CHECK(saves.host.field_i64(id, "Before") == -1);
        CHECK(saves.host.field_i64(id, "Passed") == 1);
        CHECK(saves.host.field_i64(id, "Text") == 1);
        CHECK_FALSE(std::filesystem::exists(saves.root / "outside"));
        CHECK(saved_bytes(saves.root / "files/level.json") == R"(["λ"])");
        CHECK_FALSE(std::filesystem::exists(saves.settings));
        saves.host.runtime.frame_block().unscaled_time_seconds = 0.0;
        saves.host.runtime.flush_saved_data(false);
        CHECK(saved_bytes(saves.settings).find(R"("score":42)") != std::string::npos);
        CONJURE_REQUIRE_OK(saves.directory.write_text(".conjure/play-data/settings.json", R"({"score":0})"));
        saves.host.run_frame(0.01f);
        saves.host.runtime.frame_block().unscaled_time_seconds = 0.99;
        saves.host.runtime.flush_saved_data(false);
        CHECK(saved_bytes(saves.settings) == R"({"score":0})");
        saves.host.runtime.frame_block().unscaled_time_seconds = 1.0;
        saves.host.runtime.flush_saved_data(false);
        CHECK(saved_bytes(saves.settings).find(R"("score":43)") != std::string::npos);
        saves.host.runtime.set_mode(script_mode::EDIT);
        CHECK(saved_bytes(saves.settings).find(R"("stopped":true)") != std::string::npos);
        CHECK(saved_bytes(saves.settings).find(R"("score":43)") != std::string::npos);
        saves.host.runtime.set_mode(script_mode::PLAY);
        CHECK(saves.host.field_i64(id, "Before") == 43);
        CHECK(saves.host.field_string(id, "Stored") == "Río");
    }

    TEST_CASE("Save.TryFlush - confirm only pending settings and bypass the frame delay [dotnet]" *
              doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        save_fixture saves = {};
        CONJURE_REQUIRE_OK(saves.directory.write_text(".conjure/play-data/settings.json", R"({"old":1})"));
        const auto first = saves.confirm(R"({"Score":42})");
        CHECK(saved_bytes(saves.settings) == R"({"old":1})");
        // run_frame calls the scripts without sending END_FRAME. Only TryFlush can write here.
        saves.host.run_frame();
        CHECK(saves.host.field_i64(first, "Saved") == 1);
        CHECK(saves.host.field_string(first, "Reason").empty());
        CHECK(saved_bytes(saves.settings) == R"({"best":42})");

        // No new changes. A second call neither reopens nor overwrites the file.
        CONJURE_REQUIRE_OK(saves.directory.write_text(".conjure/play-data/settings.json", R"({"outside":1})"));
        const u32 reads = sSaveDirectoryReads;
        saves.host.run_frame();
        CHECK(saves.host.field_i64(first, "Saved") == 1);
        CHECK(saves.host.field_string(first, "Reason").empty());
        CHECK(sSaveDirectoryReads == reads);
        CHECK(saved_bytes(saves.settings) == R"({"outside":1})");

        const auto second = saves.confirm(R"({"Score":73})");
        saves.host.run_frame();
        CHECK(saves.host.field_i64(second, "Saved") == 1);
        CHECK(saves.host.field_string(second, "Reason").empty());
        CHECK(saved_bytes(saves.settings) == R"({"best":73})");
    }

    TEST_CASE("Save.TryFlush - a failed replacement has a reason and retries without another Set [dotnet]" *
              doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        save_fixture saves = {};
        const auto id = saves.confirm(R"({"Score":42})");
        // Block only the final replacement, after the initial read and before the first explicit save.
        REQUIRE(std::filesystem::create_directories(saves.settings));
        const log_capture logs = {};
        for (u32 attempt = 0; attempt < 2; ++attempt) {
            saves.host.run_frame();
            CHECK(saves.host.field_i64(id, "Saved") == 0);
            CHECK_FALSE(saves.host.field_string(id, "Reason").empty());
            CHECK(saves.host.field_i64(id, "Cached") == 42);
            CHECK(std::filesystem::is_directory(saves.settings));
        }
        CHECK(logs.count(core::log_level::WARN) == 1);
        REQUIRE(std::filesystem::remove(saves.settings));
        CHECK(std::filesystem::is_empty(saves.root));
        saves.host.run_frame();
        CHECK(saves.host.field_i64(id, "Saved") == 1);
        CHECK(saves.host.field_string(id, "Reason").empty());
        CHECK(saved_bytes(saves.settings) == R"({"best":42})");
    }

    TEST_CASE("Save.TryFlush - oversized settings leave the previous save intact [dotnet]" * doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        save_fixture saves = {};
        constexpr std::string_view BEFORE = R"({"best":8})";
        CONJURE_REQUIRE_OK(saves.directory.write_text(".conjure/play-data/settings.json", BEFORE));
        const auto id = saves.confirm(R"({"Score":42,"Oversize":true})");
        saves.host.run_frame();
        CHECK(saves.host.field_i64(id, "Saved") == 0);
        CHECK(saves.host.field_string(id, "Reason").find("1 MiB") != std::string::npos);
        CHECK(saves.host.field_i64(id, "Cached") == 42);
        CHECK(saved_bytes(saves.settings) == BEFORE);
    }

    TEST_CASE("Save.TryFlush - an unread file is never confirmed or replaced without a backup [dotnet]" *
              doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        save_fixture saves = {};
        const std::string original = R"({"large":")" + std::string(1024 * 1024, 'x') + R"("})";
        CONJURE_REQUIRE_OK(saves.directory.write_text(".conjure/play-data/settings.json", original));
        const auto backup = saves.root / "settings.damaged.json";
        const auto id = saves.confirm("{}");
        saves.host.run_frame();
        CHECK(saves.host.field_i64(id, "Saved") == 0);
        CHECK(saves.host.field_string(id, "Reason").find("read") != std::string::npos);
        CHECK(saved_bytes(saves.settings) == original);
        CHECK_FALSE(std::filesystem::exists(backup));

        REQUIRE(std::filesystem::create_directory(backup));
        const auto changed = saves.confirm(R"({"Score":17})");
        saves.host.run_frame();
        CHECK(saves.host.field_i64(changed, "Saved") == 0);
        CHECK_FALSE(saves.host.field_string(changed, "Reason").empty());
        CHECK(saved_bytes(saves.settings) == original);
        REQUIRE(std::filesystem::remove(backup));
        saves.host.run_frame();
        CHECK(saves.host.field_i64(changed, "Saved") == 1);
        CHECK(saves.host.field_string(changed, "Reason").empty());
        CHECK(saved_bytes(backup) == original);
        CHECK(saved_bytes(saves.settings) == R"({"best":17})");
    }

    TEST_CASE("Save.TryFlush - a worker cannot confirm or consume a pending save [dotnet]" * doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        save_fixture saves = {};
        const log_capture logs = {};
        const auto id = saves.confirm(R"({"Score":35,"Worker":true})");
        saves.host.run_frame();
        saves.host.run_frame();
        CHECK(saves.host.field_i64(id, "Saved") == 0);
        CHECK(saves.host.field_string(id, "Reason").find("main thread") != std::string::npos);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK_FALSE(std::filesystem::exists(saves.settings));
        saves.host.runtime.set_mode(script_mode::EDIT);
        CHECK(saved_bytes(saves.settings) == R"({"best":35})");
    }

    TEST_CASE("Save - shutdown saves changes from OnDestroy without a frame [dotnet]" * doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        save_fixture saves = {};
        (void) saves.add();
        CHECK_FALSE(std::filesystem::exists(saves.settings));
        saves.host.runtime.shutdown();
        const std::string settings = saved_bytes(saves.settings);
        CHECK(settings.find(R"("score":42)") != std::string::npos);
        CHECK(settings.find(R"("stopped":true)") != std::string::npos);
    }

    TEST_CASE("Save - a damaged file is put aside once before a reload [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        save_fixture saves = {};
        CONJURE_REQUIRE_OK(saves.directory.write_text(".conjure/play-data/settings.json", "{bad"));
        CONJURE_REQUIRE_OK(saves.directory.write_text(".conjure/play-data/settings.damaged.json", "older"));
        const log_capture logs = {};
        const auto id = saves.add();
        CHECK(saves.host.field_i64(id, "Before") == -1);
        CHECK(saved_bytes(saves.root / "settings.damaged.json") == "{bad");
        CHECK(logs.contains(core::log_level::WARN, "settings.damaged.json"));
        CHECK(logs.count(core::log_level::WARN) == 1);
        CONJURE_REQUIRE_OK(saves.host.runtime.reload_game_assembly(test_scripts_assembly("v2")));
        CHECK(saved_bytes(saves.settings).find(R"("score":42)") != std::string::npos);
    }

    TEST_CASE("Save - failed settings writes warn once and retry on scene change [dotnet]" * doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        save_fixture saves = {};
        static_cast<void>(saves.add());
        REQUIRE(std::filesystem::create_directory(saves.settings));
        const log_capture logs = {};
        saves.host.runtime.flush_saved_data(true);
        saves.host.runtime.flush_saved_data(true);
        CHECK(logs.count(core::log_level::WARN) == 1);
        REQUIRE(std::filesystem::remove(saves.settings));
        saves.host.runtime.flush_saved_data(true);
        CHECK(saved_bytes(saves.settings).find(R"("score":42)") != std::string::npos);
    }

    TEST_CASE("Save - a failed first open protects the old file on the first write [dotnet]" *
              doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        save_fixture saves = {};
        constexpr std::string_view ORIGINAL = R"({"original":77})";
        CONJURE_REQUIRE_OK(saves.directory.write_text(".conjure/play-data/settings.json", ORIGINAL));
        const auto path = saves.settings.generic_u8string();
        const std::string file(reinterpret_cast<const char *>(path.data()), path.size());
        const auto fields = core::json::object({{"FileName", file}});
        const log_capture logs = {};
        sSaveDirectoryReads = 0;
        const auto id = saves.host.add_script(
          saves.host.create_entity(),
          "Conjure.TestScripts.FirstReadProbe",
          fields.to_canonical_string()
        );
        REQUIRE(saves.host.field_i64(id, "Before") == -1);
        CHECK(sSaveDirectoryReads == 4);     // one initial lookup and three retries, without a wall clock
        CHECK(logs.contains(core::log_level::WARN, "settings.json"));
        const auto backup = saves.root / "settings.damaged.json";
        saves.host.runtime.flush_saved_data(true);
        CHECK(saved_bytes(saves.settings) == ORIGINAL);
        CHECK_FALSE(std::filesystem::exists(backup));
        SUBCASE("the first Set preserves the entire unread file") {
            saves.host.run_frame();
            saves.host.runtime.flush_saved_data(true);
            CHECK(saved_bytes(backup) == ORIGINAL);
            CHECK(saved_bytes(saves.settings) == R"({"new":7})");
        }
        SUBCASE("the player already moved the unread file") {
            const auto moved = saves.root / "original.json";
            std::filesystem::rename(saves.settings, moved);
            saves.host.run_frame();
            saves.host.runtime.flush_saved_data(true);
            CHECK(saved_bytes(moved) == ORIGINAL);
            CHECK_FALSE(std::filesystem::exists(backup));
            CHECK(saved_bytes(saves.settings) == R"({"new":7})");
        }
        CHECK(logs.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("Save - a size limit is a read failure and leaves a valid file alone [dotnet]" *
              doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        save_fixture saves = {};
        const std::string original = R"({"data":")" + std::string(1024 * 1024, 'x') + R"("})";
        CONJURE_REQUIRE_OK(saves.directory.write_text(".conjure/play-data/settings.json", original));
        const auto id = saves.host.add_script(saves.host.create_entity(), "Conjure.TestScripts.FirstReadProbe");
        CHECK(saves.host.field_i64(id, "Before") == -1);
        saves.host.runtime.flush_saved_data(true);
        CHECK(saved_bytes(saves.settings) == original);
        CHECK_FALSE(std::filesystem::exists(saves.root / "settings.damaged.json"));
    }

    TEST_CASE("Save - numeric reads accept compatible values and reject overflow [dotnet]" *
              doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        save_fixture saves = {};
        CONJURE_REQUIRE_OK(saves.directory.write_text(
          ".conjure/play-data/settings.json",
          R"({"storedFloat":-8.0,"storedInt":42})"
        ));
        const auto id = saves.host.add_script(saves.host.create_entity(), "Conjure.TestScripts.NumericSaveProbe");
        CHECK(saves.host.field_i64(id, "Passed") == 1);
    }

    TEST_CASE("Save - worker calls fail quietly after one warning per Play [dotnet]" * doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        save_fixture saves = {};
        const log_capture logs = {};
        const auto id = saves.host.add_script(saves.host.create_entity(), "Conjure.TestScripts.WorkerSaveProbe");
        CHECK(saves.host.field_i64(id, "Passed") == 1);
        CHECK(logs.contains(core::log_level::WARN, "main thread"));
        CHECK(logs.count(core::log_level::WARN) == 1);
        saves.host.runtime.set_mode(script_mode::EDIT);
        saves.host.runtime.set_mode(script_mode::PLAY);
        CHECK(saves.host.field_i64(id, "Passed") == 1);
        CHECK(logs.count(core::log_level::WARN) == 2);
        CHECK_FALSE(std::filesystem::exists(saves.root / "files/worker.txt"));
    }

    TEST_CASE("Save - a failed Stop cannot flush old settings into a new project [dotnet]" * doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        save_fixture saves = {};
        static_cast<void>(saves.add());
        REQUIRE(std::filesystem::create_directory(saves.settings));
        const log_capture logs = {};
        saves.host.runtime.set_mode(script_mode::EDIT);
        CHECK(logs.contains(core::log_level::WARN, "settings.json"));
        const auto other = saves.directory.file("second/.conjure/play-data");
        sSaveDirectory = other.generic_u8string();
        saves.host.runtime.flush_saved_data(true);
        saves.host.runtime.shutdown();
        CHECK_FALSE(std::filesystem::exists(other / "settings.json"));
    }

    TEST_CASE("Save - a link out of the text directory cannot touch a player file [dotnet]" * doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        save_fixture saves = {};
        REQUIRE(std::filesystem::create_directories(saves.root));
        CONJURE_REQUIRE_OK(saves.directory.write_text("other/level.json", "player"));
        const auto failure = link_folder(saves.directory.file("other"), saves.root / "files");
        REQUIRE_MESSAGE(failure.empty(), failure);
        const auto id = saves.add();
        CHECK(saves.host.field_i64(id, "Text") == 0);
        CHECK(saved_bytes(saves.directory.file("other/level.json")) == "player");
    }

    TEST_CASE("Save - an internal folder link remains usable [dotnet]" * doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        save_fixture saves = {};
        REQUIRE(std::filesystem::create_directories(saves.root / "internal"));
        const auto failure = link_folder(saves.root / "internal", saves.root / "files");
        REQUIRE_MESSAGE(failure.empty(), failure);
        const auto id = saves.add();
        CHECK(saves.host.field_i64(id, "Text") == 1);
        CHECK(saved_bytes(saves.root / "internal/level.json") == R"(["λ"])");
    }

    TEST_CASE("Ease - clamped curves, bounded motion and fixed step damping [dotnet]" * doctest::timeout(60)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        dotnet_fixture fixture = {};
        const auto id = fixture.add_script(fixture.create_entity(), "Conjure.TestScripts.EaseProbe");
        CHECK(fixture.field_i64(id, "Curves") == 1);
        CHECK(fixture.field_i64(id, "Moves") == 1);
        CHECK(fixture.field_i64(id, "Rotation") == 1);
        CHECK(fixture.field_i64(id, "Arrived") == 1);
        CHECK(fixture.field_i64(id, "Damp") == 1);
        fixture.runtime.frame_block().delta_time = 0.25f;
        fixture.runtime.run_phase(script_phase::FIXED_UPDATE, 0.25f);
        CHECK(fixture.field_i64(id, "Fixed") == 1);
    }
}
