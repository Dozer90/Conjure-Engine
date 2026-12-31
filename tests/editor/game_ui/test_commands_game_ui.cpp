#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "conjure/testing/log_capture.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/json/document.h"
#include "conjure/core/executable_path.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/types.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/event_broadcaster.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/project.h"
#include "conjure/scene/scene.h"
#include "conjure/ui/ui_document.h"
#include "conjure/ui/ui_runtime.h"
#include "editor/core/commands/command_support.h"
#include "editor/core/game_ui/game_ui_codegen.h"

#if CONJURE_PLATFORM_WINDOWS
    #include <Windows.h>

    #include <AclAPI.h>
#endif

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// ui.create, ui.get, ui.edit, ui.registry.edit and ui.generate (docs/design/19_ui_system.md 20.1).

using namespace conjure;
using namespace conjure::editor;

namespace {

#if CONJURE_PLATFORM_WINDOWS
    // Redo creates a file that no longer exists. Refuse only creation in its private scratch folder,
    // leaving the directory readable so the ownership check sees that the destination is still free.
    class block_creation {
        private:
            std::wstring mFolder = {};
            PSECURITY_DESCRIPTOR mDescriptor = nullptr;
            PACL mOriginal = nullptr;
            PACL mBlocked = nullptr;

        public:
            explicit block_creation(const std::filesystem::path &file) :
                mFolder(file.parent_path().native()) {
                PSID owner = nullptr;
                const SECURITY_INFORMATION query = OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION;
                REQUIRE(GetNamedSecurityInfoW(
                  mFolder.data(), SE_FILE_OBJECT, query, &owner, nullptr, &mOriginal, nullptr, &mDescriptor
                ) == ERROR_SUCCESS);
                EXPLICIT_ACCESSW entry = {};
                entry.grfAccessPermissions = FILE_ADD_FILE;
                entry.grfAccessMode = DENY_ACCESS;
                BuildTrusteeWithSidW(&entry.Trustee, owner);
                REQUIRE(SetEntriesInAclW(1, &entry, mOriginal, &mBlocked) == ERROR_SUCCESS);
                REQUIRE(SetNamedSecurityInfoW(
                  mFolder.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, mBlocked, nullptr
                ) == ERROR_SUCCESS);
            }

            ~block_creation() {
                SetNamedSecurityInfoW(
                  mFolder.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, mOriginal, nullptr
                );
                LocalFree(mBlocked);
                LocalFree(mDescriptor);
            }

            block_creation(const block_creation &) = delete;
            block_creation &operator=(const block_creation &) = delete;
    };
#endif

    constexpr std::string_view ENGINE_FONT = "engine://fonts/inter/inter.font.json";
    constexpr std::string_view FIRST_REGISTRY = "assets://ui/project.uiregistry.json";

    core::json::document set_registration(std::string_view name, std::string_view asset = "assets://ui/hud.ui.json") {
        return core::json::object({{"op", "set_instance"}, {"name", name}, {"asset", asset}});
    }

    core::json::document remove_registration(std::string_view name) {
        return core::json::object({{"op", "remove_instance"}, {"name", name}});
    }

    core::json::document read_registrations(editor_test::headless_editor &editor) {
        const auto path = editor.context().project()->description().ui.registry;
        const auto text = editor.context().filesystem().read_text_file(path);
        CONJURE_REQUIRE_OK(text);
        const auto parsed = core::json::document::parse(text.value());
        CONJURE_REQUIRE_OK(parsed);
        return core::json::document::from_value(parsed->root()["instances"]);
    }

    // The managed references of the game template's Game.csproj, as a project made before the UI module has them.
    constexpr std::string_view GAME_PROJECT = "<Project Sdk=\"Microsoft.NET.Sdk\">\r\n"
                                              "  <PropertyGroup>\r\n"
                                              "    <RootNamespace>Arena</RootNamespace>\r\n"
                                              "  </PropertyGroup>\r\n"
                                              "  <ItemGroup>\r\n"
                                              "    <Reference Include=\"Conjure.Managed\">\r\n"
                                              "      <HintPath>$(ConjureManagedDir)/Conjure.Managed.dll</HintPath>\r\n"
                                              "      <Private>false</Private>\r\n"
                                              "    </Reference>\r\n"
                                              "  </ItemGroup>\r\n"
                                              "</Project>\r\n";

    void write_file(const std::filesystem::path &path, std::string_view text) {
        std::error_code ignored = {};
        std::filesystem::create_directories(path.parent_path(), ignored);
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        REQUIRE(output.is_open());
        output << text;
    }

    // A direct write has no asset.imported event. Have a second writer act on disk as the editor
    // reads the new sidecar for its history guard, after the database finished importing the file.
    class after_ui_import final : public core::vfs::file_system {
        private:
            core::vfs::file_system *&mSlot;
            core::vfs::file_system &mFiles;
            std::string mSource = {};
            std::string mSidecar = {};
            std::function<void()> mChange = {};
            bool mWritten = false;

        public:
            after_ui_import(editor_context &context, std::string_view path, std::function<void()> change) :
                mSlot(context.engine_context().filesystem),
                mFiles(context.filesystem()),
                mSource(path),
                mSidecar(mSource + ".meta"),
                mChange(std::move(change)) {
                mSlot = this;
            }

            ~after_ui_import() override {
                mSlot = &mFiles;
            }

        public:
            [[nodiscard]] core::result<std::vector<std::byte>> read_file(std::string_view path) override {
                auto bytes = mFiles.read_file(path);
                if (mWritten && path == mSidecar && bytes.has_value()) {
                    mWritten = false;
                    mChange();
                }
                return bytes;
            }

            [[nodiscard]] core::result<void> write_file_atomic(
              std::string_view path,
              std::span<const std::byte> data
            ) override {
                auto written = mFiles.write_file_atomic(path, data);
                if (path == mSource && written.has_value()) {
                    mWritten = true;
                }
                return written;
            }

            [[nodiscard]] core::result<void> write_file(
              std::string_view path,
              std::span<const std::byte> data
            ) override {
                return mFiles.write_file(path, data);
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

    void write_registration_screen(const std::filesystem::path &project) {
        write_file(
          project / "assets/ui/hud.ui.json",
          R"({"format":"conjure.ui","version":1,"kind":"SCREEN","nextNodeId":2,"nextMemberId":1,)"
          R"("contract":{"name":"Hud","properties":[],"events":[]},"root":{"id":1,"type":"panel","name":"Root"}})"
        );
    }

    bool contains(std::string_view text, std::string_view part) {
        return text.find(part) != std::string_view::npos;
    }

    std::string revision_of(editor_test::headless_editor &editor, std::string_view path) {
        return std::string(editor.ok("ui.get", core::json::object({{"path", path}})).root()["revision"].as_string());
    }

    core::json::document tree_of(editor_test::headless_editor &editor, std::string_view path) {
        const core::json::document read = editor.ok("ui.get", core::json::object({{"path", path}}));
        return core::json::document::from_value(read.root()["tree"]);
    }

    core::json::document edit_args(std::string_view path, std::string_view revision, core::json::document ops) {
        return core::json::object({{"path", path}, {"expectedRevision", revision}, {"ops", ops}});
    }

    core::json::document add_ui_label(
      editor_test::headless_editor &editor,
      std::string_view current,
      std::string_view requested
    ) {
        const auto ops = core::json::document::parse(R"([
          {"op": "add_node", "parent": "Root", "node": {"type": "label", "name": "ScoreLabel"}}
        ])");
        CONJURE_REQUIRE_OK(ops);
        return edit_args(requested, revision_of(editor, current), ops.value());
    }

    void move_ui_document(editor_test::headless_editor &editor) {
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto dir = editor.project_directory() / "assets" / "ui";
        std::error_code error = {};
        std::filesystem::rename(dir / "hud.ui.json", dir / "moved.ui.json", error);
        REQUIRE_FALSE(error);
        std::filesystem::rename(dir / "hud.ui.json.meta", dir / "moved.ui.json.meta", error);
        REQUIRE_FALSE(error);
        const auto moved = database.add_file("assets://ui/moved.ui.json");
        CONJURE_REQUIRE_OK(moved);
    }
}

TEST_SUITE("editor/game_ui/commands") {

    TEST_CASE("ui.create - the first document writes the registry and the default font, and undo takes them back") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        const std::filesystem::path root = editor.project_directory();
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);

        const core::json::document created = editor.ok(
          "ui.create",
          core::json::object({{"path", "ui/gameplay_hud"}, {"kind", "SCREEN"}})
        );

        CHECK(created.root()["path"].as_string() == "assets://ui/gameplay_hud.ui.json");
        CHECK(created.root()["contract"].as_string() == "GameplayHud");
        CHECK(created.root()["registry"].as_string() == FIRST_REGISTRY);
        CHECK(created.root()["registryCreated"].as_bool());
        CHECK(created.root()["defaultFont"].as_string() == ENGINE_FONT);
        const std::string text = editor_test::read_text_file(root / "assets" / "ui" / "gameplay_hud.ui.json");
        CHECK(contains(text, "\"name\": \"GameplayHud\""));
        CHECK(contains(editor_test::read_text_file(root / "assets" / "ui" / "project.uiregistry.json"), "instances"));
        const engine::project_description &description = editor.context().project()->description();
        CHECK(description.ui.registry == FIRST_REGISTRY);
        CHECK(description.ui.defaultFont == ENGINE_FONT);
        CHECK(contains(editor_test::read_text_file(root / "project.cnjr"), ENGINE_FONT));
        CHECK(created.root()["documentRevision"].as_string() == revision_of(editor, "ui/gameplay_hud.ui.json"));

        (void) editor.ok("history.undo");
        const editor_test::editor_snapshot undone = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(undone == before, editor_test::describe_difference(before, undone));
        CHECK(editor.context().project()->description().ui.registry.empty());

        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(root / "assets" / "ui" / "gameplay_hud.ui.json") == text);
        CHECK(editor.context().project()->description().ui.defaultFont == ENGINE_FONT);
    }

    TEST_CASE("ui.create - choosing a new start screen replaces the old one in the same Undo") {
        editor_test::headless_editor editor = {};
        auto args = core::json::object({{"path", "ui/hud"}, {"kind", "SCREEN"}, {"showOnStart", true}});
        CHECK_FALSE(editor.send("ui.create", args).ok);
        args.set("register", true);
        (void) editor.ok("ui.create", args);
        const auto file = editor.project_directory() / "assets/ui/project.uiregistry.json";
        const auto before = editor_test::read_text_file(file);
        const auto original = core::json::document::parse(before);
        CONJURE_REQUIRE_OK(original);
        CHECK(original->root()["startScreen"].as_string() == "Hud");
        const auto count = editor.context().undo().size();
        args.set("path", "ui/menu");
        (void) editor.ok("ui.create", args);
        CHECK(editor.context().undo().size() == count + 1);
        const auto after = editor_test::read_text_file(file);
        const auto updated = core::json::document::parse(after);
        CONJURE_REQUIRE_OK(updated);
        CHECK(updated->root()["startScreen"].as_string() == "Menu");
        CHECK(updated->root()["instances"].size() == 2);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == before);
        CHECK_FALSE(std::filesystem::exists(file.parent_path() / "menu.ui.json"));
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(file) == after);
        CHECK(std::filesystem::exists(file.parent_path() / "menu.ui.json"));
    }

    TEST_CASE("ui.registry.edit - the start screen follows a rename and clears on removal with one Undo each") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("ui.create", core::json::object({
          {"path", "ui/hud"}, {"kind", "SCREEN"}, {"register", true}, {"showOnStart", true}
        }));
        const auto file = editor.project_directory() / "assets/ui/project.uiregistry.json";
        const auto before = editor_test::read_text_file(file);
        const auto rename = core::json::object({{"op", "rename_instance"}, {"name", "Hud"}, {"newName", "Score"}});
        (void) editor.ok("ui.registry.edit", rename);
        const auto renamed = editor_test::read_text_file(file);
        const auto changed = core::json::document::parse(renamed);
        CONJURE_REQUIRE_OK(changed);
        CHECK(changed->root()["instances"][0]["name"].as_string() == "Score");
        CHECK(changed->root()["startScreen"].as_string() == "Score");
        (void) editor.ok("ui.registry.edit", remove_registration("Score"));
        const auto empty = core::json::document::parse(editor_test::read_text_file(file));
        CONJURE_REQUIRE_OK(empty);
        CHECK_FALSE(empty->root().contains("startScreen"));
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == renamed);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == before);
    }

    TEST_CASE("ui.registry.edit - a stale choice or a non-screen leaves files and history alone") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("ui.create", core::json::object({
          {"path", "ui/hud"}, {"kind", "SCREEN"}, {"register", true}
        }));
        const auto file = editor.project_directory() / "assets/ui/project.uiregistry.json";
        const auto before = editor_test::read_text_file(file);
        const auto count = editor.context().undo().size();
        auto args = core::json::object({{"op", "set_start_screen"}, {"name", "Missing"}});
        CHECK_FALSE(editor.send("ui.registry.edit", args).ok);
        args.set("name", "Hud");
        args.set("expectedRevision", "old");
        const auto stale = editor.send("ui.registry.edit", args);
        CHECK_FALSE(stale.ok);
        CHECK(stale.errorCode == protocol_error_code::STALE_STATE);
        args.erase("expectedRevision");
        for (const auto *kind : {"WIDGET", "MODAL", "OVERLAY"}) {
            write_file(file.parent_path() / "hud.ui.json", core::json::object({{"kind", kind}}).to_string());
            CHECK_FALSE(editor.send("ui.registry.edit", args).ok);
        }
        CHECK(editor_test::read_text_file(file) == before);
        CHECK(editor.context().undo().size() == count);
    }

    TEST_CASE("ui.registry.edit - change one entry in place, remove it and undo both edits exactly") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("ui.create", core::json::object({{"path", "ui/hud"}, {"kind", "SCREEN"}}));
        (void) editor.ok("ui.create", core::json::object({{"path", "ui/map"}, {"kind", "SCREEN"}}));
        REQUIRE(read_registrations(editor).root().size() == 0);
        const auto file = editor.project_directory() / "assets/ui/project.uiregistry.json";
        const std::string previous =
          R"({"format":"conjure.ui_registry","version":1,"instances":[)"
          R"({"name":"Hud","asset":"assets://ui/hud.ui.json"},)"
          R"({"name":"Map","asset":"assets://ui/hud.ui.json"},)"
          R"({"name":"hud","asset":"assets://ui/hud.ui.json","create":"STARTUP"}]})";
        write_file(file, previous);
        const auto original = read_registrations(editor);
        const auto count = editor.context().undo().size();
        auto update = set_registration("Map", "assets://ui/map.ui.json");
        update.set("create", "STARTUP");
        const auto changed = editor.ok("ui.registry.edit", update);
        CHECK(changed.root()["changed"].as_bool());
        CHECK(changed.root()["name"].as_string() == "Map");
        CHECK(changed.root()["path"].as_string() == FIRST_REGISTRY);
        REQUIRE_FALSE(changed.root()["registryRevision"].as_string().empty());
        const auto updated = read_registrations(editor);
        REQUIRE(updated.root().size() == 3);
        CHECK(updated.root()[0] == original.root()[0]);
        CHECK(updated.root()[1]["name"].as_string() == "Map");
        CHECK(updated.root()[1]["asset"].as_string() == "assets://ui/map.ui.json");
        CHECK(updated.root()[1]["create"].as_string() == "STARTUP");
        CHECK(updated.root()[2] == original.root()[2]);
        const std::string saved = editor_test::read_text_file(file);
        update.set("expectedRevision", changed.root()["registryRevision"]);
        CHECK_FALSE(editor.ok("ui.registry.edit", update).root()["changed"].as_bool());
        CHECK(editor.context().undo().size() == count + 1);
        const auto erased = editor.ok("ui.registry.edit", remove_registration("Map"));
        CHECK(erased.root()["changed"].as_bool());
        CHECK(editor.context().undo().size() == count + 2);
        const auto remaining = read_registrations(editor);
        REQUIRE(remaining.root().size() == 2);
        CHECK(remaining.root()[0] == original.root()[0]);
        CHECK(remaining.root()[1] == original.root()[2]);
        const auto stale = editor.send("ui.registry.edit", update);
        CHECK(stale.errorCode == protocol_error_code::STALE_STATE);
        CHECK(stale.errorDetails.root()["revision"] == erased.root()["registryRevision"]);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == saved);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == previous);
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(file) == saved);
        (void) editor.ok("history.redo");
        CHECK(read_registrations(editor) == remaining);
    }

    TEST_CASE("ui.registry.edit - making the registry and linking it to the project is one file edit") {
        editor_test::headless_editor_options options = {};
        options.beforeStart = write_registration_screen;
        bool configured = false;
        SUBCASE("choose a first registry and font") {}
        SUBCASE("honour a custom path and an intentionally empty font") {
            options.extraProjectJson = R"("ui":{"registry":"assets://custom.uiregistry.json"})";
            configured = true;
        }
        editor_test::headless_editor editor(options);
        const auto file = editor.project_directory() / "project.cnjr";
        const auto project = editor_test::read_text_file(file);
        const auto before = editor_test::capture_snapshot(editor);
        const auto path = configured ? "assets://custom.uiregistry.json" : FIRST_REGISTRY;
        CHECK_FALSE(editor.send("ui.registry.edit", remove_registration("PlayHud")).ok);
        CHECK(editor_test::capture_snapshot(editor) == before);
        const auto made = editor.ok("ui.registry.edit", set_registration("PlayHud"));
        CHECK(made.root()["path"].as_string() == path);
        const auto &uiSettings = editor.context().project()->description().ui;
        CHECK(uiSettings.registry == path);
        CHECK(uiSettings.defaultFont == (configured ? "" : ENGINE_FONT));
        const auto entries = read_registrations(editor);
        REQUIRE(entries.root().size() == 1);
        CHECK(entries.root()[0]["name"].as_string() == "PlayHud");
        CHECK(entries.root()[0]["create"].as_string() == "STARTUP");
        const auto id = editor.context().asset_database()->find_by_path(path);
        REQUIRE(id.has_value());
        (void) editor.ok("history.undo");
        CHECK(editor_test::capture_snapshot(editor) == before);
        CHECK(editor_test::read_text_file(file) == project);
        (void) editor.ok("history.redo");
        CHECK(editor.context().asset_database()->find_by_path(path) == id);
        CHECK(read_registrations(editor) == entries);
        (void) editor.ok("ui.registry.edit", remove_registration("PlayHud"));
        CHECK(read_registrations(editor).root().size() == 0);
        CHECK(editor.context().asset_database()->find_by_path(path) == id);
    }

    TEST_CASE("ui.registry.edit - a missing registry never takes over a stray sidecar") {
        editor_test::headless_editor_options options = {};
        options.beforeStart = write_registration_screen;
        editor_test::headless_editor editor(options);
        const auto root = editor.project_directory();
        const auto sidecar = root / "assets/ui/project.uiregistry.json.meta";
        write_file(sidecar, "outside");
        const auto project = editor_test::read_text_file(root / "project.cnjr");
        const auto count = editor.context().undo().size();
        SUBCASE("set a registration") {
            CHECK_FALSE(editor.send("ui.registry.edit", set_registration("Status")).ok);
        }
        SUBCASE("register a new screen") {
            const auto args = core::json::object({{"path", "ui/pause"}, {"kind", "SCREEN"}, {"register", true}});
            CHECK_FALSE(editor.send("ui.create", args).ok);
            CHECK_FALSE(std::filesystem::exists(root / "assets/ui/pause.ui.json"));
        }
        CHECK_FALSE(std::filesystem::exists(root / "assets/ui/project.uiregistry.json"));
        CHECK(editor_test::read_text_file(sidecar) == "outside");
        CHECK(editor_test::read_text_file(root / "project.cnjr") == project);
        CHECK(editor.context().undo().size() == count);
    }

    TEST_CASE("ui.registry.edit - a settings change during registry import wins on creation and Redo") {
        editor_test::headless_editor_options options = {};
        options.beforeStart = write_registration_screen;
        editor_test::headless_editor editor(options);
        const auto args = set_registration("Status");
        const auto root = editor.project_directory();
        const auto project = root / "project.cnjr";
        auto outside = editor.context().project()->to_json();
        REQUIRE(outside.set_pointer("/ui/registry", "assets://ui/other.uiregistry.json"));
        bool redo = false;
        SUBCASE("first creation") {}
        SUBCASE("Redo") {
            (void) editor.ok("ui.registry.edit", args);
            (void) editor.ok("history.undo");
            redo = true;
        }
        bool wrote = false;
        const auto change = [&]() {
            wrote = true;
            write_file(project, outside.to_string());
        };
        protocol_response response = {};
        if (redo) {
            auto &events = editor.context().events();
            const u32 listener = events.register_client([&](const protocol_event &event) {
                if (!wrote && event.name == "asset.imported" &&
                  event.data.root()["path"].as_string() == FIRST_REGISTRY) {
                    change();
                }
            });
            response = editor.send("history.redo");
            events.unregister_client(listener);
        } else {
            after_ui_import files(editor.context(), FIRST_REGISTRY, change);
            response = editor.send("ui.registry.edit", args);
        }
        REQUIRE(wrote);
        CHECK_FALSE(response.ok);
        CHECK(contains(response.errorMessage, "project.cnjr"));
        CHECK(editor_test::read_text_file(project) == outside.to_string());
        CHECK(editor.context().project()->description().ui.registry.empty());
        CHECK_FALSE(std::filesystem::exists(root / "assets/ui/project.uiregistry.json"));
        CHECK_FALSE(std::filesystem::exists(root / "assets/ui/project.uiregistry.json.meta"));
        CHECK(std::filesystem::is_regular_file(root / "assets/ui/hud.ui.json"));
    }

    TEST_CASE("ui.registry.edit - reader diagnostics and missing screens leave source and history untouched") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("ui.create", core::json::object({{"path", "ui/hud"}, {"kind", "SCREEN"}}));
        const auto file = editor.project_directory() / "assets/ui/project.uiregistry.json";
        const auto count = editor.context().undo().size();
        auto args = set_registration("Score");
        std::string_view code = "UI_SCHEMA";
        SUBCASE("unknown root key") {
            write_file(file, R"({"format":"conjure.ui_registry","version":1,"instances":[],"future":false})");
        }
        SUBCASE("unknown member on the entry being set") {
            write_file(file, R"({"format":"conjure.ui_registry","version":1,"instances":[)"
              R"({"name":"Score","asset":"assets://ui/hud.ui.json","future":{"version":3}}]})");
        }
        SUBCASE("duplicate names on disk") {
            write_file(file, R"({"format":"conjure.ui_registry","version":1,"instances":[)"
              R"({"name":"A","asset":"assets://ui/hud.ui.json"},{"name":"A","asset":"assets://ui/hud.ui.json"}]})");
            code = "UI_DUPLICATE_NAME";
        }
        SUBCASE("manual creation") {
            args.set("create", "MANUAL");
            code = "UI_NOT_YET_SUPPORTED";
        }
        SUBCASE("invalid name") {
            args.set("name", "class");
            code = "UI_REGISTRATION_NAME_INVALID";
        }
        SUBCASE("invalid path") {
            args.set("asset", "../hud");
            code = "UI_ASSET_PATH_INVALID";
        }
        SUBCASE("missing document") {
            args.set("asset", "assets://ui/gone.ui.json");
            code = "UI_ASSET_NOT_FOUND";
        }
        const std::string before = editor_test::read_text_file(file);
        const auto response = editor.send("ui.registry.edit", args);
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(response.errorDetails.root()["diagnostics"][0]["code"].as_string() == code);
        CHECK(editor_test::read_text_file(file) == before);
        CHECK(editor.context().undo().size() == count);
    }

    TEST_CASE("ui.registry.edit - a refusal names every missing screen and leaves all files alone") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("ui.create", core::json::object({{"path", "ui/hud"}, {"kind", "SCREEN"}}));
        const auto file = editor.project_directory() / "assets/ui/project.uiregistry.json";
        write_file(file, R"({"format":"conjure.ui_registry","version":1,"instances":[)"
          R"({"name":"Status","asset":"assets://ui/old.ui.json"},)"
          R"({"name":"Flight","asset":"assets://ui/hud.ui.json"},)"
          R"({"name":"Score","asset":"assets://ui/lost.ui.json","create":"STARTUP"}]})");
        const auto before = editor_test::capture_snapshot(editor);
        const auto count = editor.context().undo().size();
        std::string_view command = "ui.registry.edit";
        auto args = set_registration("Extra");
        SUBCASE("register an existing screen") {}
        SUBCASE("register a new screen") {
            command = "ui.create";
            args = core::json::object({{"path", "ui/map"}, {"kind", "SCREEN"}, {"register", true}});
        }
        const auto response = editor.send(command, args);
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::INVALID_ARGS);
        const auto diagnostics = response.errorDetails.root()["diagnostics"];
        REQUIRE(diagnostics.size() == 2);
        CHECK(diagnostics[0]["pointer"].as_string() == "/instances/0/asset");
        CHECK(diagnostics[1]["pointer"].as_string() == "/instances/2/asset");
        for (const auto item : diagnostics) {
            CHECK(item["code"].as_string() == "UI_ASSET_NOT_FOUND");
            const auto message = item["message"].as_string();
            CHECK(contains(response.errorMessage, message));
            const bool first = item["pointer"].as_string() == "/instances/0/asset";
            CHECK(contains(message, first ? "Status" : "Score"));
            CHECK(contains(message, first ? "assets://ui/old.ui.json" : "assets://ui/lost.ui.json"));
        }
        CHECK(editor_test::capture_snapshot(editor) == before);
        CHECK(editor.context().undo().size() == count);
    }

    TEST_CASE("ui.create - register at startup is opt-in and never takes another screen's name") {
        editor_test::headless_editor editor = {};
        const auto before = editor_test::capture_snapshot(editor);
        const auto count = editor.context().undo().size();
        (void) editor.ok("ui.create", core::json::object({
          {"path", "ui/status"}, {"kind", "SCREEN"}, {"contract", "FlightHud"}, {"register", true}
        }));
        const auto first = read_registrations(editor);
        REQUIRE(first.root().size() == 1);
        CHECK(first.root()[0]["name"].as_string() == "FlightHud");
        CHECK(first.root()[0]["asset"].as_string() == "assets://ui/status.ui.json");
        CHECK(first.root()[0]["create"].as_string() == "STARTUP");
        CHECK(editor.context().undo().size() == count + 1);
        (void) editor.ok("history.undo");
        CHECK(editor_test::capture_snapshot(editor) == before);
        (void) editor.ok("history.redo");
        CHECK(read_registrations(editor) == first);
        (void) editor.ok("ui.create", core::json::object({
          {"path", "ui/extra"}, {"kind", "SCREEN"}, {"register", false}
        }));
        CHECK(read_registrations(editor) == first);
        (void) editor.ok("ui.registry.edit", set_registration("Pause", "assets://ui/status.ui.json"));
        const auto prior = editor_test::capture_snapshot(editor);
        const auto args = core::json::object({{"path", "ui/pause"}, {"kind", "SCREEN"}, {"register", true}});
        const auto collision = editor.send("ui.create", args);
        REQUIRE_FALSE(collision.ok);
        CHECK(contains(collision.errorMessage, "Pause"));
        CHECK(contains(collision.errorMessage, "assets://ui/status.ui.json"));
        CHECK(editor_test::capture_snapshot(editor) == prior);
        (void) editor.ok("history.undo");
        (void) editor.ok("ui.create", args);
        const auto both = read_registrations(editor);
        REQUIRE(both.root().size() == 2);
        CHECK(both.root()[0] == first.root()[0]);
        CHECK(both.root()[1]["name"].as_string() == "Pause");
        (void) editor.ok("history.undo");
        CHECK(read_registrations(editor) == first);
        CHECK_FALSE(editor.context().filesystem().exists("assets://ui/pause.ui.json"));
        (void) editor.ok("history.redo");
        CHECK(read_registrations(editor) == both);
        CHECK(editor.context().filesystem().exists("assets://ui/pause.ui.json"));
    }

    TEST_CASE("ui.registry.edit - changing the start screen during Play waits for the next start") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("ui.create", core::json::object({
          {"path", "ui/hud"}, {"kind", "SCREEN"}, {"register", true}, {"showOnStart", true}
        }));
        (void) editor.ok("ui.create", core::json::object({
          {"path", "ui/menu"}, {"kind", "SCREEN"}, {"register", true}
        }));
        const auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().engine_context().ui);
        const auto expect_screen = [&](std::string_view name) {
            const auto expected = runtime.find_registered(conjure::ui::GAME_CONTEXT, name);
            REQUIRE(expected.is_valid());
            CHECK(runtime.active_screen(conjure::ui::GAME_CONTEXT) == expected);
        };
        (void) editor.ok("play.start");
        expect_screen("Hud");
        (void) editor.ok("ui.registry.edit", core::json::object({{"op", "set_start_screen"}, {"name", "Menu"}}));
        editor.pump(2);
        expect_screen("Hud");
        (void) editor.ok("play.stop");
        (void) editor.ok("play.start");
        expect_screen("Menu");
        (void) editor.ok("play.stop");
        (void) editor.ok("history.undo");
        (void) editor.ok("play.start");
        expect_screen("Hud");
        (void) editor.ok("play.stop");
    }

    TEST_CASE("ui.registry.edit - Play retains a registration for Undo after Stop") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("ui.create", core::json::object({{"path", "ui/hud"}, {"kind", "SCREEN"}}));
        (void) editor.ok("play.start");
        (void) editor.ok("ui.registry.edit", set_registration("Status"));
        (void) editor.ok("play.stop");
        CHECK(read_registrations(editor).root()[0]["name"].as_string() == "Status");
        (void) editor.ok("history.undo");
        CHECK(read_registrations(editor).root().size() == 0);
        (void) editor.ok("history.redo");
        CHECK(read_registrations(editor).root()[0]["name"].as_string() == "Status");
    }

    TEST_CASE("ui.create - a screen replaced during import is kept without registering it") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory();
        const auto screen = root / "assets/ui/map.ui.json";
        const auto count = editor.context().undo().size();
        after_ui_import files(editor.context(), "assets://ui/map.ui.json", [&]() {
            write_file(screen, "outside");
        });
        const auto args = core::json::object({{"path", "ui/map"}, {"kind", "SCREEN"}, {"register", true}});
        const auto failed = editor.send("ui.create", args);
        REQUIRE_FALSE(failed.ok);
        CHECK(editor_test::read_text_file(screen) == "outside");
        CHECK_FALSE(std::filesystem::exists(root / "assets/ui/project.uiregistry.json"));
        CHECK(editor.context().project()->description().ui.registry.empty());
        CHECK(editor.context().undo().size() == count);
    }

    TEST_CASE("ui.create - a skipped cleanup never promises an unchanged batch") {
        editor_test::headless_editor editor = {};
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        constexpr std::string_view SCREEN = "assets://ui/map.ui.json";
        bool removed = false;
        after_ui_import files(editor.context(), SCREEN, [&]() {
            // A second client removed both the file and its record. The history guard declines the
            // delete without setting the flags for a file kept because of an outside replacement.
            const auto id = database.find_by_path(SCREEN);
            REQUIRE(id.has_value());
            CONJURE_REQUIRE_OK(database.delete_asset(*id));
            removed = true;
        });
        const auto args = core::json::object({{"path", "ui/map"}, {"kind", "SCREEN"}, {"register", true}});
        const auto create = core::json::object({{"cmd", "ui.create"}, {"args", args}});
        const auto failed = editor.send("editor.batch", core::json::object({
          {"commands", core::json::array({create})}
        }));
        REQUIRE(removed);
        REQUIRE_FALSE(failed.ok);
        CHECK_FALSE(failed.errorDetails.root()["batchUnchanged"].as_bool(true));
        CHECK(contains(failed.errorMessage, "Recovery could not restore every file"));
        CHECK(editor.context().undo().size() == 0);
        CHECK(editor.context().project()->description().ui.registry.empty());
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets/ui/project.uiregistry.json"));
    }

    TEST_CASE("ui.create - registration protects both files when another writer changes the registry") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("ui.create", core::json::object({{"path", "ui/hud"}, {"kind", "SCREEN"}}));
        const auto root = editor.project_directory();
        const auto file = root / "assets/ui/project.uiregistry.json";
        const auto args = core::json::object({{"path", "ui/map"}, {"kind", "SCREEN"}, {"register", true}});
        const auto count = editor.context().undo().size();
        SUBCASE("between document import and registry publication") {
            after_ui_import files(editor.context(), "assets://ui/map.ui.json", [&]() {
                write_file(file, "outside");
            });
            const auto failed = editor.send("ui.create", args);
            REQUIRE_FALSE(failed.ok);
            CHECK_FALSE(std::filesystem::exists(root / "assets/ui/map.ui.json"));
            CHECK_FALSE(std::filesystem::exists(root / "assets/ui/map.ui.json.meta"));
            CHECK(editor.context().undo().size() == count);
        }
        SUBCASE("before Undo") {
            (void) editor.ok("ui.create", args);
            write_file(file, "outside");
            (void) editor.ok("history.undo");
            CHECK(std::filesystem::exists(root / "assets/ui/map.ui.json"));
        }
        CHECK(editor_test::read_text_file(file) == "outside");
    }

    TEST_CASE("regression - #410 first UI document undo and redo wait for each of the three files") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        const auto root = editor.project_directory();
        const auto project = root / "project.cnjr";
        std::filesystem::path held = {};
        SUBCASE("the document") {
            held = root / "assets" / "screens" / "score.ui.json";
        }
        SUBCASE("the registry") {
            held = root / "assets" / "ui" / "project.uiregistry.json";
        }
        SUBCASE("project.json") {
            held = project;
        }

        const auto before = editor_test::capture_snapshot(editor);
        (void) editor.ok("ui.create", core::json::object({{"path", "screens/score"}, {"kind", "SCREEN"}}));
        const auto created = editor_test::capture_snapshot(editor);
        const auto check = [&](const editor_test::editor_snapshot &expected, std::string_view registry) {
            const auto actual = editor_test::capture_snapshot(editor);
            CHECK_MESSAGE(actual == expected, editor_test::describe_difference(expected, actual));
            CHECK(editor.context().project()->description().ui.registry == registry);
        };
        {
            const editor_test::replace_blocker blocker(held);
            if (!blocker.active()) {
                return;
            }
            editor_test::check_step_stays(editor, "history.undo");
        }
        check(created, FIRST_REGISTRY);
        (void) editor.ok("history.undo");
        check(before, "");
        if (held == project) {
            const editor_test::replace_blocker blocker(project);
            REQUIRE(blocker.active());
            editor_test::check_step_stays(editor, "history.redo");
        } else {
#if CONJURE_PLATFORM_WINDOWS
            const block_creation blocker(held);
#else
            const editor_test::replace_blocker blocker(held);
            REQUIRE(blocker.active());
#endif
            editor_test::check_step_stays(editor, "history.redo");
        }
        check(before, "");
        (void) editor.ok("history.redo");
        check(created, FIRST_REGISTRY);
    }

    TEST_CASE("ui.create - undo writes project.json's earlier bytes back, also after a redo") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        const std::filesystem::path file = editor.project_directory() / "project.cnjr";
        const std::string original = editor_test::read_text_file(file);

        (void) editor.ok("ui.create", core::json::object({{"path", "ui/title"}, {"kind", "SCREEN"}}));
        CHECK(editor_test::read_text_file(file) != original);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == original);
        (void) editor.ok("history.redo");
        CHECK(contains(editor_test::read_text_file(file), ENGINE_FONT));
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == original);
    }

    TEST_CASE("regression - #379 ui.create and ui.edit leave an externally changed or moved document alone") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        constexpr std::string_view PATH = "assets://ui/hud.ui.json";
        (void) editor.ok("ui.create", core::json::object({{"path", PATH}, {"kind", "SCREEN"}}));
        const auto id = database.find_by_path(PATH);
        REQUIRE(id.has_value());
        SUBCASE("created then edited outside") {
            const auto file = editor.project_directory() / "assets" / "ui" / "hud.ui.json";
            write_file(file, editor_test::read_text_file(file) + "\n");
        }
        SUBCASE("created then moved outside") {
            move_ui_document(editor);
        }
        SUBCASE("edited in the editor") {
            (void) editor.ok("ui.edit", add_ui_label(editor, PATH, PATH));
            SUBCASE("then edited outside") {
                const auto file = editor.project_directory() / "assets" / "ui" / "hud.ui.json";
                write_file(file, editor_test::read_text_file(file) + "\n");
            }
            SUBCASE("then moved outside") {
                move_ui_document(editor);
            }
        }
        const auto path = database.asset_path_of(*id);
        REQUIRE(path.has_value());
        const auto before = editor_test::capture_snapshot(editor);
        const testing::log_capture logs = {};
        for (std::string_view step : {"history.undo", "history.redo", "history.undo"}) {
            (void) editor.ok(step);
            const auto after = editor_test::capture_snapshot(editor);
            CHECK_MESSAGE(after == before, editor_test::describe_difference(before, after));
            CHECK(database.asset_path_of(*id) == path);
            CHECK(editor.context().project()->description().ui.registry == FIRST_REGISTRY);
        }
        CHECK(logs.contains(core::log_level::WARN, ".ui.json"));
        CHECK(logs.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("regression - #379 ui.create checks the registry and project before undoing the first document") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        const auto project = editor.project_directory() / "project.cnjr";
        const auto registry = editor.project_directory() / "assets" / "ui" / "project.uiregistry.json";
        (void) editor.ok("ui.create", core::json::object({{"path", "ui/score"}, {"kind", "SCREEN"}}));
        std::string_view conflict = "project.cnjr";
        SUBCASE("the registry was edited") {
            conflict = FIRST_REGISTRY;
            write_file(registry, editor_test::read_text_file(registry) + "\n");
        }
        SUBCASE("project.json was edited") {
            write_file(project, editor_test::read_text_file(project) + "\n");
        }
        const std::string settings = editor_test::read_text_file(project);
        const auto before = editor_test::capture_snapshot(editor);
        const testing::log_capture logs = {};
        for (std::string_view step : {"history.undo", "history.redo"}) {
            (void) editor.ok(step);
            CHECK(editor_test::read_text_file(project) == settings);
            const auto after = editor_test::capture_snapshot(editor);
            CHECK_MESSAGE(after == before, editor_test::describe_difference(before, after));
        }
        CHECK(logs.contains(core::log_level::WARN, conflict));
        CHECK(logs.contains(core::log_level::WARN, "3 files"));
        CHECK(logs.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("regression - #379 ui.create redo checks the restored project before bringing back the files") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        (void) editor.ok("ui.create", core::json::object({{"path", "ui/score"}, {"kind", "SCREEN"}}));
        (void) editor.ok("history.undo");
        const auto project = editor.project_directory() / "project.cnjr";
        const std::string settings = editor_test::read_text_file(project) + "\n";
        write_file(project, settings);
        const testing::log_capture logs = {};
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(project) == settings);
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "ui" / "score.ui.json"));
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "ui" / "project.uiregistry.json"));
        CHECK(logs.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("regression - #410 first UI redo checks each file after the preceding import event") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        const auto root = editor.project_directory();
        const auto project = root / "project.cnjr";
        const auto registry = root / "assets/ui/project.uiregistry.json";
        const auto document = root / "assets/ui/score.ui.json";
        const auto original = editor_test::read_text_file(project);
        auto outside = editor.context().project()->to_json();
        REQUIRE(outside.set_pointer("/ui/registry", "assets://ui/other.uiregistry.json"));
        const auto args = core::json::object({{"path", "ui/score"}, {"kind", "SCREEN"}});
        (void) editor.ok("ui.create", args);
        const auto registryText = editor_test::read_text_file(registry);
        (void) editor.ok("history.undo");
        bool occupyRegistry = false;
        bool existingRegistry = false;
        SUBCASE("another process takes the registry path") {
            occupyRegistry = true;
        }
        SUBCASE("another process changes the project before the registry is restored") {}
        SUBCASE("an existing registry leaves only the project after the document") {
            existingRegistry = true;
            write_file(registry, registryText);
            (void) editor.ok("ui.create", args);
            (void) editor.ok("history.undo");
        }
        bool wrote = false;
        auto &events = editor.context().events();
        const u32 listener = events.register_client([&](const protocol_event &event) {
            if (!wrote && event.name == "asset.imported" &&
              event.data.root()["path"].as_string() == "assets://ui/score.ui.json") {
                wrote = true;
                if (occupyRegistry) {
                    write_file(registry, "outside");
                } else {
                    write_file(project, outside.to_string());
                }
            }
        });
        const auto response = editor.send("history.redo");
        events.unregister_client(listener);
        REQUIRE(wrote);
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::IO_ERROR);
        CHECK(contains(response.errorMessage, occupyRegistry ? "project.uiregistry.json" : "project.cnjr"));
        CHECK(contains(response.errorMessage, "registry"));
        CHECK(response.errorDetails.root()["willSkip"].as_bool());
        CHECK_FALSE(std::filesystem::exists(document));
        CHECK_FALSE(std::filesystem::exists(root / "assets/ui/score.ui.json.meta"));
        CHECK(editor_test::read_text_file(project) == (occupyRegistry ? original : outside.to_string()));
        CHECK(editor.context().project()->description().ui.registry.empty());
        if (occupyRegistry || existingRegistry) {
            CHECK(editor_test::read_text_file(registry) == (occupyRegistry ? "outside" : registryText));
        } else {
            CHECK_FALSE(std::filesystem::exists(registry));
            CHECK_FALSE(std::filesystem::exists(root / "assets/ui/project.uiregistry.json.meta"));
        }
    }

    TEST_CASE("regression - F191 ui.create and ui.edit use the spelling of existing folders and documents") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        (void) editor.ok("asset.create_folder", core::json::object({{"path", "ui"}}));
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const bool sameFolder = editor.context().filesystem().exists("assets://UI");
        constexpr std::string_view PATH = "assets://ui/hud.ui.json";
        SUBCASE("create") {
            const testing::log_capture logs = {};
            const auto created = editor.ok("ui.create", core::json::object({{"path", "UI/hud"}, {"kind", "SCREEN"}}));
            const std::string_view expected = sameFolder ? PATH : "assets://UI/hud.ui.json";
            CHECK(created.root()["path"].as_string() == expected);
            CHECK(logs.contains(core::log_level::WARN, "UI/hud.ui.json") == sameFolder);
            const auto id = database.find_by_path(expected);
            REQUIRE(id.has_value());
            CONJURE_REQUIRE_OK(database.scan());
            CHECK(database.find_by_path(expected) == id);
        }
        SUBCASE("edit") {
            (void) editor.ok("ui.create", core::json::object({{"path", PATH}, {"kind", "SCREEN"}}));
            const auto id = database.find_by_path(PATH);
            REQUIRE(id.has_value());
            constexpr std::string_view OTHER = "assets://UI/HUD.ui.json";
            const auto args = add_ui_label(editor, PATH, OTHER);
            const testing::log_capture logs = {};
            if (sameFolder) {
                const auto edited = editor.ok("ui.edit", args);
                CHECK(edited.root()["path"].as_string() == PATH);
                CHECK(logs.contains(core::log_level::WARN, OTHER));
            } else {
                CHECK(editor.fail("ui.edit", args) == protocol_error_code::PATH_NOT_FOUND);
            }
            CONJURE_REQUIRE_OK(database.scan());
            CHECK(database.find_by_path(PATH) == id);
            CHECK_FALSE(database.find_by_path(OTHER).has_value());
        }
    }

    TEST_CASE("ui.create - a default font the project already names is kept") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        options.extraProjectJson = R"("ui": {"default_font": "assets://fonts/game.font.json"})";
        // The font the project names is one of its assets.
        options.beforeStart = [](const std::filesystem::path &project) {
            write_file(
              project / "assets" / "fonts" / "game.font.json",
              R"({"format": "conjure.font", "version": 1, "faces": {"regular": "game.ttf"}, )"
              R"("render": {"mode": "DYNAMIC"}})"
            );
            std::error_code copyError = {};
            std::filesystem::copy_file(
              core::executable_directory() / "engine" / "fonts" / "inter" / "Inter-Regular.ttf",
              project / "assets" / "fonts" / "game.ttf",
              copyError
            );
            REQUIRE_FALSE(copyError);
        };
        editor_test::headless_editor editor(options);

        const core::json::document created =
          editor.ok("ui.create", core::json::object({{"path", "ui/pause"}, {"kind", "SCREEN"}, {"contract", "Pause"}}));

        CHECK(created.root()["defaultFont"].as_string() == "assets://fonts/game.font.json");
        const engine::project_description &description = editor.context().project()->description();
        CHECK(description.ui.defaultFont == "assets://fonts/game.font.json");
        CHECK(description.ui.registry == FIRST_REGISTRY);
    }

    TEST_CASE("ui.create - a later document leaves an empty default font empty") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        options.extraProjectJson = R"("ui": {"registry": "assets://ui/project.uiregistry.json"})";
        editor_test::headless_editor editor(options);
        const std::filesystem::path projectFile = editor.project_directory() / "project.cnjr";
        const std::string projectText = editor_test::read_text_file(projectFile);

        const core::json::document created =
          editor.ok("ui.create", core::json::object({{"path", "ui/pause"}, {"kind", "SCREEN"}}));

        CHECK(created.root()["defaultFont"].as_string().empty());
        CHECK_FALSE(created.root()["registryCreated"].as_bool());
        CHECK(editor.context().project()->description().ui.defaultFont.empty());
        CHECK(editor_test::read_text_file(projectFile) == projectText);
        const std::vector<const undo_entry *> history = editor.context().undo().entries();
        REQUIRE_FALSE(history.empty());
        REQUIRE(history.back()->undo.size() == 1);
        CHECK(history.back()->undo.front().name == "asset.delete");
    }

    TEST_CASE("ui.create - a contract name another document, UiLibrary or the generated code takes is refused") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        (void) editor.ok("ui.create", core::json::object({{"path", "ui/hud"}, {"kind", "SCREEN"}}));
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
        const usize entries = editor.context().undo().size();

        SUBCASE("a name another document uses, in any case") {
            const protocol_response refused = editor.send(
              "ui.create",
              core::json::object({{"path", "ui/other"}, {"kind", "SCREEN"}, {"contract", "HUD"}})
            );
            CHECK_FALSE(refused.ok);
            CHECK(refused.errorCode == support::CONTRACT_NAME_TAKEN_CODE);
            CHECK(contains(refused.errorMessage, "assets://ui/hud.ui.json"));
        }
        SUBCASE("UiLibrary") {
            const protocol_response refused = editor.send(
              "ui.create",
              core::json::object({{"path", "ui/library"}, {"kind", "SCREEN"}, {"contract", "UiLibrary"}})
            );
            CHECK_FALSE(refused.ok);
            CHECK(refused.errorCode == support::CONTRACT_NAME_TAKEN_CODE);
            CHECK(contains(refused.errorMessage, "'UiLibrary' is taken"));
        }
        SUBCASE("a generated type's name") {
            const protocol_response refused = editor.send(
              "ui.create",
              core::json::object({{"path", "ui/instances"}, {"kind", "SCREEN"}, {"contract", "UiInstances"}})
            );
            CHECK_FALSE(refused.ok);
            CHECK(refused.errorCode == support::CONTRACT_NAME_TAKEN_CODE);
            CHECK(contains(refused.errorMessage, "'UiInstances' is taken"));
        }
        SUBCASE("a Conjure SDK type's name, from the path's stem") {
            // A facade named Log would hide Conjure.Log from every script of the project's namespace.
            const protocol_response refused =
              editor.send("ui.create", core::json::object({{"path", "ui/log.ui.json"}, {"kind", "SCREEN"}}));
            CHECK_FALSE(refused.ok);
            CHECK(refused.errorCode == support::CONTRACT_NAME_TAKEN_CODE);
            CHECK(contains(refused.errorMessage, "'Log' is taken"));
            CHECK(contains(refused.errorMessage, "Conjure.Log"));
            // The name came from the file's stem, so the answer says how to choose another.
            CHECK(contains(refused.errorMessage, "pass 'contract'"));
        }
        SUBCASE("a Conjure SDK type's name, named by contract") {
            const protocol_response refused = editor.send(
              "ui.create",
              core::json::object({{"path", "ui/clock"}, {"kind", "SCREEN"}, {"contract", "Time"}})
            );
            CHECK_FALSE(refused.ok);
            CHECK(refused.errorCode == support::CONTRACT_NAME_TAKEN_CODE);
            CHECK(contains(refused.errorMessage, "Conjure.Time"));
            CHECK_FALSE(contains(refused.errorMessage, "pass 'contract'"));
        }
        SUBCASE("a name Game code cannot use is invalid, not taken") {
            const protocol_response refused = editor.send(
              "ui.create",
              core::json::object({{"path", "ui/broken"}, {"kind", "SCREEN"}, {"contract", "9Lives"}})
            );
            CHECK_FALSE(refused.ok);
            CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK_FALSE(contains(refused.errorMessage, "is taken"));
            CHECK(contains(refused.errorDetails.to_string(), "UI_NAME_INVALID"));
        }
        SUBCASE("an existing file") {
            const core::json::document args =
              core::json::object({{"path", "ui/hud.ui.json"}, {"kind", "SCREEN"}, {"contract", "Other"}});
            CHECK(editor.fail("ui.create", args) == protocol_error_code::INVALID_ARGS);
        }
        const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(after == before, editor_test::describe_difference(before, after));
        CHECK(editor.context().undo().size() == entries);
    }

    TEST_CASE("ui.get / ui.edit - ops apply in order, ids come from the document and undo writes the old bytes") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        constexpr std::string_view PATH = "assets://ui/hud.ui.json";
        (void) editor.ok("ui.create", core::json::object({{"path", PATH}, {"kind", "SCREEN"}}));
        const std::filesystem::path file = editor.project_directory() / "assets" / "ui" / "hud.ui.json";
        const std::string original = editor_test::read_text_file(file);
        const std::string revision = revision_of(editor, PATH);
        const core::json::document source =
          editor.ok("ui.get", core::json::object({{"path", PATH}, {"form", "SOURCE"}}));
        CHECK(source.root()["source"].as_string() == original);
        CHECK_FALSE(source.root()["readOnly"].as_bool(true));

        const core::json::document ops = core::json::document::parse(R"([
          {"op": "add_member", "category": "PROPERTY",
           "member": {"name": "Score", "kind": "INT", "direction": "in", "default": 0}},
          {"op": "add_member", "category": "EVENT", "member": {"name": "Paused"}},
          {"op": "add_node", "parent": "Root", "node": {"type": "label", "name": "ScoreLabel"}},
          {"op": "add_node", "parent": 1, "node": {"type": "button", "name": "PauseButton"}},
          {"op": "set", "node": "ScoreLabel", "prop": "text", "value": "0"},
          {"op": "set", "node": 3, "prop": "layout.x", "value": {"anchor": 1, "position": -16}},
          {"op": "bind", "node": "ScoreLabel", "prop": "text", "source": "Score", "convert": [{"fmt": "{0, number}"}]},
          {"op": "set_route", "node": "PauseButton", "on": "clicked", "do": [{"do": "emit", "event": "Paused"}]}
        ])").value();
        const core::json::document edited = editor.ok("ui.edit", edit_args(PATH, revision, ops));

        CHECK(edited.root()["contractChanged"].as_bool());
        REQUIRE(edited.root()["addedNodes"].size() == 2);
        CHECK(edited.root()["addedNodes"][0].as_u64() == 2);
        CHECK(edited.root()["addedNodes"][1].as_u64() == 3);
        const core::json::document tree = tree_of(editor, PATH);
        CHECK(tree.root()["nextNodeId"].as_u64() == 4);
        CHECK(tree.root()["nextMemberId"].as_u64() == 3);
        CHECK(tree.root()["contract"]["properties"][0]["id"].as_u64() == 1);
        CHECK(tree.root()["contract"]["events"][0]["id"].as_u64() == 2);
        CHECK(tree.root()["root"]["children"][0]["name"].as_string() == "ScoreLabel");
        CHECK(tree.root()["root"]["children"][1]["layout"]["x"]["position"].as_i64() == -16);
        CHECK(tree.root()["bindings"].size() == 1);
        CHECK(tree.root()["routes"].size() == 1);
        const std::string next = std::string(edited.root()["documentRevision"].as_string());
        CHECK(next == revision_of(editor, PATH));

        SUBCASE("an edit from a stale read is STALE_STATE with the current revision, and writes nothing") {
            const protocol_response stale = editor.send(
              "ui.edit",
              edit_args(PATH, revision, core::json::document::parse(R"([{"op": "remove_node", "node": 2}])").value())
            );
            CHECK_FALSE(stale.ok);
            CHECK(stale.errorCode == protocol_error_code::STALE_STATE);
            CHECK(stale.errorDetails.root()["revision"].as_string() == next);
            CHECK(next == revision_of(editor, PATH));
        }
        SUBCASE("removing a node takes its bindings and routes with it") {
            const core::json::document removed = editor.ok(
              "ui.edit",
              edit_args(
                PATH,
                next,
                core::json::document::parse(R"([{"op": "remove_node", "node": "ScoreLabel"}])").value()
              )
            );
            CHECK_FALSE(removed.root()["contractChanged"].as_bool(true));
            const core::json::document after = tree_of(editor, PATH);
            CHECK(after.root()["root"]["children"].size() == 1);
            CHECK(after.root()["bindings"].size() == 0);
            CHECK(after.root()["routes"].size() == 1);
        }
        SUBCASE("an edit that leaves the document invalid is refused with every problem and writes nothing") {
            const protocol_response refused = editor.send(
              "ui.edit",
              edit_args(
                PATH,
                next,
                core::json::document::parse(
                  R"([{"op": "set_member", "member": "Score", "values": {"kind": "SIDEWAYS"}}])"
                ).value()
              )
            );
            CHECK_FALSE(refused.ok);
            CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(refused.errorDetails.root()["diagnostics"].size() > 0);
            CHECK(next == revision_of(editor, PATH));
        }
        SUBCASE("the root node cannot be removed and a failed op names its index") {
            const protocol_response refused = editor.send(
              "ui.edit",
              edit_args(
                PATH,
                next,
                core::json::document::parse(R"([{"op": "set", "node": 1, "prop": "name", "value": "Top"},
                                                 {"op": "remove_node", "node": 1}])")
                  .value()
              )
            );
            CHECK_FALSE(refused.ok);
            CHECK(refused.errorDetails.root()["failedIndex"].as_u64() == 1);
            CHECK(next == revision_of(editor, PATH));
        }
        SUBCASE("a set through a property that holds a value is refused and names the op") {
            const usize entries = editor.context().undo().size();
            const protocol_response refused = editor.send(
              "ui.edit",
              edit_args(
                PATH,
                next,
                core::json::document::parse(R"([{"op": "set", "node": 1, "prop": "name", "value": "Top"},
                                                 {"op": "set", "node": "ScoreLabel", "prop": "text.size",
                                                  "value": 12}])")
                  .value()
              )
            );
            CHECK_FALSE(refused.ok);
            CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(refused.errorDetails.root()["failedIndex"].as_u64() == 1);
            CHECK(contains(refused.errorMessage, "'text.size' cannot be set"));
            CHECK(next == revision_of(editor, PATH));
            CHECK(editor.context().undo().size() == entries);
        }
        SUBCASE("undo writes the old bytes and redo the edited ones") {
            const std::string editedText = editor_test::read_text_file(file);
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(file) == original);
            (void) editor.ok("history.redo");
            CHECK(editor_test::read_text_file(file) == editedText);
        }
    }

    TEST_CASE("ui.edit - slider dimensions round trip and a rejected batch leaves the source and Undo alone") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        constexpr std::string_view PATH = "assets://ui/settings.ui.json";
        (void) editor.ok("ui.create", core::json::object({{"path", PATH}, {"kind", "SCREEN"}}));
        const auto file = editor.project_directory() / "assets" / "ui" / "settings.ui.json";
        const auto original = editor_test::read_text_file(file);
        const auto ops = core::json::document::parse(R"([
          {"op":"add_node","parent":"Root","node":{"type":"slider","name":"Music"}},
          {"op":"set","node":"Music","prop":"knobWidth","value":14},
          {"op":"set","node":2,"prop":"trackHeight","value":28}
        ])").value();
        const auto edited = editor.ok("ui.edit", edit_args(PATH, revision_of(editor, PATH), ops));
        CHECK_FALSE(edited.root()["contractChanged"].as_bool(true));
        const auto tree = tree_of(editor, PATH);
        const auto node = tree.root()["root"]["children"][0];
        CHECK(node["knobWidth"].as_i64() == 14);
        CHECK(node["trackHeight"].as_i64() == 28);
        const auto saved = editor_test::read_text_file(file);
        const auto entries = editor.context().undo().size();
        const auto invalid = core::json::document::parse(R"([
          {"op":"set","node":"Music","prop":"knobWidth","value":10},
          {"op":"set","node":"Music","prop":"trackHeight","value":0}
        ])").value();
        const auto refused = editor.send("ui.edit", edit_args(PATH, revision_of(editor, PATH), invalid));
        CHECK_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(contains(refused.errorMessage, "Music"));
        CHECK(contains(refused.errorMessage, "trackHeight"));
        CHECK(editor_test::read_text_file(file) == saved);
        CHECK(editor.context().undo().size() == entries);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == original);
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(file) == saved);
        const auto clear = core::json::document::parse(
          R"([{"op":"set","node":2,"prop":"knobWidth","value":null}])"
        ).value();
        (void) editor.ok("ui.edit", edit_args(PATH, revision_of(editor, PATH), clear));
        const auto after = tree_of(editor, PATH);
        const auto remaining = after.root()["root"]["children"][0];
        CHECK_FALSE(remaining["knobWidth"].is_valid());
        CHECK(remaining["trackHeight"].as_i64() == 28);
    }

    TEST_CASE("ui.edit - set and clear the unfilled track colour without changing the filled side") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        constexpr std::string_view PATH = "assets://ui/mixer.ui.json";
        (void) editor.ok("ui.create", core::json::object({{"path", PATH}, {"kind", "SCREEN"}}));
        const auto args = [&](std::string_view text) {
            return edit_args(PATH, revision_of(editor, PATH), core::json::document::parse(text).value());
        };
        const auto reply = editor.ok("ui.edit", args(R"([
          {"op":"add_node","parent":"Root","node":{"type":"slider","name":"Music","colour":[1,0,0,1]}},
          {"op":"set","node":"Music","prop":"trackColour","value":[0,0.25,1,0.5]}
        ])"));
        CHECK_FALSE(reply.root()["contractChanged"].as_bool(true));
        const auto tree = tree_of(editor, PATH);
        const auto node = tree.root()["root"]["children"][0];
        CHECK(node["colour"][0].as_i64() == 1);
        CHECK(node["trackColour"][1].as_f64() == 0.25);
        CHECK(node["trackColour"][3].as_f64() == 0.5);
        const auto revision = revision_of(editor, PATH);
        const auto entries = editor.context().undo().size();
        const auto bad = editor.send("ui.edit", args(
          R"([{"op":"set","node":"Music","prop":"trackColour","value":[0,1,0]}])"
        ));
        CHECK_FALSE(bad.ok);
        CHECK(bad.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(contains(bad.errorMessage, "Music"));
        CHECK(contains(bad.errorMessage, "trackColour"));
        CHECK(revision_of(editor, PATH) == revision);
        CHECK(editor.context().undo().size() == entries);
        (void) editor.ok("ui.edit", args(R"([{"op":"set","node":2,"prop":"trackColour","value":null}])"));
        const auto cleared = tree_of(editor, PATH);
        const auto slider = cleared.root()["root"]["children"][0];
        CHECK_FALSE(slider["trackColour"].is_valid());
        CHECK(slider["colour"][0].as_i64() == 1);
        (void) editor.ok("history.undo");
        CHECK(revision_of(editor, PATH) == revision);
        (void) editor.ok("history.redo");
        CHECK_FALSE(tree_of(editor, PATH).root()["root"]["children"][0]["trackColour"].is_valid());
    }

    TEST_CASE("regression - #342 ui.edit, undo and redo refresh a loaded document without a watcher pass") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        constexpr std::string_view PATH = "assets://ui/hud.ui.json";
        const core::json::document created =
          editor.ok("ui.create", core::json::object({{"path", PATH}, {"kind", "SCREEN"}}));
        assets::asset_manager &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().assets());
        const auto id = manager.find(PATH);
        REQUIRE(id.has_value());
        const assets::asset_handle held = manager.load(*id);
        manager.flush();
        const u32 version = held.version();
        CHECK(CONJURE_REQUIRE_NOT_NULL(held.get<conjure::ui::ui_document>()).text_nodes().empty());

        // Only drain requests the commands issued. Pumping an editor frame could run the watcher.
        const auto checkLabel = [&](bool present, u32 reloads) {
            manager.flush();
            const auto nodes = CONJURE_REQUIRE_NOT_NULL(held.get<conjure::ui::ui_document>()).text_nodes();
            CHECK(held.version() == version + reloads);
            CHECK(nodes.size() == (present ? 1u : 0u));
            if (!nodes.empty()) {
                CHECK(nodes.front().name == "ScoreLabel");
            }
        };
        const auto ops = core::json::document::parse(
          R"([{"op":"add_node","parent":"Root","node":{"type":"label","name":"ScoreLabel"}}])"
        );
        CONJURE_REQUIRE_OK(ops);
        (void) editor.ok("ui.edit", edit_args(PATH, created.root()["documentRevision"].as_string(), ops.value()));
        checkLabel(true, 1);
        (void) editor.ok("history.undo");
        checkLabel(false, 2);
        (void) editor.ok("history.redo");
        checkLabel(true, 3);
    }

    TEST_CASE("regression - #347 a second ui.edit during a reload reaches the loaded document [parallel]") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        options.engineArguments = {"--jobs", "1"};
        editor_test::headless_editor editor(options);
        constexpr std::string_view PATH = "assets://ui/hud.ui.json";
        const core::json::document created =
          editor.ok("ui.create", core::json::object({{"path", PATH}, {"kind", "SCREEN"}}));
        assets::asset_manager &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().assets());
        const auto id = manager.find(PATH);
        REQUIRE(id.has_value());
        const assets::asset_handle held = manager.load(*id);
        manager.flush();
        const u32 version = held.version();
        const auto add = core::json::document::parse(
          R"([{"op":"add_node","parent":"Root","node":{"type":"label","name":"ScoreLabel"}}])"
        );
        CONJURE_REQUIRE_OK(add);
        const core::json::document first = editor.ok(
          "ui.edit",
          edit_args(PATH, created.root()["documentRevision"].as_string(), add.value())
        );
        editor_test::stage_asset_load(editor);
        REQUIRE(held.state() == assets::asset_state::RELOADING);
        CHECK(held.version() == version);
        CHECK(CONJURE_REQUIRE_NOT_NULL(held.get<conjure::ui::ui_document>()).text_nodes().empty());

        const auto checkLabel = [&](std::string_view expected) {
            manager.flush();
            const auto nodes = CONJURE_REQUIRE_NOT_NULL(held.get<conjure::ui::ui_document>()).text_nodes();
            REQUIRE(nodes.size() == 1);
            CHECK(nodes.front().name == expected);
        };
        SUBCASE("one edit reloads exactly once") {
            checkLabel("ScoreLabel");
            CHECK(held.version() == version + 1);
        }
        SUBCASE("a rename after the first read wins without a watcher pass") {
            const auto rename = core::json::document::parse(
              R"([{"op":"set","node":"ScoreLabel","prop":"name","value":"TotalLabel"}])"
            );
            CONJURE_REQUIRE_OK(rename);
            (void) editor.ok("ui.edit", edit_args(PATH, first.root()["documentRevision"].as_string(), rename.value()));
            checkLabel("TotalLabel");
        }
    }

    TEST_CASE("ui.edit - unbind, set_member, remove_member and a null route apply, and undo writes the old bytes") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        constexpr std::string_view PATH = "assets://ui/hud.ui.json";
        (void) editor.ok("ui.create", core::json::object({{"path", PATH}, {"kind", "SCREEN"}}));
        const std::filesystem::path file = editor.project_directory() / "assets" / "ui" / "hud.ui.json";
        (void) editor.ok(
          "ui.edit",
          edit_args(
            PATH,
            revision_of(editor, PATH),
            core::json::document::parse(R"([
              {"op": "add_member", "category": "PROPERTY",
               "member": {"name": "Score", "kind": "INT", "direction": "in", "default": 0}},
              {"op": "add_member", "category": "EVENT", "member": {"name": "Paused"}},
              {"op": "add_node", "parent": "Root", "node": {"type": "label", "name": "ScoreLabel"}},
              {"op": "add_node", "parent": "Root", "node": {"type": "button", "name": "PauseButton"}},
              {"op": "bind", "node": "ScoreLabel", "prop": "text", "source": "Score",
               "convert": [{"fmt": "{0, number}"}]},
              {"op": "set_route", "node": "PauseButton", "on": "clicked", "do": [{"do": "emit", "event": "Paused"}]}
            ])").value()
          )
        );
        const std::string original = editor_test::read_text_file(file);
        const std::string revision = revision_of(editor, PATH);
        const usize entries = editor.context().undo().size();

        // Applies 'ops' and checks that undo writes the bytes from before the edit and redo the edited ones.
        const auto edit = [&](std::string_view ops) {
            const core::json::document edited =
              editor.ok("ui.edit", edit_args(PATH, revision, core::json::document::parse(ops).value()));
            const std::string editedText = editor_test::read_text_file(file);
            CHECK(editedText != original);
            CHECK(editor.context().undo().size() == entries + 1);
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(file) == original);
            (void) editor.ok("history.redo");
            CHECK(editor_test::read_text_file(file) == editedText);
            return edited;
        };

        SUBCASE("unbind removes the binding and nothing else") {
            const core::json::document edited = edit(R"([{"op": "unbind", "node": "ScoreLabel", "prop": "text"}])");
            CHECK_FALSE(edited.root()["contractChanged"].as_bool(true));
            const core::json::document tree = tree_of(editor, PATH);
            CHECK(tree.root()["bindings"].size() == 0);
            CHECK(tree.root()["routes"].size() == 1);
            CHECK(tree.root()["contract"]["properties"].size() == 1);
        }
        SUBCASE("set_member changes a member's fields, null clears one, and its id and name stay") {
            (void) edit(R"([{"op": "set_member", "member": "Score", "values": {"default": 7, "direction": null}}])");
            const core::json::document tree = tree_of(editor, PATH);
            const core::json::value member = tree.root()["contract"]["properties"][0];
            CHECK(member["default"].as_i64() == 7);
            CHECK_FALSE(member.contains("direction"));
            CHECK(member["id"].as_u64() == 1);
            CHECK(member["name"].as_string() == "Score");
            CHECK(member["kind"].as_string() == "INT");
            CHECK(tree.root()["bindings"].size() == 1);
        }
        SUBCASE("set_route with do null removes the route and nothing else") {
            const core::json::document edited =
              edit(R"([{"op": "set_route", "node": "PauseButton", "on": "clicked", "do": null}])");
            CHECK_FALSE(edited.root()["contractChanged"].as_bool(true));
            const core::json::document tree = tree_of(editor, PATH);
            CHECK(tree.root()["routes"].size() == 0);
            CHECK(tree.root()["bindings"].size() == 1);
            CHECK(tree.root()["contract"]["events"].size() == 1);
        }
        SUBCASE("remove_member takes a member once nothing binds or emits it") {
            const core::json::document edited = edit(R"([
              {"op": "unbind", "node": "ScoreLabel", "prop": "text"},
              {"op": "set_route", "node": "PauseButton", "on": "clicked", "do": null},
              {"op": "remove_member", "member": "Score"},
              {"op": "remove_member", "member": "Paused"}
            ])");
            CHECK(edited.root()["contractChanged"].as_bool());
            const core::json::document tree = tree_of(editor, PATH);
            CHECK(tree.root()["contract"]["properties"].size() == 0);
            CHECK(tree.root()["contract"]["events"].size() == 0);
            // The ids of removed members are not given again.
            CHECK(tree.root()["nextMemberId"].as_u64() == 3);
        }
        SUBCASE("remove_member of a bound property or an emitted event is refused with its diagnostic") {
            using refusal = std::pair<std::string_view, std::string_view>;
            for (const auto &[member, code] :
                 {refusal{"Score", "UI_UNKNOWN_MEMBER"}, refusal{"Paused", "UI_UNKNOWN_EVENT"}}) {
                CAPTURE(member);
                core::json::document ops = core::json::document::array();
                ops.push_back(core::json::object({{"op", "remove_member"}, {"member", member}}));
                const protocol_response refused = editor.send("ui.edit", edit_args(PATH, revision, std::move(ops)));
                CHECK_FALSE(refused.ok);
                CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
                CHECK(contains(refused.errorDetails.to_string(), code));
                CHECK(editor_test::read_text_file(file) == original);
                CHECK(revision_of(editor, PATH) == revision);
                CHECK(editor.context().undo().size() == entries);
            }
        }
    }

    TEST_CASE("regression - #310 ui.edit reports missing assets at each site before changing the document") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        constexpr std::string_view PATH = "assets://ui/hud.ui.json";
        (void) editor.ok("ui.create", core::json::object({{"path", PATH}, {"kind", "SCREEN"}}));
        const auto file = editor.project_directory() / "assets/ui/hud.ui.json";
        const auto meta = editor.project_directory() / "assets/ui/hud.ui.json.meta";
        const std::string original = editor_test::read_text_file(file);
        const std::string originalMeta = editor_test::read_text_file(meta);
        const std::string revision = revision_of(editor, PATH);
        const usize entries = editor.context().undo().size();
        const auto ops = core::json::document::parse(R"([
          {"op":"add_node","parent":"Root","node":{"type":"image","name":"Icon"}},
          {"op":"set","node":"Icon","prop":"image","value":"assets://missing.png"},
          {"op":"add_node","parent":"Root","node":{"type":"label","name":"Text","font":"assets://missing.font.json"}},
          {"op":"add_member","category":"PROPERTY",
           "member":{"name":"Portrait","kind":"ASSET","direction":"in","default":"assets://missing.png"}}
        ])");
        CONJURE_REQUIRE_OK(ops);
        const auto refused = editor.send("ui.edit", edit_args(PATH, revision, ops.value()));
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
        const auto errors = refused.errorDetails.root()["diagnostics"];
        REQUIRE(errors.size() == 3);
        for (const std::string_view pointer : {
          "/root/children/0/image", "/root/children/1/font", "/contract/properties/0/default"
        }) {
            CAPTURE(pointer);
            bool found = false;
            for (const auto error : errors) {
                if (error["pointer"].as_string() == pointer) {
                    found = true;
                    CHECK(error["file"].as_string() == PATH);
                    CHECK(error["line"].as_u64() > 0);
                    CHECK(error["code"].as_string() == "UI_ASSET_NOT_FOUND");
                    const std::string_view missing =
                      pointer.ends_with("font") ? "assets://missing.font.json" : "assets://missing.png";
                    CHECK(contains(error["message"].as_string(), missing));
                }
            }
            CHECK(found);
        }
        CHECK(editor_test::read_text_file(file) == original);
        CHECK(editor_test::read_text_file(meta) == originalMeta);
        CHECK(revision_of(editor, PATH) == revision);
        CHECK(editor.context().undo().size() == entries);
    }

    TEST_CASE("regression - #310 ui.generate checks every source before updating any file") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        const auto root = editor.project_directory();
        const auto folder = root / "assets" / std::filesystem::path(game_ui::GENERATED_UI_FOLDER);
        write_file(root / "Game.csproj", GAME_PROJECT);
        (void) editor.ok("ui.create", core::json::object({{"path", "ui/hud"}, {"kind", "SCREEN"}}));
        SUBCASE("first generation") {
            CHECK_FALSE(std::filesystem::exists(folder));
        }
        SUBCASE("existing output") {
            (void) editor.ok("ui.generate");
            REQUIRE(std::filesystem::is_regular_file(folder / "Hud.g.cs"));
        }
        const bool hadFiles = std::filesystem::exists(folder);
        const auto source = root / "assets/ui/menu.ui.json";
        write_file(source, R"({
          "format":"conjure.ui","version":1,"kind":"SCREEN","nextNodeId":3,"nextMemberId":1,
          "contract":{"name":"Menu","properties":[],"events":[]},
          "root":{"id":1,"type":"panel","children":[
            {"id":2,"type":"image","image":"assets://missing.png"}
          ]}
        })");
        CONJURE_REQUIRE_OK(editor.context().asset_database()->scan());
        const auto before = editor_test::capture_snapshot(editor);
        const usize entries = editor.context().undo().size();
        const auto refused = editor.send("ui.generate");
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
        const auto errors = refused.errorDetails.root()["diagnostics"];
        REQUIRE(errors.size() == 1);
        CHECK(errors[0]["code"].as_string() == "UI_ASSET_NOT_FOUND");
        CHECK(errors[0]["file"].as_string() == "assets://ui/menu.ui.json");
        CHECK(errors[0]["pointer"].as_string() == "/root/children/0/image");
        CHECK(errors[0]["line"].as_u64() == 5);
        CHECK(errors[0]["message"].as_string() == "no asset has the path 'assets://missing.png'");
        const auto after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(after == before, editor_test::describe_difference(before, after));
        CHECK(editor.context().undo().size() == entries);
        CHECK(std::filesystem::exists(folder) == hadFiles);
        CHECK_FALSE(std::filesystem::exists(folder / "Menu.g.cs"));

        // Repair the invalid source in place. The old document need not resolve for the edit to succeed.
        const auto fix = core::json::document::parse(R"([
          {"op":"set","node":2,"prop":"image","value":""},
          {"op":"add_member","category":"PROPERTY",
           "member":{"name":"Source","kind":"ASSET","direction":"in","default":"assets://ui/hud.ui.json"}}
        ])");
        CONJURE_REQUIRE_OK(fix);
        constexpr std::string_view PATH = "assets://ui/menu.ui.json";
        (void) editor.ok("ui.edit", edit_args(PATH, revision_of(editor, PATH), fix.value()));
        (void) editor.ok("ui.generate");
        CHECK(std::filesystem::is_regular_file(folder / "Menu.g.cs"));
    }

    TEST_CASE("ui.edit - a widget that extends another is edited, its contract told apart from its defaults") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const std::filesystem::path folder = editor.project_directory() / "assets" / "ui";
        constexpr std::string_view PATH = "assets://ui/slider_row.ui.json";
        write_file(folder / "row.ui.json", R"({"format": "conjure.ui", "version": 1, "kind": "WIDGET",
"nextNodeId": 2, "nextMemberId": 2, "contract": {"name": "Row",
"properties": [{"id": 1, "name": "Count", "kind": "INT", "default": 3}]}, "root": {"id": 1, "type": "panel"}})");
        write_file(folder / "slider_row.ui.json", R"({"format": "conjure.ui", "version": 1, "kind": "WIDGET",
"extends": "assets://ui/row.ui.json", "nextNodeId": 1, "nextMemberId": 2, "contract": {"name": "SliderRow",
"properties": [{"id": 1, "name": "Value", "kind": "INT", "default": 8}]}})");
        CONJURE_REQUIRE_OK(database.add_file("assets://ui/row.ui.json"));
        CONJURE_REQUIRE_OK(database.add_file(PATH));
        const auto edit = [&](std::string_view ops) {
            const core::json::document done = editor.ok(
              "ui.edit",
              edit_args(PATH, revision_of(editor, PATH), core::json::document::parse(ops).value())
            );
            return done.root()["contractChanged"].as_bool();
        };
        CHECK_FALSE(edit(R"([{"op": "set_member", "member": "Value", "values": {"default": 9}}])"));
        CHECK(edit(R"([{"op": "add_member", "category": "PROPERTY",
"member": {"name": "Step", "kind": "INT", "default": 1}}])"));
        const core::json::document tree = tree_of(editor, PATH);
        CHECK(tree.root()["contract"]["properties"].size() == 2);
        CHECK(tree.root()["extends"].as_string() == "assets://ui/row.ui.json");
        CHECK_FALSE(tree.root().contains("root"));

        // A clash with an inherited member is refused in the document that makes it.
        const protocol_response refused = editor.send("ui.edit", edit_args(
          PATH,
          revision_of(editor, PATH),
          core::json::document::parse(R"([{"op": "add_member", "category": "PROPERTY",
"member": {"name": "Count", "kind": "INT", "default": 1}}])").value()
        ));
        CHECK_FALSE(refused.ok);
        CHECK(contains(refused.errorMessage, "slider_row.ui.json"));
    }

    TEST_CASE("ui.create / ui.edit - the engine's read-only content is refused before anything is written") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);

        const protocol_response created =
          editor.send("ui.create", core::json::object({{"path", "engine://ui/hud"}, {"kind", "SCREEN"}}));
        CHECK_FALSE(created.ok);
        CHECK(created.errorCode == support::READ_ONLY_MOUNT_CODE);
        CHECK(contains(created.errorMessage, "read-only"));
        const protocol_response edited = editor.send(
          "ui.edit",
          edit_args("engine://ui/hud.ui.json", "0", core::json::document::parse(R"([{"op": "unbind"}])").value())
        );
        CHECK_FALSE(edited.ok);
        CHECK(edited.errorCode == support::READ_ONLY_MOUNT_CODE);

        const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(after == before, editor_test::describe_difference(before, after));
        CHECK(editor.context().project()->description().ui.registry.empty());
    }

    TEST_CASE("regression - #394 ui.generate keeps an outside Game.csproj edit on undo and redo") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory();
        const auto project = root / "Game.csproj";
        const auto facade = root / "assets" / std::filesystem::path(game_ui::GENERATED_UI_FOLDER) / "Hud.g.cs";
        write_file(project, GAME_PROJECT);
        (void) editor.ok("ui.create", core::json::object({{"path", "ui/hud"}, {"kind", "SCREEN"}}));
        (void) editor.ok("ui.generate");
        bool undo = true;
        SUBCASE("before undo") {}
        SUBCASE("before redo") {
            (void) editor.ok("history.undo");
            undo = false;
        }
        const std::string outside = editor_test::read_text_file(project) + "<!-- PackageReference -->\n";
        write_file(project, outside);
        const testing::log_capture logs = {};
        (void) editor.ok(undo ? "history.undo" : "history.redo");
        (void) editor.ok(undo ? "history.redo" : "history.undo");
        CHECK(editor_test::read_text_file(project) == outside);
        CHECK(std::filesystem::exists(facade) == undo);
        CHECK(logs.contains(core::log_level::WARN, "Game.csproj"));
        CHECK(logs.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("regression - #394 creating the first UI keeps unrelated project edits and refuses a registry conflict") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory();
        const auto project = root / "project.cnjr";
        auto disk = editor.context().project()->to_json();
        disk.set("name", "Outside");
        const auto args = core::json::object({{"path", "ui/score"}, {"kind", "SCREEN"}});
        SUBCASE("an outside name") {
            write_file(project, disk.to_string());
            (void) editor.ok("ui.create", args);
            CHECK(editor.context().project()->description().name == "Outside");
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(project) == disk.to_string());
            (void) editor.ok("history.redo");
            CHECK(editor.context().project()->description().name == "Outside");
        }
        SUBCASE("an outside registry") {
            REQUIRE(disk.set_pointer("/ui/registry", "assets://ui/other.uiregistry.json"));
            write_file(project, disk.to_string());
            const auto refused = editor.send("ui.create", args);
            CHECK_FALSE(refused.ok);
            CHECK(contains(refused.errorMessage, "project.cnjr"));
            CHECK(contains(refused.errorMessage, "registry"));
            CHECK(editor_test::read_text_file(project) == disk.to_string());
            CHECK_FALSE(std::filesystem::exists(root / "assets/ui/score.ui.json"));
            CHECK_FALSE(std::filesystem::exists(root / "assets/ui/project.uiregistry.json"));
        }
    }

    TEST_CASE("regression - #410 an atomic batch never replays the files a failed ui.create took back") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory();
        const auto project = root / "project.cnjr";
        const auto original = editor_test::read_text_file(project);
        auto disk = editor.context().project()->to_json();
        REQUIRE(disk.set_pointer("/ui/registry", "assets://ui/other.uiregistry.json"));
        write_file(project, disk.to_string());
        const auto args = core::json::object({{"path", "ui/score"}, {"kind", "SCREEN"}});
        const auto create = core::json::object({{"cmd", "ui.create"}, {"args", args}});
        const auto first = core::json::object({
          {"cmd", "entity.create"}, {"args", core::json::object({{"name", "A"}})}
        });
        const auto response = editor.send("editor.batch", core::json::object({
          {"commands", core::json::array({first, create})}
        }));
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorDetails.root()["failedIndex"].as_i64() == 1);
        CHECK(response.errorDetails.root()["batchUnchanged"].as_bool());
        CHECK(editor_test::read_text_file(project) == disk.to_string());
        CHECK(editor.context().undo().size() == 0);
        CHECK(editor.scene().world().entity_count() == 0);
        for (const char *name : {"score.ui.json", "project.uiregistry.json"}) {
            const auto path = root / "assets/ui" / name;
            CHECK_FALSE(std::filesystem::exists(path));
            CHECK_FALSE(std::filesystem::exists(root / "assets/ui" / (std::string(name) + ".meta")));
        }
        write_file(project, original);
        (void) editor.ok("ui.create", args);
        CHECK(std::filesystem::is_regular_file(root / "assets/ui/score.ui.json"));
        CHECK(std::filesystem::is_regular_file(root / "assets/ui/project.uiregistry.json"));
    }

    TEST_CASE("regression - #394 first UI document saves raw project values and replays them") {
        editor_test::headless_editor editor = {};
        const auto file = editor.project_directory() / "project.cnjr";
        auto disk = editor.context().project()->to_json();
        REQUIRE(disk.set_pointer("/time/fixed_hz", 72.0004));
        REQUIRE(disk.set_pointer("/ui/extra", 73));
        write_file(file, disk.to_string());
        (void) editor.ok("ui.create", core::json::object({{"path", "ui/score"}, {"kind", "SCREEN"}}));
        const auto edited = editor_test::read_text_file(file);
        const auto saved = core::json::document::parse(edited);
        CONJURE_REQUIRE_OK(saved);
        CHECK(saved.value().root()["time"]["fixed_hz"].as_f64() == 72.0004);
        CHECK(saved.value().root()["ui"]["extra"].as_u64() == 73u);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == disk.to_string());
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(file) == edited);
    }

    TEST_CASE("regression - #410 a batch sees the generated folder restored after Game.csproj refuses a write") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory();
        const auto project = root / "Game.csproj";
        const auto folder = root / "assets" / std::filesystem::path(game_ui::GENERATED_UI_FOLDER);
        write_file(project, GAME_PROJECT);
        (void) editor.ok("ui.create", core::json::object({{"path", "ui/hud"}, {"kind", "SCREEN"}}));
        const editor_test::replace_blocker blocker(project);
        if (!blocker.active()) {
            return;
        }
        const auto generate = core::json::object({{"cmd", "ui.generate"}});
        const auto failed = editor.send(
          "editor.batch", core::json::object({{"commands", core::json::array({generate})}})
        );
        REQUIRE_FALSE(failed.ok);
        CHECK(contains(failed.errorMessage, "Game.csproj"));
        CHECK(failed.errorDetails.root()["unchanged"].as_bool());
        CHECK(failed.errorDetails.root()["batchUnchanged"].as_bool());
        CHECK(editor_test::read_text_file(project) == GAME_PROJECT);
        CHECK_FALSE(std::filesystem::exists(folder / "Hud.g.cs"));
        CHECK_FALSE(std::filesystem::exists(folder / "ui.contracts.json"));
    }

    TEST_CASE("ui.generate - one generation is one undo entry that restores the folder and Game.csproj") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        const std::filesystem::path root = editor.project_directory();
        const std::filesystem::path project = root / "Game.csproj";
        const std::filesystem::path folder = root / "assets" / std::filesystem::path(game_ui::GENERATED_UI_FOLDER);
        write_file(project, GAME_PROJECT);
        (void) editor.ok("ui.create", core::json::object({{"path", "ui/hud"}, {"kind", "SCREEN"}}));
        const usize entries = editor.context().undo().size();

        const core::json::document generated = editor.ok("ui.generate");

        CHECK(generated.root()["referenceAdded"].as_bool());
        CHECK(generated.root()["written"].size() > 0);
        CHECK(std::filesystem::is_regular_file(folder / "Hud.g.cs"));
        CHECK(std::filesystem::is_regular_file(folder / "ui.contracts.json"));
        const std::string withReference = editor_test::read_text_file(project);
        CHECK(contains(
          withReference,
          "    </Reference>\r\n    <Reference Include=\"Conjure.Ui\">\r\n"
          "      <HintPath>$(ConjureManagedDir)/Conjure.Ui.dll</HintPath>\r\n"
          "      <Private>false</Private>\r\n    </Reference>\r\n  </ItemGroup>"
        ));
        CHECK(contains(editor_test::read_text_file(folder / "Hud.g.cs"), "namespace Arena;"));
        CHECK(editor.context().undo().size() == entries + 1);

        // Nothing changed since: no file is written and nothing is recorded.
        const core::json::document again = editor.ok("ui.generate");
        CHECK(again.root()["written"].size() == 0);
        CHECK_FALSE(again.root()["referenceAdded"].as_bool(true));
        CHECK(editor.context().undo().size() == entries + 1);

        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(folder / "Hud.g.cs"));
        CHECK_FALSE(std::filesystem::exists(folder / "ui.contracts.json"));
        CHECK(editor_test::read_text_file(project) == GAME_PROJECT);

        (void) editor.ok("history.redo");
        CHECK(std::filesystem::is_regular_file(folder / "Hud.g.cs"));
        CHECK(editor_test::read_text_file(project) == withReference);
    }

    TEST_CASE("regression - code sweep F756 the undo and redo of ui.generate stay for another try when a file cannot "
              "be written") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        const std::filesystem::path project = editor.project_directory() / "Game.csproj";
        const std::filesystem::path folder =
          editor.project_directory() / "assets" / std::filesystem::path(game_ui::GENERATED_UI_FOLDER);
        const std::filesystem::path facade = folder / "Hud.g.cs";
        const std::filesystem::path manifest = folder / "ui.contracts.json";
        write_file(project, GAME_PROJECT);
        (void) editor.ok("ui.create", core::json::object({{"path", "ui/hud"}, {"kind", "SCREEN"}}));
        (void) editor.ok("ui.generate");
        const std::string withReference = editor_test::read_text_file(project);
        const std::string facadeText = editor_test::read_text_file(facade);
        const std::string manifestText = editor_test::read_text_file(manifest);
        std::filesystem::path held = {};
        SUBCASE("a generated file") {
            held = facade;
        }
        SUBCASE("Game.csproj") {
            held = project;
        }
        {
            const editor_test::replace_blocker blocker(held);
            if (!blocker.active()) {
                return;
            }
            editor_test::check_step_stays(editor, "history.undo");
        }
        CHECK(editor_test::read_text_file(project) == withReference);
        CHECK(editor_test::read_text_file(facade) == facadeText);
        CHECK(editor_test::read_text_file(manifest) == manifestText);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(project) == GAME_PROJECT);
        CHECK_FALSE(std::filesystem::exists(facade));
        {
            const editor_test::replace_blocker blocker(project);
            editor_test::check_step_stays(editor, "history.redo");
        }
        CHECK(editor_test::read_text_file(project) == GAME_PROJECT);
        CHECK_FALSE(std::filesystem::exists(facade));
        CHECK_FALSE(std::filesystem::exists(manifest));
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(project) == withReference);
        CHECK(editor_test::read_text_file(facade) == facadeText);
    }

    TEST_CASE("ui.generate - writes where the generated code lies, wherever that was moved to") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        const std::filesystem::path assetsFolder = editor.project_directory() / "assets";
        const std::filesystem::path made = assetsFolder / std::filesystem::path(game_ui::GENERATED_UI_FOLDER);
        write_file(editor.project_directory() / "Game.csproj", GAME_PROJECT);
        (void) editor.ok("ui.create", core::json::object({{"path", "ui/hud"}, {"kind", "SCREEN"}}));
        (void) editor.ok("ui.generate");
        // Every generated file is an asset with its own .meta, which goes and comes with it.
        CHECK(std::filesystem::is_regular_file(made / "Hud.g.cs.meta"));
        CHECK(std::filesystem::is_regular_file(made / "ui.contracts.json.meta"));
        const std::string meta = editor_test::read_text_file(made / "Hud.g.cs.meta");
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(made / "Hud.g.cs.meta"));
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(made / "Hud.g.cs.meta") == meta);

        const std::filesystem::path moved = assetsFolder / "screens" / "code";
        std::error_code error = {};
        std::filesystem::create_directories(moved.parent_path(), error);
        std::filesystem::rename(made, moved, error);
        REQUIRE_FALSE(error);
        REQUIRE(editor.context().asset_database()->scan().has_value());
        (void) editor.ok("ui.create", core::json::object({{"path", "ui/menu"}, {"kind", "SCREEN"}}));
        const core::json::document generated = editor.ok("ui.generate");
        CHECK(generated.root()["written"].size() > 0);
        CHECK(std::filesystem::is_regular_file(moved / "Menu.g.cs"));
        CHECK_FALSE(std::filesystem::exists(made));

        // A class whose document went goes with its .meta, and undo brings back the same asset.
        (void) editor.ok("asset.delete", core::json::object({{"asset", "assets://ui/hud.ui.json"}}));
        (void) editor.ok("ui.generate");
        CHECK_FALSE(std::filesystem::exists(moved / "Hud.g.cs"));
        CHECK_FALSE(std::filesystem::exists(moved / "Hud.g.cs.meta"));
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(moved / "Hud.g.cs.meta") == meta);

        // Two such folders would compile every class twice.
        std::filesystem::create_directories(made, error);
        std::filesystem::copy_file(moved / "ui.contracts.json", made / "ui.contracts.json", error);
        REQUIRE_FALSE(error);
        REQUIRE(editor.context().asset_database()->scan().has_value());
        const protocol_response refused = editor.send("ui.generate");
        REQUIRE_FALSE(refused.ok);
        CAPTURE(refused.errorMessage);
        CHECK(contains(refused.errorMessage, "Two folders hold generated UI code"));
        CHECK(contains(refused.errorMessage, "assets://screens/code"));
        CHECK(contains(refused.errorMessage, "assets://scripts/Generated/UI"));
    }

    TEST_CASE("ui.generate - refuses a manifest that was moved without its files, and undo stays for another try") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        const std::filesystem::path assetsFolder = editor.project_directory() / "assets";
        const std::filesystem::path made = assetsFolder / std::filesystem::path(game_ui::GENERATED_UI_FOLDER);
        write_file(editor.project_directory() / "Game.csproj", GAME_PROJECT);
        (void) editor.ok("ui.create", core::json::object({{"path", "ui/hud"}, {"kind", "SCREEN"}}));
        (void) editor.ok("ui.generate");
        const std::filesystem::path elsewhere = assetsFolder / "ui.contracts.json";
        std::error_code error = {};
        std::filesystem::rename(made / "ui.contracts.json", elsewhere, error);
        REQUIRE_FALSE(error);
        std::filesystem::rename(made / "ui.contracts.json.meta", assetsFolder / "ui.contracts.json.meta", error);
        REQUIRE_FALSE(error);
        REQUIRE(editor.context().asset_database()->scan().has_value());

        const protocol_response refused = editor.send("ui.generate");
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorMessage ==
              "ui.contracts.json was moved without its files. Move it back to the folder of UiInstances.g.cs.");
        CHECK_FALSE(std::filesystem::exists(assetsFolder / "Hud.g.cs"));
        const usize entries = editor.context().undo().size();
        const protocol_response kept = editor.send("history.undo");
        REQUIRE_FALSE(kept.ok);
        CHECK(contains(kept.errorMessage, "was moved without its files"));
        CHECK(kept.errorDetails.root()["willSkip"].as_bool());
        CHECK(editor.context().undo().size() == entries);
        CHECK(std::filesystem::exists(made / "Hud.g.cs"));

        std::filesystem::rename(elsewhere, made / "ui.contracts.json", error);
        REQUIRE_FALSE(error);
        std::filesystem::rename(assetsFolder / "ui.contracts.json.meta", made / "ui.contracts.json.meta", error);
        REQUIRE_FALSE(error);
        REQUIRE(editor.context().asset_database()->scan().has_value());
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(made / "Hud.g.cs"));
    }

    TEST_CASE("ui.generate - generated code in a folder with # in its name is written, undone and redone there") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        const std::filesystem::path assetsFolder = editor.project_directory() / "assets";
        const std::filesystem::path made = assetsFolder / std::filesystem::path(game_ui::GENERATED_UI_FOLDER);
        const std::filesystem::path moved = assetsFolder / "C#";
        write_file(editor.project_directory() / "Game.csproj", GAME_PROJECT);
        (void) editor.ok("ui.create", core::json::object({{"path", "ui/hud"}, {"kind", "SCREEN"}}));
        (void) editor.ok("ui.generate");
        std::error_code error = {};
        std::filesystem::rename(made, moved, error);
        REQUIRE_FALSE(error);
        REQUIRE(editor.context().asset_database()->scan().has_value());
        (void) editor.ok("ui.create", core::json::object({{"path", "ui/menu"}, {"kind", "SCREEN"}}));
        (void) editor.ok("ui.generate");
        CHECK(std::filesystem::is_regular_file(moved / "Menu.g.cs"));
        CHECK_FALSE(std::filesystem::exists(made));
        CHECK_FALSE(std::filesystem::exists(assetsFolder / "C"));
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(moved / "Menu.g.cs"));
        CHECK(std::filesystem::is_regular_file(moved / "Hud.g.cs"));
        (void) editor.ok("history.redo");
        CHECK(std::filesystem::is_regular_file(moved / "Menu.g.cs"));
    }

    TEST_CASE("ui.generate - a facade renamed only in case has one record and its .meta") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        const std::filesystem::path folder =
          editor.project_directory() / "assets" / std::filesystem::path(game_ui::GENERATED_UI_FOLDER);
        write_file(editor.project_directory() / "Game.csproj", GAME_PROJECT);
        (void) editor.ok(
          "ui.create",
          core::json::object({{"path", "ui/first"}, {"kind", "SCREEN"}, {"contract", "HUD"}})
        );
        (void) editor.ok("ui.generate");
        (void) editor.ok("asset.delete", core::json::object({{"asset", "assets://ui/first.ui.json"}}));
        (void) editor.ok(
          "ui.create",
          core::json::object({{"path", "ui/second"}, {"kind", "SCREEN"}, {"contract", "Hud"}})
        );
        const auto facades = [&editor]() {
            std::vector<std::string> names = {};
            for (const assets::asset_record &record : editor.context().asset_database()->records()) {
                const std::string name(core::vfs::path_utils::filename(record.relativePath));
                if (core::str::iequals(name, "hud.g.cs") &&
                    record.status != assets::asset_record_status::MISSING_SOURCE) {
                    names.push_back(name);
                }
            }
            return names;
        };
        (void) editor.ok("ui.generate");
        CHECK(facades() == std::vector<std::string>{"Hud.g.cs"});
        CHECK(std::filesystem::is_regular_file(folder / "Hud.g.cs"));
        CHECK(std::filesystem::is_regular_file(folder / "Hud.g.cs.meta"));
        (void) editor.ok("history.undo");
        CHECK(facades() == std::vector<std::string>{"HUD.g.cs"});
        CHECK(std::filesystem::is_regular_file(folder / "HUD.g.cs.meta"));
    }

    TEST_CASE("ui.generate - two documents with one contract name are refused naming both files, writing nothing") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        const std::filesystem::path root = editor.project_directory();
        (void) editor.ok("ui.create", core::json::object({{"path", "ui/hud"}, {"kind", "SCREEN"}}));
        // A copy made outside the editor, which ui.create would have refused.
        write_file(
          root / "assets" / "ui" / "hud_copy.ui.json",
          editor_test::read_text_file(root / "assets" / "ui" / "hud.ui.json")
        );
        REQUIRE(editor.context().asset_database()->scan().has_value());
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
        const usize entries = editor.context().undo().size();

        const protocol_response refused = editor.send("ui.generate");

        CHECK_FALSE(refused.ok);
        CHECK(refused.errorCode == support::CONTRACT_NAME_TAKEN_CODE);
        CHECK(contains(refused.errorMessage, "assets://ui/hud.ui.json"));
        CHECK(contains(refused.errorMessage, "assets://ui/hud_copy.ui.json"));
        REQUIRE(refused.errorDetails.root()["diagnostics"].size() > 0);
        CHECK(refused.errorDetails.root()["diagnostics"][0]["code"].as_string() == game_ui::CONTRACT_NAME_TAKEN);
        const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(after == before, editor_test::describe_difference(before, after));
        CHECK(editor.context().undo().size() == entries);
        CHECK_FALSE(std::filesystem::exists(root / "assets" / std::filesystem::path(game_ui::GENERATED_UI_FOLDER)));
    }
}
