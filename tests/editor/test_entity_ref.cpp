#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/string_id.h"
#include "conjure/core/uuid.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/entity_ref.h"

#include <format>
#include <string>
#include <vector>

// entity_ref.h (docs/design/04_editor.md 3.5): guids and hierarchy paths.

using namespace conjure;
using namespace conjure::editor;

TEST_SUITE("editor/entity_ref") {

    TEST_CASE("entity_ref::resolve - a guid string names its entity") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Named");
        const core::json::document reference = core::json::document::from_value(
          core::json::object({{"v", guid}}).root()["v"]
        );
        const core::result<ecs::entity> entity = entity_ref::resolve(reference.root(), editor.scene());
        CONJURE_REQUIRE_OK(entity);
        CHECK(editor.scene().name_of(entity.value()).view() == "Named");
        CHECK(entity_ref::looks_like_guid(guid));
        CHECK_FALSE(entity_ref::looks_like_guid("Root/Child"));
        const core::result<core::uuid> back = entity_ref::guid_of(editor.scene(), entity.value());
        CONJURE_REQUIRE_OK(back);
        CHECK(back.value().to_string() == guid);
        CHECK(entity_ref::to_json(back.value()) == guid);
    }

    TEST_CASE("entity_ref - failed editor lookups do not keep the spelling of a query") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Stored");
        for (u32 index = 0; index < 12; ++index) {
            const auto miss = std::format("MissingLookupF725_{}", index);
            const auto path = "Stored/" + miss;
            const auto field = miss + ".value";
            CHECK(editor.fail("entity.get", core::json::object({{"entity", path}})) ==
              protocol_error_code::ENTITY_NOT_FOUND);
            CHECK(editor.fail("component.get", core::json::object({{"entity", root}, {"path", field}})) ==
              protocol_error_code::TYPE_NOT_FOUND);
            CHECK(editor.fail("module.load", core::json::object({{"name", miss}})) ==
              protocol_error_code::INVALID_ARGS);
            const auto hits = editor.ok("entity.find", core::json::object({{"name", miss}, {"tag", miss}}));
            CHECK(hits.root()["total"].as_u64() == 0);
            CHECK(core::string_id::from_hash(core::hash::fnv1a64(miss)).view().empty());
            CHECK(core::string_id::from_hash(core::hash::fnv1a64(field)).view().empty());
        }
        CHECK(editor.scene().name_of(editor.scene().find_guid(*core::uuid::parse(root))).view() == "Stored");
    }

    TEST_CASE("entity_ref - a missing module name stays out of the shared string table") {
        editor_test::headless_editor editor = {};
        const std::string miss = "UnregisteredModuleF725";
        const auto reply = editor.send("module.reload", core::json::object({{"name", miss}}));
        CHECK(reply.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(reply.errorMessage.find(miss) != std::string::npos);
        CHECK(core::string_id::from_hash(core::hash::fnv1a64(miss)).view().empty());
    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    TEST_CASE("entity_ref - a missing physics layer stays out of the shared string table") {
        editor_test::headless_editor editor = {};
        const std::string miss = "UnregisteredLayerF725";
        const auto reply = editor.send("physics.raycast", core::json::object({
          {"origin", core::json::array({0.0f, 1.0f, 0.0f})},
          {"direction", core::json::array({0.0f, -1.0f, 0.0f})},
          {"layers", core::json::array({miss})},
        }));
        CHECK(reply.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(reply.errorMessage.find(miss) != std::string::npos);
        CHECK(core::string_id::from_hash(core::hash::fnv1a64(miss)).view().empty());
    }
#endif

    TEST_CASE("entity_ref::resolve - a path walks names from the roots") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Root");
        const std::string child = editor.create_entity("Child", root);
        const std::string grandchild = editor.create_entity("Leaf", child);
        const core::json::document reference = core::json::document::from_value(
          core::json::object({{"v", "Root/Child/Leaf"}}).root()["v"]
        );
        const core::result<ecs::entity> entity = entity_ref::resolve(reference.root(), editor.scene());
        CONJURE_REQUIRE_OK(entity);
        CHECK(entity_ref::guid_of(editor.scene(), entity.value()).value().to_string() == grandchild);
        CHECK(entity_ref::path_of(editor.scene(), entity.value()) == "Root/Child/Leaf");
        const core::json::document missing = core::json::document::from_value(
          core::json::object({{"v", "Root/Nope"}}).root()["v"]
        );
        CONJURE_CHECK_ERROR(entity_ref::resolve(missing.root(), editor.scene()), protocol_error_code::ENTITY_NOT_FOUND);
        const core::json::document number = core::json::document::from_value(
          core::json::object({{"v", 12}}).root()["v"]
        );
        CONJURE_CHECK_ERROR(entity_ref::resolve(number.root(), editor.scene()), protocol_error_code::INVALID_ARGS);
        const core::json::document empty = core::json::document::from_value(
          core::json::object({{"v", ""}}).root()["v"]
        );
        CONJURE_CHECK_ERROR(entity_ref::resolve(empty.root(), editor.scene()), protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("regression - F589 an empty ancestor cannot turn a child path into another root's name") {
        editor_test::headless_editor editor = {};
        scene::scene &target = editor.scene();
        const auto root = target.create_entity(core::string_id::intern(""));
        CONJURE_REQUIRE_OK(root);
        const auto child = target.create_entity(core::string_id::intern("Enemy"), root.value());
        CONJURE_REQUIRE_OK(child);
        CONJURE_REQUIRE_OK(target.create_entity(core::string_id::intern("Enemy")));

        const std::string unnamed = std::format("#{}", root.value().index);
        CHECK(entity_ref::path_of(target, root.value()) == unnamed);
        const std::string path = entity_ref::path_of(target, child.value());
        CHECK(path == unnamed + "/Enemy");
        const auto reference = core::json::init_value(path).to_document();
        CONJURE_CHECK_ERROR(entity_ref::resolve(reference.root(), target), protocol_error_code::ENTITY_NOT_FOUND);

        CONJURE_REQUIRE_OK(target.set_name(root.value(), core::string_id()));
        CHECK(entity_ref::path_of(target, child.value()) == unnamed + "/Enemy");
        CONJURE_REQUIRE_OK(target.set_name(root.value(), core::string_id::from_hash(0xdeadbeefULL)));
        CHECK(entity_ref::path_of(target, child.value()) == "#00000000deadbeef/Enemy");
    }

    TEST_CASE("entity_ref::resolve - an ambiguous path lists the candidates") {
        editor_test::headless_editor editor = {};
        const std::string first = editor.create_entity("Twin");
        const std::string second = editor.create_entity("Twin");
        const core::json::document reference = core::json::document::from_value(
          core::json::object({{"v", "Twin"}}).root()["v"]
        );
        core::json::document details = core::json::document::object();
        const core::result<ecs::entity> entity = entity_ref::resolve(reference.root(), editor.scene(), &details);
        CONJURE_CHECK_ERROR(entity, protocol_error_code::INVALID_ARGS);
        REQUIRE(details.root()["candidates"].size() == 2);
        CHECK(details.root()["candidates"][0].as_string() == first);
        CHECK(details.root()["candidates"][1].as_string() == second);
        // Through the protocol the details reach the response.
        const protocol_response response = editor.send("entity.get", core::json::object({{"entity", "Twin"}}));
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorDetails.root()["candidates"].size() == 2);
    }

    TEST_CASE("entity_ref::resolve - a stale guid is ENTITY_NOT_FOUND") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Gone");
        (void) editor.ok("entity.destroy", core::json::object({{"entity", guid}}));
        const core::json::document reference = core::json::document::from_value(
          core::json::object({{"v", guid}}).root()["v"]
        );
        CONJURE_CHECK_ERROR(
          entity_ref::resolve(reference.root(), editor.scene()),
          protocol_error_code::ENTITY_NOT_FOUND
        );
        const core::json::document unknown = core::json::document::from_value(
          core::json::object({{"v", core::uuid::generate().to_string()}}).root()["v"]
        );
        CONJURE_CHECK_ERROR(entity_ref::resolve(unknown.root(), editor.scene()), protocol_error_code::ENTITY_NOT_FOUND);
    }

    TEST_CASE("entity_ref::resolve_many - resolves arrays and rejects anything else") {
        editor_test::headless_editor editor = {};
        const std::string a = editor.create_entity("A");
        const std::string b = editor.create_entity("B");
        const core::json::document list = core::json::array({a, "B"});
        const core::result<std::vector<ecs::entity>> entities = entity_ref::resolve_many(list.root(), editor.scene());
        CONJURE_REQUIRE_OK(entities);
        REQUIRE(entities.value().size() == 2);
        CHECK(entity_ref::guid_of(editor.scene(), entities.value()[1]).value().to_string() == b);
        const core::json::document notList = core::json::object({{"x", 1}});
        CONJURE_CHECK_ERROR(
          entity_ref::resolve_many(notList.root(), editor.scene()),
          protocol_error_code::INVALID_ARGS
        );
        const core::json::document withMissing = core::json::array({a, "Nobody"});
        CONJURE_CHECK_ERROR(
          entity_ref::resolve_many(withMissing.root(), editor.scene()),
          protocol_error_code::ENTITY_NOT_FOUND
        );
    }

    TEST_CASE("entity_ref::guid_of - a dead entity is ENTITY_NOT_FOUND") {
        editor_test::headless_editor editor = {};
        CONJURE_CHECK_ERROR(
          entity_ref::guid_of(editor.scene(), ecs::NULL_ENTITY),
          protocol_error_code::ENTITY_NOT_FOUND
        );
    }
}
