#include "editor/core/asset_move_files.h"

#include "editor/core/undo_payload_store.h"

#include "conjure/editor/log_category.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/error.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/native_path.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/core/vfs/path_utils.h"

#include <algorithm>
#include <chrono>
#include <format>
#include <map>
#include <system_error>
#include <vector>

namespace conjure::editor::moving {

    namespace {

        namespace vfs = core::vfs;
        namespace paths = vfs::path_utils;
        using file_kind = vfs::native_entry_kind;
        constexpr auto NOTE = "asset-move.json";
        constexpr auto DISPUTE = "asset-move-disputed.json";
        constexpr std::string_view LINK = "link ";      // starts a link's identity

        [[nodiscard]] core::error changed(std::string_view name) {
            return core::error(
              core::error_code::IO_FAILURE,
              std::format("{} changed outside Conjure. Check Assets and try again.", name)
            );
        }

        [[nodiscard]] std::string checksum(std::string_view document) {
            return std::format("{:016x}", core::hash::fnv1a64(document));
        }

        [[nodiscard]] std::string backup(usize index) {
            return std::format("asset-move-{}.original", index);
        }

        [[nodiscard]] std::span<const std::byte> bytes(std::string_view data) {
            return std::as_bytes(std::span(data));
        }

        // The project keeps a separator that ends its assets_root. The names in a note never double it.
        [[nodiscard]] std::filesystem::path without_separator(const std::filesystem::path &folder) {
            return folder.has_filename() || !folder.has_relative_path() ? folder : folder.parent_path();
        }

        [[nodiscard]] std::filesystem::path target(const location &root, std::string_view name) {
            return name.empty() ? root.project / native(root.projectFile) : root.assets / native(name);
        }

        // A document can start with a BOM. Keep that and every unrelated byte for Undo.
        [[nodiscard]] core::result<std::string> read_bytes(const std::filesystem::path &path) {
            CONJURE_TRY_ASSIGN(const auto type, vfs::native_kind_of(path));
            if (type != file_kind::REGULAR_FILE) {
                return changed(text(path));
            }
            vfs::native_file_system files(path.parent_path(), true);
            CONJURE_TRY_ASSIGN(const auto data, files.read_file(text(path.filename())));
            return std::string(reinterpret_cast<const char *>(data.data()), data.size());
        }

        [[nodiscard]] core::result<void> replace(
          const location &root,
          std::string_view name,
          std::string_view before,
          std::string_view after
        ) {
            CONJURE_TRY_ASSIGN(const auto live, read_document(root, name));
            if (live != before) {
                return changed(name.empty() ? std::string_view(root.projectFile) : name);
            }
            return vfs::write_native_file_atomic(target(root, name), bytes(after));
        }

        [[nodiscard]] core::result<void> rename_one(
          const location &root,
          const std::string &from,
          const std::string &to,
          std::string_view expected,
          bool folder
        ) {
            const bool link = expected.starts_with(LINK);
            CONJURE_TRY_ASSIGN(const auto now, identity(root.assets / native(from), folder, link));
            if (now != expected) {
                return changed(from);
            }
            const auto moved = vfs::move_native_entry_below(root.assets, native(from), native(to));
            if (!moved.has_value()) {
                return core::error(
                  core::error_code::IO_FAILURE,
                  std::format(
                    "Close {} in the other program and try again. {}",
                    paths::filename(from),
                    moved.get_error().message()
                  )
                );
            }
            if (!folder) {
                CONJURE_TRY_ASSIGN(const auto there, identity(root.assets / native(to), false, link));
                if (there != expected) {
                    return changed(to);
                }
            }
            return core::status::success();
        }

        [[nodiscard]] core::result<void> transfer_one(const location &root, const transfer &entry) {
            if (entry.temporary.empty()) {
                return rename_one(root, entry.from, entry.to, entry.identity, entry.folder);
            }
            CONJURE_TRY(rename_one(root, entry.from, entry.temporary, entry.identity, entry.folder));
            return rename_one(root, entry.temporary, entry.to, entry.identity, entry.folder);
        }

        // For a case-only rename, both spellings can find the same entry. Ask for its stored name.
        [[nodiscard]] core::result<bool> exists_as(
          const std::filesystem::path &root,
          const std::string &name,
          bool exact
        ) {
            const auto file = root / native(name);
            const auto state = vfs::native_kind_of(file);
            if (!state.has_value()) {
                if (state.get_error().generic_code() == core::error_code::NOT_FOUND) {
                    return false;
                }
                return state.get_error();
            }
            if (!exact) {
                return true;
            }
            CONJURE_TRY_ASSIGN(const auto entries, vfs::list_native_directory(file.parent_path()));
            return std::ranges::any_of(entries, [&](const auto &item) {
                return item.path.filename() == file.filename();
            });
        }

        // Recreate a deleted original folder without walking through links or crossing mounts. CHECK
        // accepts a missing tail and validates the existing part of the route before each new directory.
        [[nodiscard]] core::result<void> restore_parents(
          const std::filesystem::path &root,
          const std::filesystem::path &from,
          const std::filesystem::path &to
        ) {
            auto parent = root;
            for (const auto &segment : to.parent_path()) {
                parent /= segment;
                const auto type = vfs::native_kind_of(parent);
                if (type.has_value()) {
                    if (type.value() != file_kind::DIRECTORY) {
                        return changed(text(parent));
                    }
                    continue;
                }
                if (type.get_error().generic_code() != core::error_code::NOT_FOUND) {
                    return type.get_error();
                }
                CONJURE_TRY(vfs::move_native_entry_below(root, from, to, vfs::native_move::CHECK));
                CONJURE_TRY(vfs::create_native_directory(parent));
            }
            return core::status::success();
        }

        // Walk the transfers backwards, so the source determines which name its .meta should follow.
        // Only use a stamp to distinguish two occupants. A save can change it at either name.
        enum class restore_side : u8 {
            ORIGINAL,
            DESTINATION,
            LEAVE,
        };

        [[nodiscard]] core::result<restore_side> reverse_one(
          const location &root,
          const core::json::value &row,
          restore_side side,
          std::string &reason,
          const std::filesystem::path &slot,
          bool resolution
        ) {
            const auto from = std::string(row["from"].as_string());
            const auto to = std::string(row["to"].as_string());
            const auto temporary = std::string(row["temp"].as_string());
            const bool exact = !temporary.empty();
            if (!slot.empty()) {
                // Each private endpoint must be a direct child of this session's slot. Resolution
                // also moves selected files between two validated names inside the assets folder.
                const auto privateEnd = [&](const std::string &name) {
                    const auto path = native(name);
                    return path.parent_path() == slot && paths::is_portable_name(text(path.filename()));
                };
                const auto &live = privateEnd(from) ? to : from;
                const bool relocating = resolution && !privateEnd(from) && !privateEnd(to);
                const bool named = relocating ? valid_name(from) && valid_name(to) :
                  privateEnd(from) != privateEnd(to) && valid_loose_name(live);
                if (exact || !named) {
                    return changed(from);
                }
            } else if (!valid_name(from) || !valid_name(to) || (exact && !valid_name(temporary))) {
                return changed(from);
            }
            if (side == restore_side::LEAVE) {
                reason = "the source has no unambiguous location";
                return side;
            }
            const bool link = row["id"].as_string().starts_with(LINK);
            CONJURE_TRY_ASSIGN(const bool old, exists_as(root.assets, from, exact));
            CONJURE_TRY_ASSIGN(const bool moved, exists_as(root.assets, to, exact));
            bool between = false;
            if (exact) {
                CONJURE_TRY_ASSIGN(between, exists_as(root.assets, temporary, false));
            }
            if (static_cast<int>(old) + static_cast<int>(moved) + static_cast<int>(between) != 1) {
                reason = old || moved || between ? "more than one name exists" : "neither name exists";
                if (old && moved && !between && !row["dir"].as_bool()) {
                    const auto prior = identity(root.assets / native(from), false, link);
                    const auto next = identity(root.assets / native(to), false, link);
                    const bool wasOld = prior.has_value() && prior.value() == row["id"].as_string();
                    const bool wasNew = next.has_value() && next.value() == row["id"].as_string();
                    if (wasOld != wasNew) {
                        return wasNew ? restore_side::DESTINATION : restore_side::ORIGINAL;
                    }
                }
                return restore_side::LEAVE;
            }
            const auto &wanted = side == restore_side::DESTINATION ? to : from;
            const auto &current = between ? temporary : (old ? from : to);
            if (current != wanted) {
                if (!slot.empty()) {
                    const auto stamp = identity(root.assets / native(current), row["dir"].as_bool(), link);
                    if (!stamp.has_value() || stamp.value() != row["id"].as_string()) {
                        reason = "the copy was replaced";
                        return restore_side::LEAVE;
                    }
                } else if (!exact && current == to) {
                    const auto folders = restore_parents(root.assets, native(current), native(wanted));
                    if (!folders.has_value()) {
                        reason = std::format(
                          "could not restore the original folder ({})", folders.get_error().message()
                        );
                        return restore_side::DESTINATION;
                    }
                }
                const auto move = [&](const std::string &a, const std::string &b) {
                    return vfs::move_native_entry_below(root.assets, native(a), native(b));
                };
                if (exact && !between) {
                    CONJURE_TRY(move(current, temporary));
                    CONJURE_TRY(move(temporary, wanted));
                } else {
                    CONJURE_TRY(move(current, wanted));
                }
            }
            return side;
        }

        [[nodiscard]] bool has_note(const std::filesystem::path &file) {
            const auto found = vfs::native_kind_of(file);
            return found.has_value() || found.get_error().generic_code() != core::error_code::NOT_FOUND;
        }

        // A note from before .cnjr doesn't name the project file, and that file got its new name before the repair
        // runs. A folder with several can't tell which one it was.
        [[nodiscard]] std::string project_file_now(const location &root) {
            const auto former = vfs::native_kind_of(root.project / native(root.projectFile));
            if (former.has_value() || former.get_error().generic_code() != core::error_code::NOT_FOUND) {
                return root.projectFile;
            }
            const auto entries = vfs::list_native_directory(root.project);
            std::vector<std::string> found = {};
            if (entries.has_value()) {
                for (const auto &entry : entries.value()) {
                    auto name = text(entry.path.filename());
                    if (entry.kind == file_kind::REGULAR_FILE && core::str::iends_with(name, ".cnjr")) {
                        found.push_back(std::move(name));
                    }
                }
            }
            return found.size() == 1 ? found.front() : root.projectFile;
        }

        [[nodiscard]] core::result<void> clear_note(const location &root, const std::filesystem::path &session) {
            return vfs::remove_native_entry_below(
              root.project, (session / NOTE).lexically_relative(root.project), vfs::native_cleanup::ENTRY
            );
        }

    }   // namespace

    std::filesystem::path native(std::string_view name) {
        return std::filesystem::path(std::u8string(name.begin(), name.end()));
    }

    std::string text(const std::filesystem::path &path) {
        const auto value = path.generic_u8string();
        return std::string(reinterpret_cast<const char *>(value.data()), value.size());
    }

    bool valid_name(std::string_view name) {
        return name.find('#') == std::string_view::npos && valid_loose_name(name);
    }

    bool valid_loose_name(std::string_view name) {
        if (name.empty() || name.find('\\') != std::string_view::npos ||
            name.find('\0') != std::string_view::npos || assets::is_left_out_of_scan(name)) {
            return false;
        }
        for (;;) {
            const auto slash = name.find('/');
            if (!paths::is_portable_name(name.substr(0, slash))) {
                return false;
            }
            if (slash == std::string_view::npos) {
                return true;
            }
            name.remove_prefix(slash + 1);
        }
    }

    bool editable(std::string_view name) {
        return core::str::iends_with(name, ".gltf") || core::str::iends_with(name, ".ui.json") ||
          core::str::iends_with(name, ".uiregistry.json");
    }

    core::result<std::string> identity(const std::filesystem::path &file, bool folder, bool links) {
        CONJURE_TRY_ASSIGN(const auto type, vfs::native_kind_of(file));
        if (links && !folder && type == file_kind::LINK) {
            std::error_code error = {};
            const auto named = std::filesystem::read_symlink(core::native_path(file), error);
            if (error) {
                return core::error(core::error_code::IO_FAILURE, std::format(
                  "Cannot read the link '{}': {}", text(file), core::system_error_message(error)
                ));
            }
            return std::string(LINK) + checksum(text(named));   // a note holds only valid UTF-8, a link any name
        }
        if (type != (folder ? file_kind::DIRECTORY : file_kind::REGULAR_FILE)) {
            return changed(text(file));
        }
        CONJURE_TRY_ASSIGN(
          const auto id, folder ? vfs::identify_native_directory(file) : vfs::identify_native_file(file)
        );
        if (!id.stableFileNumber) {
            return std::format("{:x}-{:x}", folder ? 0 : id.size, folder ? 0 : id.writeTime);
        }
        return std::format(
          "{:x}-{:x}-{:x}-{:x}-{:x}", id.volume, id.file[0], id.file[1],
          folder ? 0 : id.size, folder ? 0 : id.writeTime
        );
    }

    core::result<std::string> read_document(const location &root, std::string_view name) {
        if (!name.empty()) {
            if (!valid_name(name) || (!editable(name) && !core::str::iends_with(name, ".cs") &&
                !core::str::iends_with(name, ".scene.json") && !core::str::iends_with(name, ".prefab.json") &&
                !core::str::iends_with(name, ".cmat"))) {
                return changed(name);
            }
            const auto relative = native(name);
            CONJURE_TRY(vfs::move_native_entry_below(
              root.assets,
              relative,
              relative.parent_path() / core::uuid::generate().to_string(),
              vfs::native_move::CHECK
            ));
        }
        return read_bytes(target(root, name));
    }

    bool pending(const std::filesystem::path &session) {
        return has_note(session / NOTE);
    }

    bool disputed(const std::filesystem::path &session) {
        return has_note(session / DISPUTE);
    }

    core::result<bool> old_enough_to_recover(const std::filesystem::path &session) {
        const auto note = session / NOTE;
        CONJURE_TRY_ASSIGN(const auto type, vfs::native_kind_of(note));
        if (type != file_kind::REGULAR_FILE) {
            return changed(text(note));
        }
        std::error_code error = {};
        const auto written = std::filesystem::last_write_time(core::native_path(note), error);
        if (error) {
            return core::error(core::error_code::IO_FAILURE, std::format(
              "Cannot check the age of '{}': {}", text(note), core::system_error_message(error)
            ));
        }
        return written < std::filesystem::file_time_type::clock::now() - std::chrono::minutes{10};
    }

    core::result<void> recover(
      const location &folders,
      const std::filesystem::path &session,
      std::vector<std::string> *startupWarnings
    ) {
        location root = folders;
        root.assets = without_separator(root.assets);
        CONJURE_TRY_ASSIGN(const auto directory, vfs::native_kind_of(root.assets));
        if (directory != file_kind::DIRECTORY) {
            return changed(text(root.assets));
        }
        CONJURE_TRY_ASSIGN(const auto raw, read_bytes(session / NOTE));
        CONJURE_TRY_ASSIGN(const auto note, core::json::document::parse(raw));
        const auto names = note.root()["moves"];
        const auto documents = note.root()["documents"];
        const auto assets = text(without_separator(native(note.root()["assets"].as_string())));
        const auto assetsName = text(root.assets.lexically_relative(root.project));
        // An assets_root of "." is the project folder itself, whose files have no folder in front.
        const auto assetsPrefix = assetsName == "." ? std::string() : assetsName + "/";
        // Recover only the file that was originally edited, even after opening a sibling project.
        if (note.root().contains("projectFile")) {
            const auto leaf = note.root()["projectFile"].as_string();
            if (!vfs::path_utils::is_portable_name(leaf) ||
                (leaf != "project.json" && !core::str::iends_with(leaf, ".cnjr"))) {
                return changed(text(session));
            }
            root.projectFile = leaf;
        } else {
            root.projectFile = project_file_now(root);
        }
        if ((assets != assetsName && assets != text(root.assets)) ||
            !names.is_array() || !documents.is_array()) {
            return changed(text(session));
        }
        const auto copy = note.root()["copySlot"].as_string();
        const bool resolution = !copy.empty() && note.root()["resolution"].as_bool();
        auto transferRoot = root;
        std::filesystem::path slot = {};
        if (!copy.empty()) {
            if (copy.size() != 20 || !copy.ends_with(".tmp") ||
                copy.substr(0, 16).find_first_not_of("0123456789abcdef") != std::string_view::npos ||
                (!resolution && documents.size() != 0)) {
                return changed(text(session));
            }
            transferRoot.assets = root.project;
            slot = session.lexically_relative(root.project) / native(copy);
        }
        // A renamed document can have both a name dispute and a content dispute. Report it once.
        std::map<std::string, std::string> disputes = {};
        auto side = restore_side::ORIGINAL;
        std::string sidecar = {};
        for (usize index = names.size(); index != 0; --index) {
            const auto row = names[index - 1];
            const auto from = row["from"].as_string();
            const auto wanted = from == sidecar ? side : restore_side::ORIGINAL;
            std::string reason = {};
            if (!slot.empty()) {
                const auto permitted = [&](std::string_view name) {
                    return native(name).parent_path() == slot ||
                      (name.starts_with(assetsPrefix) && valid_loose_name(name.substr(assetsPrefix.size())));
                };
                if (!permitted(from) || !permitted(row["to"].as_string())) {
                    return changed(text(session));
                }
            }
            CONJURE_TRY_ASSIGN(side, reverse_one(transferRoot, row, wanted, reason, slot, resolution));
            if (!reason.empty()) {
                disputes[std::string(from)] = std::format("move to '{}': {}", row["to"].as_string(), reason);
            }
            sidecar = std::string(from) + ".meta";
        }
        for (usize index = 0; index < documents.size(); ++index) {
            const auto item = documents[index];
            const auto name = item["name"].as_string();
            const bool known = name.empty() || editable(name) || core::str::iends_with(name, ".cs") ||
              (resolution && (core::str::iends_with(name, ".cmat") || core::str::iends_with(name, ".scene.json") ||
                core::str::iends_with(name, ".prefab.json")));
            if (!item["name"].is_string() || !known) {
                return changed(text(session));
            }
            const auto original = session / backup(index);
            const auto found = disputes.find((resolution ? assetsPrefix : "") + std::string(name));
            if (found != disputes.end()) {
                // The old name may now belong to another file, even if its contents happen to match.
                found->second += std::format(". Backup: '{}'", text(original));
                continue;
            }
            CONJURE_TRY_ASSIGN(const auto before, read_bytes(original));
            const auto now = read_document(root, name);
            if (now.has_value() && now.value() == before) {
                continue;
            }
            const bool intact = checksum(before) == item["before"].as_string();
            if (!now.has_value() || !intact || checksum(now.value()) != item["after"].as_string()) {
                const auto why = !now.has_value() ? "the document is missing or unreadable" :
                  !intact ? "the backup changed" : "the document changed since the move";
                disputes[std::string(name)] = std::format("{}. Backup: '{}'", why, text(original));
                continue;
            }
            CONJURE_TRY(replace(root, name, now.value(), before));
        }
        if (disputes.empty()) {
            return clear_note(root, session);
        }
        if (startupWarnings == nullptr) {
            return changed(text(session));
        }
        // All unambiguous pairs are back together. Preserve both occupants and the original documents.
        const auto relative = session.lexically_relative(root.project);
        CONJURE_TRY(vfs::move_native_entry_below(root.project, relative / NOTE, relative / DISPUTE));
        for (const auto &[name, reason] : disputes) {
            startupWarnings->push_back(std::format(
              "Interrupted move of '{}': {}. Move record and backups: '{}'.",
              name.empty() ? root.projectFile : name, reason, text(session)
            ));
        }
        return core::status::success();
    }

    core::result<void> apply(
      undo_payload_store &store,
      const location &root,
      std::span<const transfer> entries,
      std::span<const replacement> documents,
      const copy_batch *copy
    ) {
        CONJURE_TRY_ASSIGN(const auto session, store.move_session());
        if (pending(session)) {
            return core::error(
              core::error_code::IO_FAILURE, "Reopen the project to repair the interrupted move before moving files."
            );
        }
        if (!copy && entries.size() == 1 && entries.front().temporary.empty() && documents.empty()) {
            return transfer_one(root, entries.front());
        }
        auto saved = core::json::document::array();
        for (usize index = 0; index < documents.size(); ++index) {
            const auto &edit = documents[index];
            CONJURE_TRY(vfs::write_native_file_atomic(session / backup(index), bytes(edit.before)));
            saved.push_back(core::json::object({
                {"name", edit.name}, {"before", checksum(edit.before)}, {"after", checksum(edit.after)}
            }));
        }
        // Until every edited document is in place, no name has moved. File numbers for
        // individually moved documents are known only after the atomic replacements.
        const auto record = [&](const core::json::document &names) {
            auto note = core::json::object({
                {"projectFile", root.projectFile},
                {"assets", text(root.assets.lexically_relative(root.project))}, {"documents", saved}, {"moves", names}
            });
            if (copy) {
                note.set("copySlot", copy->slot);
                if (copy->resolution) {
                    note.set("resolution", true);
                }
            }
            return vfs::write_native_file_atomic(session / NOTE, bytes(note.to_string()));
        };
        auto names = core::json::document::array();
        if (!documents.empty()) {
            CONJURE_TRY(record(names));
        }
        const auto execute = [&]() -> core::result<void> {
            for (const auto &edit : documents) {
                CONJURE_TRY(replace(root, edit.name, edit.before, edit.after));
            }
            std::vector<transfer> prepared(entries.begin(), entries.end());
            for (auto &entry : prepared) {
                auto item = core::json::object({
                    {"from", entry.from}, {"to", entry.to}, {"temp", entry.temporary}, {"dir", entry.folder}
                });
                const auto source = copy ? root.project / native(entry.from) : root.assets / native(entry.from);
                const auto name = text(source.lexically_relative(root.assets));
                if (std::ranges::find(documents, name, &replacement::name) != documents.end()) {
                    CONJURE_TRY_ASSIGN(entry.identity, identity(source, false));
                }
                item.set("id", entry.identity);
                names.push_back(item);
            }
            CONJURE_TRY(record(names));
            const auto transferRoot = copy ? location{root.project, root.project} : root;
            for (const auto &entry : prepared) {
                CONJURE_TRY(transfer_one(transferRoot, entry));
            }
            if (copy) {
                CONJURE_TRY(copy->updateIndex());
            }
            // Retiring the intent is the commit. A crash after this needs only the normal scan.
            return clear_note(root, session);
        };
        const auto applied = execute();
        if (!applied.has_value() && pending(session)) {
            const auto restored = recover(root, session, nullptr);
            if (!restored.has_value()) {
                return core::error(
                  core::error_code::IO_FAILURE,
                  std::format(
                    "{} Reopen the project to retry recovery from '{}'. {}",
                    applied.get_error().message(), text(session),
                    restored.get_error().message()
                  )
                );
            }
        }
        for (usize index = 0; index < documents.size(); ++index) {
            const auto name = (session / backup(index)).lexically_relative(root.project);
            const auto removed = vfs::remove_native_entry_below(root.project, name, vfs::native_cleanup::ENTRY);
            if (!removed.has_value()) {
                CONJURE_LOG_WARN(LOG_EDITOR, "Undo will clean up '{}': {}", text(name), removed.get_error().message());
            }
        }
        return applied;
    }

}   // namespace conjure::editor::moving
