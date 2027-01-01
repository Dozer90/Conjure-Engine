#include "scene/prefab_file.h"

#include "conjure/scene/log_category.h"
#include "conjure/scene/scene_serializer.h"

#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/log.h"
#include "conjure/core/string_utils.h"
#include "conjure/ecs/world.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <initializer_list>
#include <limits>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

using namespace conjure;

// Pinned roots must reproduce every existing member guid. The domain, byte order, and version
// and variant bits are part of the saved format. The ordinal distinguishes repeated links.
core::uuid conjure::scene::instance_member_guid(const core::uuid &root, const core::uuid &link, u32 ordinal) {
    constexpr std::string_view MEMBER_GUID_DOMAIN = "conjure.prefab.instance_member";
    const std::array<u64, 5> words = {root.high(), root.low(), link.high(), link.low(), u64{ordinal}};
    std::array<std::byte, 40> bytes = {};
    for (usize word = 0; word < words.size(); ++word) {
        for (usize shift = 0; shift < 8; ++shift) {
            bytes[word * 8 + shift] = static_cast<std::byte>((words[word] >> (shift * 8)) & 0xFFu);
        }
    }
    const u64 seed = core::hash::fnv1a64(MEMBER_GUID_DOMAIN);
    const u64 high = core::hash::fnv1a64(bytes, seed);
    const u64 low = core::hash::fnv1a64(bytes, core::hash::combine(seed, high));
    constexpr u64 VERSION_MASK = 0xF000ull;
    constexpr u64 VERSION_8 = 0x8000ull;
    constexpr u64 VARIANT_MASK = 0xC000000000000000ull;
    constexpr u64 VARIANT_RFC = 0x8000000000000000ull;
    return core::uuid((high & ~VERSION_MASK) | VERSION_8, (low & ~VARIANT_MASK) | VARIANT_RFC);
}

// A previous copy may have left its guid on a part moved out of the instance. Probe the same
// chain as the editor did. In the unlikely event of a hash cycle, set_guid rejects the collision.
core::uuid conjure::scene::free_member_guid(
  const scene &target,
  const core::uuid &root,
  const core::uuid &link,
  u32 ordinal
) {
    const u64 candidates = u64{target.world().entity_count()} + 1;
    core::uuid candidate = instance_member_guid(root, link, ordinal);
    for (u64 attempt = 1; attempt < candidates && !target.find_guid(candidate).is_null(); ++attempt) {
        candidate = instance_member_guid(candidate, link, ordinal);
    }
    return candidate;
}

core::uuid conjure::scene::derived_member_guid(const core::uuid &owner, const prefab_path &firstName) {
    auto derived = owner;
    for (const auto &id : firstName.ids) {
        derived = instance_member_guid(derived, id, 0);
    }
    return derived;
}

namespace conjure::scene::nested {

    using core::json::document;
    using core::json::value;

    core::error file_check::bad(std::string_view field, std::string_view reason) const {
        return core::make_error(scene_error::BAD_FORMAT, "{}: {} on part {}: {}", fileName, field, part, reason);
    }

    void file_check::warn(warning kind, std::string_view field, std::string_view reason) {
        if (!std::exchange(warned[static_cast<usize>(kind)], true)) {
            CONJURE_LOG_WARN(LOG_SCENE, "{}: {} on part {}: {}", fileName, field, part, reason);
        }
    }

    namespace {

        // File Envelope and Placement

        using keys = std::initializer_list<std::string_view>;

        // Only the fixed vocabulary of the envelope goes through this check. In particular, never look up
        // each reference by name in a JSON object. Each lookup there would walk all the preceding entries.
        core::status fields(file_check &check, value in, std::string_view field, keys known) {
            if (!in.is_object()) {
                return check.bad(field, "expected an object");
            }
            u32 seen = 0;
            for (const auto &[key, item] : in.members()) {
                const auto found = std::find(known.begin(), known.end(), key);
                if (found == known.end()) {
                    check.warn(warning::UNKNOWN_KEY, key, "unknown key ignored");
                    continue;
                }
                const u32 bit = u32{1} << static_cast<u32>(found - known.begin());
                if ((seen & bit) != 0) {
                    return check.bad(key, "key written twice");
                }
                seen |= bit;
            }
            return {};
        }

        core::result<u32> version(const file_check &check, value in) {
            const auto format = in["format"].as_string();
            if (format != PREFAB_FORMAT_NAME && format != SCENE_FORMAT_NAME) {
                return check.bad("format", "expected a scene or prefab");
            }
            const auto number = in["version"];
            if (!number.is_integer() || number.as_u64() == 0) {
                return check.bad("version", "expected a positive integer");
            }
            if (number.as_u64() > NESTED_FORMAT_VERSION) {
                return core::make_error(
                  scene_error::UNSUPPORTED_VERSION,
                  "{}: version on part header: the file is version {}, this build reads up to {}",
                  check.fileName,
                  number.as_u64(),
                  NESTED_FORMAT_VERSION
                );
            }
            return static_cast<u32>(number.as_u64());
        }

        std::string path_name(const prefab_path &path) {
            std::string text = {};
            for (const auto &id : path.ids) {
                if (!text.empty()) {
                    text += OLD_NAME_SEPARATOR;
                }
                text += id.to_string();
            }
            return text;
        }

        core::result<core::uuid> read_id(const file_check &check, std::string_view field, std::string_view text) {
            const auto id = core::uuid::parse(text);
            if (!id || id->is_null()) {
                return check.bad(field, "expected a nonzero uuid");
            }
            return *id;
        }

        core::result<prefab_path> read_path(const file_check &check, std::string_view field, value in) {
            if (!in.is_array() || in.size() == 0 || in.size() > MAX_PREFAB_PATH_LENGTH) {
                return check.bad(field, "expected a path of 1 to 32 ids");
            }
            prefab_path path = {};
            path.ids.reserve(in.size());
            for (const auto id : in) {
                CONJURE_TRY_ASSIGN(const auto parsed, read_id(check, field, id.as_string()));
                path.ids.push_back(parsed);
            }
            return path;
        }

        core::result<prefab_path> old_path(const file_check &check, std::string_view key) {
            prefab_path result = {};
            for (;;) {
                if (result.size() == MAX_PREFAB_PATH_LENGTH) {
                    return check.bad("oldIds", "the old name exceeds 32 ids");
                }
                const auto end = key.find(OLD_NAME_SEPARATOR);
                CONJURE_TRY_ASSIGN(const auto id, read_id(check, "oldIds", key.substr(0, end)));
                result.ids.push_back(id);
                if (end == std::string_view::npos) {
                    return result;
                }
                key.remove_prefix(end + 1);
            }
        }

        bool unsigned_number(value in) {
            return in.is_integer() && in.as_i64() >= 0;
        }

        core::result<part_place> read_place(const file_check &check, value row) {
            part_place place = {};
            if (!row["parent"].is_null()) {
                CONJURE_TRY_ASSIGN(place.parent, read_path(check, "parent", row["parent"]));
            }
            if (!row["after"].is_null()) {
                CONJURE_TRY_ASSIGN(place.after, read_path(check, "after", row["after"]));
            }
            if (row.contains("order")) {
                const auto order = row["order"];
                if (!unsigned_number(order) || order.as_u64() > std::numeric_limits<u32>::max()) {
                    return check.bad("order", "expected an integer from 0 to 4294967295");
                }
                place.order = static_cast<u32>(order.as_u64());
            }
            return place;
        }

        core::status read_parts(file_check &check, value in, prefab_file &file) {
            file.entities.reserve(in["entities"].size());
            for (const auto row : in["entities"]) {
                check.part = row["guid"].as_string("entity");
                CONJURE_TRY(fields(check, row, "entities", {"guid", "parent", "after", "order", "components"}));
                CONJURE_TRY_ASSIGN(const auto guid, read_id(check, "guid", check.part));
                CONJURE_TRY_ASSIGN(const auto place, read_place(check, row));
                if (file.entities.empty() && file.kind == prefab_file_kind::PREFAB && !place.parent.empty()) {
                    return check.bad("parent", "the first entity must be the prefab root");
                }
                file.entities.push_back({guid, place, document::from_value(row["components"])});
            }
            file.instances.reserve(in["instances"].size());
            for (const auto row : in["instances"]) {
                check.part = row["guid"].as_string("instance");
                CONJURE_TRY(fields(check, row, "instances",
                  {"guid", "parent", "after", "order", "prefab", "name", "transform"}));
                CONJURE_TRY_ASSIGN(const auto guid, read_id(check, "guid", check.part));
                CONJURE_TRY_ASSIGN(const auto prefab, read_id(check, "prefab", row["prefab"].as_string()));
                if (!row["name"].is_string() || !row["transform"].is_object()) {
                    return check.bad("name/transform", "expected an instance name and a transform object");
                }
                CONJURE_TRY_ASSIGN(const auto place, read_place(check, row));
                file.instances.push_back({
                  guid, prefab, std::string(row["name"].as_string()), document::from_value(row["transform"]), place
                });
            }
            for (const auto row : in["guids"]) {
                check.part = row["guid"].as_string("listed guid");
                CONJURE_TRY(fields(check, row, "guids", {"part", "guid"}));
                CONJURE_TRY_ASSIGN(auto part, read_path(check, "guids.part", row["part"]));
                CONJURE_TRY_ASSIGN(const auto guid, read_id(check, "guid", check.part));
                file.guids.push_back({std::move(part), guid});
            }
            return {};
        }

        core::status read_changes(file_check &check, value in, prefab_file &file) {
            file.changes.reserve(in.size());
            for (const auto row : in) {
                check.part = "change " + std::to_string(file.changes.size());
                auto &change = file.changes.emplace_back();
                CONJURE_TRY_ASSIGN(change.part, read_path(check, "changes.part", row["part"]));
                check.part = path_name(change.part);
                CONJURE_TRY(fields(check, row, "changes",
                  {"part", "removed", "parent", "after", "order", "prefab", "components"}));
                if (row.contains("removed")) {
                    if (!row["removed"].as_bool()) {
                        return check.bad("removed", "expected true");
                    }
                    change.removed = true;
                    if (row.size() > 2) {
                        check.warn(warning::REMOVED_KEYS, "removed", "other changes to this part dropped");
                    }
                    continue;
                }
                if (row.contains("parent") || row.contains("after") || row.contains("order")) {
                    if (!row.contains("parent") || !row.contains("after") || !row.contains("order")) {
                        return check.bad("parent", "a move needs parent, after, and order");
                    }
                    CONJURE_TRY_ASSIGN(change.place, read_place(check, row));
                }
                if (row.contains("prefab")) {
                    change.prefab = assets::asset_id{};
                    if (!row["prefab"].is_null()) {
                        CONJURE_TRY_ASSIGN(change.prefab, read_id(check, "prefab", row["prefab"].as_string()));
                    }
                }
                if (row.contains("components")) {
                    change.components = document::from_value(row["components"]);
                }
            }
            return {};
        }

        core::status read_tables(file_check &check, value in, prefab_file &file) {
            file.references.reserve(in["references"].size());
            for (const auto &[key, item] : in["references"].members()) {
                check.part = key;
                u32 number = 0;
                const auto end = key.data() + key.size();
                const auto parsed = std::from_chars(key.data(), end, number);
                if (parsed.ec != std::errc{} || parsed.ptr != end) {
                    return check.bad("references", "expected a decimal number");
                }
                CONJURE_TRY_ASSIGN(auto path, read_path(check, "references", item));
                file.references.push_back({number, std::move(path)});
            }
            file.oldIds.reserve(in["oldIds"].size());
            for (const auto &[key, item] : in["oldIds"].members()) {
                check.part = key;
                CONJURE_TRY_ASSIGN(auto was, old_path(check, key));
                CONJURE_TRY_ASSIGN(auto now, read_path(check, "oldIds", item));
                file.oldIds.push_back({std::move(was), std::move(now)});
            }
            return {};
        }

        // Component and Script Changes

        bool names(value in) {
            if (!in.is_array()) {
                return false;
            }
            return std::all_of(in.begin(), in.end(), [](value item) { return item.is_string(); });
        }

        core::result<document> list_edits(file_check &check, value list) {
            if (!list.is_array()) {
                return check.bad("list", "expected an array of changes");
            }
            std::set<std::pair<u64, u64>> seen = {};
            auto edits = document::array();
            for (const auto row : list) {
                CONJURE_TRY(fields(check, row, "list",
                  {"hash", "nth", "removed", "set", "clear", "entityFields", "enabled", "add"}));
                auto edit = document::object();
                if (row.contains("add")) {
                    const auto added = row["add"];
                    if (!unsigned_number(added["hash"]) || row.contains("hash") || row.contains("nth") ||
                        row.contains("removed") || row.contains("set") || row.contains("clear") ||
                        row.contains("enabled") || row.contains("entityFields")) {
                        return check.bad("list.add", "expected a new entry with a hash and no other changes");
                    }
                    if ((added.contains("fields") && !added["fields"].is_object()) ||
                        (added.contains("entityFields") && !names(added["entityFields"]))) {
                        return check.bad("list.add.fields", "invalid fields or field names");
                    }
                    std::set<std::string_view> addedKeys = {};
                    for (const auto &[key, item] : added.members()) {
                        if (!addedKeys.insert(key).second) {
                            return check.bad(key, "repeated key in a new list entry");
                        }
                    }
                    if (added.contains("enabled") && !added["enabled"].is_bool()) {
                        return check.bad("list.add.enabled", "expected a boolean");
                    }
                    // The full entry belongs to its component, including the fields of a missing class.
                    auto entry = document::from_value(added);
                    if (added["enabled"].as_bool()) {
                        entry.erase("enabled");
                    }
                    edit.set("add", entry);
                } else {
                    if (!unsigned_number(row["hash"]) || !unsigned_number(row["nth"])) {
                        return check.bad("list.hash/nth", "expected two unsigned integers");
                    }
                    if (!seen.emplace(row["hash"].as_u64(), row["nth"].as_u64()).second) {
                        return check.bad("list.hash/nth", "the same occurrence is changed twice");
                    }
                    if (row.contains("enabled") && !row["enabled"].is_bool()) {
                        return check.bad("list.enabled", "expected a boolean");
                    }
                    if ((row.contains("removed") && !row["removed"].as_bool()) ||
                        (row.contains("set") && !row["set"].is_object()) ||
                        (row.contains("clear") && !names(row["clear"])) ||
                        (row.contains("entityFields") && !names(row["entityFields"]))) {
                        return check.bad("list", "invalid removal, fields, or field names");
                    }
                    for (const auto field : {"hash", "nth", "removed", "set", "clear", "entityFields", "enabled"}) {
                        if (row.contains(field)) {
                            edit.set(field, row[field]);
                        }
                    }
                }
                edits.push_back(edit);
            }
            return edits;
        }

        bool empty_object(value in) {
            return in.is_object() && in.size() == 0;
        }

        core::result<document> component_edit(file_check &check, std::string_view key, value change) {
            CONJURE_TRY(fields(check, change, key, {"set", "add", "removed", "list"}));
            const auto count = static_cast<i32>(change.contains("set")) + static_cast<i32>(change.contains("add")) +
              static_cast<i32>(change.contains("removed")) + static_cast<i32>(change.contains("list"));
            if (count != 1) {
                return check.bad(key, "expected exactly one of set, add, removed, and list");
            }
            if (key.ends_with(":off") && !(change.contains("removed") || empty_object(change["add"]))) {
                return check.bad(key, "a switch takes only an empty add or removed");
            }
            auto edit = document::object();
            if (change.contains("list")) {
                CONJURE_TRY_ASSIGN(auto entries, list_edits(check, change["list"]));
                edit.set("list", entries);
            } else if (change.contains("removed")) {
                if (!change["removed"].as_bool()) {
                    return check.bad(key, "removed must be true");
                }
                edit.set("removed", true);
            } else if (change.contains("set")) {
                if (!change["set"].is_object()) {
                    return check.bad(key, "set needs an object of fields");
                }
                edit.set("set", change["set"]);
            } else {
                edit.set("add", change["add"]);
            }
            return edit;
        }

        core::status check_components(const file_check &check, value components) {
            if (!components.is_object()) {
                return check.bad("components", "expected an object");
            }
            std::set<std::string_view> seen = {};
            for (const auto &[key, item] : components.members()) {
                if (key == "conjure.scene.parent" || key == "conjure.scene.prefab_link" ||
                    key == "conjure.scene.prefab_instance") {
                    return check.bad(key, "the file already describes the parent and prefab links");
                }
                if (key.empty() || !seen.emplace(key).second) {
                    return check.bad("components", "missing or repeated component name");
                }
                if (key.ends_with(":off") && !empty_object(item)) {
                    return check.bad(key, "expected an empty switch");
                }
            }
            for (const auto key : seen) {
                if (key.ends_with(":off") && !seen.contains(key.substr(0, key.size() - 4))) {
                    return check.bad(key, "a switch needs its component");
                }
            }
            return {};
        }

        // Checks and Ordering Shared by Both Directions

        bool valid(const prefab_path &path) {
            return !path.empty() && path.size() <= MAX_PREFAB_PATH_LENGTH &&
              std::none_of(path.ids.begin(), path.ids.end(), [](const auto &id) { return id.is_null(); });
        }

        core::status placement(const file_check &check, const part_place &place) {
            if (!place.parent.empty() && !valid(place.parent)) {
                return check.bad("parent", "invalid parent path");
            }
            if (!place.after.empty() && !valid(place.after)) {
                return check.bad("after", "invalid sibling path");
            }
            return {};
        }

        using guid_set = std::set<core::uuid>;

        core::status claim(const file_check &check, guid_set &ids, const core::uuid &id) {
            if (id.is_null()) {
                return check.bad("guid", "expected a nonzero uuid");
            }
            if (!ids.emplace(id).second) {
                return core::make_error(
                  scene_error::DUPLICATE_GUID,
                  "{}: guid {} is repeated on part {}",
                  check.fileName,
                  id,
                  check.part
                );
            }
            return {};
        }

        core::status sort_parts(file_check &check, prefab_file &file, guid_set &own) {
            const bool prefab = file.kind == prefab_file_kind::PREFAB;
            if (prefab && file.entities.empty()) {
                return check.bad("entities", "the prefab has no root");
            }
            std::sort(file.entities.begin(), file.entities.end(), [prefab](const auto &a, const auto &b) {
                if (prefab && a.place.parent.empty() != b.place.parent.empty()) {
                    return a.place.parent.empty();
                }
                return a.guid < b.guid;
            });
            for (const auto &entity : file.entities) {
                check.part = entity.guid.to_string();
                CONJURE_TRY(claim(check, own, entity.guid));
                if (prefab && entity.place.parent.empty() != (&entity == &file.entities.front())) {
                    return check.bad("parent", "only the prefab root can be without a parent");
                }
                CONJURE_TRY(placement(check, entity.place));
                CONJURE_TRY(check_components(check, entity.components.root()));
            }
            guid_set ids = own;
            std::sort(file.instances.begin(), file.instances.end(), [](const auto &a, const auto &b) {
                return a.guid < b.guid;
            });
            for (const auto &instance : file.instances) {
                check.part = instance.guid.to_string();
                CONJURE_TRY(claim(check, ids, instance.guid));
                if (instance.prefab.is_null()) {
                    return check.bad("prefab", "an instance needs a prefab");
                }
                if (!instance.transform.root().is_object() || !core::str::is_valid_utf8(instance.name)) {
                    return check.bad("transform/name", "invalid instance transform or name");
                }
                if (prefab && instance.place.parent.empty()) {
                    return check.bad("parent", "an inner instance needs a parent");
                }
                CONJURE_TRY(placement(check, instance.place));
            }
            std::sort(file.guids.begin(), file.guids.end(), [](const auto &a, const auto &b) {
                return a.part < b.part;
            });
            const prefab_path *last = nullptr;
            for (const auto &entry : file.guids) {
                check.part = path_name(entry.part);
                if (!valid(entry.part) || (last && *last == entry.part)) {
                    return check.bad("guids", "invalid or repeated part path");
                }
                CONJURE_TRY(claim(check, ids, entry.guid));
                last = &entry.part;
            }
            return {};
        }

        // Gather one equal-path run before building its object. Repeated JSON object insertion for a
        // long run would be quadratic, and looking up a repeated key could hide one of the two edits.
        core::result<file_change> merge(file_check &check, std::span<const file_change> rows, bool direct) {
            file_change result = {};
            result.part = rows.front().part;
            if (rows.size() > 1) {
                check.warn(warning::MERGED, "changes", "merged changes for the same part");
            }
            if (std::any_of(rows.begin(), rows.end(), [](const auto &row) { return row.removed; })) {
                const auto &first = rows.front();
                if (rows.size() > 1 || first.place || first.prefab || !empty_object(first.components.root())) {
                    check.warn(warning::REMOVED_KEYS, "removed", "other changes to this part dropped");
                }
                result.removed = true;
                return result;
            }
            std::map<std::string_view, value> members = {};
            for (const auto &row : rows) {
                if (row.place) {
                    CONJURE_TRY(placement(check, *row.place));
                    if (result.place && result.place != row.place) {
                        return check.bad("parent", "two different moves for one part");
                    }
                    result.place = row.place;
                }
                if (row.prefab) {
                    if (result.prefab && result.prefab != row.prefab) {
                        return check.bad("prefab", "two different prefabs for one part");
                    }
                    result.prefab = row.prefab;
                }
                if (!row.components.root().is_object()) {
                    return check.bad("components", "expected an object");
                }
                for (const auto &[key, item] : row.components.root().members()) {
                    if (key.empty() || !core::str::is_valid_utf8(key) ||
                        !members.emplace(key, item).second) {
                        return check.bad("components", "missing or repeated component change");
                    }
                }
            }
            core::json::writer out = {};
            out.begin_object();
            for (const auto &[key, item] : members) {
                CONJURE_TRY_ASSIGN(const auto edit, component_edit(check, key, item));
                if (direct && item.contains("set") &&
                    (key == "conjure.scene.name" || key == "conjure.scene.local_transform")) {
                    check.warn(warning::INSTANCE_FIELD, key, "ignored here, the instance gives this value");
                    continue;
                }
                out.key(key);
                out.write_raw_json(edit.to_canonical_string());
            }
            out.end_object();
            auto parsed = document::parse(out.finish());
            if (!parsed.has_value()) {
                return check.bad("components", "cannot represent the changes within the JSON nesting limit");
            }
            result.components = std::move(parsed).value();
            return result;
        }

        core::status sort_changes(file_check &check, prefab_file &file, const guid_set &own) {
            auto &rows = file.changes;
            std::sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) { return a.part < b.part; });
            usize written = 0;
            for (usize start = 0; start < rows.size();) {
                const auto &part = rows[start].part;
                check.part = path_name(part);
                if (!valid(part)) {
                    return check.bad("changes.part", "invalid path");
                }
                if (part.size() == 1 && own.contains(part.ids.front())) {
                    check.warn(warning::OWN_PART, "changes", "kept but ignored on an own part");
                }
                usize end = start + 1;
                while (end < rows.size() && rows[end].part == part) {
                    ++end;
                }
                // A missing instance has no name or transform here. Keep its waiting edits too.
                const bool direct = part.size() == 1 &&
                  std::ranges::binary_search(file.instances, part.ids.front(), {}, &file_instance::guid);
                CONJURE_TRY_ASSIGN(auto joined, merge(check, std::span(rows).subspan(start, end - start), direct));
                rows[written++] = std::move(joined);
                start = end;
            }
            rows.resize(written);
            return {};
        }

        core::status sort_tables(file_check &check, prefab_file &file) {
            auto &refs = file.references;
            std::sort(refs.begin(), refs.end(), [](const auto &a, const auto &b) { return a.number < b.number; });
            for (usize i = 0; i < refs.size(); ++i) {
                const auto &row = refs[i];
                if (row.number >= REFERENCE_NUMBER_END || !valid(row.part)) {
                    check.part = std::to_string(row.number);
                    return check.bad("references", "invalid number or path");
                }
                if (i != 0 && refs[i - 1].number == row.number) {
                    check.part = path_name(row.part);
                    if (refs[i - 1].part != row.part) {
                        return check.bad("references", "number " + std::to_string(row.number) + " has two paths");
                    }
                    check.warn(warning::REPEATED_REFERENCE, "references", "repeated number counted once");
                }
            }
            refs.erase(std::unique(refs.begin(), refs.end(), [](const auto &a, const auto &b) {
                return a.number == b.number;
            }), refs.end());

            auto &names = file.oldIds;
            std::sort(names.begin(), names.end(), [](const auto &a, const auto &b) { return a.was < b.was; });
            for (usize i = 0; i < names.size(); ++i) {
                const auto &row = names[i];
                if (!valid(row.was) || !valid(row.now) || (i != 0 && names[i - 1].was == row.was)) {
                    check.part = path_name(row.was);
                    return check.bad("oldIds", "invalid path or repeated old name");
                }
            }
            return {};
        }

        // Both directions use the same invariants, including on a file assembled entirely in memory.
        core::status prepare(file_check &check, prefab_file &file) {
            check.part = "header";
            if (file.version != NESTED_FORMAT_VERSION) {
                return check.bad("version", "expected version 2");
            }
            if (file.kind != prefab_file_kind::PREFAB && file.kind != prefab_file_kind::SCENE) {
                return check.bad("format", "expected a prefab or scene");
            }
            if (!core::str::is_valid_utf8(file.name)) {
                return check.bad("name", "expected UTF-8");
            }
            if (file.kind == prefab_file_kind::PREFAB &&
                (!file.guids.empty() || !empty_object(file.settings.root()))) {
                return check.bad("guids/settings", "only a scene has these fields");
            }
            if (!file.settings.root().is_object()) {
                return check.bad("settings", "expected an object");
            }
            guid_set own = {};
            CONJURE_TRY(sort_parts(check, file, own));
            CONJURE_TRY(sort_changes(check, file, own));
            return sort_tables(check, file);
        }

        // Text Layout

        // Paths contain only canonical uuid strings. User strings and opaque values go through the JSON
        // library. In particular never convert an integer to double, even inside an unknown component.
        std::string quote_string(std::string_view text) {
            return core::json::init_value(text).to_document().to_string();
        }

        std::string path_text(const prefab_path &path) {
            if (path.empty()) {
                return "null";
            }
            std::string result = "[";
            for (const auto &id : path.ids) {
                if (result.size() > 1) {
                    result += ',';
                }
                result += '"' + id.to_string() + '"';
            }
            result += ']';
            return result;
        }

        std::string place_text(const part_place &place) {
            return R"(,"parent":)" + path_text(place.parent) + R"(,"after":)" + path_text(place.after) +
              R"(,"order":)" + std::to_string(place.order);
        }

        std::string entry(const file_entity &row) {
            return R"({"guid":")" + row.guid.to_string() + '"' + place_text(row.place) +
              R"(,"components":)" + row.components.to_canonical_string() + '}';
        }

        std::string entry(const file_instance &row) {
            return R"({"guid":")" + row.guid.to_string() + R"(","prefab":")" + row.prefab.to_string() +
              R"(","name":)" + quote_string(row.name) + R"(,"transform":)" + row.transform.to_canonical_string() +
              place_text(row.place) + '}';
        }

        std::string entry(const file_change &row) {
            std::string line = R"({"part":)" + path_text(row.part);
            if (row.removed) {
                return line + R"(,"removed":true})";
            }
            if (row.place) {
                line += place_text(*row.place);
            }
            if (row.prefab) {
                line += R"(,"prefab":)";
                line += row.prefab->is_null() ? "null" : '"' + row.prefab->to_string() + '"';
            }
            if (row.components.root().size() != 0) {
                line += R"(,"components":)" + row.components.to_canonical_string();
            }
            return line + '}';
        }

        std::string entry(const file_reference &row) {
            return '"' + std::to_string(row.number) + R"(":)" + path_text(row.part);
        }

        std::string entry(const old_name &row) {
            return '"' + path_name(row.was) + R"(":)" + path_text(row.now);
        }

        std::string entry(const listed_guid &row) {
            return R"({"part":)" + path_text(row.part) + R"(,"guid":")" + row.guid.to_string() + R"("})";
        }

        template <class RowType>
        void block(std::string &text, std::string_view label, const std::vector<RowType> &rows, bool object = false) {
            text += ",\n  \"";
            text += label;
            text += object ? "\": {" : "\": [";
            for (usize i = 0; i < rows.size(); ++i) {
                text += i == 0 ? "\n    " : ",\n    ";
                text += entry(rows[i]);
            }
            if (!rows.empty()) {
                text += "\n  ";
            }
            text += object ? '}' : ']';
        }

        std::string write_text(const prefab_file &file) {
            const bool sceneFile = file.kind == prefab_file_kind::SCENE;
            std::string text = "{\n  \"format\": ";
            text += quote_string(sceneFile ? SCENE_FORMAT_NAME : PREFAB_FORMAT_NAME);
            text += ",\n  \"version\": " + std::to_string(file.version);
            text += ",\n  \"name\": " + quote_string(file.name);
            if (sceneFile) {
                text += ",\n  \"settings\": " + file.settings.to_canonical_string();
            }
            block(text, "entities", file.entities);
            block(text, "instances", file.instances);
            block(text, "changes", file.changes);
            block(text, "references", file.references, true);
            block(text, "oldIds", file.oldIds, true);
            if (sceneFile) {
                block(text, "guids", file.guids);
            }
            text += "\n}\n";
            return text;
        }
    }
}

namespace conjure::scene {

    core::result<u32> read_file_version(const core::json::value &in) {
        const nested::file_check check = {.fileName = "file"};
        bool format = false;
        bool number = false;
        for (const auto &[key, item] : in.members()) {
            if ((key == "format" && std::exchange(format, true)) ||
                (key == "version" && std::exchange(number, true))) {
                return check.bad(key, "key written twice");
            }
        }
        return nested::version(check, in);
    }

    core::result<prefab_file> read_prefab_file(const core::json::value &in, std::string_view fileName) {
        nested::file_check check = {.fileName = fileName};
        CONJURE_TRY_ASSIGN(const auto number, nested::version(check, in));
        if (number != NESTED_FORMAT_VERSION) {
            return check.bad("version", "expected version 2");
        }
        CONJURE_TRY(nested::fields(check, in, "file",
          {"format", "version", "name", "settings", "entities", "instances", "changes", "references", "oldIds",
           "guids", "modelBase"}));
        prefab_file file = {};
        if (in.contains("name") && !in["name"].is_string()) {
            return check.bad("name", "expected a string");
        }
        file.name = in["name"].as_string();
        if (in["format"].as_string() == SCENE_FORMAT_NAME) {
            if (in.contains("modelBase")) {
                return check.bad("modelBase", "only a prefab has a model base");
            }
            file.kind = prefab_file_kind::SCENE;
            file.settings = core::json::document::from_value(in["settings"]);
        } else if (in.contains("settings") || in.contains("guids")) {
            return check.bad("settings/guids", "only a scene has these fields");
        }
        if (!in["entities"].is_array()) {
            return check.bad("entities", "expected an array of own parts");
        }
        for (const auto key : {"instances", "changes", "guids"}) {
            if (in.contains(key) && !in[key].is_array()) {
                return check.bad(key, "expected an array");
            }
        }
        for (const auto key : {"references", "oldIds"}) {
            if (in.contains(key) && !in[key].is_object()) {
                return check.bad(key, "expected an object");
            }
        }
        CONJURE_TRY(nested::read_parts(check, in, file));
        CONJURE_TRY(nested::read_changes(check, in["changes"], file));
        CONJURE_TRY(nested::read_tables(check, in, file));
        CONJURE_TRY(nested::prepare(check, file));
        return file;
    }

    core::result<std::string> write_prefab_file(const prefab_file &file) {
        nested::file_check check = {.fileName = file.name.empty() ? std::string_view("file") : file.name};
        prefab_file sorted = file;
        CONJURE_TRY(nested::prepare(check, sorted));
        auto text = nested::write_text(sorted);
        // Wrapping a component from another document can take it past the JSON nesting limit.
        if (!core::json::document::parse(text).has_value()) {
            check.part = "file";
            return check.bad("contents", "cannot represent this file as JSON within the nesting limit");
        }
        return text;
    }
}
