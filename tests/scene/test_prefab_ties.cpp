#include "prefab_loading_kit.h"

#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"

#include "scene/prefab_capture.h"

#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity_archive.h"
#include "conjure/ecs/serialization.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/register.h"
#include "conjure/scene/scene_error.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scene/scene_serializer.h"

#include <algorithm>
#include <filesystem>
#include <initializer_list>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace conjure;

namespace older_test {

    using core::json::document;
    using core::json::value;
    using scene::joined_tree;
    using scene::older_match;
    using scene::older_tie;
    using scene::prefab_path;

    using archive_ptr = std::shared_ptr<const ecs::entity_archive>;
    using lookup_table = std::map<core::uuid, std::shared_ptr<joined_tree>>;

    constexpr std::string_view GUID_KEY = "conjure.scene.guid";
    constexpr std::string_view MARKER = "conjure.scene.prefab_instance";
    constexpr std::string_view LINK = "conjure.scene.prefab_link";
    constexpr std::string_view PARENT = "conjure.scene.parent";
    constexpr std::string_view NAME = "conjure.scene.name";

    struct row {
        u64 id = 0;
        std::string_view label = {};
        u32 parent = scene::NO_ENTRY;
        u64 link = 0;
        u64 marker = 0;
        u32 order = 0;
    };

    core::uuid id(u64 number) {
        return core::uuid(0, number);
    }

    prefab_path path(std::initializer_list<u64> numbers) {
        prefab_path result = {};
        for (const auto number : numbers) {
            result.ids.push_back(id(number));
        }
        return result;
    }

    document legacy(std::initializer_list<row> parts) {
        auto entities = document::array();
        for (const auto &part : parts) {
            auto components = document::object();
            components.set(GUID_KEY, core::json::object({{"value", id(part.id).to_string()}}));
            components.set(NAME, core::json::object({{"value", part.label}}));
            if (part.parent != scene::NO_ENTRY) {
                components.set(PARENT, core::json::object({{"value", part.parent}, {"siblingIndex", part.order}}));
            }
            if (part.link != 0) {
                components.set(LINK, core::json::object({{"assetGuid", id(part.link).to_string()}}));
            }
            if (part.marker != 0) {
                components.set(MARKER, core::json::object({{"prefab", id(part.marker).to_string()}}));
            }
            entities.push_back(core::json::object({{"components", components}}));
        }
        return core::json::object({
          {"format", "conjure.prefab"}, {"version", 1}, {"name", "Parts"},
          {"archive", core::json::object({{"entities", entities}})}
        });
    }

    document load_json(const std::filesystem::path &file) {
        CAPTURE(file.string());
        auto doc = document::parse_file(file);
        CONJURE_REQUIRE_OK(doc);
        return std::move(doc).value();
    }

    document contents(const ecs::entity_archive &archive) {
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(ecs::write_archive_json(archive, out));
        auto doc = document::parse(out.finish());
        CONJURE_REQUIRE_OK(doc);
        return std::move(doc).value();
    }

    struct library {
        ecs::component_registry registry = {};
        lookup_table trees = {};

        library() {
            CONJURE_REQUIRE_OK(scene::register_components(registry));
        }

        scene::prefab_lookup lookup() {
            return {[](void *user, const core::uuid &asset) -> std::shared_ptr<const joined_tree> {
                const auto &map = *static_cast<const lookup_table *>(user);
                const auto it = map.find(asset);
                return it == map.end() ? nullptr : it->second;
            }, &trees};
        }

        archive_ptr parse(document input) const {
            if (input.root()["format"].as_string() == scene::SCENE_FORMAT_NAME) {
                const auto parsed = scene::scene_serializer::parse_document(input.root(), registry);
                CONJURE_REQUIRE_OK(parsed);
                return parsed->archive;
            }
            // Only the caller knows this is a prefab file. Never discard the root link or touch
            // a marker in a scene, even if the scene holds a single root with the very same archive.
            constexpr std::string_view ROOT = "/archive/entities/0/components";
            if (input.at_pointer(ROOT).contains(MARKER)) {
                auto root = document::from_value(input.at_pointer(ROOT));
                REQUIRE(root.erase(MARKER));
                REQUIRE(input.set_pointer(ROOT, root));
            }
            const auto parsed = scene::scene_serializer::parse_prefab(input.root(), registry);
            CONJURE_REQUIRE_OK(parsed);
            return parsed->archive;
        }

        joined_tree &publish(u64 asset, const document &input, std::initializer_list<prefab_path> paths) {
            auto &tree = trees[id(asset)];
            tree = std::make_shared<joined_tree>();
            tree->archive = parse(input);
            for (const auto &part : paths) {
                tree->table.emplace_back().path = part;
            }
            REQUIRE(tree->table.size() == tree->archive->entity_count());
            return *tree;
        }

        std::vector<older_match> match(const ecs::entity_archive &flat) {
            auto matched = scene::match_older_file(flat, lookup());
            CONJURE_REQUIRE_OK(matched);
            REQUIRE(matched->size() == flat.entity_count());
            return std::move(matched).value();
        }

        std::vector<older_match> match(const document &input) {
            return match(*parse(input));
        }
    };

    // Every part as "name<the name above it", sorted: what a tree shows, whatever the order of its entries.
    std::vector<std::string> look(const ecs::entity_archive &archive) {
        const document all = contents(archive);
        const value entities = all.root()["entities"];
        std::vector<std::string> names = {};
        for (const auto item : entities) {
            names.emplace_back(item["components"][NAME]["value"].as_string());
        }
        std::vector<std::string> parts = {};
        u32 index = 0;
        for (const auto item : entities) {
            const value above = item["components"][PARENT];
            const bool top = above.is_null() || above["value"].is_null();
            parts.push_back(names[index] + "<" + (top ? std::string() : names[above["value"].as_u64()]));
            ++index;
        }
        std::sort(parts.begin(), parts.end());
        return parts;
    }

    void check(const older_match &match, older_tie how, std::initializer_list<u64> numbers) {
        CHECK(match.tie == how);
        CHECK(match.path == path(numbers));
    }

    // expect.json names a part by its place in the original file, not by the id the matcher
    // should return. Equal names get #0, #1, ... in sibling order. A prefab omits its own root.
    struct saved_part {
        core::uuid guid = {};
        core::uuid link = {};
        core::uuid marker = {};
        std::string label = {};
        u32 above = scene::NO_ENTRY;
        u32 order = 0;
    };

    core::uuid read_id(value in) {
        if (in.is_null()) {
            return {};
        }
        const auto parsed = core::uuid::parse(in.as_string());
        REQUIRE(parsed.has_value());
        return *parsed;
    }

    std::vector<saved_part> read_parts(const document &file) {
        std::vector<saved_part> parts = {};
        for (const auto item : file.root()["archive"]["entities"]) {
            const auto components = item["components"];
            saved_part part = {};
            part.guid = read_id(components[GUID_KEY]["value"]);
            part.link = read_id(components[LINK]["assetGuid"]);
            part.marker = read_id(components[MARKER]["prefab"]);
            part.label = components[NAME]["value"].as_string();
            part.above = static_cast<u32>(components[PARENT]["value"].as_u64(scene::NO_ENTRY));
            part.order = static_cast<u32>(components[PARENT]["siblingIndex"].as_u64(parts.size()));
            parts.push_back(std::move(part));
        }
        return parts;
    }

    std::string location(const std::vector<saved_part> &parts, u32 index, bool prefab) {
        std::string result = {};
        while (index != scene::NO_ENTRY && !(prefab && index == 0)) {
            const auto &part = parts[index];
            usize count = 0;
            usize rank = 0;
            for (u32 i = 0; i < parts.size(); ++i) {
                if (parts[i].above == part.above && parts[i].label == part.label) {
                    ++count;
                    if (std::pair{parts[i].order, i} < std::pair{part.order, index}) {
                        ++rank;
                    }
                }
            }
            const auto name = count == 1 ? part.label : part.label + "#" + std::to_string(rank);
            result = result.empty() ? name : name + "/" + result;
            index = part.above;
        }
        return result;
    }

    struct saved_file {
        std::string key = {};
        document input = {};
        std::vector<saved_part> parts = {};
        bool prefab = false;
    };

    // Publish only a lookup table over the original, migrated archive. Nothing is converted or joined.
    // The expectations record which asset provides each tied part, including parts two copies deep.
    struct fixture_set {
        library assets = {};
        std::map<core::uuid, saved_file> files = {};
        std::set<core::uuid> visiting = {};
        usize followed = 0;

        void read_all(const std::filesystem::path &folder) {
            usize count = 0;
            for (const auto &entry : std::filesystem::recursive_directory_iterator(folder)) {
                if (!entry.is_regular_file()) {
                    continue;
                }
                ++count;
                const auto &file = entry.path();
                auto input = load_json(file);
                REQUIRE(input.root().is_object());
                if (file.extension() != ".json") {
                    continue;
                }
                auto meta = file;
                meta += ".meta";
                const auto asset = read_id(load_json(meta).root()["uuid"]);
                REQUIRE_FALSE(asset.is_null());
                REQUIRE_FALSE(files.contains(asset));
                auto &stored = files[asset];
                stored.prefab = input.root()["format"].as_string() == scene::PREFAB_FORMAT_NAME;
                stored.key = stored.prefab ? "" : "scenes/";
                stored.key += file.stem().stem().string();
                stored.parts = read_parts(input);
                stored.input = std::move(input);
            }
            const bool switches = folder.filename() == "e_main_cd7c";
            CHECK(count == (switches ? 56u : 46u));
            CHECK(files.size() == (switches ? 27u : 22u));
        }

        core::uuid origin(const saved_file &file, const older_match &match) const {
            const auto &ids = match.path.ids;
            REQUIRE_FALSE(ids.empty());
            const auto owner = std::find_if(file.parts.begin(), file.parts.end(), [&](const auto &part) {
                return part.guid == ids.front();
            });
            REQUIRE(owner != file.parts.end());
            const auto found = assets.trees.find(owner->marker);
            REQUIRE(found != assets.trees.end());
            if (ids.size() == 1) {
                return owner->marker;
            }
            prefab_path below = {};
            below.ids.assign(ids.begin() + 1, ids.end());
            const auto &entries = found->second->table;
            const auto target = std::find_if(entries.begin(), entries.end(), [&](const auto &part) {
                return part.path == below;
            });
            REQUIRE(target != entries.end());
            return target->originPrefab.is_null() ? owner->marker : target->originPrefab;
        }

        void compare(const core::uuid &asset, value expected) {
            if (assets.trees.contains(asset)) {
                return;
            }
            REQUIRE(visiting.insert(asset).second);
            REQUIRE(files.contains(asset));
            const auto &file = files.at(asset);
            CAPTURE(file.key);
            const auto wanted = expected[file.key];
            REQUIRE(wanted.is_object());
            std::map<core::uuid, usize> links = {};
            std::set<core::uuid> guids = {};
            for (u32 i = 0; i < file.parts.size(); ++i) {
                const auto &part = file.parts[i];
                ++links[part.link];
                guids.insert(part.guid);
                if (!part.marker.is_null() && !(file.prefab && i == 0)) {
                    compare(part.marker, expected);
                }
            }
            auto tree = std::make_shared<joined_tree>();
            tree->archive = assets.parse(file.input);
            const auto result = assets.match(*tree->archive);
            REQUIRE(result.size() == file.parts.size());
            std::set<std::string> seen = {};
            for (u32 i = 0; i < result.size(); ++i) {
                const auto &part = file.parts[i];
                const auto &match = result[i];
                const auto label = location(file.parts, i, file.prefab);
                CAPTURE(label);
                auto &row = tree->table.emplace_back();
                row.path = match.path;
                if (match.tie == older_tie::OWN) {
                    CHECK_FALSE(wanted.contains(label));
                    CHECK(row.path == scene::prefab_path{{part.guid}});
                } else {
                    row.originPrefab = origin(file, match);
                    REQUIRE(files.contains(row.originPrefab));
                    CHECK(wanted[label].as_string() == files.at(row.originPrefab).key);
                    CHECK(seen.insert(label).second);
                    ++followed;
                }
                // A containing file may still carry the part's old id or a unique older link.
                if (file.prefab && i != 0) {
                    if (row.path != scene::prefab_path{{part.guid}}) {
                        tree->oldIds.push_back({{{part.guid}}, row.path});
                    }
                    if (!part.link.is_null() && links[part.link] == 1 && !guids.contains(part.link)) {
                        tree->oldIds.push_back({{{part.link}}, row.path});
                    }
                }
            }
            CHECK(seen.size() == wanted.size());
            assets.trees.emplace(asset, std::move(tree));
            visiting.erase(asset);
        }
    };

    TEST_SUITE("scene/prefab_ties") {

        TEST_CASE("match_older_file - all three editors agree with the saved part expectations") {
            testing::log_capture logs = {};
            const auto folder = std::filesystem::path(CONJURE_SCENE_TEST_DATA_DIR) / "prefabs_v1";
            const auto expected = load_json(folder / "expect.json");
            REQUIRE(expected.root().size() == 27);
            for (const auto editor : {"e1227", "e_ca4b", "e_main_cd7c"}) {
                CAPTURE(editor);
                fixture_set set = {};
                set.read_all(folder / editor);
                for (const auto &entry : set.files) {
                    set.compare(entry.first, expected.root());
                }
                CHECK(set.followed == (std::string_view(editor) == "e_main_cd7c" ? 442u : 412u));
            }
        }

        TEST_CASE("match_older_file - links take precedence over matching names even after moving") {
            library files = {};
            files.publish(50, legacy({{1, "Wheel"}, {2, "Rim", 0}, {3, "Nut", 1}}),
              {path({1}), path({2}), path({3})});
            const auto result = files.match(legacy({
              {10, "Car"}, {11, "Wheel", 0, 1, 50}, {12, "Rim", 1, 3}, {13, "Moved", 1, 2}
            }));
            check(result[0], older_tie::OWN, {10});
            check(result[1], older_tie::BY_LINK, {11});
            check(result[2], older_tie::BY_LINK, {11, 3});
            check(result[3], older_tie::BY_LINK, {11, 2});
        }

        TEST_CASE("match_older_file - repeated links take only the unique part in its original place") {
            library files = {};
            files.publish(50, legacy({{1, "Wheel"}, {2, "Rim", 0}, {3, "Nut", 1}}),
              {path({1}), path({2}), path({3})});
            const auto result = files.match(legacy({
              {10, "Car"}, {11, "Wheel", 0, 1, 50}, {12, "Loose", 1, 3},
              {13, "Renamed", 1, 2}, {14, "Tight", 3, 3}
            }));
            check(result[2], older_tie::OWN, {12});
            check(result[3], older_tie::BY_LINK, {11, 2});
            check(result[4], older_tie::BY_LINK, {11, 3});
        }

        TEST_CASE("match_older_file - two rims in the same place leave both rims and their nuts untied") {
            library files = {};
            files.publish(50, legacy({{1, "Wheel"}, {2, "Rim", 0}, {3, "Nut", 1}}),
              {path({1}), path({2}), path({3})});
            const auto result = files.match(legacy({
              {10, "Car"}, {11, "Wheel", 0, 1, 50}, {12, "Rim", 1, 2}, {13, "Nut", 2, 3},
              {14, "Rim", 1, 2}, {15, "Nut", 4, 3}
            }));
            for (u32 i = 2; i < 6; ++i) {
                check(result[i], older_tie::OWN, {10u + i});
            }
        }

        TEST_CASE("match_older_file - a live id wins before old names and old names follow each step") {
            library files = {};
            auto &tree = files.publish(50, legacy({{1, "Wheel"}, {2, "Rim", 0}, {3, "Nut", 1}}),
              {path({1}), path({2}), path({3})});
            tree.oldIds = {
              {path({2}), path({3})}, {path({5}), path({6, 7})}, {path({6, 7}), path({3})},
              {path({8}), path({9})}, {path({9}), path({8})}
            };
            const auto result = files.match(legacy({
              {10, "Car"}, {11, "Wheel", 0, 1, 50}, {12, "Outer", 1, 2},
              {13, "Inner", 2, 5}, {14, "Loop", 2, 8}
            }));
            check(result[2], older_tie::BY_LINK, {11, 2});
            check(result[3], older_tie::BY_LINK, {11, 3});
            check(result[4], older_tie::OWN, {14});
        }

        TEST_CASE("match_older_file - nested owners are tied outside in and isolate equal wheel links") {
            library files = {};
            files.publish(50, legacy({{1, "Wheel"}, {2, "Rim", 0}}), {path({1}), path({2})});
            files.publish(60, legacy({
              {3, "Car"}, {4, "Left", 0, 1, 50}, {5, "Rim", 1, 2}, {6, "Right", 0, 1, 50}, {7, "Rim", 3, 2}
            }), {path({3}), path({4}), path({4, 2}), path({6}), path({6, 2})});
            const auto result = files.match(legacy({
              {10, "Garage"}, {11, "Car", 0, 3, 60}, {12, "A", 1, 4, 50}, {13, "Blue", 2, 2},
              {14, "B", 1, 6, 50}, {15, "Red", 4, 2}
            }));
            check(result[2], older_tie::BY_LINK, {11, 4});
            check(result[3], older_tie::BY_LINK, {11, 4, 2});
            check(result[4], older_tie::BY_LINK, {11, 6});
            check(result[5], older_tie::BY_LINK, {11, 6, 2});
        }

        TEST_CASE("match_older_file - an old name can lead inside a wheel only below that wheel") {
            library files = {};
            files.publish(50, legacy({{1, "Wheel"}, {2, "Rim", 0}}), {path({1}), path({2})});
            auto &base = files.publish(60, legacy({{3, "Car"}, {4, "Left", 0, 1, 50}, {5, "Rim", 1, 2}}),
              {path({3}), path({4}), path({4, 2})});
            base.oldIds = {{path({70}), path({6, 2})}, {path({6}), path({4})}};
            const auto result = files.match(legacy({
              {10, "Garage"}, {11, "Car", 0, 3, 60}, {12, "Left", 1, 4, 50}, {13, "Blue", 2, 70},
              {14, "Car", 0, 3, 60}, {15, "Left", 4, 4, 50}, {16, "Loose", 4, 70}
            }));
            check(result[3], older_tie::BY_LINK, {11, 4, 2});
            check(result[6], older_tie::OWN, {16});
        }

        TEST_CASE("match_older_file - equal remaining names pair by sibling order below a tied parent") {
            library files = {};
            files.publish(50, legacy({
              {1, "Wheel"}, {2, "Rim", 0}, {3, "Nut", 1}, {4, "Nut", 1}, {5, "Nut", 1}
            }), {path({1}), path({2}), path({3}), path({4}), path({5})});
            const auto result = files.match(legacy({
              {10, "Car"}, {11, "Wheel", 0, 1, 50}, {12, "Rim", 1},
              {13, "Nut", 2, 0, 0, 2}, {14, "Nut", 2, 4}, {15, "Nut", 2, 0, 0, 1}
            }));
            check(result[2], older_tie::BY_NAME, {11, 2});
            check(result[3], older_tie::BY_NAME, {11, 5});
            check(result[4], older_tie::BY_LINK, {11, 4});
            check(result[5], older_tie::BY_NAME, {11, 3});
        }

        TEST_CASE("older_file_text - an older file reads as the copies it holds and what differs on them (#395)") {
            library files = {};
            files.publish(50, legacy({{1, "Wheel"}, {2, "Rim", 0}, {3, "Nut", 1}}),
              {path({1}), path({2}), path({3})});
            // The car's wheel has a wider rim and no nut, and a flag of the car's own hangs on it.
            const archive_ptr car = files.parse(legacy({
              {10, "Car"}, {11, "Wheel", 0, 1, 50}, {12, "Wide Rim", 1, 2}, {14, "Flag", 1}
            }));
            const auto text =
              scene::older_file_text(car, scene::prefab_file_kind::PREFAB, "Parts", files.lookup(), files.registry);
            CONJURE_REQUIRE_OK(text);
            REQUIRE(text->entities.size() == 2);
            CHECK(text->entities[0].guid == id(10));
            CHECK(text->entities[1].guid == id(14));
            CHECK(text->entities[1].place.parent == path({11}));
            REQUIRE(text->instances.size() == 1);
            CHECK(text->instances[0].guid == id(11));
            CHECK(text->instances[0].prefab == id(50));
            REQUIRE(text->changes.size() == 2);
            const auto about = [&](const prefab_path &part) {
                const auto found = std::find_if(text->changes.begin(), text->changes.end(), [&](const auto &change) {
                    return change.part == part;
                });
                REQUIRE(found != text->changes.end());
                return found;
            };
            CHECK(about(path({11, 3}))->removed);
            CHECK_FALSE(about(path({11, 2}))->removed);
            CHECK(about(path({11, 2}))->components.root()[NAME]["set"]["value"].as_string() == "Wide Rim");
            // The rim was the entity 12 in the older file: whoever named it so is led to it.
            REQUIRE(text->oldIds.size() == 1);
            CHECK(text->oldIds[0].was == path({12}));
            CHECK(text->oldIds[0].now == path({11, 2}));
            // The text shows what the file showed.
            const auto joined = scene::join(*text, files.lookup(), files.registry);
            CONJURE_REQUIRE_OK(joined);
            CHECK(look(*joined->tree.archive) == look(*car));
        }

        TEST_CASE("check_same_look - a text that would not look as its file does is refused with the part that "
          "differs (#395)") {
            library files = {};
            files.publish(50, legacy({{1, "Wheel"}, {2, "Rim", 0}}), {path({1}), path({2})});
            const auto shown = [&](std::initializer_list<row> parts) {
                const archive_ptr car = files.parse(legacy(parts));
                const auto text = scene::older_file_text(
                  car, scene::prefab_file_kind::PREFAB, "Parts", files.lookup(), files.registry
                );
                CONJURE_REQUIRE_OK(text);
                auto joined = scene::join(*text, files.lookup(), files.registry);
                CONJURE_REQUIRE_OK(joined);
                return std::move(joined->tree);
            };
            const auto compare = [&](const joined_tree &was, const joined_tree &now) {
                return scene::detail::check_same_look(
                  was, now, scene::prefab_file_kind::PREFAB, "Parts", files.registry
                );
            };
            const joined_tree car = shown({{10, "Car"}, {11, "Wheel", 0, 1, 50}, {12, "Rim", 1, 2}, {14, "Flag", 0}});
            CONJURE_CHECK_OK(compare(car, car));

            // A value differs.
            const core::result<void> renamed = compare(
              car, shown({{10, "Car"}, {11, "Wheel", 0, 1, 50}, {12, "Wide Rim", 1, 2}, {14, "Flag", 0}})
            );
            CONJURE_CHECK_ERROR(renamed, scene::scene_error::BAD_FORMAT);
            CHECK(renamed.get_error().message().find("a component or a value") != std::string::npos);
            // A part stands below another parent.
            const core::result<void> moved = compare(
              car, shown({{10, "Car"}, {11, "Wheel", 0, 1, 50}, {12, "Rim", 1, 2}, {14, "Flag", 1}})
            );
            CONJURE_CHECK_ERROR(moved, scene::scene_error::BAD_FORMAT);
            // A part is missing.
            const core::result<void> fewer =
              compare(car, shown({{10, "Car"}, {11, "Wheel", 0, 1, 50}, {12, "Rim", 1, 2}}));
            CONJURE_CHECK_ERROR(fewer, scene::scene_error::BAD_FORMAT);
            CHECK(fewer.get_error().message().find("from 4 to 3") != std::string::npos);
            // A part is the car's own where the other is the wheel's.
            const core::result<void> own = compare(
              car, shown({{10, "Car"}, {11, "Wheel", 0}, {12, "Rim", 1}, {14, "Flag", 0}})
            );
            CONJURE_CHECK_ERROR(own, scene::scene_error::BAD_FORMAT);
        }

        TEST_CASE("older_file_text - older files are read inside out, and a guid of the inner file leads on (#395)") {
            library files = {};
            files.publish(50, legacy({{1, "Wheel"}, {2, "Rim", 0}, {3, "Nut", 1}}),
              {path({1}), path({2}), path({3})});
            const archive_ptr car = files.parse(legacy({
              {10, "Car"}, {11, "Wheel", 0, 1, 50}, {12, "Wide Rim", 1, 2}, {14, "Flag", 1}
            }));
            const auto inner =
              scene::older_file_text(car, scene::prefab_file_kind::PREFAB, "Parts", files.lookup(), files.registry);
            CONJURE_REQUIRE_OK(inner);
            auto carTree = scene::join(*inner, files.lookup(), files.registry);
            CONJURE_REQUIRE_OK(carTree);
            files.trees[id(60)] = std::make_shared<joined_tree>(std::move(carTree->tree));
            // The garage names the car's rim by the guid it had in the car's older file.
            const archive_ptr garage = files.parse(legacy({
              {20, "Garage"}, {21, "Car", 0, 10, 60}, {22, "Wheel", 1, 11, 50}, {23, "Blue Rim", 2, 12},
              {24, "Flag", 2, 14}
            }));
            const auto text =
              scene::older_file_text(garage, scene::prefab_file_kind::PREFAB, "Parts", files.lookup(), files.registry);
            CONJURE_REQUIRE_OK(text);
            CHECK(text->entities.size() == 1);
            REQUIRE(text->instances.size() == 1);
            CHECK(text->instances[0].guid == id(21));
            CHECK(text->instances[0].prefab == id(60));
            // (These bare entries have no transform, and a copy always has one: the text says so for the wheel.)
            const auto rim = std::find_if(text->changes.begin(), text->changes.end(), [&](const auto &change) {
                return change.part == path({21, 11, 2});
            });
            REQUIRE(rim != text->changes.end());
            CHECK(rim->components.root()[NAME]["set"]["value"].as_string() == "Blue Rim");
            CHECK(std::none_of(text->changes.begin(), text->changes.end(), [](const auto &change) {
                return change.removed;
            }));
            const auto joined = scene::join(*text, files.lookup(), files.registry);
            CONJURE_REQUIRE_OK(joined);
            CHECK(look(*joined->tree.archive) == look(*garage));
        }

        TEST_CASE("older_file_text - an older file that holds no prefab is its own parts (#395)") {
            library files = {};
            const archive_ptr crate = files.parse(legacy({{1, "Crate"}, {2, "Lid", 0}}));
            const auto text =
              scene::older_file_text(crate, scene::prefab_file_kind::PREFAB, "Parts", files.lookup(), files.registry);
            CONJURE_REQUIRE_OK(text);
            CHECK(text->entities.size() == 2);
            CHECK(text->instances.empty());
            CHECK(text->changes.empty());
            CHECK(text->oldIds.empty());
            const auto joined = scene::join(*text, files.lookup(), files.registry);
            CONJURE_REQUIRE_OK(joined);
            CHECK(look(*joined->tree.archive) == look(*crate));
            REQUIRE(joined->tree.table.size() == 2);
            CHECK(joined->tree.table[0].path == path({1}));
            CHECK(joined->tree.table[1].path == path({2}));
        }

        TEST_CASE("read_prefab_text - a file of either version gives its text, an older root without marker (#395)") {
            library files = {};
            files.publish(50, legacy({{1, "Wheel"}, {2, "Rim", 0}}), {path({1}), path({2})});
            // Made from a whole placed wheel by an older editor: the root still names the wheel.
            const document older = legacy({{10, "Wheel B", scene::NO_ENTRY, 1, 50}, {12, "Rim", 0, 2}});
            const auto first = scene::read_prefab_text(older.root(), "wheel_b", files.lookup(), files.registry);
            CONJURE_REQUIRE_OK(first);
            CHECK(first->version == scene::NESTED_FORMAT_VERSION);
            CHECK(first->entities.size() == 2);
            CHECK(first->instances.empty());
            CHECK(first->changes.empty());
            // The text of today is read as it stands.
            const auto written = scene::write_prefab_file(*first);
            CONJURE_REQUIRE_OK(written);
            const auto again = document::parse(*written);
            CONJURE_REQUIRE_OK(again);
            const auto second = scene::read_prefab_text(again->root(), "wheel_b", {}, files.registry);
            CONJURE_REQUIRE_OK(second);
            CHECK(second->entities.size() == 2);
            const auto rewritten = scene::write_prefab_file(*second);
            CONJURE_REQUIRE_OK(rewritten);
            CHECK(*rewritten == *written);
        }

        TEST_CASE("prefab loader - an older file that holds a prefab is tied to it when it loads (#395)") {
            scene_test::scene_fixture fixture = {};
            prefab_loading_kit::register_types(fixture);
            const assets::asset_type_id type = assets::asset_type_traits<scene::prefab_asset>::id();
            const auto cook = [&](u64 prefab, const document &older, std::vector<assets::asset_id> holds) {
                prefab_loading_kit::cook_text(fixture, id(prefab), type, older.to_string(), std::move(holds));
            };
            // A car from before version 2 holds a wheel, whose rim it names "Rim" as the wheel does.
            const document car = legacy({{10, "Car"}, {11, "Wheel", 0, 1, 50}, {12, "Rim", 1, 2}});
            const auto load = [&] {
                const core::result<assets::asset_handle> loaded = fixture.assets.load_blocking(id(60));
                CONJURE_REQUIRE_OK(loaded);
                const scene::prefab_asset *asset = loaded.value().get<scene::prefab_asset>();
                REQUIRE(asset != nullptr);
                REQUIRE(asset->tree != nullptr);
                return asset->tree;
            };

            SUBCASE("the wheel is there: its parts in the car are the wheel's, and the car looks as its file says") {
                cook(50, legacy({{1, "Wheel"}, {2, "Rim", 0}}), {});
                cook(60, car, {id(50)});
                const std::shared_ptr<const joined_tree> tree = load();
                REQUIRE(tree->table.size() == 3);
                CHECK(tree->table[0].path == path({10}));
                CHECK(tree->table[1].path == path({11}));
                CHECK(tree->table[1].owner == 1);
                CHECK(tree->table[2].path == path({11, 2}));
                CHECK(tree->table[2].owner == 1);
                // Whoever names the rim by the guid the older file gave is led to the wheel's rim.
                REQUIRE(tree->oldIds.size() == 1);
                CHECK(tree->oldIds[0].was == path({12}));
                CHECK(tree->oldIds[0].now == path({11, 2}));

                // The wheel gets a hub. The car that is loaded again still shows what its file shows: an older
                // file keeps its look until it is written as a file of today.
                cook(50, legacy({{1, "Wheel"}, {2, "Rim", 0}, {3, "Hub", 0, 0, 0, 1}}), {});
                fixture.assets.reload(id(50));
                fixture.assets.flush();
                fixture.assets.reload(id(60));
                fixture.assets.flush();
                const std::shared_ptr<const joined_tree> after = load();
                REQUIRE(after->table.size() == 3);
                CHECK(after->table[2].path == path({11, 2}));
            }
            SUBCASE("the wheel is missing: the parts stay the car's own, as the file has them") {
                cook(60, car, {id(50)});
                conjure::testing::log_capture log = {};
                log.allow_errors();                        // the manager says that the wheel is in no source
                const std::shared_ptr<const joined_tree> tree = load();
                REQUIRE(tree->table.size() == 3);
                CHECK(tree->table[1].path == path({11}));
                CHECK(tree->table[2].path == path({12}));
                CHECK(tree->oldIds.empty());
            }
        }

        TEST_CASE("open_scene_text - an older scene is tied to the prefabs of its copies and written as one of today "
          "(#395)") {
            scene_test::scene_fixture fixture = {};
            prefab_loading_kit::register_types(fixture);
            const assets::asset_type_id type = assets::asset_type_traits<scene::prefab_asset>::id();
            // A level from before version 2: a box, and a copy of the wheel whose rim it names "Wide Rim".
            document level = legacy({
              {30, "Box"}, {20, "Spare", scene::NO_ENTRY, 1, 50, 1}, {21, "Wide Rim", 1, 2},
            });
            level.set("format", scene::SCENE_FORMAT_NAME);
            level.set("name", "level");
            const scene::prefab_lookup prefabs = scene::published_prefabs(&fixture.assets);
            const auto open = [&] {
                core::result<scene::scene_text> kept = scene::open_scene_text(
                  fixture.active(), level.root(), "level", prefabs, scene::SCENE_ID_AUTHORED, scene::guid_policy::KEEP
                );
                CONJURE_REQUIRE_OK(kept);
                return std::move(kept).value();
            };

            SUBCASE("the wheel is there") {
                prefab_loading_kit::cook_text(
                  fixture, id(50), type, legacy({{1, "Wheel"}, {2, "Rim", 0}}).to_string(), {}
                );
                CONJURE_REQUIRE_OK(fixture.assets.load_blocking(id(50)));
                const scene::scene_text kept = open();
                CHECK(kept.file.version == scene::NESTED_FORMAT_VERSION);
                REQUIRE(kept.file.entities.size() == 1);
                CHECK(kept.file.entities[0].guid == id(30));
                REQUIRE(kept.file.instances.size() == 1);
                CHECK(kept.file.instances[0].guid == id(20));
                CHECK(kept.file.instances[0].prefab == id(50));
                CHECK(kept.file.instances[0].name == "Spare");
                // What differs from the wheel is what the level says about its copy, and nothing else.
                REQUIRE(kept.file.changes.size() == 1);
                CHECK(kept.file.changes[0].part == path({20, 2}));
                CHECK(kept.file.changes[0].components.root().contains(NAME));
                // The entities are the ones the file named, and nobody is led anywhere.
                REQUIRE(kept.file.guids.size() == 1);
                CHECK(kept.file.guids[0].part == path({20, 2}));
                CHECK(kept.file.guids[0].guid == id(21));
                CHECK(kept.file.oldIds.empty());
                scene::scene &target = fixture.active();
                const ecs::entity rim = target.find_guid(id(21));
                REQUIRE(fixture.world.is_alive(rim));
                CHECK(target.name_of(rim).to_string() == "Wide Rim");
                CHECK(target.tree().parent_of(rim) == target.find_guid(id(20)));

                // Saved, it is a file of today, which opens as the same scene.
                const core::result<scene::written_scene> written = scene::write_scene_text(target, kept, prefabs);
                CONJURE_REQUIRE_OK(written);
                const auto parsed = document::parse(written.value().text);
                CONJURE_REQUIRE_OK(parsed);
                const core::result<scene::prefab_file> file = scene::read_prefab_file(parsed.value().root(), "level");
                CONJURE_REQUIRE_OK(file);
                CHECK(file.value().version == scene::NESTED_FORMAT_VERSION);
                CHECK(file.value().instances.size() == 1);
                CHECK(file.value().changes.size() == 1);
            }
            SUBCASE("the wheel is missing: the scene stays the older file it is") {
                const scene::scene_text kept = open();
                CHECK(kept.file.version < scene::NESTED_FORMAT_VERSION);
                CHECK(kept.file.instances.empty());
                REQUIRE(fixture.world.is_alive(fixture.active().find_guid(id(21))));
            }
        }

        TEST_CASE("scene_manager - a game loads an older scene as it was written, and only an editor's load ties it "
          "(#395)") {
            scene_test::scene_fixture fixture = {};
            prefab_loading_kit::register_types(fixture);
            const assets::asset_type_id type = assets::asset_type_traits<scene::prefab_asset>::id();
            prefab_loading_kit::cook_text(
              fixture, id(50), type, legacy({{1, "Wheel"}, {2, "Rim", 0}}).to_string(), {}
            );
            // A level from before version 2: a box, and a copy of the wheel whose rim it names "Wide Rim".
            document level = legacy({
              {30, "Box"}, {20, "Spare", scene::NO_ENTRY, 1, 50, 1}, {21, "Wide Rim", 1, 2},
            });
            level.set("format", scene::SCENE_FORMAT_NAME);
            level.set("name", "level");
            constexpr std::string_view LEVEL_FILE = "scenes/level.scene.json";
            core::vfs::memory_file_system fs = {};
            CONJURE_REQUIRE_OK(fs.write_text_file(LEVEL_FILE, level.to_string()));
            const auto load = [&](scene::older_scenes older) {
                const core::result<scene::scene_id> loaded =
                  fixture.manager.load_file(fs, LEVEL_FILE, scene::load_mode::REPLACE, older);
                CONJURE_REQUIRE_OK(loaded);
                std::shared_ptr<const scene::scene_text> kept = fixture.manager.text_of(loaded.value());
                REQUIRE(kept != nullptr);
                // The entities are the ones the file names, either way.
                const ecs::entity rim = fixture.active().find_guid(id(21));
                REQUIRE(fixture.world.is_alive(rim));
                CHECK(fixture.active().name_of(rim).to_string() == "Wide Rim");
                CHECK(fixture.active().tree().parent_of(rim) == fixture.active().find_guid(id(20)));
                return kept;
            };

            SUBCASE("a game, which asks for nothing: nobody names the parts of its copies, so none is matched") {
                const core::result<scene::scene_id> loaded = fixture.manager.load_file(fs, LEVEL_FILE);
                CONJURE_REQUIRE_OK(loaded);
                const std::shared_ptr<const scene::scene_text> kept = fixture.manager.text_of(loaded.value());
                REQUIRE(kept != nullptr);
                CHECK(kept->file.version < scene::NESTED_FORMAT_VERSION);
                CHECK(kept->file.instances.empty());
                CHECK(kept->joinedWith.empty());
                CHECK(fixture.world.is_alive(fixture.active().find_guid(id(21))));
            }
            SUBCASE("as written, asked for by name") {
                const std::shared_ptr<const scene::scene_text> kept = load(scene::older_scenes::AS_WRITTEN);
                CHECK(kept->file.version < scene::NESTED_FORMAT_VERSION);
                CHECK(kept->file.instances.empty());
            }
            SUBCASE("an editor: the scene is tied to the wheel, and its text is one of today") {
                const std::shared_ptr<const scene::scene_text> kept = load(scene::older_scenes::TIED);
                CHECK(kept->file.version == scene::NESTED_FORMAT_VERSION);
                REQUIRE(kept->file.instances.size() == 1);
                CHECK(kept->file.instances[0].guid == id(20));
                CHECK(kept->file.instances[0].prefab == id(50));
                REQUIRE(kept->file.changes.size() == 1);
                CHECK(kept->file.changes[0].part == path({20, 2}));
                REQUIRE(kept->joinedWith.size() == 1);
                CHECK(kept->joinedWith[0].prefab == id(50));
            }
        }

        TEST_CASE("older_file_text - a prefab the file names that nobody finds is an error (#395)") {
            library files = {};
            const archive_ptr car = files.parse(legacy({{10, "Car"}, {11, "Wheel", 0, 1, 50}}));
            CONJURE_CHECK_ERROR(
              scene::older_file_text(car, scene::prefab_file_kind::PREFAB, "Parts", files.lookup(), files.registry),
              scene::scene_error::PREFAB_NOT_LOADED
            );
        }

        TEST_CASE("match_older_file - names cannot substitute an ordinary part for an instance") {
            library files = {};
            files.publish(50, legacy({{1, "Wheel"}}), {path({1})});
            files.publish(60, legacy({{2, "Car"}, {3, "Wheel", 0, 1, 50}}), {path({2}), path({3})});
            const auto result = files.match(legacy({
              {10, "Garage"}, {11, "Car", 0, 2, 60}, {12, "Wheel", 1, 3}
            }));
            check(result[2], older_tie::OWN, {12});
        }

        TEST_CASE("match_older_file - unequal groups and their descendants stay the outer file's own") {
            library files = {};
            files.publish(50, legacy({{1, "Wheel"}, {2, "Rim", 0}, {3, "Nut", 1}}),
              {path({1}), path({2}), path({3})});
            const auto result = files.match(legacy({
              {10, "Car"}, {11, "Wheel", 0, 1, 50}, {12, "Rim", 1}, {13, "Nut", 2},
              {14, "Rim", 1}, {15, "Trim", 1, 90}
            }));
            for (u32 i = 2; i < 6; ++i) {
                check(result[i], older_tie::OWN, {10u + i});
            }
        }

        TEST_CASE("match_older_file - the same marked root is own in a prefab and placed in a scene") {
            library files = {};
            files.publish(50, legacy({{1, "Wheel"}, {2, "Rim", 0}}), {path({1}), path({2})});
            auto input = legacy({{8, "Wheel B", scene::NO_ENTRY, 1, 50}, {9, "Rim", 0, 2}});
            const auto original = input.to_string();
            const auto prefab = files.parse(input);
            const auto plain = files.match(*prefab);
            check(plain[0], older_tie::OWN, {8});
            check(plain[1], older_tie::OWN, {9});
            const auto saved = contents(*prefab);
            CHECK(saved.root()["entities"][0]["components"][LINK]["assetGuid"].as_string() == id(1).to_string());
            CHECK(input.to_string() == original);
            input.set("format", scene::SCENE_FORMAT_NAME);
            const auto placed = files.match(input);
            check(placed[0], older_tie::BY_LINK, {8});
            check(placed[1], older_tie::BY_LINK, {8, 2});
        }

        TEST_CASE("match_older_file - missing prefab is reported to the caller") {
            library files = {};
            const auto flat = files.parse(legacy({{1, "Car"}, {2, "Wheel", 0, 3, 50}}));
            CONJURE_CHECK_ERROR(scene::match_older_file(*flat, files.lookup()), scene::scene_error::PREFAB_NOT_LOADED);
            CONJURE_CHECK_ERROR(scene::match_older_file(*flat, {}), scene::scene_error::PREFAB_NOT_LOADED);
        }

        TEST_CASE("match_older_file - a script without entityFields keeps its number and its part") {
            testing::log_capture logs = {};
            library files = {};
            files.publish(50, legacy({{1, "Wheel"}, {2, "Rim", 0}}), {path({1}), path({2})});
            auto input = legacy({{10, "Car"}, {11, "Wheel", 0, 1, 50}, {12, "Renamed", 1, 2}});
            const auto component = document::parse(
              R"({"scripts":[{"class":"Gone","hash":441,"fields":{"target":18446744069414584322}}]})"
            );
            CONJURE_REQUIRE_OK(component);
            REQUIRE(input.set_pointer("/archive/entities/2/components/conjure.scripting.script_component", *component));
            const auto flat = files.parse(input);
            const auto result = files.match(*flat);
            check(result[2], older_tie::BY_LINK, {11, 2});
            const auto saved = contents(*flat);
            const auto part = saved.root()["entities"][2]["components"];
            const auto script = part["conjure.scripting.script_component"]["scripts"][0];
            CHECK_FALSE(script.contains("entityFields"));
            CHECK(script["fields"]["target"].as_u64() == 18446744069414584322ull);
        }

        TEST_CASE("match_older_file - both archives migrate listeners and discard stray switches first") {
            testing::log_capture logs = {};
            library files = {};
            const auto listener = core::json::object({{"active", false}});
            auto wheel = legacy({{1, "Wheel"}, {2, "Rim", 0}});
            auto car = legacy({{10, "Car"}, {11, "Wheel", 0, 1, 50}, {12, "Rim", 1}});
            car.set("format", scene::SCENE_FORMAT_NAME);
            REQUIRE(wheel.set_pointer("/archive/entities/1/components/conjure.audio.audio_listener", listener));
            REQUIRE(car.set_pointer("/archive/entities/2/components/conjure.audio.audio_listener", listener));
            REQUIRE(wheel.set_pointer("/archive/entities/1/components/conjure.scene.name:off", document::object()));
            REQUIRE(car.set_pointer("/archive/entities/2/components/conjure.scene.name:off", document::object()));
            const auto &base = files.publish(50, wheel, {path({1}), path({2})});
            const auto flat = files.parse(car);
            const auto migrated = [](const ecs::entity_archive &archive, usize index) {
                const auto saved = contents(archive);
                const auto part = saved.root()["entities"][index]["components"];
                CHECK_FALSE(part["conjure.audio.audio_listener"].contains("active"));
                CHECK(part.contains("conjure.audio.audio_listener:off"));
                CHECK_FALSE(part.contains("conjure.scene.name:off"));
            };
            migrated(*base.archive, 1);
            migrated(*flat, 2);
            const auto result = files.match(*flat);
            check(result[2], older_tie::BY_NAME, {11, 2});
        }
    }
}
