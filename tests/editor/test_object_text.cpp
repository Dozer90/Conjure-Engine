#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "editor/core/object_text.h"

#include <string>

using namespace conjure;
using namespace conjure::editor;

namespace {
    objects::group sample_group() {
        objects::group result = {};
        result.source = core::uuid::generate();
        result.copy = core::uuid::generate();
        result.cut = true;
        result.file.kind = scene::prefab_file_kind::SCENE;
        result.file.name = "Hall";
        const auto root = core::uuid::generate();
        result.roots.push_back({root, core::uuid::generate()});
        result.roots.front().world[3][0] = 18.5f;
        result.roots.front().above[0][0] = -1.0f;
        result.file.entities.push_back({.guid = root});
        auto &child = result.file.instances.emplace_back();
        child.guid = core::uuid::generate();
        child.name = "Chair";
        child.prefab = core::uuid::generate();
        child.place.parent.ids.push_back(root);
        return result;
    }
}

TEST_SUITE("editor/object_text") {
    TEST_CASE("object_text - one marked group carries its root pose and an unresolved child without loading") {
        editor_test::headless_editor editor = {};
        const auto group = sample_group();
        const auto encoded = objects::write(group);
        REQUIRE(encoded.has_value());
        CHECK(encoded->root()["format"].as_string() == "conjure.objects");
        CHECK(encoded->root()["version"].as_i64() == 1);
        const auto read = objects::parse(encoded->to_string(), editor.context().components());
        REQUIRE(read.has_value());
        CHECK(read->copy == group.copy);
        CHECK(read->source == group.source);
        CHECK(read->cut);
        REQUIRE(read->roots.size() == 1);
        CHECK(read->roots.front().parent == group.roots.front().parent);
        CHECK(read->roots.front().world[3][0] == 18.5f);
        CHECK(read->roots.front().above[0][0] == -1.0f);
        REQUIRE(read->file.instances.size() == 1);
        CHECK(read->file.instances.front().prefab == group.file.instances.front().prefab);
        CHECK(read->file.instances.front().place.parent.ids.front() == read->roots.front().id);
        CHECK(editor.scene().roots().empty());
    }

    TEST_CASE("object_text - reject damaged or foreign packets before placing anything") {
        editor_test::headless_editor editor = {};
        const auto &registry = editor.context().components();
        auto group = sample_group();
        auto packet = objects::write(group);
        REQUIRE(packet.has_value());
        SUBCASE("duplicate key") {
            const auto twice = std::string("{\"version\":1,") + packet->to_string().substr(1);
            CHECK_FALSE(objects::parse(twice, registry).has_value());
        }
        SUBCASE("other text") {
            CHECK_FALSE(objects::parse("{}", registry).has_value());
            packet->set("format", "other");
            CHECK_FALSE(objects::read(packet->root(), registry).has_value());
        }
        SUBCASE("future version") {
            packet->set("version", 2);
            CHECK_FALSE(objects::read(packet->root(), registry).has_value());
        }
        SUBCASE("root repeated") {
            group.roots.push_back(group.roots.front());
            const auto twice = objects::write(group);
            REQUIRE(twice.has_value());
            CHECK_FALSE(objects::read(twice->root(), registry).has_value());
        }
        SUBCASE("parent cycle") {
            auto &child = group.file.instances.front();
            child.place.parent.ids.front() = child.guid;
            const auto cycle = objects::write(group);
            REQUIRE(cycle.has_value());
            CHECK_FALSE(objects::read(cycle->root(), registry).has_value());
        }
        SUBCASE("not affine") {
            group.roots.front().world[3][3] = 0.0f;
            const auto bad = objects::write(group);
            REQUIRE(bad.has_value());
            CHECK_FALSE(objects::read(bad->root(), registry).has_value());
        }
        SUBCASE("unknown component") {
            group.file.entities.front().components.set("unknown.component", core::json::document::object());
            const auto bad = objects::write(group);
            REQUIRE(bad.has_value());
            CHECK_FALSE(objects::read(bad->root(), registry).has_value());
        }
        SUBCASE("64 MiB before parsing") {
            std::string text = packet->to_string();
            text.resize(64 * MIB, ' ');
            CHECK(objects::parse(text, registry).has_value());
            text += ' ';
            CHECK_FALSE(objects::parse(text, registry).has_value());
        }
        CHECK(editor.scene().roots().empty());
    }
}
