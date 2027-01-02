#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"

#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/scene_error.h"

#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/result.h"
#include "conjure/core/uuid.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace conjure;
using core::json::document;
using scene::prefab_file;
using scene::scene_error;
using scene::write_prefab_file;

namespace {

    constexpr auto WARN_LEVEL = core::log_level::WARN;

    core::uuid part_id(u64 index) {
        return core::uuid(0, index);
    }

    // Keep the examples legible and let raw JSON carry identical keys through to the reader.
    document input(std::string text) {
        for (auto at = text.find('@'); at != std::string::npos; at = text.find('@', at)) {
            const auto digit = text[at + 1];
            REQUIRE(digit >= '0');
            REQUIRE(digit <= '9');
            text.replace(at, 2, part_id(static_cast<u64>(digit - '0')).to_string());
        }
        auto parsed = document::parse(text);
        CONJURE_REQUIRE_OK(parsed);
        return std::move(parsed).value();
    }

    core::result<prefab_file> read(std::string text) {
        const auto parsed = input(std::move(text));
        return scene::read_prefab_file(parsed.root(), "Car.prefab");
    }

    core::result<prefab_file> car(std::string extra = {}) {
        return read(R"({"format":"conjure.prefab","version":2,"name":"Car",)"
          R"("entities":[{"guid":"@9","components":{}}])" + extra + "}");
    }

    core::result<prefab_file> changes(std::string rows) {
        return car(R"(,"changes":[)" + rows + "]");
    }

    core::result<prefab_file> change(std::string edit) {
        return changes(R"({"part":["@2","@3"],"components":{"Script":)" + edit + "}}");
    }

    std::string written(const prefab_file &file) {
        auto result = write_prefab_file(file);
        CONJURE_REQUIRE_OK(result);
        return std::move(result).value();
    }

    prefab_file again(const prefab_file &file) {
        const auto text = written(file);
        auto parsed = read(text);
        CONJURE_REQUIRE_OK(parsed);
        CHECK(written(parsed.value()) == text);
        return std::move(parsed).value();
    }

    std::vector<std::string> lines(const std::string &text) {
        std::vector<std::string> result = {};
        usize start = 0;
        for (usize at = 0; at < text.size(); ++at) {
            if (text[at] == '\n') {
                result.push_back(text.substr(start, at - start));
                start = at + 1;
            }
        }
        CHECK(start == text.size());
        return result;
    }
}

TEST_SUITE("scene/prefab_file") {

    TEST_CASE("read_file_version - scene and prefab headers distinguish both generations") {
        for (const auto kind : {"conjure.prefab", "conjure.scene"}) {
            for (const u32 version : {1u, 2u}) {
                auto header = document::object();
                header.set("format", kind);
                header.set("version", version);
                const auto found = scene::read_file_version(header.root());
                CONJURE_REQUIRE_OK(found);
                CHECK(found.value() == version);
                if (version == 1) {
                    header.set("entities", document::array());
                    CONJURE_CHECK_ERROR(scene::read_prefab_file(header.root(), "old"), scene_error::BAD_FORMAT);
                }
            }
        }
        for (const auto bad : {
               R"({"format":"other","version":1})", R"({"version":1})", R"({"format":"conjure.scene"})",
               R"({"format":"conjure.prefab","version":2.0})", R"({"format":"conjure.prefab","version":-1})",
               R"({"format":"conjure.scene","version":0})", R"({"format":"conjure.scene","version":1,"version":2})"
             }) {
            CAPTURE(bad);
            const auto header = input(bad);
            CONJURE_CHECK_ERROR(scene::read_file_version(header.root()), scene_error::BAD_FORMAT);
        }
    }

    TEST_CASE("prefab_file - a newer version names both numbers") {
        const auto json = input(R"({"format":"conjure.scene","version":3})");
        CONJURE_CHECK_ERROR(scene::read_file_version(json.root()), scene_error::UNSUPPORTED_VERSION);
        const auto parsed = scene::read_prefab_file(json.root(), "Race.scene");
        CONJURE_CHECK_ERROR(parsed, scene_error::UNSUPPORTED_VERSION);
        REQUIRE_FALSE(parsed.has_value());
        const auto &message = parsed.get_error().message();
        CHECK(message.find("Race.scene") != std::string::npos);
        CHECK(message.find("the file is version 3, this build reads up to 2") != std::string::npos);
    }

    TEST_CASE("prefab_file - damage names the file field and part and cannot look like an empty scene") {
        for (const auto bad : {
               "null", "[]", R"({"version":2,"format":"conjure.scene","settings":{},"archive":{"entities":[]}})",
               R"({"version":2,"format":"conjure.scene","entities":[],"settings":[]})"
             }) {
            CONJURE_CHECK_ERROR(read(bad), scene_error::BAD_FORMAT);
        }
        for (const auto bad : {
               R"(,"entities":[])", R"(,"changes":{})", R"(,"references":[])", R"(,"oldIds":[])",
               R"(,"instances":false)", R"(,"name":"Other")", R"(,"guids":[])", R"(,"settings":{})"
             }) {
            CAPTURE(bad);
            CONJURE_CHECK_ERROR(car(bad), scene_error::BAD_FORMAT);
        }
        const auto damaged = read(R"({"format":"conjure.prefab","version":2,"entities":[{"guid":"@7"}]})");
        CONJURE_CHECK_ERROR(damaged, scene_error::BAD_FORMAT);
        REQUIRE_FALSE(damaged.has_value());
        const auto &message = damaged.get_error().message();
        CHECK(message.find("Car.prefab") != std::string::npos);
        CHECK(message.find("components") != std::string::npos);
        CHECK(message.find(part_id(7).to_string()) != std::string::npos);
    }

    TEST_CASE("prefab_file - the only prefab root comes first even when its id sorts last") {
        const std::string header = R"({"format":"conjure.prefab","version":2,"entities":[)";
        CONJURE_CHECK_ERROR(read(header + "]}"), scene_error::BAD_FORMAT);
        CONJURE_CHECK_ERROR(read(header + R"({"guid":"@1","components":{}},{"guid":"@2","components":{}}]})"),
          scene_error::BAD_FORMAT);
        const std::string child = R"({"guid":"@1","parent":["@9"],"components":{}})";
        const std::string root = R"({"guid":"@9","components":{}})";
        CONJURE_CHECK_ERROR(read(header + child + "," + root + "]}"), scene_error::BAD_FORMAT);
        auto parsed = read(header + root + "," + child + "]}");
        CONJURE_REQUIRE_OK(parsed);
        REQUIRE(parsed->entities.size() == 2);
        std::swap(parsed->entities.front(), parsed->entities.back());
        const auto saved = again(parsed.value());
        REQUIRE(saved.entities.size() == 2);
        CHECK(saved.entities.front().guid == part_id(9));
        CHECK(saved.entities.back().place.parent == scene::prefab_path{{part_id(9)}});
        CHECK(parsed->entities.front().guid == part_id(1));
    }

    TEST_CASE("prefab_file - own entities cannot carry parents or instance markers in their components") {
        for (const auto forbidden :
             {"conjure.scene.parent", "conjure.scene.prefab_link", "conjure.scene.prefab_instance"}) {
            CAPTURE(forbidden);
            const std::string head = R"({"format":"conjure.prefab","version":2,"entities":[{"guid":"@1",)";
            CONJURE_CHECK_ERROR(read(head + R"("components":{")" + forbidden + R"(":{}}}]})"),
              scene_error::BAD_FORMAT);
        }
    }

    TEST_CASE("prefab_file - own and instance guids must all be distinct and nonzero") {
        CONJURE_CHECK_ERROR(read(R"({"format":"conjure.prefab","version":2,)"
          R"("entities":[{"guid":"@0","components":{}}]})"),
          scene_error::BAD_FORMAT);
        CONJURE_CHECK_ERROR(car(R"(,"instances":[{"guid":"@9","prefab":"@3","name":"Wheel",)"
          R"("parent":["@9"],"transform":{}}])"), scene_error::DUPLICATE_GUID);
        CONJURE_CHECK_ERROR(read(R"({"format":"conjure.scene","version":2,"settings":{},"entities":[)"
          R"({"guid":"@2","components":{}},{"guid":"@2","components":{}}]})"), scene_error::DUPLICATE_GUID);
    }

    TEST_CASE("prefab_file - an instance keeps its name and transform and requires a prefab") {
        const auto parsed = car(R"(,"instances":[{"guid":"@3","prefab":"@5","name":"R\"L",)"
          R"("parent":["@9"],"transform":{"position":[4,0,0]}}])");
        CONJURE_REQUIRE_OK(parsed);
        const auto saved = again(parsed.value());
        REQUIRE(saved.instances.size() == 1);
        CHECK(saved.instances[0].prefab == part_id(5));
        CHECK(saved.instances[0].name == "R\"L");
        CHECK(saved.instances[0].transform.root()["position"][0].as_i64() == 4);
        for (const auto id : {"null", "\"@0\"", "\"bad\""}) {
            const std::string start =
              R"(,"instances":[{"guid":"@3","parent":["@9"],"name":"W","transform":{},"prefab":)";
            CONJURE_CHECK_ERROR(car(start + id + "}]"), scene_error::BAD_FORMAT);
        }
        CONJURE_CHECK_ERROR(car(R"(,"instances":[{"guid":"@1","prefab":"@2","name":"W","transform":{}}])"),
          scene_error::BAD_FORMAT);
    }

    TEST_CASE("prefab_file - sibling position distinguishes absent and explicit anchors and bounds order") {
        const auto parsed = car(R"(,"instances":[{"guid":"@2","prefab":"@5","name":"A","transform":{},)"
          R"("parent":["@9"],"after":["@3","@1"],"order":4294967295}])");
        CONJURE_REQUIRE_OK(parsed);
        const auto saved = again(parsed.value());
        REQUIRE(saved.instances.size() == 1);
        const auto &place = saved.instances.front().place;
        CHECK((place.after == scene::prefab_path{{part_id(3), part_id(1)}}));
        CHECK(place.order == std::numeric_limits<u32>::max());
        REQUIRE(saved.entities.size() == 1);
        CHECK(saved.entities.front().place.after.empty());
        CHECK(saved.entities.front().place.order == 0);
        for (const auto order : {"-1", "4294967296", "0.5", "null"}) {
            const std::string row = R"({"part":["@1"],"parent":null,"after":null,"order":)";
            CONJURE_CHECK_ERROR(changes(row + order + "}"), scene_error::BAD_FORMAT);
        }
    }

    TEST_CASE("prefab_file - paths contain between one and thirty two nonzero ids") {
        for (const auto bad : {R"({"part":[]})", R"({"part":["@0"]})", R"({"part":"@1"})", R"({"part":[17]})"}) {
            CONJURE_CHECK_ERROR(changes(bad), scene_error::BAD_FORMAT);
        }
        std::string path = R"({"part":["@1")";
        for (u32 i = 1; i < scene::MAX_PREFAB_PATH_LENGTH; ++i) {
            path += R"(,"@2")";
        }
        CONJURE_REQUIRE_OK(changes(path + "]}"));
        CONJURE_CHECK_ERROR(changes(path + R"(,"@3"]})"), scene_error::BAD_FORMAT);
    }

    TEST_CASE("prefab_file - disjoint changes merge once per path and warn once per file") {
        testing::log_capture logs = {};
        const auto parsed = changes(R"({"part":["@5"],"components":{"A":{"add":{}}}},)"
          R"({"part":["@2"],"components":{"A":{"removed":true}}},)"
          R"({"part":["@5"],"components":{"B":{"set":{"value":4}}}},)"
          R"({"part":["@2"],"components":{"C":{"add":{}}}})");
        CONJURE_REQUIRE_OK(parsed);
        REQUIRE(parsed->changes.size() == 2);
        CHECK(parsed->changes[0].components.root()["C"].contains("add"));
        CHECK(parsed->changes[0].components.root()["A"]["removed"].as_bool());
        CHECK(parsed->changes[1].components.root()["B"]["set"]["value"].as_i64() == 4);
        CHECK(parsed->changes[1].components.root()["A"].contains("add"));
        CHECK(logs.count(WARN_LEVEL) == 1);
        CHECK(logs.contains(WARN_LEVEL, "Car.prefab"));
        CHECK(logs.contains(WARN_LEVEL, part_id(2).to_string()));
    }

    TEST_CASE("prefab_file - repeated component changes fail in one row or across rows") {
        CONJURE_CHECK_ERROR(changes(R"({"part":["@3"],"components":{"A":{"add":{}},"A":{"removed":true}}})"),
          scene_error::BAD_FORMAT);
        CONJURE_CHECK_ERROR(changes(R"({"part":["@3"],"components":{"A":{"set":{"x":2}}}},)"
          R"({"part":["@3"],"components":{"A":{"set":{"y":3}}}})"), scene_error::BAD_FORMAT);
    }

    TEST_CASE("prefab_file - a change on an own part stays with one warning") {
        testing::log_capture logs = {};
        const auto parsed = changes(R"({"part":["@9"],"components":{"A":{"set":{"x":3}}}})");
        CONJURE_REQUIRE_OK(parsed);
        REQUIRE(parsed->changes.size() == 1);
        CHECK(parsed->changes[0].components.root()["A"]["set"]["x"].as_i64() == 3);
        CHECK(logs.count(WARN_LEVEL) == 1);
        CHECK(logs.contains(WARN_LEVEL, "changes"));
        CHECK(logs.contains(WARN_LEVEL, part_id(9).to_string()));
    }

    TEST_CASE("prefab_file - a component change has exactly one state") {
        for (const auto invalid : {
               R"({})", R"({"add":{},"set":{}})", R"({"removed":true,"list":[]})", R"({"set":42})",
               R"({"set":{},"set":{}})", R"({"removed":false})", R"({"list":{}})"
             }) {
            CAPTURE(invalid);
            CONJURE_CHECK_ERROR(change(invalid), scene_error::BAD_FORMAT);
        }
    }

    TEST_CASE("prefab_file - an off key needs its neighbour and changes only by add or removal") {
        const auto parsed = read(R"({"format":"conjure.prefab","version":2,)"
          R"("entities":[{"guid":"@1","components":{"Lamp:off":{},"Lamp":{}}}],)"
          R"("changes":[{"part":["@2"],"components":{"Lamp:off":{"add":{}},"Bell:off":{"removed":true}}}]})");
        CONJURE_REQUIRE_OK(parsed);
        const auto saved = again(parsed.value());
        REQUIRE(saved.entities.size() == 1);
        CHECK(saved.entities[0].components.root().contains("Lamp:off"));
        REQUIRE(saved.changes.size() == 1);
        CHECK(saved.changes[0].components.root()["Lamp:off"].contains("add"));
        CHECK(saved.changes[0].components.root()["Bell:off"]["removed"].as_bool());
        CONJURE_CHECK_ERROR(read(R"({"format":"conjure.prefab","version":2,)"
          R"("entities":[{"guid":"@1","components":{"Lamp:off":{}}}]})"), scene_error::BAD_FORMAT);
        for (const auto state : {R"({"set":{}})", R"({"list":[]})", R"({"add":{"x":3}})"}) {
            const std::string prefix = R"({"part":["@1"],"components":{"X:off":)";
            CONJURE_CHECK_ERROR(changes(prefix + state + "}}"), scene_error::BAD_FORMAT);
        }
    }

    TEST_CASE("prefab_file - a list addresses one occurrence of each hash at a time") {
        const auto parsed = change(R"({"list":[{"hash":81,"nth":1,"set":{"X":42},"clear":["Y"],)"
          R"("entityFields":["X"]},{"hash":81,"nth":2,"removed":true},{"hash":82,"nth":1,"removed":true}]})");
        CONJURE_REQUIRE_OK(parsed);
        const auto saved = again(parsed.value());
        REQUIRE(saved.changes.size() == 1);
        const auto list = saved.changes.front().components.root()["Script"]["list"];
        REQUIRE(list.size() == 3);
        CHECK(list[0]["set"]["X"].as_i64() == 42);
        CHECK(list[0]["clear"][0].as_string() == "Y");
        CHECK(list[0]["entityFields"][0].as_string() == "X");
        CHECK(list[1]["removed"].as_bool());
        CHECK(list[2]["hash"].as_i64() == 82);
        CONJURE_CHECK_ERROR(change(R"({"list":[{"hash":81,"nth":1,"removed":true},)"
          R"({"hash":81,"nth":1,"set":{"X":4}}]})"), scene_error::BAD_FORMAT);
        CONJURE_CHECK_ERROR(change(R"({"list":[{"hash":81,"nth":-1}]})"), scene_error::BAD_FORMAT);
        CONJURE_CHECK_ERROR(change(R"({"list":[{"hash":81,"nth":0,"clear":[3]}]})"), scene_error::BAD_FORMAT);
    }

    TEST_CASE("prefab_file - list switches allow true overrides and omit true on added scripts") {
        const auto parsed = change(R"({"list":[{"hash":18446744073709551615,"nth":0,"enabled":true},)"
          R"({"add":{"hash":4,"enabled":true,"fields":{}}},{"add":{"hash":4,"enabled":false,"fields":{}}}]})");
        CONJURE_REQUIRE_OK(parsed);
        const auto saved = again(parsed.value());
        REQUIRE(saved.changes.size() == 1);
        const auto list = saved.changes.front().components.root()["Script"]["list"];
        CHECK(list[0]["hash"].as_u64() == std::numeric_limits<u64>::max());
        CHECK(list[0]["enabled"].as_bool());
        CHECK_FALSE(list[1]["add"].contains("enabled"));
        CHECK_FALSE(list[2]["add"]["enabled"].as_bool(true));
        CONJURE_CHECK_ERROR(change(R"({"list":[{"hash":1,"nth":0,"enabled":1}]})"), scene_error::BAD_FORMAT);
        CONJURE_CHECK_ERROR(change(R"({"list":[{"add":{"hash":1,"enabled":"false"}}]})"), scene_error::BAD_FORMAT);
        CONJURE_CHECK_ERROR(change(R"({"list":[{"add":{"hash":1,"enabled":true,"enabled":false}}]})"),
          scene_error::BAD_FORMAT);
    }

    TEST_CASE("prefab_file - only a direct instance ignores name and transform sets") {
        testing::log_capture logs = {};
        const auto parsed = car(R"(,"instances":[{"guid":"@1","prefab":"@2","parent":["@9"],)"
          R"("name":"Door","transform":{}}],"changes":[{"part":["@1"],"components":{)"
          R"("conjure.scene.name":{"set":{"value":"Other"}},"conjure.scene.local_transform":{"set":{}},)"
          R"("Tag":{"set":{"value":4}}}},{"part":["@1","@3"],"components":{)"
          R"("conjure.scene.name":{"set":{"value":"Latch"}},"conjure.scene.local_transform":{"set":{}}}}])");
        CONJURE_REQUIRE_OK(parsed);
        REQUIRE(parsed->changes.size() == 2);
        CHECK(parsed->changes[0].components.root().size() == 1);
        CHECK(parsed->changes[0].components.root().contains("Tag"));
        CHECK(parsed->changes[1].components.root().size() == 2);
        CHECK(logs.count(WARN_LEVEL) == 1);
        CHECK(logs.contains(WARN_LEVEL, part_id(1).to_string()));
    }

    TEST_CASE("prefab_file - removed parts drop other keys with one warning") {
        testing::log_capture logs = {};
        const auto parsed = changes(R"({"part":["@1"],"removed":true,"components":{"Lost":{"add":{}}}},)"
          R"({"part":["@2"],"removed":true,"prefab":"bad","parent":null})");
        CONJURE_REQUIRE_OK(parsed);
        CHECK(logs.count(WARN_LEVEL) == 1);
        CHECK(logs.contains(WARN_LEVEL, "removed"));
        const auto saved = again(parsed.value());
        REQUIRE(saved.changes.size() == 2);
        for (const auto &row : saved.changes) {
            CHECK(row.removed);
            CHECK_FALSE(row.prefab.has_value());
            CHECK_FALSE(row.place.has_value());
            CHECK(row.components.root().size() == 0);
        }
        CONJURE_CHECK_ERROR(changes(R"({"part":["@1"],"removed":false})"), scene_error::BAD_FORMAT);
    }

    TEST_CASE("prefab_file - a move names parent anchor and order together") {
        const auto parsed = changes(R"({"part":["@1"],"parent":null,"after":null,"order":0},)"
          R"({"part":["@2"],"parent":["@7"],"after":["@1"],"order":42})");
        CONJURE_REQUIRE_OK(parsed);
        const auto saved = again(parsed.value());
        REQUIRE(saved.changes.size() == 2);
        REQUIRE(saved.changes[0].place.has_value());
        CHECK(saved.changes[0].place->parent.empty());
        REQUIRE(saved.changes[1].place.has_value());
        CHECK(saved.changes[1].place->parent == scene::prefab_path{{part_id(7)}});
        CHECK(saved.changes[1].place->after == scene::prefab_path{{part_id(1)}});
        CHECK(saved.changes[1].place->order == 42);
        CONJURE_CHECK_ERROR(changes(R"({"part":["@1"],"parent":null,"order":0})"), scene_error::BAD_FORMAT);
        CONJURE_CHECK_ERROR(changes(R"({"part":["@1"],"after":null,"order":0})"), scene_error::BAD_FORMAT);
        CONJURE_CHECK_ERROR(changes(R"({"part":["@1"],"parent":null,"after":null})"), scene_error::BAD_FORMAT);
    }

    TEST_CASE("prefab_file - a replacement prefab differs from explicit unpack and no replacement") {
        const auto parsed = changes(R"({"part":["@1"],"prefab":"@4"},{"part":["@2"],"prefab":null},)"
          R"({"part":["@3"],"components":{"Bell":{"removed":true}}})");
        CONJURE_REQUIRE_OK(parsed);
        const auto saved = again(parsed.value());
        REQUIRE(saved.changes.size() == 3);
        CHECK(saved.changes[0].prefab == part_id(4));
        REQUIRE(saved.changes[1].prefab.has_value());
        CHECK(saved.changes[1].prefab->is_null());
        CHECK_FALSE(saved.changes[2].prefab.has_value());
        CONJURE_CHECK_ERROR(changes(R"({"part":["@1"],"prefab":"@0"})"), scene_error::BAD_FORMAT);
        CONJURE_CHECK_ERROR(changes(R"({"part":["@1"],"prefab":7})"), scene_error::BAD_FORMAT);
    }

    TEST_CASE("prefab_file - reference numbers stay put including old places unused rows and aliases") {
        const auto parsed = car(R"(,"references":{"2147483647":["@1","@3"],"1048576":["@8"],)"
          R"("0":["@1","@3"],"4":["@7"]})");
        CONJURE_REQUIRE_OK(parsed);
        const auto saved = again(parsed.value());
        REQUIRE(saved.references.size() == 4);
        CHECK(saved.references[0].number == 0);
        CHECK(saved.references[1].number == 4);
        CHECK(saved.references[2].number == scene::FIRST_REFERENCE_NUMBER);
        CHECK(saved.references[3].number == scene::REFERENCE_NUMBER_END - 1);
        CHECK(saved.references.front().part == saved.references.back().part);
        for (const auto key : {"-1", "1.0", "3x", "2147483648", "4294967296"}) {
            const std::string prefix = R"(,"references":{")";
            CONJURE_CHECK_ERROR(car(prefix + key + R"(":["@3"]})"), scene_error::BAD_FORMAT);
        }
    }

    TEST_CASE("prefab_file - repeated references coalesce once unless a number names two paths") {
        testing::log_capture logs = {};
        const auto parsed = car(R"(,"references":{"9":["@1"],"8":["@2"],"9":["@1"],"8":["@2"]})");
        CONJURE_REQUIRE_OK(parsed);
        REQUIRE(parsed->references.size() == 2);
        CHECK(logs.count(WARN_LEVEL) == 1);
        CHECK(logs.contains(WARN_LEVEL, "references"));
        CONJURE_CHECK_ERROR(car(R"(,"references":{"9":["@1"],"9":["@2"]})"), scene_error::BAD_FORMAT);
    }

    TEST_CASE("prefab_file - old names of one or several ids retain every step as a path") {
        const auto parsed = car(R"(,"oldIds":{"@3/@4":["@6"],"@2":["@3","@4"],"@6":["@8"]})");
        CONJURE_REQUIRE_OK(parsed);
        const auto saved = again(parsed.value());
        REQUIRE(saved.oldIds.size() == 3);
        CHECK(saved.oldIds[0].was == scene::prefab_path{{part_id(2)}});
        CHECK((saved.oldIds[1].was == scene::prefab_path{{part_id(3), part_id(4)}}));
        CHECK(saved.oldIds[0].now == saved.oldIds[1].was);
        CHECK(saved.oldIds[1].now == saved.oldIds[2].was);
        const auto json = input(written(saved));
        const auto now = json.root()["oldIds"][part_id(3).to_string() + "/" + part_id(4).to_string()];
        CHECK(now.is_array());
        CHECK(now[0].as_string() == part_id(6).to_string());
        CONJURE_CHECK_ERROR(car(R"(,"oldIds":{"@1":"@2"})"), scene_error::BAD_FORMAT);
        CONJURE_CHECK_ERROR(car(R"(,"oldIds":{"@1/":["@2"]})"), scene_error::BAD_FORMAT);
        CONJURE_CHECK_ERROR(car(R"(,"oldIds":{"@1":["@2"],"@1":["@2"]})"), scene_error::BAD_FORMAT);
    }

    TEST_CASE("prefab_file - scenes keep multiple roots settings and listed guids for absent parts") {
        const std::string prefix = R"({"format":"conjure.scene","version":2,"settings":{"gravity":-4},)"
          R"("entities":[{"guid":"@8","components":{}},{"guid":"@1","components":{}}],)"
          R"("instances":[{"guid":"@2","name":"Car","prefab":"@7","transform":{}}],"guids":[)";
        const auto parsed = read(prefix + R"({"part":["@2","@3"],"guid":"@4"}]})");
        CONJURE_REQUIRE_OK(parsed);
        const auto saved = again(parsed.value());
        CHECK(saved.kind == scene::prefab_file_kind::SCENE);
        CHECK(saved.settings.root()["gravity"].as_i64() == -4);
        REQUIRE(saved.entities.size() == 2);
        CHECK(saved.entities.front().guid == part_id(1));
        REQUIRE(saved.instances.size() == 1);
        CHECK(saved.instances.front().place.parent.empty());
        REQUIRE(saved.guids.size() == 1);
        CHECK(saved.guids.front().guid == part_id(4));
        CHECK((saved.guids.front().part == scene::prefab_path{{part_id(2), part_id(3)}}));
        CONJURE_CHECK_ERROR(read(prefix + R"({"part":["@2","@3"],"guid":"@1"}]})"), scene_error::DUPLICATE_GUID);
        CONJURE_CHECK_ERROR(read(prefix + R"({"part":["@2","@3"],"guid":"@5"},{"part":["@2","@3"],"guid":"@6"}]})"),
          scene_error::BAD_FORMAT);
        CONJURE_REQUIRE_OK(read(R"({"format":"conjure.scene","version":2,"settings":{},"entities":[]})"));
    }

    TEST_CASE("prefab_file - unknown envelope keys disappear with one warning per file") {
        testing::log_capture logs = {};
        for (usize i = 0; i < 2; ++i) {
            const auto parsed = car(R"(,"extra":123,"changes":[{"part":["@2"],"future":{},"components":)"
              R"({"Gone":{"set":{"nested":1},"another":true}}}])");
            CONJURE_REQUIRE_OK(parsed);
            const auto text = written(parsed.value());
            CHECK(text.find("extra") == std::string::npos);
            CHECK(text.find("future") == std::string::npos);
            CHECK(text.find("another") == std::string::npos);
            CHECK(text.find("nested") != std::string::npos);
            CHECK(logs.count(WARN_LEVEL) == i + 1);
        }
    }

    TEST_CASE("prefab_file - unknown components keep unsigned integers precise reals and signed real zero") {
        const auto parsed = read(R"({"format":"conjure.prefab","version":2,"entities":[{"guid":"@1",)"
          R"("components":{"Missing":{"z":-0.0,"big":18446744073709551615,"f":1.0000000000000002,)"
          R"("small":-9223372036854775808,"whole":1e0,"v":[true,null,"door\nframe"]}}}]})");
        CONJURE_REQUIRE_OK(parsed);
        const auto saved = again(parsed.value());
        REQUIRE(saved.entities.size() == 1);
        const auto data = saved.entities[0].components.root()["Missing"];
        CHECK(data["big"].is_integer());
        CHECK(data["big"].as_u64() == std::numeric_limits<u64>::max());
        CHECK(data["small"].as_i64() == std::numeric_limits<i64>::min());
        CHECK_FALSE(data["whole"].is_integer());
        CHECK(data["whole"].as_f64() == 1.0);
        CHECK(data["f"].as_f64() == 1.0000000000000002);
        CHECK_FALSE(data["z"].is_integer());
        CHECK(std::signbit(data["z"].as_f64()));
        CHECK(data["v"][2].as_string() == "door\nframe");
    }

    TEST_CASE("prefab_file - changes waiting for missing parts scripts and fields survive another write") {
        const auto parsed = change(R"({"list":[{"hash":91,"nth":4,"set":{"target":1048580},)"
          R"("entityFields":["target"]},{"add":{"class":"Lost","hash":27,"fields":{"n":18446744073709551615}}}]})");
        CONJURE_REQUIRE_OK(parsed);
        const auto saved = again(parsed.value());
        REQUIRE(saved.changes.size() == 1);
        const auto list = saved.changes[0].components.root()["Script"]["list"];
        CHECK(list[0]["nth"].as_u64() == 4);
        CHECK(list[0]["set"]["target"].as_u64() == 1048580);
        const auto missing = changes(R"({"part":["@6"],"components":{"conjure.scene.name":{"set":{"value":"W"}}}})");
        CONJURE_REQUIRE_OK(missing);
        REQUIRE(missing->changes.size() == 1);
        CHECK(missing->changes[0].components.root().contains("conjure.scene.name"));
        CHECK(list[1]["add"]["class"].as_string() == "Lost");
        CHECK(list[1]["add"]["fields"]["n"].as_u64() == std::numeric_limits<u64>::max());
    }

    TEST_CASE("prefab_file - shuffling all six lists leaves the bytes and each entry line unchanged") {
        const auto parsed = read(R"({"format":"conjure.scene","version":2,"settings":{"x":0},"entities":[)"
          R"({"guid":"@9","components":{"Z":{},"A":{}}},{"guid":"@8","components":{}}],)"
          R"("instances":[{"guid":"@4","prefab":"@1","name":"Rear","transform":{}},)"
          R"({"guid":"@3","prefab":"@1","name":"Front","transform":{}}],)"
          R"("changes":[{"part":["@4","@2"],"removed":true},{"part":["@3","@2"],"prefab":null}],)"
          R"("references":{"11":["@9"],"2":["@8"]},"oldIds":{"@2":["@8"],"@1":["@9"]},)"
          R"("guids":[{"part":["@4","@2"],"guid":"@6"},{"part":["@3","@2"],"guid":"@5"}]})");
        CONJURE_REQUIRE_OK(parsed);
        auto file = again(parsed.value());
        const auto before = written(file);
        std::reverse(file.entities.begin(), file.entities.end());
        std::reverse(file.instances.begin(), file.instances.end());
        std::reverse(file.changes.begin(), file.changes.end());
        std::reverse(file.guids.begin(), file.guids.end());
        std::reverse(file.references.begin(), file.references.end());
        std::reverse(file.oldIds.begin(), file.oldIds.end());
        REQUIRE(file.entities.size() == 2);
        file.entities.front().components = input(R"({"A":{},"Z":{}})");
        CHECK(written(file) == before);
        const auto original = lines(before);
        CHECK(std::count_if(original.begin(), original.end(), [](const auto &line) {
            return line.starts_with("    ");
        }) == 12);
        REQUIRE(file.instances.size() == 2);
        file.instances[0].name = "Back";
        const auto after = lines(written(file));
        REQUIRE(after.size() == original.size());
        usize changed = 0;
        for (usize i = 0; i < original.size(); ++i) {
            if (original[i] != after[i]) {
                ++changed;
                CHECK(original[i].find("Rear") != std::string::npos);
                CHECK(after[i].find("Back") != std::string::npos);
            }
        }
        CHECK(changed == 1);
    }

    TEST_CASE("prefab_file - a writer refuses invalid in-memory edits before returning any text") {
        auto parsed = car(R"(,"references":{"4":["@1"]},"oldIds":{"@3":["@7"]})");
        CONJURE_REQUIRE_OK(parsed);
        auto &file = parsed.value();
        file.references.push_back({4, {{part_id(2)}}});
        CONJURE_CHECK_ERROR(write_prefab_file(file), scene_error::BAD_FORMAT);
        file.references.pop_back();
        file.oldIds.push_back({{{part_id(3)}}, {{part_id(7)}}});
        CONJURE_CHECK_ERROR(write_prefab_file(file), scene_error::BAD_FORMAT);
        file.oldIds.pop_back();
        file.changes.emplace_back();
        CONJURE_CHECK_ERROR(write_prefab_file(file), scene_error::BAD_FORMAT);
        file.changes.back().part.ids.push_back(part_id(2));
        file.changes.back().components = input(R"({"X":{"set":{},"add":{}}})");
        CONJURE_CHECK_ERROR(write_prefab_file(file), scene_error::BAD_FORMAT);
        file.changes.clear();
        file.entities[0].place.after.ids.resize(scene::MAX_PREFAB_PATH_LENGTH + 1, part_id(1));
        CONJURE_CHECK_ERROR(write_prefab_file(file), scene_error::BAD_FORMAT);
        file.entities[0].place.after.ids.clear();
        file.version = 1;
        CONJURE_CHECK_ERROR(write_prefab_file(file), scene_error::BAD_FORMAT);
    }

    TEST_CASE("prefab_file - a quarter million unused references survive in number order") {
        prefab_file file = {};
        file.kind = scene::prefab_file_kind::SCENE;
        file.references.reserve(scene::MAX_PREFAB_PARTS);
        for (u32 i = scene::MAX_PREFAB_PARTS; i > 0; --i) {
            file.references.push_back({scene::FIRST_REFERENCE_NUMBER + i, {{part_id(i)}}});
        }
        const auto text = written(file);
        const auto parsed = read(text);
        CONJURE_REQUIRE_OK(parsed);
        REQUIRE(parsed->references.size() == 250000);
        CHECK(parsed->references.front().number == scene::FIRST_REFERENCE_NUMBER + 1);
        CHECK(parsed->references.back().part == scene::prefab_path{{part_id(250000)}});
        CHECK(written(parsed.value()) == text);
    }
}
