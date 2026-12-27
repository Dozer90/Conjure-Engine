#include "editor/core/project_lists.h"

#include "conjure/editor/editor_error.h"

#include "conjure/core/string_utils.h"

#include <algorithm>
#include <format>
#include <string_view>

namespace conjure::editor {

namespace {
    [[nodiscard]] bool blank_list_name(std::string_view name) {
        return name.find_first_not_of(" \t\n\r") == std::string_view::npos || name.find('\0') != name.npos;
    }

    [[nodiscard]] core::result<void> check_layer_names(const std::vector<std::string> &names, bool slots) {
        const auto label = slots ? "Object Layers" : "Collision Layers";
        if (names.size() > 32 || (!slots && names.empty())) {
            return core::make_error(protocol_error_code::INVALID_ARGS, "{} needs 1 to 32 slots.", label);
        }
        for (const auto &name : names) {
            if (slots && name.empty()) {
                continue;
            }
            if (blank_list_name(name) || std::ranges::count(names, name) != 1) {
                return core::make_error(
                  protocol_error_code::INVALID_ARGS, "{} needs distinct, nonblank names. Check '{}'.", label, name
                );
            }
        }
        return {};
    }

    [[nodiscard]] core::json::document list_names(const std::vector<std::string> &names) {
        auto list = core::json::document::array();
        for (const auto &name : names) {
            list.push_back(name);
        }
        return list;
    }
}

core::result<project_lists> project_lists::read(const engine::project_description &description) {
    project_lists lists = {};
    lists.objects = description.layers;
    const auto section = description.extensions.root()["physics_layers"];
    if (section.is_valid()) {
        const auto names = section["names"];
        if (!names.is_array() || names.size() > 32) {
            return core::make_error(protocol_error_code::INVALID_ARGS, "Collision Layers needs up to 32 names.");
        }
        lists.collisions.clear();
        for (const auto name : names) {
            lists.collisions.emplace_back(name.as_string());
        }
        const auto retiredSlots = section["retired"];
        if (retiredSlots.is_valid() && !retiredSlots.is_array()) {
            return core::make_error(protocol_error_code::INVALID_ARGS, "Expected a list of retired collision layers.");
        }
        for (const auto item : retiredSlots) {
            const u64 slot = item.as_u64();
            if (!item.is_integer() || slot == 0 || slot >= names.size() || lists.retired[static_cast<usize>(slot)]) {
                return core::make_error(protocol_error_code::INVALID_ARGS, "Invalid retired collision layer.");
            }
            lists.retired.set(static_cast<usize>(slot));
        }
        const auto pairs = section["ignore"];
        if (pairs.is_valid() && !pairs.is_array()) {
            return core::make_error(protocol_error_code::INVALID_ARGS, "Expected a list of ignored collision pairs.");
        }
        for (const auto pair : pairs) {
            const auto a = std::ranges::find(lists.collisions, pair[0].as_string());
            const auto b = std::ranges::find(lists.collisions, pair[1].as_string());
            if (!pair.is_array() || pair.size() != 2 || a == lists.collisions.end() || b == lists.collisions.end()) {
                return core::make_error(protocol_error_code::INVALID_ARGS, "Ignored pairs need two known layer names.");
            }
            lists.set_contact(
              static_cast<usize>(a - lists.collisions.begin()),
              static_cast<usize>(b - lists.collisions.begin()),
              false
            );
        }
    }
    for (const auto &group : description.audio.groups) {
        const auto source = description.sourceGroups.root()[lists.groups.size()];
        auto &row = lists.groups.emplace_back();
        row.name = group.name;
        row.parent = group.parent;
        row.gain = group.gain;
        if (source.is_object()) {
            row.source = core::json::document::from_value(source);
        }
    }
    CONJURE_TRY(lists.validate());
    return lists;
}

core::result<void> project_lists::validate() const {
    CONJURE_TRY(check_layer_names(objects, true));
    CONJURE_TRY(check_layer_names(collisions, false));
    if (retired[0]) {
        return core::make_error(protocol_error_code::INVALID_ARGS, "The first collision layer cannot be removed.");
    }
    if (groups.size() > 31) {
        return core::make_error(protocol_error_code::INVALID_ARGS, "Sound Groups holds up to 31 groups plus Master.");
    }
    for (const auto &group : groups) {
        if (blank_list_name(group.name) || core::str::to_lower(group.name) == "master"
          || std::ranges::count(groups, group.name, &sound_group_row::name) != 1) {
            return core::make_error(
              protocol_error_code::INVALID_ARGS,
              "Sound Groups needs distinct, nonblank names other than Master. Check '{}'.",
              group.name
            );
        }
        auto parent = std::string_view(group.parent);
        for (usize depth = 1; !parent.empty(); ++depth) {
            const auto found = std::ranges::find(groups, parent, &sound_group_row::name);
            if (found == groups.end() || depth >= 8) {
                return core::make_error(
                  protocol_error_code::INVALID_ARGS,
                  "Check the parent of '{}'. Sound groups need a known parent and at most eight levels without loops.",
                  group.name
                );
            }
            parent = found->parent;
        }
    }
    return {};
}

bool project_lists::contact(usize a, usize b) const {
    return !ignored[a][b];
}

void project_lists::set_contact(usize a, usize b, bool enabled) {
    ignored[a].set(b, !enabled);
    ignored[b].set(a, !enabled);
}

std::string project_lists::collision_label(usize slot) const {
    if (slot >= collisions.size()) {
        return std::format("Missing · Layer {}", slot);
    }
    return retired[slot] ? std::format("Missing · {} ({})", collisions[slot], slot) : collisions[slot];
}

std::string project_lists::sound_label(std::string_view name) const {
    if (name.empty()) {
        return "Master";
    }
    return std::ranges::find(groups, name, &sound_group_row::name) == groups.end()
      ? std::format("Missing · {}", name) : std::string(name);
}

void project_lists::rename_group(usize index, const std::string &name) {
    const std::string old = groups[index].name;
    groups[index].name = name;
    for (auto &group : groups) {
        if (group.parent == old) {
            group.parent = name;
        }
    }
}

void project_lists::remove_group(usize index) {
    const auto removed = groups[index];
    groups.erase(groups.begin() + static_cast<isize>(index));
    for (auto &group : groups) {
        if (group.parent == removed.name) {
            group.parent = removed.parent;
        }
    }
}

core::json::document project_lists::patch(const project_lists &before) const {
    auto result = core::json::document::object();
    if (objects != before.objects) {
        result.set("layers", list_names(objects));
    }
    if (collisions != before.collisions || ignored != before.ignored || retired != before.retired) {
        auto pairs = core::json::document::array();
        auto removed = core::json::document::array();
        for (usize a = 0; a < collisions.size(); ++a) {
            if (retired[a]) {
                removed.push_back(static_cast<u32>(a));
            }
            for (usize b = a; b < collisions.size(); ++b) {
                if (ignored[a][b]) {
                    auto pair = core::json::document::array();
                    pair.push_back(collisions[a]);
                    pair.push_back(collisions[b]);
                    pairs.push_back(pair);
                }
            }
        }
        auto section = core::json::object({{"names", list_names(collisions)}, {"ignore", pairs}});
        if (retired.any() || before.retired.any()) {
            section.set("retired", removed);
        }
        result.set("extensions", core::json::object({{"physics_layers", section}}));
    }
    if (groups != before.groups) {
        auto entries = core::json::document::array();
        for (const auto &group : groups) {
            auto entry = group.source;
            if (group.name != entry.root()["name"].as_string()) {
                entry.set("name", group.name);
            }
            if (group.parent != entry.root()["parent"].as_string()) {
                entry.set("parent", group.parent);
            }
            if (group.gain != static_cast<f32>(entry.root()["gain"].as_f64(1.0))) {
                entry.set("gain", group.gain);
            }
            entries.push_back(entry);
        }
        result.set("audio", core::json::object({{"groups", entries}}));
    }
    return result;
}

}
