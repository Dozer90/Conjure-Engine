#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "editor/core/message_target.h"

#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/entity.h"
#include "conjure/editor/editor_context.h"
#include "conjure/scene/scene.h"

#include <filesystem>
#include <format>
#include <string>
#include <string_view>

// message_target.h: what a double click on a Console message leads to (#554).

using namespace conjure;
using namespace conjure::editor;

namespace {
    [[nodiscard]] core::uuid id_of(const std::string &guid) {
        const auto id = core::uuid::parse(guid);
        REQUIRE(id.has_value());
        return *id;
    }

    [[nodiscard]] message_target find(editor_test::headless_editor &editor, std::string_view text) {
        return find_message_target(editor.context(), text, {});
    }
}

TEST_SUITE("editor/message_target") {

    TEST_CASE("message_target - the subject of a message leads to its object for as long as the scene has it") {
        editor_test::headless_editor editor = {};
        const std::string sphere = editor.create_entity("Sphere");
        const std::string box = editor.create_entity("Box");
        const std::string text = std::format("entity {} (Box)", editor.scene().find_guid(id_of(box)));
        const core::log_subject subject = {id_of(sphere)};
        const message_target alive = find_message_target(editor.context(), text, subject);
        CHECK(alive.object == id_of(sphere));
        CHECK(alive.missing.empty());
        (void) editor.ok("entity.destroy", core::json::object({{"entity", sphere}}));
        const message_target gone = find_message_target(editor.context(), text, subject);
        CHECK_FALSE(gone.found());
        CHECK(gone.missing == "Not in this scene");
        (void) editor.ok("history.undo", core::json::object({}));
        CHECK(find_message_target(editor.context(), text, subject).object == id_of(sphere));
    }

    TEST_CASE("message_target - a message passed on as text names its object by number and name") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Wheel (Left)");
        const ecs::entity entity = editor.scene().find_guid(id_of(guid));
        const std::string text = std::format("no shape for entity {} (Wheel (Left)): it has no mesh", entity);
        CHECK(find(editor, text).object == id_of(guid));
        // Another number after the scene was built anew: the name finds it while only one object has it.
        const std::string plain = editor.create_entity("Crate");
        CHECK(find(editor, "no shape for entity 4000:7 (Crate)").object == id_of(plain));
        (void) editor.create_entity("Crate");
        const message_target either = find(editor, "no shape for entity 4000:7 (Crate)");
        CHECK_FALSE(either.found());
        CHECK(either.missing.empty());
        const message_target gone = find(editor, "no shape for entity 4000:7 (Barrel)");
        CHECK_FALSE(gone.found());
        CHECK(gone.missing == "Not in this scene");
        // Of several objects of one name, the number tells which.
        const std::string second = editor.create_entity("Wheel (Left)");
        CHECK(find(editor, text).object == id_of(guid));
        CHECK(find(editor, std::format("entity {} (Wheel (Left)) has no mesh",
          editor.scene().find_guid(id_of(second)))).object == id_of(second));
        (void) editor.ok("entity.destroy", core::json::object({{"entity", second}}));
        // The number of one object and the name of another: the name counts.
        CHECK(find(editor, std::format("entity {} (Wheel (Left)) has no mesh (yet)",
          editor.scene().find_guid(id_of(plain)))).object == id_of(guid));
        for (const std::string_view other : {"entity", "entity ", "entity 12", "entity 2:1", "every entity (Crate)"}) {
            CAPTURE(other);
            CHECK_FALSE(find(editor, other).found());
            CHECK(find(editor, other).missing.empty());
        }
    }

    TEST_CASE("message_target - a path in a message leads to the file or folder in Assets") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path assets = editor.project_directory() / "assets";
        (void) editor_test::write_tiny_png(assets / "my art" / "crate (1).png");
        (void) editor.ok("asset.import", core::json::object({{"source", "my art/crate (1).png"}}));
        const std::string file = "assets/my art/crate (1).png";
        for (const std::string_view text : {
          "'assets/my art/crate (1).png' is too large",
          "Cannot read assets://my art/crate (1).png.",
          "assets/my art/crate (1).png(12,5): error",
          R"(in A:\Games\Demo\assets\my art\crate (1).png:line 12)",
          "assets/gone.png and assets/my art/crate (1).png differ",
        }) {
            CAPTURE(text);
            CHECK(find(editor, text).path == file);
        }
        CHECK(find(editor, "Imported 3 files into assets/my art.").path == "assets/my art");
        // A file that went keeps its row in Assets, a script does not.
        editor_test::write_file_with_folders(assets / "scripts" / "Gone.cs", "public class Gone {}");
        (void) CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database()).scan();
        constexpr std::string_view SCRIPT = "assets/scripts/Gone.cs(4,50): CS1525: Invalid expression term ';'";
        CHECK(find(editor, SCRIPT).path == "assets/scripts/Gone.cs");
        std::filesystem::remove(assets / "scripts" / "Gone.cs");
        std::filesystem::remove(assets / "my art" / "crate (1).png");
        (void) CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database()).scan();
        CHECK_FALSE(find(editor, SCRIPT).found());
        CHECK(find(editor, SCRIPT).missing == "Not in Assets");
        CHECK(find(editor, file).path == file);
        const message_target gone = find(editor, "'assets/textures/gone.png' has no picture");
        CHECK_FALSE(gone.found());
        CHECK(gone.missing == "Not in Assets");
        for (const std::string_view other : {"No script in assets/ declares it", "myassets/my art", "Saved"}) {
            CAPTURE(other);
            CHECK_FALSE(find(editor, other).found());
            CHECK(find(editor, other).missing.empty());
        }
    }

    TEST_CASE("message_target - an object named in a message comes before a file") {
        editor_test::headless_editor editor = {};
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "crate.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "crate.png"}}));
        const std::string guid = editor.create_entity("Wall");
        const message_target both = find(editor, "entity 900:1 (Wall) cannot show 'assets/crate.png'");
        CHECK(both.object == id_of(guid));
        CHECK(both.path.empty());
        CHECK(find(editor, "entity 900:1 (Door) cannot show 'assets/crate.png'").path == "assets/crate.png");
    }
}
