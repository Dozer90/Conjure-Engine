#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/core/types.h"
#include "conjure/editor/builtin_commands.h"
#include "conjure/editor/command_registry.h"
#include "conjure/editor/editor_command.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/editor_ui_host.h"
#include "conjure/editor/protocol/protocol_message.h"

#include <filesystem>
#include <memory>
#include <system_error>

// editor_ui_host.h (docs/design/04_editor.md 3.14, 3.15): the UI side that core commands reach through the
// editor_context. A fake host stands in for the UI layer on a headless editor.

using namespace conjure;
using namespace conjure::editor;

namespace {
    /// <summary>
    /// Counts the requests it receives, as the UI layer would queue them.
    /// </summary>
    class fake_ui_host final : public editor_ui_host {
        private:
            u32 mLayoutResets = 0;
            u32 mThemeRefreshes = 0;

        public:
            fake_ui_host() = default;
            ~fake_ui_host() override = default;

        public:
            void request_layout_reset() override {
                ++mLayoutResets;
            }

            void request_theme_refresh() override {
                ++mThemeRefreshes;
            }

            [[nodiscard]] u32 layout_resets() const noexcept {
                return mLayoutResets;
            }

            [[nodiscard]] u32 theme_refreshes() const noexcept {
                return mThemeRefreshes;
            }
    };

    /// <summary>
    /// Writes a second project below 'parent' and returns its folder.
    /// </summary>
    [[nodiscard]] std::filesystem::path write_other_project(const std::filesystem::path &parent) {
        const std::filesystem::path folder = parent / "other_project";
        std::error_code ignored = {};
        std::filesystem::create_directories(folder / "assets", ignored);
        const core::json::document project = core::json::object({
          {"schema_version", 1},
          {"name", "other"},
          {"assets_root", "assets"},
        });
        CONJURE_REQUIRE_OK(project.write_file(folder / "project.json", true));
        return folder;
    }
}

TEST_SUITE("editor/editor_ui_host") {

    TEST_CASE("editor_ui_host - the requests reach the implementation through the base class") {
        std::unique_ptr<fake_ui_host> owned = std::make_unique<fake_ui_host>();
        fake_ui_host *fake = owned.get();
        std::unique_ptr<editor_ui_host> host = std::move(owned);
        host->request_layout_reset();
        host->request_theme_refresh();
        host->request_theme_refresh();
        CHECK(fake->layout_resets() == 1);
        CHECK(fake->theme_refreshes() == 2);
        // Destroyed through the base pointer: the virtual destructor runs the derived one.
        host.reset();
    }

    TEST_CASE("editor_ui_host - a headless context has no host until one is registered") {
        editor_test::headless_editor editor = {};
        CHECK(editor.context().ui_host() == nullptr);
        fake_ui_host fake = {};
        editor.context().set_ui_host(&fake);
        CHECK(editor.context().ui_host() == &fake);
        editor.context().set_ui_host(nullptr);
        CHECK(editor.context().ui_host() == nullptr);
    }

    TEST_CASE("editor_ui_host - editor.layout.reset reaches the registered host and answers {}") {
        editor_test::headless_editor editor = {};
        fake_ui_host fake = {};
        editor.context().set_ui_host(&fake);
        const u64 revision = editor.context().revision();
        const usize history = editor.context().undo().size();
        const bool dirty = editor.context().scene_dirty();

        const core::json::document result = editor.ok("editor.layout.reset");
        CHECK(result.root().is_object());
        CHECK(result.root().size() == 0);
        CHECK(fake.layout_resets() == 1);
        CHECK(fake.theme_refreshes() == 0);
        // UI state: nothing to undo, no revision, the scene stays as it was.
        CHECK(editor.context().revision() == revision);
        CHECK(editor.context().undo().size() == history);
        CHECK(editor.context().scene_dirty() == dirty);

        (void) editor.ok("editor.layout.reset");
        CHECK(fake.layout_resets() == 2);
        editor.context().set_ui_host(nullptr);
    }

    TEST_CASE("editor_ui_host - editor.layout.reset without a host is NOT_AVAILABLE") {
        editor_test::headless_editor editor = {};
        CHECK(editor.fail("editor.layout.reset") == protocol_error_code::NOT_AVAILABLE);

        fake_ui_host fake = {};
        editor.context().set_ui_host(&fake);
        editor.context().set_ui_host(nullptr);
        CHECK(editor.fail("editor.layout.reset") == protocol_error_code::NOT_AVAILABLE);
        CHECK(fake.layout_resets() == 0);
    }

    TEST_CASE("editor_ui_host - editor.layout.reset refuses arguments") {
        editor_test::headless_editor editor = {};
        fake_ui_host fake = {};
        editor.context().set_ui_host(&fake);
        const protocol_error_code code = editor.fail("editor.layout.reset", core::json::object({{"panels", true}}));
        CHECK(code == protocol_error_code::INVALID_ARGS);
        CHECK(fake.layout_resets() == 0);
        editor.context().set_ui_host(nullptr);
    }

    TEST_CASE("editor_ui_host - editor.layout.reset is registered as UI state, not as an edit") {
        command_registry registry = {};
        register_builtin_commands(registry);
        const command_descriptor *descriptor = registry.find("editor.layout.reset");
        REQUIRE(descriptor != nullptr);
        CHECK_FALSE(has_command_flag(*descriptor, command_flags::MUTATES));
        CHECK_FALSE(has_command_flag(*descriptor, command_flags::NO_UNDO));
        CHECK_FALSE(has_command_flag(*descriptor, command_flags::ON_DISK));
        CHECK_FALSE(has_command_flag(*descriptor, command_flags::ASYNC));
        CHECK_FALSE(has_command_flag(*descriptor, command_flags::EDITING_ONLY));
        CHECK_FALSE(has_command_flag(*descriptor, command_flags::PLAYING_ONLY));
    }

    TEST_CASE("editor_ui_host - the host is forgotten when project.open restarts the engine") {
        editor_test::headless_editor editor = {};
        fake_ui_host fake = {};
        editor.context().set_ui_host(&fake);
        const std::filesystem::path other = write_other_project(editor.project_directory());
        editor.trust_project(other);
        CONJURE_REQUIRE_OK(editor.application().request_open_project(other));
        editor.pump(1);
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "other");
        // The old engine's UI layer registered the host; the new engine's layer registers its own.
        CHECK(editor.context().ui_host() == nullptr);
        CHECK(editor.fail("editor.layout.reset") == protocol_error_code::NOT_AVAILABLE);
        CHECK(fake.layout_resets() == 0);
    }
}
