#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "scripting_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/entity.h"
#include "conjure/scripting/script_class_registry.h"
#include "conjure/scripting/script_fields.h"
#include "conjure/scripting/scripting_error.h"

#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <span>
#include <string>
#include <vector>

using namespace conjure;
using namespace conjure::scripting;
using namespace conjure::testing;
using namespace scripting_test;

namespace {

    /// <summary>
    /// A class with one field of every kind (the LIST holds INT32 elements).
    /// </summary>
    [[nodiscard]] script_class_info every_kind_class() {
        return make_class("Game.EveryKind", {}, {
          make_field("flag", script_field_kind::BOOL, "false"),
          make_field("count", script_field_kind::INT32, "0"),
          make_field("big", script_field_kind::INT64, "0"),
          make_field("ratio", script_field_kind::FLOAT, "0.0"),
          make_field("precise", script_field_kind::DOUBLE, "0.0"),
          make_field("label", script_field_kind::STRING, "\"\""),
          make_field("planar", script_field_kind::VEC2, "[0,0]"),
          make_field("spatial", script_field_kind::VEC3, "[0,0,0]"),
          make_field("homogeneous", script_field_kind::VEC4, "[0,0,0,0]"),
          make_field("orientation", script_field_kind::QUAT, "[0,0,0,1]"),
          make_field("tint", script_field_kind::COLOR, "[1,1,1,1]"),
          make_field("link", script_field_kind::ENTITY, "0"),
          make_field("texture", script_field_kind::ASSET, "\"\""),
          make_field("mode", script_field_kind::ENUM, "0"),
          make_field("ints", script_field_kind::LIST, "[]", script_field_kind::INT32),
        });
    }

    constexpr std::string_view EVERY_KIND_JSON = R"({
        "flag": true, "count": 7, "big": 1099511627776, "ratio": 1.5, "precise": 2.25, "label": "hello",
        "planar": [1, 2], "spatial": [1, 2, 3], "homogeneous": [1, 2, 3, 4],
        "orientation": [0, 0.70710677, 0, 0.70710677],
        "tint": [1, 0.5, 0.25, 1], "link": 4294967297, "texture": "01234567-89ab-cdef-0123-456789abcdef",
        "mode": 2, "ints": [1, 2, 3]
    })";

    [[nodiscard]] std::vector<u8> encode(const script_class_info &info, const core::json::value &fields) {
        const core::result<usize> needed = json_to_blob(info, fields, {});
        REQUIRE(needed.has_value());
        std::vector<u8> blob(needed.value());
        const core::result<usize> written = json_to_blob(info, fields, blob);
        REQUIRE(written.has_value());
        REQUIRE(written.value() == blob.size());
        return blob;
    }

    /// <summary>
    /// A class with a FLOAT, a DOUBLE, a VEC3 and a FLOAT list, the kinds that carry floats.
    /// </summary>
    [[nodiscard]] script_class_info float_kinds_class() {
        return make_class("Game.FloatKinds", {}, {
          make_field("ratio", script_field_kind::FLOAT, "1.0"),
          make_field("precise", script_field_kind::DOUBLE, "2.0"),
          make_field("spatial", script_field_kind::VEC3, "[0,0,0]"),
          make_field("floats", script_field_kind::LIST, "[]", script_field_kind::FLOAT),
        });
    }

    /// <summary>
    /// The f32 at 'index' of a payload of f32s (a FLOAT, a vector, or a FLOAT list after its u32 count).
    /// </summary>
    [[nodiscard]] f32 payload_f32(std::span<const u8> payload, usize index) {
        REQUIRE(payload.size() >= (index + 1) * sizeof(f32));
        f32 single = 0.0f;
        std::memcpy(&single, payload.data() + index * sizeof(f32), sizeof(single));
        return single;
    }

    /// <summary>
    /// The payload of the field named 'name' in 'blob' (REQUIREs it).
    /// </summary>
    [[nodiscard]] std::span<const u8> payload_of(std::span<const u8> blob, std::string_view name) {
        field_blob_reader reader(blob);
        field_blob_field field = {};
        while (true) {
            const core::result<bool> more = reader.next(field);
            REQUIRE(more.has_value());
            REQUIRE(more.value());
            if (field.hash == hash_of(name)) {
                return field.payload;
            }
        }
    }
}

TEST_SUITE("scripting/script_fields") {

    TEST_CASE("regression - F759 blob fields and staged defaults use the same single precision as saves") {
        const script_class_info info = float_kinds_class();
        const auto input = json(R"({
            "ratio": 0.10000000149011612, "precise": 0.10000000149011612,
            "spatial": [0.1,0.2,0.7], "floats": [0.1,0.2,0.7]
        })");
        const auto blob = encode(info, input.root());
        const auto decoded = blob_to_json(info, blob);
        CONJURE_REQUIRE_OK(decoded);
        const auto fields = decoded->root();
        CHECK(fields["ratio"].as_f64() == 0.1);
        CHECK(fields["precise"].as_f64() == static_cast<f64>(0.1f));
        CHECK(fields["spatial"] == input.root()["spatial"]);
        CHECK(fields["floats"] == input.root()["floats"]);
        CHECK(encode(info, fields) == blob);

        script_class_registry registry = {};
        registry.begin_staging();
        const auto type = make_class("Game.Defaults", {}, {
          make_field("ratio", script_field_kind::FLOAT, "0.10000000149011612"),
          make_field("precise", script_field_kind::DOUBLE, "0.10000000149011612"),
        });
        CONJURE_REQUIRE_OK(registry.stage_class(type));
        registry.commit_staging();
        const auto &active = CONJURE_REQUIRE_NOT_NULL(registry.find(type.hash));
        const auto &ratio = CONJURE_REQUIRE_NOT_NULL(active.find_field("ratio"));
        const auto &precise = CONJURE_REQUIRE_NOT_NULL(active.find_field("precise"));
        CHECK(ratio.defaultValue.root().as_f64() == 0.1);
        CHECK(precise.defaultValue.root().as_f64() == static_cast<f64>(0.1f));
    }

    TEST_CASE("field_blob - round trips every kind through json_to_blob and blob_to_json") {
        const script_class_info info = every_kind_class();
        const core::json::document input = json(EVERY_KIND_JSON);
        const std::vector<u8> blob = encode(info, input.root());
        CONJURE_REQUIRE_OK(field_blob_reader::validate(blob));

        field_blob_reader reader(blob);
        CHECK(reader.is_valid());
        CHECK(reader.field_count() == 15);

        const core::result<core::json::document> decoded = blob_to_json(info, blob);
        CONJURE_REQUIRE_OK(decoded);
        const core::json::value root = decoded.value().root();
        CHECK(root["flag"].as_bool() == true);
        CHECK(root["count"].as_i64() == 7);
        CHECK(root["big"].as_i64() == 1099511627776);
        CHECK(root["ratio"].as_f64() == doctest::Approx(1.5));
        CHECK(root["precise"].as_f64() == doctest::Approx(2.25));
        CHECK(root["label"].as_string() == "hello");
        CHECK(root["planar"].size() == 2);
        CHECK(root["planar"][1].as_f64() == doctest::Approx(2.0));
        CHECK(root["spatial"][2].as_f64() == doctest::Approx(3.0));
        CHECK(root["homogeneous"][3].as_f64() == doctest::Approx(4.0));
        CHECK(root["orientation"][1].as_f64() == doctest::Approx(0.70710677));
        CHECK(root["tint"][1].as_f64() == doctest::Approx(0.5));
        CHECK(root["link"].as_u64() == 4294967297ull);
        CHECK(root["texture"].as_string() == "01234567-89ab-cdef-0123-456789abcdef");
        CHECK(root["mode"].as_i64() == 2);
        REQUIRE(root["ints"].size() == 3);
        CHECK(root["ints"][2].as_i64() == 3);
        CHECK(decoded.value() == core::json::document::from_value(root));
    }

    TEST_CASE("field_blob - the reader rejects a truncated payload") {
        const script_class_info info = every_kind_class();
        const std::vector<u8> blob = encode(info, json(EVERY_KIND_JSON).root());
        for (
          const usize cut : {blob.size() - 1, blob.size() - 5, FIELD_BLOB_HEADER_SIZE + 3, FIELD_BLOB_HEADER_SIZE + 20}
        ) {
            CAPTURE(cut);
            const std::span<const u8> truncated(blob.data(), cut);
            CONJURE_CHECK_ERROR(field_blob_reader::validate(truncated), scripting_error::FIELD_BLOB_INVALID);
            CONJURE_CHECK_ERROR(blob_to_json(info, truncated), scripting_error::FIELD_BLOB_INVALID);
        }
    }

    TEST_CASE("field_blob - the reader rejects bad magic, version and kinds") {
        const script_class_info info = every_kind_class();
        std::vector<u8> blob = encode(info, json(EVERY_KIND_JSON).root());

        SUBCASE("magic") {
            blob[0] = 'X';
            field_blob_reader reader(blob);
            CHECK_FALSE(reader.is_valid());
            field_blob_field field = {};
            CONJURE_CHECK_ERROR(reader.next(field), scripting_error::FIELD_BLOB_INVALID);
            CONJURE_CHECK_ERROR(blob_to_json(info, blob), scripting_error::FIELD_BLOB_INVALID);
        }
        SUBCASE("version") {
            blob[4] = 2;
            CONJURE_CHECK_ERROR(field_blob_reader::validate(blob), scripting_error::FIELD_BLOB_INVALID);
        }
        SUBCASE("kind byte") {
            blob[FIELD_BLOB_HEADER_SIZE + 8] = static_cast<u8>(script_field_kind::COUNT);
            CONJURE_CHECK_ERROR(field_blob_reader::validate(blob), scripting_error::FIELD_BLOB_INVALID);
        }
        SUBCASE("short header") {
            const std::array<u8, 3> stub = {'C', 'S', 'F'};
            field_blob_reader reader(stub);
            CHECK_FALSE(reader.is_valid());
        }
    }

    TEST_CASE("json_to_blob - uses defaults for missing and mismatched fields") {
        log_capture logs = {};
        const script_class_info info = make_class("Game.Defaults", {}, {
          make_field("speed", script_field_kind::FLOAT, "4.5"),
          make_field("name", script_field_kind::STRING, "\"anon\""),
          make_field("count", script_field_kind::INT32, "9"),
          make_field("nodefault", script_field_kind::INT32),
        });
        const core::json::document input = json(R"({"count": "not a number", "extra": 1})");
        const std::vector<u8> blob = encode(info, input.root());
        const core::result<core::json::document> decoded = blob_to_json(info, blob);
        CONJURE_REQUIRE_OK(decoded);
        CHECK(decoded.value().root()["speed"].as_f64() == doctest::Approx(4.5));
        CHECK(decoded.value().root()["name"].as_string() == "anon");
        CHECK(decoded.value().root()["count"].as_i64() == 9);
        CHECK(decoded.value().root()["nodefault"].as_i64(-1) == 0);
        CHECK_FALSE(decoded.value().root().contains("extra"));
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "count"));
    }

    TEST_CASE("blob_to_json - skips hashes the class does not know and keeps unknown JSON keys apart") {
        const script_class_info sender = make_class("Game.Sender", {}, {
          make_field("kept", script_field_kind::INT32, "0"),
          make_field("removed", script_field_kind::INT32, "0"),
        });
        const script_class_info receiver = make_class("Game.Receiver", {}, {
          make_field("kept", script_field_kind::INT32, "0"),
        });
        const std::vector<u8> blob = encode(sender, json(R"({"kept": 1, "removed": 2})").root());
        const core::result<core::json::document> decoded = blob_to_json(receiver, blob);
        CONJURE_REQUIRE_OK(decoded);
        CHECK(decoded.value().root()["kept"].as_i64() == 1);
        CHECK_FALSE(decoded.value().root().contains("removed"));

        // The runtime merges decoded members into the stored JSON, so keys outside the schema survive.
        core::json::document stored = json(R"({"kept": 0, "removed": 2, "custom": "yes"})");
        for (const core::json::member member : decoded.value().root().members()) {
            stored.set(member.key, member.item);
        }
        CHECK(stored.root()["kept"].as_i64() == 1);
        CHECK(stored.root()["removed"].as_i64() == 2);
        CHECK(stored.root()["custom"].as_string() == "yes");
    }

    TEST_CASE("field_blob - list fields of every element kind round trip") {
        const script_class_info info = make_class("Game.Lists", {}, {
          make_field("ints", script_field_kind::LIST, "[]", script_field_kind::INT32),
          make_field("names", script_field_kind::LIST, "[]", script_field_kind::STRING),
          make_field("floats", script_field_kind::LIST, "[]", script_field_kind::FLOAT),
          make_field("links", script_field_kind::LIST, "[]", script_field_kind::ENTITY),
          make_field("points", script_field_kind::LIST, "[]", script_field_kind::VEC3),
          make_field("flags", script_field_kind::LIST, "[]", script_field_kind::BOOL),
          make_field("empty", script_field_kind::LIST, "[]", script_field_kind::INT32),
        });
        const core::json::document input = json(R"({
            "ints": [1, -2, 3], "names": ["a", "", "longer name"], "floats": [0.5, 1.5], "links": [1, 4294967297],
            "points": [[1, 2, 3], [4, 5, 6]], "flags": [true, false, true], "empty": []
        })");
        const std::vector<u8> blob = encode(info, input.root());
        CHECK(blob.size() % 4 == 0);
        const core::result<core::json::document> decoded = blob_to_json(info, blob);
        CONJURE_REQUIRE_OK(decoded);
        const core::json::value root = decoded.value().root();
        CHECK(root["ints"][1].as_i64() == -2);
        REQUIRE(root["names"].size() == 3);
        CHECK(root["names"][1].as_string().empty());
        CHECK(root["names"][2].as_string() == "longer name");
        CHECK(root["floats"][1].as_f64() == doctest::Approx(1.5));
        CHECK(root["links"][1].as_u64() == 4294967297ull);
        CHECK(root["points"][1][2].as_f64() == doctest::Approx(6.0));
        CHECK(root["flags"][2].as_bool() == true);
        CHECK(root["empty"].size() == 0);
        CHECK(root["empty"].is_array());
    }

    TEST_CASE("field_blob_writer - reports the size without writing") {
        field_blob_writer measuring({});
        measuring.begin();
        measuring.write_int32(1, 5);
        measuring.write_string(2, "abc");
        measuring.write_bool(3, true);
        const usize needed = measuring.finish();
        CHECK(measuring.overflowed());
        CHECK(measuring.field_count() == 3);
        CHECK(needed == FIELD_BLOB_HEADER_SIZE + 3 * FIELD_BLOB_FIELD_HEADER_SIZE + 4 + 4 + 4);

        std::vector<u8> buffer(needed);
        field_blob_writer writer(buffer);
        writer.begin();
        writer.write_int32(1, 5);
        writer.write_string(2, "abc");
        writer.write_bool(3, true);
        CHECK(writer.finish() == needed);
        CHECK_FALSE(writer.overflowed());
        CHECK(writer.required_size() == needed);
        CONJURE_CHECK_OK(field_blob_reader::validate(buffer));

        std::vector<u8> small(needed - 1);
        field_blob_writer cramped(small);
        cramped.begin();
        cramped.write_int32(1, 5);
        cramped.write_string(2, "abc");
        cramped.write_bool(3, true);
        CHECK(cramped.finish() == needed);
        CHECK(cramped.overflowed());
    }

    TEST_CASE("field_blob - an empty blob is valid and decodes to an empty object") {
        const std::span<const u8> empty = {};
        field_blob_reader reader(empty);
        CHECK(reader.is_valid());
        CHECK(reader.field_count() == 0);
        field_blob_field field = {};
        const core::result<bool> next = reader.next(field);
        CONJURE_REQUIRE_OK(next);
        CHECK_FALSE(next.value());
        CONJURE_CHECK_OK(field_blob_reader::validate(empty));
        const core::result<core::json::document> decoded = blob_to_json(every_kind_class(), empty);
        CONJURE_REQUIRE_OK(decoded);
        CHECK(decoded.value().root().is_object());
        CHECK(decoded.value().root().size() == 0);

        // A header with zero fields is the shortest real blob.
        std::array<u8, FIELD_BLOB_HEADER_SIZE> headerOnly = {};
        field_blob_writer writer(headerOnly);
        writer.begin();
        CHECK(writer.finish() == FIELD_BLOB_HEADER_SIZE);
        CONJURE_CHECK_OK(field_blob_reader::validate(headerOnly));
    }

    TEST_CASE("remap_entity_fields_json - rewrites entity fields and lists of entities only") {
        const script_class_info info = make_class("Game.Links", {}, {
          make_field("target", script_field_kind::ENTITY, "0"),
          make_field("friends", script_field_kind::LIST, "[]", script_field_kind::ENTITY),
          make_field("count", script_field_kind::INT32, "0"),
          make_field("ints", script_field_kind::LIST, "[]", script_field_kind::INT32),
        });
        const ecs::entity first = {1, 1};
        const ecs::entity second = {2, 1};
        const ecs::entity third = {3, 1};
        core::json::document input = core::json::document::object();
        input.set("target", first.to_u64());
        core::json::document friends = core::json::document::array();
        friends.push_back(second.to_u64());
        friends.push_back(third.to_u64());
        input.set("friends", friends);
        input.set("count", 5);
        core::json::document ints = core::json::document::array();
        ints.push_back(1);
        input.set("ints", ints);
        input.set("extra", "kept");

        const core::json::document remapped = remap_entity_fields_json(info, input.root(), [](ecs::entity value) {
            return ecs::entity{value.index + 10, value.generation};
        });
        CHECK(entity_from_json(remapped.root()["target"]) == ecs::entity{11, 1});
        CHECK(entity_from_json(remapped.root()["friends"][0]) == ecs::entity{12, 1});
        CHECK(entity_from_json(remapped.root()["friends"][1]) == ecs::entity{13, 1});
        CHECK(remapped.root()["count"].as_i64() == 5);
        CHECK(remapped.root()["ints"][0].as_i64() == 1);
        CHECK(remapped.root()["extra"].as_string() == "kept");
        CHECK(entity_from_json(core::json::value()) == ecs::NULL_ENTITY);
        CHECK(entity_from_json(remapped.root()["extra"]) == ecs::NULL_ENTITY);

        const core::json::document notObject = remap_entity_fields_json(info, core::json::value(), [](ecs::entity v) {
            return v;
        });
        CHECK(notObject.root().is_object());
    }

    TEST_CASE("find_archive_references - only whole archive-local ids the class does not describe are references") {
        const u64 local = ecs::entity::archive_local(3).to_u64();
        core::json::document input = core::json::document::object();
        input.set("link", local);
        input.set("links", core::json::array({local, 0, ecs::entity::archive_local(0).to_u64()}));

        SUBCASE("a number and a list, with or without null references in it") {
            CHECK(find_archive_references(nullptr, input.root()) == std::vector<std::string>{"link", "links"});
        }
        SUBCASE("a field the class describes follows the class") {
            const script_class_info info = make_class("Game.Marked", {}, {
              make_field("link", script_field_kind::ENTITY, "0"),
            });
            CHECK(find_archive_references(&info, input.root()) == std::vector<std::string>{"links"});
        }
        SUBCASE("everything else a script field can hold stays a value") {
            // 1.8446744069414584e19 is the number of archive-local reference 0, written as a double.
            const core::json::document values = json(R"({
              "minusOne": -1, "smallest": -9223372036854775808, "largest": 9223372036854775807,
              "zero": 0, "wholeDouble": 1.8446744069414584e19, "live": 4294967297, "text": "18446744069414584320",
              "longs": [-1, 1, 0], "doubles": [1.8446744069414584e19], "zeros": [0, 0], "empty": [], "nothing": null
            })");
            CHECK(find_archive_references(nullptr, values.root()).empty());
        }
        SUBCASE("one archive-local reference proves a list, whatever stands beside it") {
            // The id of an entity that is deleted, or outside the archive, stays the real one it was.
            const u64 deleted = ecs::entity{3, 1}.to_u64();
            core::json::document lists = core::json::document::object();
            lists.set("behind", core::json::array({deleted, local}));
            lists.set("before", core::json::array({local, deleted}));
            lists.set("realOnly", core::json::array({deleted, 0}));
            CHECK(find_archive_references(nullptr, lists.root()) == std::vector<std::string>{"behind", "before"});
        }
        SUBCASE("input that is not an object") {
            CHECK(find_archive_references(nullptr, core::json::value()).empty());
        }
    }

    TEST_CASE("remap_marked_entity_fields_json - rewrites the marked fields the class does not describe") {
        const auto shift = [](ecs::entity value) {
            return value.is_null() ? value : ecs::entity{value.index + 10, value.generation};
        };
        const ecs::entity first = {1, 1};
        const ecs::entity second = {2, 1};
        core::json::document input = core::json::document::object();
        input.set("link", first.to_u64());
        core::json::document links = core::json::document::array();
        links.push_back(second.to_u64());
        links.push_back("not a number");
        input.set("links", links);
        input.set("label", "kept");
        input.set("count", first.to_u64());

        SUBCASE("without class metadata every marked field is rewritten, the unmarked ones are kept") {
            const std::array<std::string, 3> marked = {"label", "link", "links"};
            const core::json::document remapped = remap_marked_entity_fields_json(nullptr, marked, input.root(), shift);
            CHECK(entity_from_json(remapped.root()["link"]) == ecs::entity{11, 1});
            REQUIRE(remapped.root()["links"].size() == 2);
            CHECK(entity_from_json(remapped.root()["links"][0]) == ecs::entity{12, 1});
            // An element that is not a number becomes the null entity, as in a LIST of ENTITY.
            CHECK(remapped.root()["links"][1].as_u64() == ecs::NULL_ENTITY.to_u64());
            // A marked value that is neither a number nor an array passes through.
            CHECK(remapped.root()["label"].as_string() == "kept");
            // Never guessed from a number: an unmarked field keeps its value.
            CHECK(remapped.root()["count"].as_u64() == first.to_u64());
        }
        SUBCASE("a field the class describes follows the class, whatever its kind") {
            const script_class_info info = make_class("Game.Marked", {}, {
              make_field("link", script_field_kind::INT64, "0"),
            });
            const std::array<std::string, 2> marked = {"link", "links"};
            const core::json::document remapped = remap_marked_entity_fields_json(&info, marked, input.root(), shift);
            CHECK(remapped.root()["link"].as_u64() == first.to_u64());
            CHECK(entity_from_json(remapped.root()["links"][0]) == ecs::entity{12, 1});
        }
        SUBCASE("a missing marked field, no marks and input that is not an object") {
            const std::array<std::string, 1> missing = {"absent"};
            const core::json::document untouched =
              remap_marked_entity_fields_json(nullptr, missing, input.root(), shift);
            CHECK_FALSE(untouched.root()["absent"].is_valid());
            CHECK(untouched.root()["link"].as_u64() == first.to_u64());
            const core::json::document unmarked = remap_marked_entity_fields_json(nullptr, {}, input.root(), shift);
            CHECK(unmarked.root()["link"].as_u64() == first.to_u64());
            const core::json::document notObject =
              remap_marked_entity_fields_json(nullptr, missing, core::json::value(), shift);
            CHECK(notObject.root().is_object());
            CHECK(notObject.root().size() == 0);
        }
    }

    TEST_CASE("is_value_compatible - matches JSON types to kinds") {
        const core::json::document values = json(R"({
            "b": true, "i": 3, "f": 1.5, "s": "text", "v2": [1, 2], "v3": [1, 2, 3], "v4": [1, 2, 3, 4],
            "bad3": [1, "x", 3], "uuid": "01234567-89ab-cdef-0123-456789abcdef", "notuuid": "x", "arr": [1, 2]
        })");
        const core::json::value root = values.root();
        CHECK(is_value_compatible(script_field_kind::BOOL, script_field_kind::BOOL, root["b"]));
        CHECK_FALSE(is_value_compatible(script_field_kind::BOOL, script_field_kind::BOOL, root["i"]));
        CHECK(is_value_compatible(script_field_kind::INT32, script_field_kind::INT32, root["i"]));
        CHECK(is_value_compatible(script_field_kind::INT64, script_field_kind::INT64, root["i"]));
        CHECK(is_value_compatible(script_field_kind::FLOAT, script_field_kind::FLOAT, root["f"]));
        CHECK(is_value_compatible(script_field_kind::DOUBLE, script_field_kind::DOUBLE, root["i"]));
        CHECK(is_value_compatible(script_field_kind::ENUM, script_field_kind::ENUM, root["i"]));
        CHECK(is_value_compatible(script_field_kind::ENTITY, script_field_kind::ENTITY, root["i"]));
        CHECK_FALSE(is_value_compatible(script_field_kind::INT32, script_field_kind::INT32, root["s"]));
        CHECK(is_value_compatible(script_field_kind::STRING, script_field_kind::STRING, root["s"]));
        CHECK(is_value_compatible(script_field_kind::VEC2, script_field_kind::VEC2, root["v2"]));
        CHECK_FALSE(is_value_compatible(script_field_kind::VEC3, script_field_kind::VEC3, root["v2"]));
        CHECK(is_value_compatible(script_field_kind::VEC3, script_field_kind::VEC3, root["v3"]));
        CHECK_FALSE(is_value_compatible(script_field_kind::VEC3, script_field_kind::VEC3, root["bad3"]));
        CHECK(is_value_compatible(script_field_kind::VEC4, script_field_kind::VEC4, root["v4"]));
        CHECK(is_value_compatible(script_field_kind::QUAT, script_field_kind::QUAT, root["v4"]));
        CHECK(is_value_compatible(script_field_kind::COLOR, script_field_kind::COLOR, root["v4"]));
        CHECK(is_value_compatible(script_field_kind::ASSET, script_field_kind::ASSET, root["uuid"]));
        CHECK_FALSE(is_value_compatible(script_field_kind::ASSET, script_field_kind::ASSET, root["notuuid"]));
        CHECK(is_value_compatible(script_field_kind::LIST, script_field_kind::INT32, root["arr"]));
        CHECK_FALSE(is_value_compatible(script_field_kind::LIST, script_field_kind::STRING, root["arr"]));
        CHECK_FALSE(is_value_compatible(script_field_kind::LIST, script_field_kind::LIST, root["arr"]));
        CHECK_FALSE(is_value_compatible(script_field_kind::LIST, script_field_kind::INT32, root["i"]));
        CHECK_FALSE(is_value_compatible(script_field_kind::INT32, script_field_kind::INT32, root["missing"]));
        CHECK_FALSE(is_value_compatible(script_field_kind::COUNT, script_field_kind::COUNT, root["i"]));
    }

    TEST_CASE("field_value - the entity's own value where it fits the field, else the class default") {
        const script_field_info speed = make_field("speed", script_field_kind::INT32, "5");
        const core::json::document own = json(R"({"number": 7, "text": "seven"})");
        CHECK(field_value(speed, own.root()["number"]).as_i64() == 7);
        CHECK(field_value(speed, own.root()["text"]).as_i64() == 5);
        CHECK(field_value(speed, own.root()["missing"]).as_i64() == 5);
        // The class could not be created to read its defaults.
        const script_field_info unknown = make_field("speed", script_field_kind::INT32, "null");
        CHECK(field_value(unknown, own.root()["missing"]).is_null());
        CHECK(field_value(unknown, own.root()["number"]).as_i64() == 7);
    }

    TEST_CASE("field_numbers - a real field's numbers are reals of its precision, any other value is copied") {
        const core::json::document values = json(R"({
            "whole": 5, "long": 0.12345678901234568, "wide": 0.10000000149011612,
            "list": [1, 0.12345678901234568, null], "vector": [1, 2, 3], "infinite": "inf", "text": "words"
        })");
        const core::json::value root = values.root();
        const script_field_info precise = make_field("precise", script_field_kind::DOUBLE, "0.0");
        CHECK_FALSE(field_numbers(precise, root["whole"]).root().is_integer());
        CHECK(field_numbers(precise, root["whole"]).root().as_f64() == 5.0);
        CHECK(field_numbers(precise, root["long"]).root().as_f64() == 0.12345678901234568);
        CHECK(field_numbers(precise, root["infinite"]).root().as_string() == "inf");
        CHECK(field_numbers(precise, root["text"]).root().as_string() == "words");
        const script_field_info list =
          make_field("list", script_field_kind::LIST, "[]", script_field_kind::DOUBLE);
        const core::json::document numbers = field_numbers(list, root["list"]);
        REQUIRE(numbers.root().size() == 3);
        CHECK_FALSE(numbers.root()[0].is_integer());
        CHECK(numbers.root()[1].as_f64() == 0.12345678901234568);
        CHECK(numbers.root()[2].is_null());
        const script_field_info ratio = make_field("ratio", script_field_kind::FLOAT, "0.0");
        CHECK_FALSE(field_numbers(ratio, root["whole"]).root().is_integer());
        CHECK(field_numbers(ratio, root["wide"]).root().as_f64() == 0.1);
        const script_field_info spatial = make_field("spatial", script_field_kind::VEC3, "[0,0,0]");
        CHECK_FALSE(field_numbers(spatial, root["vector"]).root()[2].is_integer());
        const script_field_info count = make_field("count", script_field_kind::INT32, "0");
        CHECK(field_numbers(count, root["whole"]).root().is_integer());
    }

    TEST_CASE("field_blob_writer - typed helpers produce the documented payloads") {
        std::array<u8, 256> buffer = {};
        field_blob_writer writer(buffer);
        writer.begin();
        writer.write_entity(1, ecs::entity{5, 7});
        writer.write_asset(2, core::uuid(0x1122334455667788ull, 0x99AABBCCDDEEFF00ull));
        const std::array<f32, 3> xyz = {1.0f, 2.0f, 3.0f};
        writer.write_floats(3, script_field_kind::VEC3, xyz);
        writer.write_int64(4, -9);
        writer.write_double(5, 0.5);
        const usize size = writer.finish();

        field_blob_reader reader(std::span<const u8>(buffer.data(), size));
        field_blob_field field = {};
        REQUIRE(reader.next(field).value());
        CHECK(field.hash == 1);
        CHECK(field.kind == script_field_kind::ENTITY);
        REQUIRE(field.payload.size() == 8);
        u64 packed = 0;
        std::memcpy(&packed, field.payload.data(), sizeof(packed));
        CHECK(ecs::entity::from_u64(packed) == ecs::entity{5, 7});
        REQUIRE(reader.next(field).value());
        CHECK(field.kind == script_field_kind::ASSET);
        CHECK(field.payload.size() == 16);
        CHECK(field.payload[0] == 0x88);
        REQUIRE(reader.next(field).value());
        CHECK(field.kind == script_field_kind::VEC3);
        CHECK(field.payload.size() == 12);
        REQUIRE(reader.next(field).value());
        CHECK(field.kind == script_field_kind::INT64);
        REQUIRE(reader.next(field).value());
        CHECK(field.kind == script_field_kind::DOUBLE);
        CHECK_FALSE(reader.next(field).value());
    }

    TEST_CASE("read_field_value - rejects short payloads and odd lists") {
        const script_field_info vec = make_field("v", script_field_kind::VEC3);
        const std::array<u8, 4> tooShort = {};
        CONJURE_CHECK_ERROR(read_field_value(vec, tooShort), scripting_error::FIELD_BLOB_INVALID);

        const script_field_info list = make_field("l", script_field_kind::LIST, "[]", script_field_kind::INT32);
        const std::array<u8, 2> noCount = {};
        CONJURE_CHECK_ERROR(read_field_value(list, noCount), scripting_error::FIELD_BLOB_INVALID);
        const std::array<u8, 6> truncatedList = {2, 0, 0, 0, 1, 0};
        CONJURE_CHECK_ERROR(read_field_value(list, truncatedList), scripting_error::FIELD_BLOB_INVALID);

        const script_field_info strings = make_field("s", script_field_kind::LIST, "[]", script_field_kind::STRING);
        const std::array<u8, 8> badLength = {1, 0, 0, 0, 9, 0, 0, 0};
        CONJURE_CHECK_ERROR(read_field_value(strings, badLength), scripting_error::FIELD_BLOB_INVALID);

        const script_field_info text = make_field("t", script_field_kind::STRING);
        const core::result<core::json::document> empty = read_field_value(text, {});
        CONJURE_REQUIRE_OK(empty);
        CHECK(empty.value().root().as_string().empty());
    }

    TEST_CASE("regression - code sweep A10-2 NaN and infinite fields round-trip through the inspector JSON") {
        // The managed side reports whatever a script holds. Before the fix blob_to_json handed an
        // infinity or a NaN to the json library, whose non-finite trap ended the Development editor
        // whenever the inspector, a save or a hot reload collected the fields.
        log_capture logs = {};
        const script_class_info info = float_kinds_class();
        constexpr f32 INFINITY_F32 = std::numeric_limits<f32>::infinity();
        constexpr f32 NAN_F32 = std::numeric_limits<f32>::quiet_NaN();
        std::array<u8, 256> buffer = {};
        field_blob_writer writer(buffer);
        writer.begin();
        writer.write_float(hash_of("ratio"), INFINITY_F32);
        writer.write_double(hash_of("precise"), -std::numeric_limits<f64>::infinity());
        const std::array<f32, 3> xyz = {NAN_F32, -INFINITY_F32, 1.5f};
        writer.write_floats(hash_of("spatial"), script_field_kind::VEC3, xyz);
        writer.begin_field(hash_of("floats"), script_field_kind::LIST, script_field_kind::FLOAT);
        writer.write_u32(2);
        const std::array<f32, 2> listed = {NAN_F32, INFINITY_F32};
        writer.write_bytes(std::span<const u8>(reinterpret_cast<const u8 *>(listed.data()), sizeof(listed)));
        writer.end_field();
        const usize size = writer.finish();
        const std::span<const u8> blob(buffer.data(), size);

        const core::result<core::json::document> decoded = blob_to_json(info, blob);
        CONJURE_REQUIRE_OK(decoded);
        const core::json::value root = decoded.value().root();
        CHECK(root["ratio"].as_string() == "inf");
        CHECK(root["precise"].as_string() == "-inf");
        REQUIRE(root["spatial"].size() == 3);
        CHECK(root["spatial"][0].is_null());
        CHECK(root["spatial"][1].as_string() == "-inf");
        CHECK(root["spatial"][2].as_f64() == doctest::Approx(1.5));
        REQUIRE(root["floats"].size() == 2);
        CHECK(root["floats"][0].is_null());
        CHECK(root["floats"][1].as_string() == "inf");

        // The JSON goes back into a blob with the same values, not the defaults.
        const std::vector<u8> again = encode(info, root);
        CHECK(payload_f32(payload_of(again, "ratio"), 0) == INFINITY_F32);
        const std::span<const u8> precise = payload_of(again, "precise");
        REQUIRE(precise.size() == sizeof(f64));
        f64 wide = 0.0;
        std::memcpy(&wide, precise.data(), sizeof(wide));
        CHECK(wide == -std::numeric_limits<f64>::infinity());
        const std::span<const u8> spatial = payload_of(again, "spatial");
        CHECK(std::isnan(payload_f32(spatial, 0)));
        CHECK(payload_f32(spatial, 1) == -INFINITY_F32);
        CHECK(payload_f32(spatial, 2) == 1.5f);
        const std::span<const u8> floats = payload_of(again, "floats");
        CHECK(std::isnan(payload_f32(floats, 1)));
        CHECK(payload_f32(floats, 2) == INFINITY_F32);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("json_to_blob - takes the inf, -inf and null spellings of non-finite floats and no others") {
        // Known-open FU19: the script-field JSON accepted numbers only, so the F250 spellings fell back
        // to the field default.
        log_capture logs = {};
        const script_class_info info = float_kinds_class();
        const std::vector<u8> blob = encode(
          info,
          json(R"({"ratio": "-inf", "precise": null, "spatial": ["inf", 2, null], "floats": ["-inf"]})").root()
        );
        CHECK(payload_f32(payload_of(blob, "ratio"), 0) == -std::numeric_limits<f32>::infinity());
        const std::span<const u8> precise = payload_of(blob, "precise");
        REQUIRE(precise.size() == sizeof(f64));
        f64 wide = 0.0;
        std::memcpy(&wide, precise.data(), sizeof(wide));
        CHECK(std::isnan(wide));
        const std::span<const u8> spatial = payload_of(blob, "spatial");
        CHECK(payload_f32(spatial, 0) == std::numeric_limits<f32>::infinity());
        CHECK(payload_f32(spatial, 1) == 2.0f);
        CHECK(std::isnan(payload_f32(spatial, 2)));
        CHECK(payload_f32(payload_of(blob, "floats"), 1) == -std::numeric_limits<f32>::infinity());
        CHECK(logs.count(core::log_level::WARN) == 0);

        // Any other string is a mismatch: the default, with a warning naming the field.
        const std::vector<u8> other = encode(
          info,
          json(R"({"ratio": "Infinity", "precise": "nan", "spatial": ["inf", "x", 0]})").root()
        );
        CHECK(payload_f32(payload_of(other, "ratio"), 0) == 1.0f);
        const std::span<const u8> fallback = payload_of(other, "precise");
        REQUIRE(fallback.size() == sizeof(f64));
        std::memcpy(&wide, fallback.data(), sizeof(wide));
        CHECK(wide == 2.0);
        CHECK(payload_f32(payload_of(other, "spatial"), 0) == 0.0f);
        CHECK(logs.count(core::log_level::WARN) == 3);
        CHECK(logs.contains(core::log_level::WARN, "ratio"));
        CHECK(logs.contains(core::log_level::WARN, "spatial"));

        const core::json::document values = json(R"({"inf": "inf", "neg": "-inf", "nan": null, "word": "inf "})");
        CHECK(is_value_compatible(script_field_kind::FLOAT, script_field_kind::FLOAT, values.root()["inf"]));
        CHECK(is_value_compatible(script_field_kind::DOUBLE, script_field_kind::DOUBLE, values.root()["neg"]));
        CHECK(is_value_compatible(script_field_kind::DOUBLE, script_field_kind::DOUBLE, values.root()["nan"]));
        CHECK_FALSE(is_value_compatible(script_field_kind::FLOAT, script_field_kind::FLOAT, values.root()["word"]));
        // Only the float kinds take the spellings.
        CHECK_FALSE(is_value_compatible(script_field_kind::INT32, script_field_kind::INT32, values.root()["inf"]));
        CHECK_FALSE(is_value_compatible(script_field_kind::INT64, script_field_kind::INT64, values.root()["nan"]));
    }
}
