#include "editor/core/example_store.h"

#include "editor/core/commands/command_support.h"

#include "conjure/editor/editor_context.h"

#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/engine/application.h"

#include <algorithm>
#include <format>

namespace conjure::editor::examples {

    namespace {
        namespace vfs = core::vfs;
        using vfs::native_entry_kind;
        using support::io_error;

        constexpr usize MAX_PACK = 64 * 1024 * 1024;

        [[nodiscard]] bool digest(std::string_view value) {
            return value.size() == 64 && value.find_first_not_of("0123456789abcdef") == std::string_view::npos;
        }

        [[nodiscard]] bool identifier(std::string_view name) {
            return !name.empty() && name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-") ==
              std::string_view::npos && vfs::path_utils::is_portable_name(name);
        }

        // Reject duplicate leaves, files used as directories, and differently cased names on every host.
        bool record_path(std::string_view path, starter::sources &seen, starter::choices &leaves) {
            if (path.empty() || path.front() == '/' || path.back() == '/' ||
                path.find("//") != std::string_view::npos || path.find('\\') != std::string_view::npos) {
                return false;
            }
            std::string prefix = {};
            for (const auto segment : core::str::split(path, '/')) {
                if (!vfs::path_utils::is_portable_name(segment)) {
                    return false;
                }
                if (!prefix.empty()) {
                    prefix += '/';
                }
                prefix += segment;
                const auto [other, added] = seen.emplace(core::str::to_lower(prefix), prefix);
                if (!added && (prefix == path || leaves.contains(prefix) || other->second != prefix)) {
                    return false;
                }
            }
            return leaves.emplace(path).second;
        }

        // Each edge stays inside this example. Reject cycles before exposing the tick dependencies.
        bool ordered(const starter::catalogue &content) {
            starter::choices ready = {};
            for (;;) {
                const auto count = ready.size();
                for (const auto &entry : content.entries) {
                    if (std::ranges::all_of(entry.needs, [&](const auto &id) { return ready.contains(id); })) {
                        ready.insert(entry.id);
                    }
                }
                if (ready.size() == count) {
                    return count == content.entries.size();
                }
            }
        }

        bool parse_items(definition &pack, const core::json::value &items, std::string_view scene) {
            if (!items.is_array() || items.size() == 0 || items.size() > 128) {
                return false;
            }
            auto &entries = pack.content.entries;
            auto &game = entries.emplace_back();
            game.id = pack.entry.id;
            game.name = pack.entry.name;
            game.mainScene = scene;
            for (const auto row : items) {
                starter::item item = {};
                item.id = row["id"].as_string();
                item.name = row["name"].as_string();
                item.pack = pack.entry.name;
                const auto groups = row["groups"];
                if (!identifier(item.id) || !item.id.starts_with(pack.entry.id + ".") || pack.content.find(item.id) ||
                    item.name.empty() || !groups.is_array() || groups.size() == 0 || groups.size() > 8 ||
                    !row["requires"].is_array()) {
                    return false;
                }
                for (const auto label : groups) {
                    if (label.as_string().empty()) {
                        return false;
                    }
                    item.subgroups.emplace_back(label.as_string());
                }
                for (const auto id : row["requires"]) {
                    item.needs.emplace_back(id.as_string());
                }
                entries.front().needs.push_back(item.id);
                entries.push_back(std::move(item));
            }
            return ordered(pack.content);
        }

        bool parse_files(definition &pack, const core::json::value &files) {
            if (!files.is_array() || files.size() == 0 || files.size() > 2048) {
                return false;
            }
            const auto &entries = pack.content.entries;
            const auto descriptor = pack.entry.name + ".cnjr";
            starter::sources seen = {};
            starter::choices leaves = {};
            std::map<std::string, usize> owners = {};
            std::set<usize> used = {};
            usize total = 0;
            usize transfer = 0;
            for (const auto row : files) {
                part file = {};
                file.path = row["path"].as_string();
                file.digest = row["sha256"].as_string();
                const auto size = row["size"].as_i64(-1);
                const auto *owner = pack.content.find(row["item"].as_string());
                if (!owner || !digest(file.digest) || size < 0 || size > 1024 * 1024 || !row["bundled"].is_bool() ||
                    !record_path(file.path, seen, leaves)) {
                    return false;
                }
                file.size = static_cast<usize>(size);
                file.item = static_cast<usize>(owner - entries.data());
                file.bundled = row["bundled"].as_bool();
                if (file.item == 0 ? file.path != descriptor || file.bundled : !file.path.starts_with("assets/")) {
                    return false;
                }
                total += file.size;
                if (total > MAX_PACK) {
                    return false;
                }
                if (!file.bundled) {
                    transfer += file.size;
                }
                owners.emplace(file.path, file.item);
                used.insert(file.item);
                pack.files.push_back(std::move(file));
            }
            for (const auto &[path, owner] : owners) {
                if (owner != 0) {
                    const auto companion = path.ends_with(".meta") ? path.substr(0, path.size() - 5) : path + ".meta";
                    const auto found = owners.find(companion);
                    if (found == owners.end() || found->second != owner) {
                        return false;
                    }
                }
            }
            return used.size() == entries.size() && transfer == pack.entry.bytes &&
              leaves.contains("assets/" + entries.front().mainScene);
        }

        [[nodiscard]] bool matches(std::string_view bytes, std::string_view expected) {
            return core::hash::sha256(std::as_bytes(std::span(bytes))) == expected;
        }

        core::result<void> verify(
          const std::filesystem::path &engine,
          const std::filesystem::path &folder,
          const definition &pack,
          starter::catalogue &content,
          std::stop_token stop
        ) {
            for (const auto &file : pack.files) {
                if (stop.stop_requested()) {
                    return io_error("Download cancelled.");
                }
                const auto &base = file.bundled ? engine / "starter" : folder;
                CONJURE_TRY_ASSIGN(auto bytes, starter::installed(base, file.path));
                if (bytes.size() != file.size || !matches(bytes, file.digest)) {
                    return io_error("The installed example has changed. Uninstall and download it again.");
                }
                content.entries[file.item].files.emplace(file.path, std::move(bytes));
            }
            for (auto &item : content.entries) {
                item.problem = starter::unavailable(item);
            }
            // A missing editor capability also disables every item that depends on it.
            bool changed = true;
            while (changed) {
                changed = false;
                for (auto &item : content.entries) {
                    if (!item.problem.empty()) {
                        continue;
                    }
                    for (const auto &need : item.needs) {
                        const auto &required = *content.find(need);
                        if (!required.problem.empty()) {
                            item.problem = std::format("Needs {}. {}", required.name, required.problem);
                            changed = true;
                            break;
                        }
                    }
                }
            }
            const auto &game = content.entries.front();
            CONJURE_TRY_ASSIGN(const auto doc, core::json::document::parse(game.files.begin()->second));
            if (doc.root()["assets_root"].as_string() != "assets" ||
                doc.root()["startup_scene"].as_string() != game.mainScene) {
                return io_error("The example project does not match its description.");
            }
            return core::status::success();
        }
    }

    core::result<std::vector<definition>> catalogue(const std::filesystem::path &engine) {
        CONJURE_TRY_ASSIGN(const auto text, starter::installed(engine / "examples", "catalogue.json"));
        CONJURE_TRY_ASSIGN(const auto doc, core::json::document::parse(text));
        const auto rows = doc.root()["packs"];
        if (doc.root()["schema"].as_i64() != 1 || !rows.is_array() || rows.size() > 32) {
            return io_error("Invalid example catalogue.");
        }
        std::vector<definition> packs = {};
        starter::choices ids = {"simple", "empty", "game-2d", "first-person"};
        starter::choices hashes = {};
        for (const auto row : rows) {
            definition pack = {};
            auto &entry = pack.entry;
            entry.id = row["id"].as_string();
            entry.name = row["name"].as_string();
            entry.summary = row["summary"].as_string();
            entry.description = row["description"].as_string();
            pack.digest = row["sha256"].as_string();
            pack.tag = row["tag"].as_string();
            entry.bytes = row["size"].as_u64();
            if (!identifier(entry.id) || entry.id.find('.') != std::string::npos || !ids.insert(entry.id).second ||
                !vfs::path_utils::is_portable_name(entry.name) || !row["tag"].is_string() ||
                (!pack.tag.empty() && !identifier(core::str::to_lower(pack.tag))) ||
                !digest(pack.digest) || !hashes.insert(pack.digest).second || entry.bytes == 0 ||
                entry.bytes > MAX_PACK || !parse_items(pack, row["items"], row["scene"].as_string()) ||
                !parse_files(pack, row["files"])) {
                return io_error("Invalid example. Reinstall the editor.");
            }
            entry.picture = engine / "examples" / (entry.id + ".jxl");
            packs.push_back(std::move(pack));
        }
        return packs;
    }

    lease::~lease() {
        if (lock.held()) {
            (void) lock.release_and_remove();
        }
    }

    core::result<lease> acquire(const std::filesystem::path &root, const definition &pack) {
        const auto kind = vfs::native_kind_of(root);
        if (!kind.has_value() || kind.value() != native_entry_kind::DIRECTORY) {
            return io_error("Cannot open the examples folder.");
        }
        auto lock = core::file_lock::try_acquire(root / (pack.digest + ".lock"), core::file_lock_open::CREATE);
        if (!lock.has_value() || !lock.value().held()) {
            return io_error("Cannot lock this example. Another editor may be using it.");
        }
        lease owner(std::move(lock.value()));
        CONJURE_TRY(vfs::remove_native_entry_below(root, pack.digest + ".partial", vfs::native_cleanup::TREE));
        return owner;
    }

    std::string archive_name(const definition &pack) {
        return "Conjure-" + pack.entry.id + ".pack";
    }

    core::result<void> unpack(
      vfs::file_system &stage,
      const definition &pack,
      std::string_view payload,
      std::stop_token stop
    ) {
        if (payload.size() != pack.entry.bytes || !matches(payload, pack.digest)) {
            return io_error("The download is incomplete or damaged.");
        }
        for (const auto &file : pack.files) {
            if (stop.stop_requested()) {
                return io_error("Download cancelled.");
            }
            if (file.bundled) {
                continue;
            }
            if (file.size > payload.size()) {
                return io_error("The example is incomplete.");
            }
            const auto bytes = payload.substr(0, file.size);
            if (!matches(bytes, file.digest)) {
                return io_error("A file in the example is damaged.");
            }
            const auto folder = vfs::path_utils::parent(file.path);
            if ((!folder.empty() && !stage.create_directories(folder).has_value()) ||
                !stage.write_file(file.path, std::as_bytes(std::span(bytes))).has_value()) {
                return io_error("Cannot save the example. Check free space and permissions.");
            }
            payload.remove_prefix(file.size);
        }
        if (!payload.empty()) {
            return io_error("Unexpected data in the example.");
        }
        return core::status::success();
    }

    core::result<void> install(
      const std::filesystem::path &engine,
      const std::filesystem::path &root,
      const definition &pack,
      const source &fetch,
      receiver &output
    ) {
        CONJURE_TRY_ASSIGN([[maybe_unused]] const auto held, acquire(root, pack));
        const auto destination = vfs::native_kind_of(root / pack.digest);
        if (destination.has_value() || destination.get_error().generic_code() != core::error_code::NOT_FOUND) {
            return io_error("This example is already installed or its folder is unavailable.");
        }
        CONJURE_TRY(transfer(engine, pack, fetch, output));
        if (output.stop.stop_requested()) {
            return io_error("Download cancelled.");
        }
        const auto pending = pack.digest + ".partial";
        if (!vfs::create_native_directory(root / pending).has_value()) {
            return io_error("Cannot create the example folder. Check free space and permissions.");
        }
        const auto publish = [&]() -> core::result<void> {
            vfs::native_file_system stage(root / pending);
            CONJURE_TRY(unpack(stage, pack, output.data, output.stop));
            auto snapshot = pack.content;
            if (!verify(engine, root / pending, pack, snapshot, output.stop).has_value()) {
                return io_error("Cannot verify the installed files. Check free space or reinstall the editor.");
            }
            if (output.stop.stop_requested()) {
                return io_error("Download cancelled.");
            }
            if (!vfs::move_native_entry_below(root, pending, pack.digest).has_value()) {
                return io_error("Cannot finish installing this example.");
            }
            return core::status::success();
        };
        const auto result = publish();
        if (!result.has_value()) {
            CONJURE_TRY(vfs::remove_native_entry_below(root, pending, vfs::native_cleanup::TREE));
        }
        return result;
    }

    namespace {
        core::result<starter::catalogue> merged(
          const editor_context &context,
          std::string_view project,
          const starter::choices &picked,
          std::vector<lease> *held
        ) {
            const auto engine = context.engine().engine_directory();
            CONJURE_TRY_ASSIGN(auto all, starter::read(engine / "starter"));
            const auto packs = catalogue(engine);
            if (!packs.has_value()) {
                return all; // Built-ins still work with an older or incomplete editor installation.
            }
            const auto &config = context.user_config_directory();
            const auto root = config / "examples";
            for (const auto &pack : packs.value()) {
                const bool selected = project == pack.entry.id || std::ranges::any_of(picked, [&](const auto &id) {
                    return pack.content.find(id) != nullptr;
                });
                if (held && !selected) {
                    continue;
                }
                const auto folder = root / pack.digest;
                if (config.empty() || !vfs::native_kind_of(folder).has_value()) {
                    if (selected) {
                        return support::invalid_args(std::format(
                          "Download {} from the Example Projects tab first.", pack.entry.name
                        ));
                    }
                    continue;
                }
                if (held) {
                    CONJURE_TRY_ASSIGN(auto owner, acquire(root, pack));
                    held->push_back(std::move(owner));
                }
                auto snapshot = pack.content;
                if (!verify(engine, folder, pack, snapshot, {}).has_value()) {
                    if (selected) {
                        return io_error("Damaged example. Uninstall and download it again in Example Projects.");
                    }
                    for (auto &entry : snapshot.entries) {
                        entry.problem = "Damaged example. Uninstall and download it again.";
                        entry.files.clear();
                    }
                }
                for (auto &entry : snapshot.entries) {
                    if (all.find(entry.id)) {
                        return io_error("An example conflicts with a starter item.");
                    }
                    all.entries.push_back(std::move(entry));
                }
            }
            return all;
        }
    }

    core::result<starter::catalogue> for_creation(
      const editor_context &context,
      std::string_view project,
      const starter::choices &picked,
      std::vector<lease> &held
    ) {
        return merged(context, project, picked, &held);
    }
}

namespace conjure::editor::starter {
    core::result<catalogue> read(const editor_context &context) {
        return examples::merged(context, {}, {}, nullptr);
    }
}
