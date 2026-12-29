#include "editor/core/commands/asset_resolution.h"

#include "editor/core/commands/command_support.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/play_controller.h"

#include "conjure/core/hash.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/engine/project.h"

#include <algorithm>
#include <format>
#include <map>
#include <set>
#include <string_view>
#include <tuple>
#include <utility>

namespace conjure::editor::resolving {

    namespace {

        using support::invalid_args;

        [[nodiscard]] bool contains(std::string_view root, std::string_view child) {
            return !root.empty() && (child == root ||
              (child.starts_with(root) && child.size() > root.size() && child[root.size()] == '/'));
        }

        [[nodiscard]] core::result<void> parse_decisions(
          editor_context &context, plan &work, const core::json::value &rows
        ) {
            const auto &database = *context.asset_database();
            if (rows.is_valid() && !rows.is_array()) {
                return invalid_args("Provide one resolution per asset.");
            }
            for (const auto row : rows) {
                const std::string key(row["asset"].as_string());
                const auto it = work.items.find(key);
                if (it == work.items.end() || work.choices.contains(key)) {
                    return invalid_args("Choose only listed assets, each once.");
                }
                const auto &source = it->second;
                auto &answer = work.choices[key];
                answer.action = row["action"].as_string();
                answer.to = row["to"].as_string();
                if (answer.action == "clear") {
                    continue;
                }
                if (answer.action == "replace") {
                    const auto id = core::uuid::parse(answer.to);
                    const auto path = id ? database.asset_path_of(*id) : std::nullopt;
                    if (!path || source.type.empty() || work.items.contains(id->to_string()) ||
                        contains(work.folder, *path) || !path->starts_with("assets://")) {
                        return invalid_args("Choose a replacement outside the deletion.");
                    }
                    const auto record = database.find(*id);
                    const auto original = database.find(core::uuid::parse(key).value_or(core::uuid::null()));
                    if (!record || !original || record->type != original->type ||
                        record->status != assets::asset_record_status::OK) {
                        return invalid_args("Choose a working asset of the same type.");
                    }
                    answer.destination = *path;
                    answer.to = id->to_string();
                    continue;
                }
                if (work.folder.empty() || (answer.action != "keep" && answer.action != "move")) {
                    return invalid_args("Choose Replace or None for a single file.");
                }
                if (answer.action == "move") {
                    const auto &to = answer.to;
                    if (!to.starts_with("assets://") || contains(work.folder, to) ||
                        (to.size() != 9 && !moving::valid_name(std::string_view(to).substr(9)))) {
                        return invalid_args("Choose a folder outside the deletion.");
                    }
                    answer.destination = to + (to.size() == 9 ? "" : "/") +
                      std::string(core::vfs::path_utils::filename(source.path));
                }
            }
            return core::status::success();
        }

        // Start at owners outside the selection. Only a surviving owner can make another
        // decision relevant. This also drops a previously exposed cycle when its last user goes.
        void surviving_files(plan &work) {
            std::multimap<std::string, std::string> edges = {};
            std::vector<std::string> pending = {};
            for (const auto &[key, answer] : work.choices) {
                if (answer.action == "keep" || answer.action == "move") {
                    const auto &entry = work.items.at(key);
                    for (const auto &use : entry.sites) {
                        if (work.removed.contains(use.owner)) {
                            edges.emplace(use.owner, entry.path);
                        } else {
                            pending.push_back(entry.path);
                        }
                    }
                }
            }
            while (!pending.empty()) {
                const auto path = std::move(pending.back());
                pending.pop_back();
                if (work.removed.erase(path)) {
                    work.retained.insert(path);
                    const auto [first, last] = edges.equal_range(path);
                    for (auto edge = first; edge != last; ++edge) {
                        pending.push_back(edge->second);
                    }
                }
            }
        }

        [[nodiscard]] core::result<void> check_file(
          const moving::location &root, std::string_view name, std::vector<std::string> &facts, bool required
        ) {
            const auto relative = moving::native(name.substr(9));
            const auto file = root.assets / relative;
            if (!moving::valid_name(name.substr(9))) {
                return invalid_args("Choose a file under Assets.");
            }
            // CHECK validates the parents and requires a source. A missing primary or .meta is a fact
            // about this deletion, not permission to skip the route check.
            const auto checked = core::vfs::move_native_entry_below(root.assets, relative,
              relative.parent_path() / core::uuid::generate().to_string(), core::vfs::native_move::CHECK);
            if (!checked.has_value()) {
                if (required || checked.get_error().generic_code() != core::error_code::NOT_FOUND) {
                    return checked.get_error();
                }
                facts.emplace_back(std::format("missing {}", name));
                return core::status::success();
            }
            // An asset can be a link. It goes as one, and what it names stays.
            CONJURE_TRY_ASSIGN(auto identity, moving::identity(file, false, true));
            CONJURE_TRY_ASSIGN(const auto type, core::vfs::native_kind_of(file));
            if (required && type == core::vfs::native_entry_kind::LINK) {
                CONJURE_TRY_ASSIGN(const auto named, core::vfs::identify_native_file(file));
                identity += std::format("-{:x}-{:x}", named.size, named.writeTime);
            }
            facts.emplace_back(std::format("{} {}", identity, name));
            return core::status::success();
        }

        [[nodiscard]] core::json::document names_array(const std::set<std::string> &names, usize most) {
            auto list = core::json::document::array();
            for (const auto &name : names) {
                if (most-- == 0) {
                    break;
                }
                list.push_back(name);
            }
            return list;
        }

        // The importer finds a font's glyph list by the font's own name, so the list moves along under the new one, as
        // in asset.move. Nothing else can be chosen for it then.
        [[nodiscard]] core::result<std::map<std::string, std::string>> glyph_lists_of_moves(
          editor_context &context, plan &work
        ) {
            std::map<std::string, std::string> lists = {};
            for (const auto &[key, answer] : work.choices) {
                const auto &path = work.items.at(key).path;
                if (answer.action != "move" || !work.retained.contains(path)) {
                    continue;
                }
                CONJURE_TRY_ASSIGN(const auto list, moving::glyph_list_beside(work.moves.root.assets, path.substr(9)));
                if (list.empty()) {
                    continue;
                }
                if (!context.asset_database()->find_by_path("assets://" + list)) {
                    return invalid_args(std::format(
                      "Import or repair {} before moving {}.", list, core::vfs::path_utils::filename(path)
                    ));
                }
                lists.emplace("assets://" + list, moving::glyph_list_of(answer.destination));
            }
            for (const auto &[path, to] : lists) {
                if (work.removed.erase(path) != 0) {
                    work.retained.insert(path);
                }
            }
            return lists;
        }

    }   // namespace

    core::result<u64> target_stamp(const moving::location &root, const std::string &path) {
        const auto target = path.substr(0, path.find('#'));
        std::vector<std::string> facts = {};
        CONJURE_TRY(check_file(root, target, facts, true));
        CONJURE_TRY(check_file(root, target + ".meta", facts, false));
        return core::hash::fnv1a64(facts.back(), core::hash::fnv1a64(facts.front()));
    }

    core::result<plan> preview(
      command_invocation &invocation, command_outcome &outcome, inventory items,
      std::string_view folder, std::string_view listing
    ) {
        auto &context = invocation.context;
        const auto &project = *context.project();
        plan work = {};
        work.folder = folder;
        work.items = std::move(items);
        work.moves.root = {project.root_directory(), project.assets_directory(), project.file_name()};
        CONJURE_TRY(parse_decisions(context, work, invocation.args["resolutions"]));
        const auto &root = work.moves.root;
        std::vector<std::string> facts = {std::string(listing), moving::text(root.project)};
        std::set<std::string> sources = {};
        std::set<std::string> missing = {};
        for (const auto &[key, entry] : work.items) {
            facts.push_back(std::format("{}:{}:{}", key, entry.path, entry.type));
            if (entry.part.empty() && entry.missing) {
                missing.insert(entry.path);
            }
            if (sources.insert(entry.path).second) {
                if (work.folder.empty()) {
                    CONJURE_TRY(check_file(root, entry.path, facts, false));
                    CONJURE_TRY(check_file(root, entry.path + ".meta", facts, false));
                }
                work.removed.insert(entry.path);
            }
        }
        surviving_files(work);
        CONJURE_TRY_ASSIGN(const auto glyphLists, glyph_lists_of_moves(context, work));
        std::map<std::string, std::string> moved = {};
        std::set<std::string> kept = {};
        // The items go by their identities. A person reads the rows by path.
        using row_place = std::tuple<std::string_view, std::string_view, std::string_view>;     // into work.items
        std::map<row_place, core::json::document> byPath = {};
        bool complete = true;
        // A missing file may go although something keeps naming it. One that exists never does.
        const bool force = work.folder.empty() && invocation.args["force"].as_bool();
        std::set<std::string> broken = {};
        for (const auto &[key, entry] : work.items) {
            std::set<std::string> users = {};
            std::set<std::string> stuck = {};       // the users with a place that can't be cleared
            std::string why = "";
            std::set<std::string> skipped = {};
            bool instances = false;
            bool required = false;
            for (const auto &use : entry.sites) {
                facts.push_back(std::format("{}:{}:{}:{}:{}:{}:{}", key, use.owner, use.entity, use.component,
                  use.pointer, use.stamp, use.reason));
                if (work.removed.contains(use.owner)) {
                    continue;
                }
                users.insert(use.owner);
                instances = instances || use.kind == storage::INSTANCE;
                if (use.kind == storage::REQUIRED_PATH) {
                    required = true;
                    stuck.insert(use.owner);
                }
                if (!use.reason.empty()) {
                    if (use.kind == storage::UNCHECKED) {
                        skipped.insert(use.reason);
                    } else {
                        why = use.reason;
                    }
                    stuck.insert(use.owner);
                }
            }
            const auto follows = glyphLists.find(entry.path);
            if (follows != glyphLists.end() && work.retained.contains(entry.path)) {
                moved.insert(*follows);
                work.choices.erase(key);
                continue;
            }
            if (users.empty()) {
                work.choices.erase(key);
                continue;
            }
            const std::string confirmedReason = why;
            for (const auto &problem : skipped) {
                if (!why.empty()) {
                    why += ' ';
                }
                why += problem;
            }
            const bool canReplace = why.empty() && !instances && !entry.type.empty();
            if (required && why.empty()) {
                why = "A UI document needs a widget here. Keep it or choose another widget.";
            }
            const auto &answer = work.choices[key];
            if (answer.action.empty()) {
                complete = false;
            } else if (answer.action == "keep") {
                kept.insert(entry.path);
            } else if (answer.action == "move") {
                auto [at, added] = moved.emplace(entry.path, answer.destination);
                if (!added && at->second != answer.destination) {
                    return invalid_args("Move every part of the same file to one folder.");
                }
            } else {
                if (work.retained.contains(entry.path)) {
                    return invalid_args("Keep or move all parts of the same file together.");
                }
                if (!why.empty() && force && entry.missing && answer.action == "clear") {
                    broken.insert(stuck.begin(), stuck.end());
                } else if (!why.empty() && !(answer.action == "replace" && canReplace)) {
                    invocation.errorDetails.set("missingSource", entry.missing);
                    invocation.errorDetails.set("path", entry.path);
                    invocation.errorDetails.set("count", static_cast<u64>(stuck.size()));
                    invocation.errorDetails.set("references", names_array(stuck, 20));
                    return invalid_args(std::format("{}: {}", entry.path, why));
                }
                if (instances && answer.action == "replace") {
                    return invalid_args(std::format(
                      "{}: Its instances can't take another prefab. Clear the references to unpack them.", entry.path
                    ));
                }
            }
            auto row = core::json::object({
              {"asset", key}, {"path", entry.path}, {"part", entry.part}, {"type", entry.type},
              {"users", names_array(users, users.size())},
              {"action", answer.action}, {"to", answer.to}, {"reason", why},
              {"deadLinks", names_array(stuck, work.folder.empty() && entry.missing ? stuck.size() : 0)},
              {"canMove", !work.folder.empty() && !entry.missing && !entry.type.empty()},
              {"canReplace", canReplace}
            });
            if (!skipped.empty()) {
                // Keep the complete users and reason for consent and for commands. The question can
                // distinguish a live use even when the saved copy of that same scene was unreadable.
                std::set<std::string> confirmed = {};
                for (const auto &use : entry.sites) {
                    if (use.kind != storage::UNCHECKED && !work.removed.contains(use.owner)) {
                        confirmed.insert(use.owner);
                    }
                }
                row.set("confirmedUsers", names_array(confirmed, confirmed.size()));
                row.set("confirmedReason", confirmedReason);
                row.set("skipped", names_array(skipped, skipped.size()));
            }
            byPath.emplace(row_place(entry.path, entry.part, key), std::move(row));
        }
        auto rows = core::json::document::array();
        for (const auto &[place, row] : byPath) {
            rows.push_back(row);
        }
        auto moves = core::json::document::array();
        for (const auto &[path, to] : moved) {
            if (kept.contains(path)) {
                return invalid_args("Keep or move all parts of the same file together.");
            }
            moves.push_back(core::json::object({{"from", path}, {"to", to}}));
        }
        std::ranges::sort(facts);
        u64 signature = core::hash::FNV1A64_OFFSET_BASIS;
        for (const auto &fact : facts) {
            signature = core::hash::fnv1a64(std::format("{}:{}", fact.size(), fact), signature);
        }
        const auto revision = std::format("{:016x}", signature);
        if (invocation.args.contains("referenceRevision") &&
            invocation.args["referenceRevision"].as_string() != revision) {
            return core::make_error(protocol_error_code::STALE_STATE, "The files or references changed. Check again.");
        }
        for (const auto &[key, answer] : work.choices) {
            if (answer.action == "replace") {
                CONJURE_TRY_ASSIGN(const auto stamp, target_stamp(root, answer.destination));
                work.targets.push_back({*core::uuid::parse(answer.to), answer.destination, stamp});
                signature = core::hash::fnv1a64(std::to_string(stamp), signature);
            }
        }
        if (!moved.empty()) {
            CONJURE_TRY(moving::prepare_resolution(context, work.moves, moves.root()));
            for (const auto &doc : work.moves.documents) {
                signature = core::hash::fnv1a64(doc.before, signature);
            }
            for (const auto &file : work.moves.entries) {
                signature = core::hash::fnv1a64(file.identity, signature);
            }
        }
        signature = core::hash::fnv1a64(rows.to_string(), signature);
        const auto expected = std::format("{:016x}", signature);
        if (invocation.args.contains("expected") && invocation.args["expected"].as_string() != expected) {
            return core::make_error(protocol_error_code::STALE_STATE, "The files or choices changed. Check again.");
        }
        const auto count = static_cast<u64>(std::ranges::count_if(work.removed, [&](const auto &path) {
            return !missing.contains(path);
        }));
        const bool allKept = !work.choices.empty() && std::ranges::all_of(work.choices, [](const auto &item) {
            return item.second.action == "keep";
        });
        work.ready = complete && !allKept && (!work.removed.empty() || !moved.empty());
        if (work.ready) {
            CONJURE_TRY(check_rest(work));
        }
        outcome.result.set("referenceRows", rows);
        if (force) {
            outcome.result.set("brokenReferences", names_array(broken, broken.size()));
        }
        outcome.result.set("ready", work.ready);
        outcome.result.set("referenceRevision", revision);
        outcome.result.set("expected", expected);
        outcome.result.set("deleteCount", count);
        outcome.result.set("moveCount", static_cast<u64>(moved.size()));
        outcome.result.set("dryRun", invocation.args["dryRun"].as_bool());
        outcome.skipRecording = true;
        outcome.replay.reset();
        outcome.inverse.reset();
        return work;
    }

}   // namespace conjure::editor::resolving
