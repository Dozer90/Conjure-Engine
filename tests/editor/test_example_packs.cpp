#include "conjure/testing/doctest.h"

#include "conjure/testing/folder_link.h"
#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "editor/core/example_store.h"

#include "conjure/core/executable_path.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/editor/background_imports.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/protocol/protocol_message.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <thread>

using namespace conjure;
using namespace conjure::editor;

namespace {
    constexpr std::string_view GRID = "grid-sweeper";
    constexpr std::string_view CELL = "grid-sweeper.prefabs.cell";
    constexpr std::string_view RELAY = "grid-sweeper.pictures.relay";

    void replace_once(std::string &text, std::string_view before, std::string_view after) {
        const auto pos = text.find(before);
        REQUIRE(pos != std::string::npos);
        text.replace(pos, before.size(), after);
    }

    // Use the release payload from the build, but never the system transfer backend, even in a tagged build.
    struct fixture {
        testing::temp_directory scratch = {};
        std::filesystem::path engine = scratch.path() / "bin";
        std::filesystem::path config = scratch.path() / "user";
        std::filesystem::path store = config / "examples";
        std::filesystem::path manifest = engine / "examples/catalogue.json";
        examples::definition pack = {};
        std::string text = {};
        std::string payload = {};

        fixture() {
            const auto directory = core::executable_directory();
            const auto shipped = examples::catalogue(directory);
            CONJURE_REQUIRE_OK(shipped);
            REQUIRE(shipped.value().size() == 1);
            pack = shipped.value().front();
            REQUIRE(pack.entry.id == GRID);
            payload = editor_test::read_text_file(directory / "examples" / examples::archive_name(pack));
            text = editor_test::read_text_file(directory / "examples/catalogue.json");
            replace_once(text, "\"tag\": \"" + pack.tag + "\"", "\"tag\": \"v0.1.0-dev\"");
            editor_test::write_file_with_folders(manifest, text);
            for (const auto &file : pack.files) {
                if (file.bundled) {
                    editor_test::write_file_with_folders(
                      engine / "starter" / file.path, editor_test::read_text_file(directory / "starter" / file.path)
                    );
                }
            }
        }

        examples::source good() const {
            return [this](const std::string &, examples::receiver &out) {
                return examples::response{out.append(payload) ? 200 : 400, {}};
            };
        }

        void local() {
            replace_once(text, "\"tag\": \"v0.1.0-dev\"", "\"tag\": \"\"");
            editor_test::write_file_with_folders(manifest, text);
            editor_test::write_file_with_folders(engine / "examples" / examples::archive_name(pack), payload);
        }

        void check_clean() const {
            CHECK_FALSE(std::filesystem::exists(store / pack.digest));
            CHECK_FALSE(std::filesystem::exists(store / (pack.digest + ".partial")));
            CHECK_FALSE(std::filesystem::exists(store / (pack.digest + ".lock")));
        }
    };

    const example_pack &row(const example_packs &service) {
        REQUIRE(service.entries().size() == 1);
        return service.entries().front();
    }

    void finish(example_packs &service) {
        REQUIRE(editor_test::step_until([&]() { service.tick(); }, [&]() {
            return row(service).state != example_state::DOWNLOADING;
        }));
    }

    void install_grid(example_packs &service) {
        CONJURE_REQUIRE_OK(service.download(GRID));
        finish(service);
        REQUIRE_MESSAGE(row(service).state == example_state::INSTALLED, row(service).error);
    }

    class limited_space final : public core::vfs::file_system {
        private:
            core::vfs::memory_file_system mFiles = {};

        public:
            std::stop_source *cancel = nullptr;
            usize limit = 1;
            usize written = 0;

            [[nodiscard]] core::result<std::vector<std::byte>> read_file(std::string_view path) override {
                return mFiles.read_file(path);
            }

            [[nodiscard]] core::result<void> write_file(
              std::string_view path,
              std::span<const std::byte> data
            ) override {
                if (written == limit) {
                    return core::make_error(core::error_code::IO_FAILURE, "No space left on device");
                }
                ++written;
                if (cancel) {
                    cancel->request_stop();
                }
                return mFiles.write_file(path, data);
            }

            [[nodiscard]] core::result<void> write_file_atomic(
              std::string_view path,
              std::span<const std::byte> data
            ) override {
                return mFiles.write_file_atomic(path, data);
            }

            [[nodiscard]] core::result<core::vfs::file_stat> stat(std::string_view path) override {
                return mFiles.stat(path);
            }

            [[nodiscard]] core::result<void> enumerate(
              std::string_view directory,
              core::vfs::enumerate_flags flags,
              const core::vfs::enumerate_callback &callback
            ) override {
                return mFiles.enumerate(directory, flags, callback);
            }

            [[nodiscard]] core::result<void> rename(std::string_view from, std::string_view to) override {
                return mFiles.rename(from, to);
            }

            [[nodiscard]] core::result<void> remove(std::string_view path) override {
                return mFiles.remove(path);
            }

            [[nodiscard]] core::result<void> create_directories(std::string_view path) override {
                return mFiles.create_directories(path);
            }

            [[nodiscard]] core::result<std::unique_ptr<core::vfs::file>> open_read(std::string_view path) override {
                return mFiles.open_read(path);
            }
    };

    core::json::document create(const std::filesystem::path &path) {
        return core::json::object({{"path", path.generic_string()}, {"name", "My Game"}, {"template", GRID}});
    }
}

TEST_SUITE("editor/example_packs") {
    TEST_CASE("examples - the release source is idle until clicked and only follows HTTPS release hosts") {
        fixture data = {};
        std::vector<std::string> urls = {};
        auto service = examples::open(data.engine, data.config, [&](const std::string &url, examples::receiver &out) {
            urls.push_back(url);
            if (urls.size() == 1) {
                return examples::response{302, "https://release-assets.githubusercontent.com/abc"};
            }
            return examples::response{out.append(data.payload) ? 200 : 400, {}};
        });
        CHECK(row(*service).name == "Grid Sweeper");
        CHECK(row(*service).picture == data.engine / "examples/grid-sweeper.jxl");
        CHECK(row(*service).bytes == data.payload.size());
        CHECK(row(*service).disabledReason.empty());
        service->refresh();
        service->tick();
        CHECK(urls.empty());
        CHECK_FALSE(std::filesystem::exists(data.store));
        install_grid(*service);
        REQUIRE(urls.size() == 2);
        CHECK(urls.front() == "https://github.com/Dozer90/Conjure-Engine/releases/download/v0.1.0-dev/"
              "Conjure-grid-sweeper.pack");
        CHECK(urls.back() == "https://release-assets.githubusercontent.com/abc");
        CHECK(row(*service).received == data.payload.size());
        CHECK(row(*service).error.empty());
    }

    TEST_CASE("examples - only an HTTP 200 body counts towards the archive and progress") {
        fixture data = {};
        std::atomic<u64> count{0};
        examples::receiver out{{}, count};
        data.pack.tag = "v0.1.0-dev";
        i32 status = 404;
        SUBCASE("large error page still reports server failure") {}
        SUBCASE("large redirect page followed by the real bytes") {
            status = 302;
        }
        usize requests = 0;
        const auto page = data.payload + "extra";
        const auto source = [&](const std::string &, examples::receiver &sink) {
            if (++requests == 1) {
                CHECK(sink.body(status, page) == page.size());
                CHECK(count.load() == 0);
                CHECK(sink.data.empty());
                CHECK_FALSE(sink.overflow);
                return examples::response{status, "https://release-assets.githubusercontent.com/pack"};
            }
            CHECK(sink.body(200, data.payload) == data.payload.size());
            return examples::response{200, {}};
        };
        const auto result = examples::transfer(data.engine, data.pack, source, out);
        if (status == 404) {
            REQUIRE_FALSE(result.has_value());
            CHECK(result.get_error().message() == "The example is unavailable on GitHub.");
            CHECK(requests == 1);
            CHECK(count.load() == 0);
        } else {
            CONJURE_REQUIRE_OK(result);
            CHECK(requests == 2);
            CHECK(count.load() == data.payload.size());
            CHECK(out.data == data.payload);
        }
    }

    TEST_CASE("examples - a foreign or insecure redirect is never contacted and a loop stops") {
        fixture data = {};
        std::string target = "https://github.com.example.org/trap";
        usize expected = 1;
        SUBCASE("lookalike") {}
        SUBCASE("user info") {
            target = "https://github.com@example.org/trap";
        }
        SUBCASE("downgrade") {
            target = "http://github.com/trap";
        }
        SUBCASE("loop") {
            target = "https://objects.githubusercontent.com/again";
            expected = 5;
        }
        usize calls = 0;
        auto service = examples::open(data.engine, data.config, [&](const std::string &, examples::receiver &) {
            ++calls;
            return examples::response{302, calls <= 5 ? target : ""};
        });
        CONJURE_REQUIRE_OK(service->download(GRID));
        finish(*service);
        CHECK(calls == expected);
        CHECK_FALSE(row(*service).error.empty());
        data.check_clean();
    }

    TEST_CASE("examples - no provider disables only a release and a missing local file stays offline") {
        fixture data = {};
        auto remote = examples::open(data.engine, data.config, {});
        CHECK(row(*remote).disabledReason.find("libcurl") != std::string::npos);
        CHECK_FALSE(remote->download(GRID).has_value());
        data.local();
        auto local = examples::open(data.engine, data.config, {});
        CHECK(row(*local).disabledReason.empty());
        install_grid(*local);
        CONJURE_REQUIRE_OK(local->uninstall(GRID));
        REQUIRE(std::filesystem::remove(data.engine / "examples" / examples::archive_name(data.pack)));
        auto missing = examples::open(data.engine, data.config, data.good());
        CHECK_FALSE(row(*missing).disabledReason.empty());
        CHECK_FALSE(missing->download(GRID).has_value());
        data.check_clean();
    }

    TEST_CASE("examples - a failed installation removes the files that it had already written") {
        fixture data = {};
        data.pack.tag = "v0.1.0-dev";
        REQUIRE(std::ranges::count(data.pack.files, false, &examples::part::bundled) > 1);
        auto &last = data.pack.files.back();
        REQUIRE_FALSE(last.bundled);
        last.digest.front() = last.digest.front() == '0' ? '1' : '0';
        std::atomic<u64> count{0};
        examples::receiver out{{}, count};
        std::filesystem::create_directories(data.store);
        const auto result = examples::install(data.engine, data.store, data.pack, data.good(), out);
        REQUIRE_FALSE(result.has_value());
        CHECK(result.get_error().message() == "A file in the example is damaged.");
        // The start screen would clear them later, but a failed click must not leave them until then.
        data.check_clean();
    }

    TEST_CASE("examples - no interrupted or corrupt download is published or retried") {
        fixture data = {};
        bool lost = false;
        bool extra = false;
        SUBCASE("truncated") {
            data.payload.pop_back();
        }
        SUBCASE("lost connection after receiving all bytes") {
            lost = true;
        }
        SUBCASE("extra bytes never enter the buffer") {
            extra = true;
        }
        SUBCASE("archive digest despite valid individual files") {
            const auto old = data.pack.digest;
            data.pack.digest.front() = old.front() == '0' ? '1' : '0';
            replace_once(data.text, old, data.pack.digest);
            editor_test::write_file_with_folders(data.manifest, data.text);
        }
        SUBCASE("last file digest even though the archive matches") {
            const auto &file = data.pack.files.back();
            REQUIRE_FALSE(file.bundled);
            const auto offset = data.text.rfind(file.digest);
            REQUIRE(offset != std::string::npos);
            data.text[offset] = data.text[offset] == '0' ? '1' : '0';
            editor_test::write_file_with_folders(data.manifest, data.text);
        }
        usize calls = 0;
        bool accepted = false;
        auto service = examples::open(data.engine, data.config, [&](
          const std::string &, examples::receiver &out
        ) -> core::result<examples::response> {
            ++calls;
            accepted = out.append(data.payload);
            if (extra) {
                accepted = out.append("x");
            }
            if (lost) {
                return core::make_error(core::error_code::IO_FAILURE, "connection lost");
            }
            return examples::response{200, {}};
        });
        CONJURE_REQUIRE_OK(service->download(GRID));
        finish(*service);
        service->tick();
        service->refresh();
        CHECK(accepted == !extra);
        CHECK(calls == 1);
        CHECK(row(*service).state == example_state::AVAILABLE);
        CHECK_FALSE(row(*service).error.empty());
        data.check_clean();
    }

    TEST_CASE("examples - a local archive with the right length still needs a valid digest") {
        fixture data = {};
        data.payload.back() ^= 1;
        data.local();
        auto service = examples::open(data.engine, data.config, {});
        CONJURE_REQUIRE_OK(service->download(GRID));
        finish(*service);
        CHECK(row(*service).error == "The download is incomplete or damaged.");
        data.check_clean();
    }

    TEST_CASE("examples - reject unsafe paths and conflicting entries before offering a download") {
        fixture data = {};
        const auto &path = data.pack.files[1].path;
        REQUIRE(path.starts_with("assets/"));
        SUBCASE("escape the root") {
            replace_once(data.text, path, "assets/../outside");
            replace_once(data.text, path + ".meta", "assets/../outside.meta");
        }
        SUBCASE("backslash") {
            replace_once(data.text, path, R"(assets/..\\outside)");
        }
        SUBCASE("two entries for one file") {
            const auto &file = data.pack.files[3];
            replace_once(data.text, path, file.path);
            replace_once(data.text, path + ".meta", file.path + ".meta");
        }
        SUBCASE("case twins") {
            replace_once(data.text, path, "assets/collision");
            replace_once(data.text, path + ".meta", "assets/collision.meta");
            replace_once(data.text, data.pack.files[3].path, "assets/COLLISION");
            replace_once(data.text, data.pack.files[3].path + ".meta", "assets/COLLISION.meta");
        }
        SUBCASE("missing requirement") {
            replace_once(data.text, "\"requires\": []", "\"requires\": [\"missing\"]");
        }
        SUBCASE("oversize") {
            replace_once(data.text, std::to_string(data.payload.size()), "9999999999");
        }
        editor_test::write_file_with_folders(data.manifest, data.text);
        CHECK_FALSE(examples::catalogue(data.engine).has_value());
        auto service = examples::open(data.engine, data.config, data.good());
        CHECK_FALSE(service->download(GRID).has_value());
        data.check_clean();
    }

    TEST_CASE("examples - cancellation and shutdown join a waiting transfer without leaving any files") {
        fixture data = {};
        const auto main = std::this_thread::get_id();
        std::atomic<bool> started{false};
        bool sawStop = false;
        bool offMain = false;
        auto service = examples::open(data.engine, data.config, [&](const std::string &, examples::receiver &out) {
            offMain = std::this_thread::get_id() != main;
            std::mutex mutex = {};
            std::unique_lock guard(mutex);
            std::condition_variable_any waiting = {};
            (void) out.append("a");
            started.store(true);
            (void) waiting.wait_for(guard, out.stop, std::chrono::seconds(15), []() { return false; });
            sawStop = out.stop.stop_requested();
            return examples::response{200, {}};
        });
        CONJURE_REQUIRE_OK(service->download(GRID));
        REQUIRE(editor_test::step_until([&]() { service->tick(); }, [&]() { return started.load(); }));
        service->tick();
        REQUIRE(row(*service).state == example_state::DOWNLOADING);
        CHECK(row(*service).received == 1);
        CHECK_FALSE(service->download(GRID).has_value());
        SUBCASE("click Cancel") {
            service->cancel(GRID);
            finish(*service);
            CHECK(row(*service).error == "Download cancelled.");
        }
        SUBCASE("close editor") {
            service.reset();
        }
        CHECK(sawStop);
        CHECK(offMain);
        data.check_clean();
    }

    TEST_CASE("examples - cancellation before or after receiving bytes never publishes the game") {
        fixture data = {};
        std::stop_source stop = {};
        usize calls = 0;
        usize expected = 0;
        SUBCASE("before sending") {
            stop.request_stop();
        }
        SUBCASE("at the last byte") {
            expected = 1;
        }
        REQUIRE(std::filesystem::create_directories(data.store));
        std::atomic<u64> count{0};
        examples::receiver out{stop.get_token(), count};
        data.pack.tag = "v0.1.0-dev";
        examples::source source = [&](const std::string &url, examples::receiver &target) {
            ++calls;
            const auto reply = data.good()(url, target);
            stop.request_stop();
            return reply;
        };
        CHECK_FALSE(examples::install(data.engine, data.store, data.pack, source, out).has_value());
        CHECK(calls == expected);
        data.check_clean();
    }

    TEST_CASE("examples - a full disk or cancellation while splitting the archive stops at the first failed file") {
        fixture data = {};
        std::stop_source stop = {};
        limited_space disk = {};
        SUBCASE("disk full") {}
        SUBCASE("stop requested after the first write") {
            disk.cancel = &stop;
            disk.limit = data.pack.files.size();
        }
        const auto result = examples::unpack(disk, data.pack, data.payload, stop.get_token());
        REQUIRE_FALSE(result.has_value());
        CHECK(disk.written == 1);
        CHECK(result.get_error().message().find(disk.cancel ? "cancelled" : "free space") != std::string::npos);
    }

    TEST_CASE("project.create - unknown templates name all choices including installed examples") {
        editor_test::headless_editor editor = {};
        testing::temp_directory temporary = {};
        const auto root = temporary.path() / "Game";
        for (const auto *id : {"arena", "", "pictures.star"}) {
            auto args = create(root);
            args.set("template", id);
            const auto refused = editor.send("project.create", args);
            CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(refused.errorMessage ==
                  "args.template: expected simple, empty, game-2d, first-person, or an installed example");
            CHECK_FALSE(std::filesystem::exists(root));
        }
    }

    TEST_CASE("project.create - the legacy scene argument lists only the four built-in choices") {
        editor_test::headless_editor editor = {};
        testing::temp_directory temporary = {};
        const auto root = temporary.path() / "Game";
        const auto args = core::json::object({{"path", root.generic_string()}, {"name", "Game"}, {"scene", "arena"}});
        const auto refused = editor.send("project.create", args);
        CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(refused.errorMessage ==
              R"(args.scene: value "arena" is not one of ["simple","empty","game-2d","first-person"])");
        CHECK_FALSE(std::filesystem::exists(root));
    }

    TEST_CASE("examples - two editors share installs and an active project copy prevents uninstall") {
        fixture data = {};
        data.local();
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        context.set_user_config_directory(data.config);
        auto &other = context.examples();
        const auto revision = other.revision();
        REQUIRE(row(other).state == example_state::AVAILABLE);
        const auto destination = data.scratch.path() / "Game";
        const auto refusal = editor.send("project.create", create(destination));
        CHECK(refusal.errorMessage.find("Example Projects") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(destination));
        CHECK_FALSE(std::filesystem::exists(data.store));

        const auto pending = data.store / (data.pack.digest + ".partial");
        editor_test::write_file_with_folders(pending / "unfinished", "old");
        auto first = examples::open(data.engine, data.config, {});
        CHECK_FALSE(std::filesystem::exists(pending));
        install_grid(*first);
        REQUIRE(std::filesystem::is_directory(data.store / data.pack.digest));
        CHECK_FALSE(std::filesystem::exists(pending));
        for (const auto &file : data.pack.files) {
            CHECK(std::filesystem::exists(data.store / data.pack.digest / file.path) == !file.bundled);
        }
        other.refresh();
        REQUIRE(row(other).state == example_state::INSTALLED);
        CHECK(other.revision() > revision);
        const auto installed = other.revision();
        {
            std::vector<examples::lease> held = {};
            const auto selection = examples::for_creation(context, GRID, {}, held);
            CONJURE_REQUIRE_OK(selection);
            REQUIRE(held.size() == 1);
            first->refresh();
            CHECK_FALSE(row(*first).disabledReason.empty());
            CHECK_FALSE(first->uninstall(GRID).has_value());
            const auto *game = selection.value().find(GRID);
            REQUIRE(game != nullptr);
            CHECK(game->mainScene == data.pack.content.entries.front().mainScene);
        }
        first->refresh();
        CHECK(row(*first).disabledReason.empty());
        CONJURE_REQUIRE_OK(first->uninstall(GRID));
        other.refresh();
        CHECK(other.revision() > installed);
        CHECK(row(other).state == example_state::AVAILABLE);
        CHECK(editor.send("project.create", create(destination)).errorMessage.find("Example Projects") !=
              std::string::npos);
        CHECK_FALSE(std::filesystem::exists(destination));
        data.check_clean();
    }

    TEST_CASE("examples - an edited script or redirected folder is refused before project creation") {
        fixture data = {};
        data.local();
        auto service = examples::open(data.engine, data.config, {});
        install_grid(*service);
        const auto directory = data.store / data.pack.digest;
        const auto script = std::ranges::find_if(data.pack.files, [](const auto &file) {
            return file.path.starts_with("assets/scripts/Flight.") && !file.path.ends_with(".meta");
        });
        REQUIRE(script != data.pack.files.end());
        const auto target = data.scratch.path() / "Real Scripts";
        bool linked = false;
        SUBCASE("tampered script of the same length") {
            auto text = editor_test::read_text_file(directory / script->path);
            REQUIRE_FALSE(text.empty());
            text.back() ^= 1;
            editor_test::write_file_with_folders(directory / script->path, text);
        }
        SUBCASE("directory link with identical bytes") {
            const auto folder = (directory / script->path).parent_path();
            std::filesystem::rename(folder, target);
            const auto error = testing::link_folder(target, folder);
            REQUIRE_MESSAGE(error.empty(), error);
            linked = true;
        }
        editor_test::headless_editor editor = {};
        editor.context().set_user_config_directory(data.config);
        const auto &settings = editor.context();
        const auto refreshed = starter::read(settings);
        CONJURE_REQUIRE_OK(refreshed);
        REQUIRE(refreshed.value().find(GRID) != nullptr);
        CHECK_FALSE(refreshed.value().find(GRID)->problem.empty());
        const auto destination = data.scratch.path() / "Unsafe";
        const auto reply = editor.send("project.create", create(destination));
        CHECK(reply.errorMessage.find("Damaged example") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(destination));
        CONJURE_REQUIRE_OK(service->uninstall(GRID));
        if (linked) {
            CHECK(std::filesystem::exists(target / std::filesystem::path(script->path).filename()));
        }
    }

    TEST_CASE("examples - installed subgroups and the Cell dependency join the ordinary starter choices") {
        fixture data = {};
        data.local();
        auto service = examples::open(data.engine, data.config, {});
        install_grid(*service);
        editor_test::headless_editor editor = {};
        editor.context().set_user_config_directory(data.config);
        const auto loaded = starter::read(editor.context());
        CONJURE_REQUIRE_OK(loaded);
        const auto &all = loaded.value();
        REQUIRE(all.find("first-person") != nullptr);
        REQUIRE(all.find("game-2d") != nullptr);
        REQUIRE(all.find(GRID) != nullptr);
        const auto *cell = all.find(CELL);
        REQUIRE(cell != nullptr);
        CHECK(cell->pack == "Grid Sweeper");
        CHECK(cell->subgroups == std::vector<std::string>{"Prefabs"});
        REQUIRE(all.find(RELAY) != nullptr);
        CHECK(all.find(RELAY)->subgroups == std::vector<std::string>{"Pictures"});
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        const auto needs = all.required_by({}, {std::string(CELL)});
        REQUIRE(needs.size() == 1);
        REQUIRE(needs.contains(RELAY));
        CHECK(needs.at(std::string(RELAY)) == "Cell");
        const auto destination = data.scratch.path() / "One";
        const auto args = core::json::object({
          {"path", destination.generic_string()}, {"name", "One"}, {"template", "empty"},
          {"starter", core::json::array({CELL})}
        });
        (void) editor.ok("project.create", args);
        for (const auto &file : data.pack.files) {
            const auto &item = data.pack.content.entries[file.item].id;
            if (item == CELL || item == RELAY) {
                CHECK(editor_test::read_text_file(destination / file.path) ==
                      editor_test::read_text_file(data.store / data.pack.digest / file.path));
            }
            if (item == "grid-sweeper.pictures.dishes") {
                CHECK_FALSE(std::filesystem::exists(destination / file.path));
            }
        }
#endif
#if !defined(CONJURE_WITH_SCRIPTING) || !CONJURE_WITH_SCRIPTING
        CHECK(all.find(GRID)->problem.find("scripting") != std::string::npos);
        CHECK_FALSE(editor.send("project.create", create(data.scratch.path() / "Full")).errorMessage.empty());
#elif defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER && defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        CHECK(all.required_by(GRID, {}).size() == 20);
#endif
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER && defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
#if defined(CONJURE_EDITOR_TEST_HAS_BINDINGS)
    TEST_CASE("examples - a fresh project opens compiles and plays after uninstall [dotnet][slow]"
      * doctest::timeout(900)) {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        REQUIRE(editor_test::dotnet_available());
        fixture data = {};
        data.local();
        editor_test::headless_editor_options options = {};
        options.dotnetHost = true;
        editor_test::headless_editor editor(options);
        auto service = examples::open(data.engine, editor.context().user_config_directory(), {});
        install_grid(*service);
        const auto folder = data.scratch.path() / "Mine";
        auto args = create(folder);
        args.set("starter", core::json::array({"sounds.jump"}));
        const auto created = editor.ok("project.create", args);
        CHECK(created.root()["trust"].as_string() == "session");
        CONJURE_REQUIRE_OK(service->uninstall(GRID));
        for (const auto &file : data.pack.files) {
            if (file.item != 0) {
                const auto contents = editor_test::read_text_file(folder / file.path);
                CHECK(core::hash::sha256(std::as_bytes(std::span(contents))) == file.digest);
            }
        }
        const auto game = core::json::document::parse(editor_test::read_text_file(folder / "My Game.cnjr"));
        CONJURE_REQUIRE_OK(game);
        const auto &scene = data.pack.content.entries.front().mainScene;
        CHECK(game.value().root()["name"].as_string() == "My Game");
        CHECK(game.value().root()["startup_scene"].as_string() == scene);
        (void) editor.ok("project.open", core::json::object({{"path", folder.generic_string()}, {"discard", true}}));
        editor.pump();
        REQUIRE(editor_test::pump_until(editor, [&]() { return !editor.context().imports().running(); }));
        editor.context().set_dotnet_executable("dotnet");
        const auto build = editor.ok("script.compile");
        REQUIRE(build.root()["succeeded"].as_bool());
        REQUIRE(build.root()["diagnostics"].is_array());
        for (const auto item : build.root()["diagnostics"]) {
            CHECK(item["severity"].as_string() != "warning");
        }
        (void) editor.ok("script.reload");
        (void) editor.ok("scene.open", core::json::object({{"path", "assets://" + scene}}));
        (void) editor.ok("play.start", core::json::object({{"requireScripts", true}}));
        editor.pump(3);
        CHECK(editor.context().play().state() == play_state::PLAYING);
        (void) editor.ok("play.stop");
    }
#endif
#endif
}
