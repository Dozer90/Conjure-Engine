#include "conjure/testing/doctest.h"

#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_environment.h"
#include "support_child_runner.h"

#include "conjure/core/platform_detect.h"
#include "conjure/core/process.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

using namespace conjure;
using namespace conjure::core;
using namespace conjure::testing;

namespace {
    bool probe_true() noexcept {
        return true;
    }

    bool probe_false() noexcept {
        return false;
    }

    struct probe_reset {
        precondition value = precondition::LOOPBACK_TCP;

        ~probe_reset() {
            set_precondition_probe(value, nullptr);
        }
    };

    // Runs the child's DOWNLOADED_ASSETS case against <scratch>/.downloaded, with or without the
    // <scratch>/.assets_ready stamp next to it.
    process_result run_downloaded_assets_child(const temp_directory &scratch, bool withStamp) {
        const std::filesystem::path root = scratch.file(".downloaded");
        std::error_code failure = {};
        std::filesystem::create_directories(root, failure);
        REQUIRE_MESSAGE(!failure, failure.message());
        if (withStamp) {
            CONJURE_REQUIRE_OK(scratch.write_text(".assets_ready", "ready"));
        }

        return run_support_child(
          {"-tc=support_child - downloaded assets precondition", "--conjure-isolated"},
          {{"CONJURE_TEST_DOWNLOADED_ASSET_ROOT", root.string()}}
        );
    }

    process_result run_split_child(std::string option = {}) {
        process_desc desc = {
            .executable = CONJURE_SUPPORT_SPLIT_CHILD_PATH,
            .arguments = {"--order-by=file", "--no-colors"},
            .environment = {{"CONJURE_TEST_ISOLATED", ""}, {"CONJURE_TEST_SEED", ""}, {"CONJURE_TEST_THREADS", ""}},
            .timeoutSeconds = 120.0
        };
        if (!option.empty()) {
            desc.arguments.push_back(std::move(option));
        }
        result<process_result> finished = process::run(desc);
        CONJURE_REQUIRE_OK(finished);
        REQUIRE_FALSE(finished->timedOut);
        std::erase(finished->standardError, '\r');
        return std::move(finished).value();
    }

    void check_visits(const process_result &run, int exitCode, std::string_view expected) {
        CAPTURE(run.standardError);
        CHECK(run.exitCode == exitCode);
        const usize first = run.standardError.find("ran ");
        REQUIRE(first != std::string::npos);
        CHECK(std::string_view(run.standardError).substr(first) == expected);
    }

    void check_once(std::string_view output, std::string_view marker) {
        CAPTURE(marker);
        const usize first = output.find(marker);
        REQUIRE(first != std::string_view::npos);
        CHECK(output.find(marker, first + 1) == std::string_view::npos);
    }
}

TEST_SUITE("testing/test_environment") {

    /*-----------------------------------------------------------------------*/
    // In-process

    TEST_CASE("test_environment - defaults come from the compile definitions") {
        const test_environment &env = environment();

        CHECK(env.executableName == "conjure_support_tests");
        CHECK(env.repoAssetRoot.filename() == "assets");
        CHECK(env.repoAssetRoot.parent_path().filename() == "tests");
        CHECK(env.outputRoot.filename() == "conjure_support_tests");
        CHECK(env.temporaryRoot.filename() == "conjure_support_tests");
        CHECK(env.temporaryRoot.parent_path().filename() == "test_tmp");
        CHECK_FALSE(env.updateGoldens);
    }

    TEST_CASE("precondition - every value has a name") {
        CHECK(to_string(precondition::DOTNET_RUNTIME) == "DOTNET_RUNTIME");
        CHECK(to_string(precondition::DOWNLOADED_ASSETS) == "DOWNLOADED_ASSETS");
        CHECK(to_string(precondition::SOFTWARE_GPU_ADAPTER) == "SOFTWARE_GPU_ADAPTER");
        CHECK(to_string(precondition::SOFTWARE_VULKAN_ADAPTER) == "SOFTWARE_VULKAN_ADAPTER");
        CHECK(to_string(precondition::LOOPBACK_TCP) == "LOOPBACK_TCP");
        CHECK(to_string(precondition::REAL_WINDOW) == "REAL_WINDOW");
        CHECK(to_string(precondition::AUDIO_DEVICE) == "AUDIO_DEVICE");
        CHECK(to_string(precondition::COUNT) == "UNKNOWN");
    }

    TEST_CASE("precondition_holds - module preconditions are decided by their probe") {
        const probe_reset reset = {precondition::LOOPBACK_TCP};

        CHECK_FALSE(precondition_holds(precondition::LOOPBACK_TCP));

        set_precondition_probe(precondition::LOOPBACK_TCP, &probe_true);
        CHECK(precondition_holds(precondition::LOOPBACK_TCP));

        set_precondition_probe(precondition::LOOPBACK_TCP, &probe_false);
        CHECK_FALSE(precondition_holds(precondition::LOOPBACK_TCP));

        set_precondition_probe(precondition::LOOPBACK_TCP, nullptr);
        CHECK_FALSE(precondition_holds(precondition::LOOPBACK_TCP));
        CHECK_FALSE(precondition_holds(precondition::COUNT));
    }

    TEST_CASE("require_precondition - a met precondition returns true and continues") {
        const probe_reset reset = {precondition::SOFTWARE_GPU_ADAPTER};
        set_precondition_probe(precondition::SOFTWARE_GPU_ADAPTER, &probe_true);

        CHECK(require_precondition(precondition::SOFTWARE_GPU_ADAPTER, __FILE__, 1));
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        CHECK(true);
    }

    TEST_CASE("detail - the test thread is the one that installed the environment") {
        CHECK(testing::detail::is_test_thread());
    }

    /*-----------------------------------------------------------------------*/
    // Through the child executable

    TEST_CASE("require_precondition - unmet exits 77 in isolated mode") {
        const process_result run = run_support_child({"-tc=support_child - unmet precondition", "--conjure-isolated"});

        CHECK(run.exitCode == SKIP_EXIT_CODE);
        CHECK(output_contains(run.standardOutput, "skipped: precondition REAL_WINDOW not met"));
        CHECK_FALSE(output_contains(run.standardOutput, "REAL_WINDOW must not hold"));
    }

    TEST_CASE("require_precondition - unmet returns false in direct mode") {
        const process_result run = run_support_child({"-tc=support_child - unmet precondition"});

        CHECK(run.exitCode == 0);
        CHECK(output_contains(run.standardOutput, "skipped: precondition REAL_WINDOW not met"));
        CHECK_FALSE(output_contains(run.standardOutput, "REAL_WINDOW must not hold"));
    }

    TEST_CASE("precondition_holds - REAL_WINDOW holds only with CONJURE_TEST_WINDOW=1") {
        const process_result enabled = run_support_child(
          {"-tc=support_child - met precondition runs the case", "--conjure-isolated"},
          {{"CONJURE_TEST_WINDOW", "1"}}
        );
        CHECK(enabled.exitCode == 0);
        CHECK_FALSE(output_contains(enabled.standardOutput, "skipped: precondition"));

        const process_result disabled = run_support_child(
          {"-tc=support_child - met precondition runs the case", "--conjure-isolated"},
          {{"CONJURE_TEST_WINDOW", "0"}}
        );
        CHECK(disabled.exitCode == SKIP_EXIT_CODE);

        const process_result unset = run_support_child(
          {"-tc=support_child - met precondition runs the case", "--conjure-isolated"}
        );
        CHECK(unset.exitCode == SKIP_EXIT_CODE);
    }

    TEST_CASE("precondition_holds - DOWNLOADED_ASSETS needs the directory and the .assets_ready stamp") {
        const temp_directory scratch = {};

        const process_result withoutStamp = run_downloaded_assets_child(scratch, false);
        CHECK(withoutStamp.exitCode == SKIP_EXIT_CODE);
        CHECK(output_contains(withoutStamp.standardOutput, "skipped: precondition DOWNLOADED_ASSETS not met"));

        const process_result withStamp = run_downloaded_assets_child(scratch, true);
        CHECK(withStamp.exitCode == 0);
        CHECK_FALSE(output_contains(withStamp.standardOutput, "skipped: precondition"));

        // A root that does not exist is treated as absent, stamp or not.
        const process_result missingRoot = run_support_child(
          {"-tc=support_child - downloaded assets precondition", "--conjure-isolated"},
          {{"CONJURE_TEST_DOWNLOADED_ASSET_ROOT", scratch.file("does_not_exist").string()}}
        );
        CHECK(missingRoot.exitCode == SKIP_EXIT_CODE);
    }

    TEST_CASE("test_main - seed and threads come from the arguments") {
        const process_result run = run_support_child({
          "-tc=support_child - environment reflects the arguments",
          "--conjure-seed=0x1234",
          "--conjure-threads=3",
        });

        CHECK(run.exitCode == 0);
        CHECK(output_contains(run.standardError, "seed=4660 threads=3"));
        CHECK_FALSE(output_contains(run.standardOutput, "seed="));   // stdout belongs to the reporter
    }

    TEST_CASE("test_main - environment variables are the fallback for the arguments") {
        const process_result run = run_support_child(
          {"-tc=support_child - passes"},
          {{"CONJURE_TEST_SEED", "77"}, {"CONJURE_TEST_THREADS", "5"}}
        );

        CHECK(run.exitCode == 0);
        CHECK(output_contains(run.standardError, "seed=77 threads=5"));
    }

    TEST_CASE("test_main - arguments win over environment variables") {
        const process_result run = run_support_child(
          {"-tc=support_child - passes", "--conjure-seed=9"},
          {{"CONJURE_TEST_SEED", "77"}}
        );

        CHECK(run.exitCode == 0);
        CHECK(output_contains(run.standardError, "seed=9 "));
    }

    TEST_CASE("test_main - an unknown --conjure option exits 3") {
        const process_result run = run_support_child({"-tc=support_child - passes", "--conjure-bogus"});

        CHECK(run.exitCode == 3);
        CHECK(output_contains(run.standardError, "unknown option '--conjure-bogus'"));
    }

    TEST_CASE("test_main - an invalid seed exits 3") {
        const process_result run = run_support_child({"-tc=support_child - passes", "--conjure-seed=abc"});

        CHECK(run.exitCode == 3);
    }

    TEST_CASE("test_main - an explicit case filter that matches nothing fails the run") {
        const process_result run = run_support_child({"--test-case=missing case", "--reporters=xml"});
        CHECK(run.exitCode == 3);
        CHECK(output_contains(run.standardError, "no test cases matched"));
        CHECK(output_contains(run.standardError, "missing case"));
        CHECK(run.standardOutput.starts_with("<?xml"));
        CHECK_FALSE(output_contains(run.standardOutput, "no test cases matched"));

        const process_result prefixed = run_support_child({"-dt-tc=missing*", "--conjure-isolated"});
        CHECK(prefixed.exitCode == 3);
        CHECK(output_contains(prefixed.standardError, "no test cases matched"));
    }

    TEST_CASE("test_main - an empty case listing or an empty shard is valid") {
        CHECK(run_support_child({"--list-test-cases", "-tc=missing*"}).exitCode == 0);
        CHECK(run_support_child({"--dt-count", "--dt-test-case=missing*"}).exitCode == 0);
        CHECK(run_support_child({"-tc=support_child - passes", "--first=2"}).exitCode == 0);
    }

    TEST_CASE("regression - #370 the native group runs first and either group can fail the whole run") {
        check_visits(
          run_split_child(),
          1,
          "ran native pass\nran native fail\nran managed pass\nran managed fail\n"
          "Native FAIL | [dotnet] FAIL | Overall FAIL\n"
        );
        check_visits(
          run_split_child("-tce=*managed fails*"),
          1,
          "ran native pass\nran native fail\nran managed pass\nNative FAIL | [dotnet] PASS | Overall FAIL\n"
        );
        check_visits(
          run_split_child("-tce=*native fails*"),
          1,
          "ran native pass\nran managed pass\nran managed fail\nNative PASS | [dotnet] FAIL | Overall FAIL\n"
        );
        check_visits(
          run_split_child("-tce=*fails*"),
          0,
          "ran native pass\nran managed pass\nNative PASS | [dotnet] PASS | Overall PASS\n"
        );
    }

    TEST_CASE("regression - #370 only direct whole runs split into two groups") {
        const process_result filtered = run_split_child("-tc=*passes*");
        check_visits(filtered, 0, "ran managed pass\nran native pass\n");
        check_once(filtered.standardOutput, "[doctest] Status:");

        const process_result isolated = run_split_child("--conjure-isolated");
        check_visits(isolated, 1, "ran managed pass\nran native pass\nran managed fail\nran native fail\n");
        check_once(isolated.standardOutput, "[doctest] Status:");

        const process_result listed = run_split_child("--list-test-cases");
        CHECK(listed.exitCode == 0);
        CHECK(listed.standardError.empty());
        constexpr const char *NAMES[] = {
            "managed passes [dotnet]", "native passes", "managed fails [dotnet]", "native fails"
        };
        for (const char *name : NAMES) {
            check_once(listed.standardOutput, std::string("split_child - ") + name);
        }
    }

    TEST_CASE("test_main - listing test cases prints nothing but the list") {
        const process_result plain = run_support_child({"--list-test-cases"});
        CHECK(plain.exitCode == 0);
        CHECK_FALSE(output_contains(plain.standardOutput, "seed="));
        CHECK_FALSE(output_contains(plain.standardError, "seed="));
        CHECK(output_contains(plain.standardOutput, "support_child - passes"));

        // doctest also accepts every option with its dt- prefix.
        const process_result prefixed = run_support_child({"--dt-list-test-cases"});
        CHECK(prefixed.exitCode == 0);
        CHECK_FALSE(output_contains(prefixed.standardError, "seed="));
        CHECK(output_contains(prefixed.standardOutput, "support_child - passes"));

        const process_result shortForm = run_support_child({"-dt-ltc"});
        CHECK(shortForm.exitCode == 0);
        CHECK_FALSE(output_contains(shortForm.standardError, "seed="));
    }

    TEST_CASE("test_main - the xml reporter's document is not corrupted by the banner") {
        const process_result run = run_support_child({"-tc=support_child - passes", "--reporters=xml"});

        CHECK(run.exitCode == 0);
        CHECK(run.standardOutput.starts_with("<?xml"));
        CHECK(output_contains(run.standardError, "seed="));
    }

    TEST_CASE("test_main - an unexpected assert fails the case and aborts in direct and isolated mode") {
        const process_result direct = run_support_child({"-tc=support_child - unexpected assert fails the case"});
        const process_result isolated = run_support_child(
          {"-tc=support_child - unexpected assert fails the case", "--conjure-isolated"}
        );

#if CONJURE_ASSERTS_ENABLED
        CHECK(direct.exitCode != 0);
        CHECK(direct.exitCode != SKIP_EXIT_CODE);
        CHECK(output_contains(direct.standardOutput, "Unexpected assertion failure"));
        CHECK_FALSE(output_contains(direct.standardOutput, "reached after the assert"));
        CHECK(output_contains(direct.standardError, "log captured before the assertion"));

        CHECK(isolated.exitCode != 0);
        CHECK(isolated.exitCode != SKIP_EXIT_CODE);
        CHECK(output_contains(isolated.standardOutput, "Unexpected assertion failure"));
        CHECK_FALSE(output_contains(isolated.standardOutput, "reached after the assert"));
#else
        // The assert is compiled out, so the case simply passes.
        CHECK(direct.exitCode == 0);
        CHECK(output_contains(direct.standardOutput, "reached after the assert"));
        CHECK(isolated.exitCode == 0);
#endif
    }

    TEST_CASE("test_main - continue-on-assert keeps a direct run going after the failure") {
        const process_result argument = run_support_child(
          {"-tc=support_child - unexpected assert fails the case", "--conjure-continue-on-assert"}
        );
        const process_result variable = run_support_child(
          {"-tc=support_child - unexpected assert fails the case"},
          {{"CONJURE_TEST_CONTINUE_ON_ASSERT", "1"}}
        );

#if CONJURE_ASSERTS_ENABLED
        CHECK(argument.exitCode != 0);
        CHECK(argument.exitCode != SKIP_EXIT_CODE);
        CHECK(output_contains(argument.standardOutput, "Unexpected assertion failure"));
        CHECK(output_contains(argument.standardOutput, "reached after the assert"));

        CHECK(variable.exitCode != 0);
        CHECK(output_contains(variable.standardOutput, "reached after the assert"));
#else
        CHECK(argument.exitCode == 0);
        CHECK(variable.exitCode == 0);
#endif
    }
}
