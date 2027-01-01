#include "conjure/testing/doctest.h"

#include "editor_test_support.h"
#include "panel_test_support.h"

#include "editor/core/prefab_view.h"
#include "editor/ui/object_clipboard.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/undo_stack.h"

#include "conjure/scene/hierarchy.h"

#include <array>
#include <string_view>

using namespace conjure;
using namespace conjure::editor;

namespace {
    namespace clipboard = conjure::editor::ui::object_clipboard;
    using core::json::object;
    using editor_test::headless_editor;

    core::uuid make(headless_editor &editor, std::string_view name) {
        return core::uuid::parse(editor.create_entity(name)).value();
    }

    core::uuid parent_of(headless_editor &editor, core::uuid id) {
        const auto &scene = editor.scene();
        const auto child = scene.find_guid(id);
        REQUIRE_FALSE(child.is_null());
        return scene.guid_of(scene.tree().parent_of(child)).value_or(core::uuid{});
    }

    constexpr std::string_view PENDING = "Paste here to move the objects, or press Escape to cancel.";
}

TEST_SUITE("editor/ui/object_clipboard") {
    TEST_CASE("object_clipboard - a Cut stays in its own document and the source root travels only as a copy") {
        headless_editor editor = {};
        conjure::editor::ui::imgui_frame_scope scope{};
        editor_ui_test::use_panel_clipboard("");
        auto &context = editor.context();
        const auto source = editor.create_entity("Tree");
        const auto made = editor.ok("prefab.create", object({{"entity", source}, {"path", "Tree"}}));
        const auto leaf = make(editor, "Leaf");
        REQUIRE(clipboard::copy(context, leaf, true));
        const auto parked = context.object_transfer();
        REQUIRE(parked);
        const auto level = context.scene_token();
        const auto steps = context.undo().size();
        CONJURE_REQUIRE_OK(context.open_prefab(core::uuid::parse(made.root()["uuid"].as_string()).value()));
        auto &view = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
        {
            const prefab_target target(context, view.address());
            REQUIRE(static_cast<bool>(target));
            CHECK(context.scene_token() != level);
            CHECK_FALSE(context.object_transfer());
            CHECK_FALSE(clipboard::copy(context, {}, true));
            REQUIRE(clipboard::paste(context));
            REQUIRE(view.scene.tree().children_of(view.root).size() == 1);
            const auto child = view.selection.primary();
            REQUIRE(clipboard::copy(context, child, false));
            REQUIRE(clipboard::paste(context));
            CHECK(view.scene.tree().children_of(view.root).size() == 2);
            REQUIRE(clipboard::copy(context, view.scene.guid_of(view.root).value(), false));
        }
        CHECK(context.object_transfer() == parked);
        CHECK(context.undo().size() == steps);
        REQUIRE(view.history.size() == 2);
        for (int step = 0; step < 2; ++step) {
            const prefab_target target(context, view.address());
            CONJURE_REQUIRE_OK(context.dispatcher().execute({"history.undo", object({})}));
        }
        CHECK_FALSE(view.dirty);
        context.leave_prefab();
        REQUIRE_FALSE(context.viewed_prefab());
        REQUIRE(clipboard::paste(context));
        CHECK_FALSE(context.scene().find_guid(leaf).is_null());
        CHECK(context.scene().roots().size() == 3);
        CHECK(context.undo().size() == steps + 1);
    }

    TEST_CASE("object_clipboard - Cut waits for a valid destination and moves the group only once") {
        headless_editor editor = {};
        conjure::editor::ui::imgui_frame_scope scope{};
        editor_ui_test::use_panel_clipboard("");
        auto &context = editor.context();
        const auto root = make(editor, "Tree");
        const auto leaf = core::uuid::parse(editor.create_entity("Leaf", root.to_string())).value();
        const auto other = make(editor, "Stone");
        const auto box = make(editor, "Box");
        const auto original = editor.scene().find_guid(root);
        context.selection().set(std::array{other, leaf, root});
        (void) editor.ok("scene.save");
        const auto steps = context.undo().size();
        const auto revision = context.revision();
        REQUIRE(clipboard::copy(context, other, true));
        CHECK(clipboard::notice(context) == PENDING);
        CHECK(context.revision() == revision);
        CHECK_FALSE(context.scene_dirty());
        CHECK(context.undo().size() == steps);
        CHECK(editor.scene().roots().size() == 3);
        CHECK_FALSE(clipboard::paste(context, {.parent = leaf}));
        CHECK(context.undo().size() == steps);
        CHECK(parent_of(editor, root).is_null());
        CHECK(context.selection().size() == 3);
        REQUIRE(clipboard::paste(context, {.parent = box}));
        CHECK(editor.scene().find_guid(root) == original);
        CHECK(parent_of(editor, root) == box);
        CHECK(parent_of(editor, other) == box);
        CHECK(parent_of(editor, leaf) == root);
        CHECK(context.selection().size() == 2);
        CHECK(context.selection().primary() == root);
        CHECK(context.undo().size() == steps + 1);
        (void) editor.ok("history.undo");
        REQUIRE(editor.scene().roots().size() == 3);
        CHECK(editor.scene().roots()[0].entity == original);
        CHECK(editor.scene().roots()[1].entity == editor.scene().find_guid(other));
        (void) editor.ok("history.redo");
        REQUIRE(parent_of(editor, other) == box);
        REQUIRE(clipboard::paste(context, {.parent = core::uuid{}}));
        CHECK(context.selection().primary() != root);
        CHECK(parent_of(editor, root) == box);
        CHECK(editor.scene().roots().size() == 3);
    }

    TEST_CASE("object_clipboard - a move already at the end consumes Cut without recording a step") {
        headless_editor editor = {};
        conjure::editor::ui::imgui_frame_scope scope{};
        editor_ui_test::use_panel_clipboard("");
        auto &context = editor.context();
        const auto last = make(editor, "Last");
        const auto steps = context.undo().size();
        REQUIRE(clipboard::copy(context, last, true));
        REQUIRE(clipboard::paste(context));
        CHECK(context.undo().size() == steps);
        CHECK(clipboard::notice(context).empty());
        REQUIRE(clipboard::paste(context));
        CHECK(context.selection().primary() != last);
        CHECK(editor.scene().roots().size() == 2);
    }

    TEST_CASE("object_clipboard - only the unmodified local Cut can move objects") {
        headless_editor editor = {};
        conjure::editor::ui::imgui_frame_scope scope{};
        editor_ui_test::use_panel_clipboard("");
        auto &context = editor.context();
        const auto house = make(editor, "House");
        const auto road = make(editor, "Road");
        REQUIRE(clipboard::copy(context, house, true));
        SUBCASE("Escape") {
            ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
            scope.begin_frame();
            CHECK(clipboard::notice(context).empty());
            scope.end_frame();
            ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
            scope.begin_frame();
            scope.end_frame();
        }
        SUBCASE("source edited") {
            (void) editor.ok("entity.rename", object({{"entity", house.to_string()}, {"name", "New"}}));
        }
        SUBCASE("Undo and Redo") {
            (void) editor.ok("history.undo");
            (void) editor.ok("history.redo");
        }
        SUBCASE("another copy") {
            REQUIRE(clipboard::copy(context, house, false));
        }
        SUBCASE("text replaced and then restored") {
            const auto old = kit::clipboard_text();
            kit::set_clipboard_text("notes");
            CHECK_FALSE(clipboard::paste(context));
            kit::set_clipboard_text(old);
        }
        SUBCASE("Play and Stop") {
            (void) editor.ok("play.start");
            CHECK_FALSE(clipboard::available(context));
            CHECK_FALSE(clipboard::paste(context));
            CHECK_FALSE(clipboard::copy(context, house, true));
            (void) editor.ok("play.stop");
        }
        REQUIRE(clipboard::paste(context, {.parent = road}));
        CHECK(parent_of(editor, house).is_null());
        const auto pasted = context.selection().primary();
        REQUIRE(pasted != house);
        CHECK(parent_of(editor, pasted) == road);
    }

    TEST_CASE("object_clipboard - closing a scene leaves a copy with a message naming the source") {
        headless_editor editor = {};
        conjure::editor::ui::imgui_frame_scope scope{};
        editor_ui_test::use_panel_clipboard("");
        auto &context = editor.context();
        const auto root = make(editor, "Tree");
        (void) editor.ok("scene.save");
        REQUIRE(clipboard::copy(context, root, true));
        (void) editor.ok("scene.close");
        CHECK_FALSE(clipboard::available(context));
        (void) editor.ok("scene.new", object({{"name", "Destination"}}));
        REQUIRE(clipboard::paste(context));
        CHECK(context.selection().primary() != root);
        CHECK(editor.scene().roots().size() == 1);
        CHECK(clipboard::notice(context) == "Pasted copies. The originals are still in test_scene.");
        (void) editor.ok("scene.open", object({{"path", editor_test::TEST_SCENE}, {"discard", true}}));
        CHECK_FALSE(editor.scene().find_guid(root).is_null());
    }

    TEST_CASE("object_clipboard - a failed clipboard write or insufficient history leaves the scene intact") {
        headless_editor editor = {};
        conjure::editor::ui::imgui_frame_scope scope{};
        editor_ui_test::use_panel_clipboard("");
        auto &context = editor.context();
        const auto root = make(editor, "Birch");
        const auto box = make(editor, "Box");
        (void) editor.ok("scene.save");
        context.selection().set(std::array{root});
        context.undo().set_limits(100, 1);
        const auto before = editor.serialised_scene();
        const auto steps = context.undo().size();
        bool retry = false;
        SUBCASE("clipboard owner refuses the write") {
            ImGui::GetPlatformIO().Platform_SetClipboardTextFn = [](ImGuiContext *, const char *) {};
            CHECK_FALSE(clipboard::copy(context, root, true));
            CHECK(clipboard::notice(context) == "Could not put the objects on the clipboard.");
        }
        SUBCASE("the move does not fit") {
            retry = true;
            REQUIRE(clipboard::copy(context, root, true));
            CHECK_FALSE(clipboard::paste(context, {.parent = box}));
        }
        CHECK(context.selection().primary() == root);
        CHECK(context.undo().size() == steps);
        CHECK_FALSE(context.scene_dirty());
        CHECK(editor.serialised_scene() == before);
        if (retry) {
            context.undo().set_limits(100, 32 * MIB);
            REQUIRE(clipboard::paste(context, {.parent = box}));
            CHECK(parent_of(editor, root) == box);
        }
    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    TEST_CASE("object_clipboard - incoming links keep pointing to the moved original") {
        headless_editor editor = {};
        conjure::editor::ui::imgui_frame_scope scope{};
        editor_ui_test::use_panel_clipboard("");
        const auto frame = make(editor, "Frame");
        const auto door = editor.create_entity("Door");
        const auto room = make(editor, "Room");
        (void) editor.ok("component.add", object({
          {"entity", door}, {"type", "joint"}, {"value", object({{"other", frame.to_string()}})}
        }));
        REQUIRE(clipboard::copy(editor.context(), frame, true));
        REQUIRE(clipboard::paste(editor.context(), {.parent = room}));
        CHECK(parent_of(editor, frame) == room);
        const auto joint = editor.ok("component.get", object({{"entity", door}, {"path", "joint"}}));
        CHECK(joint.root()["value"]["other"].as_string() == frame.to_string());
    }
#endif
}
