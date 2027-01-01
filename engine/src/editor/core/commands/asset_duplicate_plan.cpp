#include "editor/core/commands/asset_duplicate.h"

#include "editor/core/commands/asset_move.h"
#include "editor/core/commands/command_support.h"
#include "editor/core/commands/model_base.h"
#include "editor/core/undo_payload_store.h"
#include "conjure/editor/background_imports.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/play_controller.h"

#include "conjure/assets/asset_meta.h"
#include "conjure/core/hash.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/engine/project.h"

#include <algorithm>
#include <format>
#include <set>

namespace conjure::editor::duplicating {

    namespace {

        namespace vfs = core::vfs;
        namespace paths = vfs::path_utils;
        using kind = vfs::native_entry_kind;
        using names = std::set<std::string>;
        using moving::native;
        using moving::text;
        using support::invalid_args;

        [[nodiscard]] bool selected(const names &roots, std::string_view path) {
            for (auto part = path; !part.empty(); part = paths::parent(part)) {
                if (roots.contains(std::string(part))) {
                    return true;
                }
            }
            return false;
        }

        [[nodiscard]] bool model(std::string_view name) {
            return core::str::iends_with(name, ".glb") || core::str::iends_with(name, ".gltf");
        }

        // Match generator ownership by identity, even if the two files have been moved apart.
        [[nodiscard]] core::result<void> add_pairs(const assets::asset_database &database, names &roots) {
            names models = {};
            for (const auto &record : database.records()) {
                if (!record.is_sub_asset() && database.mounts()[record.mountIndex].name == "assets" &&
                    model(record.relativePath) && selected(roots, record.relativePath)) {
                    models.insert(record.id.to_string());
                }
            }
            if (models.empty()) {
                return core::status::success();
            }
            names claimed = {};
            for (const auto &record : database.records()) {
                if (record.is_sub_asset() || database.mounts()[record.mountIndex].name != "assets" ||
                    !core::str::iends_with(record.relativePath, ".prefab.json")) {
                    continue;
                }
                const auto meta = database.read_meta(record.id);
                if (!meta.has_value()) {
                    continue;
                }
                const auto stamp = meta.value().unknown.root()["modelPrefab"];
                const auto owner = std::string(stamp["model"].as_string());
                if (!models.contains(owner)) {
                    continue;
                }
                if (!claimed.insert(owner).second || stamp["prefab"].as_string() != record.id.to_string() ||
                    stamp["version"].as_u64() != 1) {
                    return invalid_args(std::format("Check the generated prefab {} first.", record.relativePath));
                }
                roots.insert(record.relativePath);
            }
            return core::status::success();
        }

        [[nodiscard]] core::result<void> read_entry(
          plan &work, const std::string &name, const std::string &target, const std::string &slot
        ) {
            if (!moving::valid_name(name) || !moving::valid_name(target)) {
                return invalid_args(std::format("Choose a portable asset name for '{}'.", name));
            }
            const auto path = work.location.assets / native(name);
            CONJURE_TRY_ASSIGN(const auto type, vfs::native_kind_of(path));
            const bool folder = type == kind::DIRECTORY;
            if (!folder && core::str::iends_with(name, ".cs")) {
                return invalid_args(std::format(
                  "{} already defines a class. Create a script with a new class name.", paths::filename(name)
                ));
            }
            CONJURE_TRY_ASSIGN(work.original[name], moving::identity(path, folder));
            source item = {.path = name, .staged = slot, .target = target, .folder = folder};
            if (!folder) {
                CONJURE_TRY_ASSIGN(const auto file, vfs::identify_native_file(path));
                item.size = file.size;
            }
            work.sources.push_back(std::move(item));
            if (folder) {
                CONJURE_TRY_ASSIGN(const auto children, vfs::list_native_directory(path));
                // By name, not as the system lists them: the copies then import in the same order everywhere.
                std::vector<std::string> parts = {};
                for (const auto &child : children) {
                    parts.push_back("/" + text(child.path.filename()));
                }
                std::sort(parts.begin(), parts.end());
                for (const auto &part : parts) {
                    CONJURE_TRY(read_entry(work, name + part, target + part, slot + part));
                }
            }
            return core::status::success();
        }

        // Increment decimal text in place, even past the largest integer. A digit belongs
        // to an asset name like Map9 unless separated by a space. Contracts cannot contain spaces.
        void advance_suffix(std::string &value, bool contract) {
            usize first = value.size();
            while (first > 0 && value[first - 1] >= '0' && value[first - 1] <= '9') {
                --first;
            }
            if (first == value.size() || (!contract && (first == 0 || value[first - 1] != ' '))) {
                value += contract ? "2" : " 2";
                return;
            }
            for (usize end = value.size(); end > first; --end) {
                auto &digit = value[end - 1];
                if (digit != '9') {
                    ++digit;
                    return;
                }
                digit = '0';
            }
            value.insert(first, 1, '1');
        }

        // The copies wait in the project's own Undo folder. A rename can't take them past a link or a project's edge.
        [[nodiscard]] core::result<void> check_assets_folder(const moving::location &location) {
            const auto relative = location.assets.lexically_relative(location.project);
            bool inside = !relative.empty() && *relative.begin() != "..";
            auto folder = location.project;
            for (auto part = relative.begin(); inside && part != relative.end(); ++part) {
                if (part->empty()) {
                    continue;   // assets_root can end in a separator
                }
                folder /= *part;
                CONJURE_TRY_ASSIGN(const auto type, vfs::native_kind_of(folder));
                inside = type == kind::DIRECTORY;
            }
            if (!inside) {
                return invalid_args(
                  "The assets folder is a link or lies outside the project, so Undo can't keep the copies."
                );
            }
            return core::status::success();
        }

        [[nodiscard]] names names_of_records(const assets::asset_database &database) {
            names taken = {};
            for (const auto &row : database.records()) {
                if (!row.is_sub_asset() && database.mounts()[row.mountIndex].name == "assets") {
                    taken.insert(core::str::fold_case_unicode(row.relativePath));
                }
            }
            return taken;
        }

        // The folder listing and the records answer first. The disk has the last word on what counts as one name.
        [[nodiscard]] core::result<bool> name_is_free(
          const std::filesystem::path &base, const std::string &name, const names &taken
        ) {
            const auto key = core::str::fold_case_unicode(name);
            if (taken.contains(key) || taken.contains(key + ".meta")) {
                return false;
            }
            for (const auto &entry : {name, name + ".meta"}) {
                const auto occupant = vfs::native_kind_of(base / native(entry));
                if (occupant.has_value()) {
                    return false;
                }
                if (occupant.get_error().generic_code() != core::error_code::NOT_FOUND) {
                    return occupant.get_error();
                }
            }
            return true;
        }

        [[nodiscard]] core::result<void> add_root(
          plan &work, editor_context &context, const std::string &name, const std::string &to, bool folder
        ) {
            const auto &base = work.location.assets;
            CONJURE_TRY(support::require_writable(context, "assets://" + to));
            CONJURE_TRY(vfs::move_native_entry_below(base, native(name), native(to), vfs::native_move::CHECK));
            auto &roots = work.saved->roots;
            const auto slot = std::to_string(roots.size());
            CONJURE_TRY(read_entry(work, name, to, slot));
            const auto sidecar = vfs::native_kind_of(base / native(name + ".meta"));
            if (sidecar.has_value()) {
                if (folder || sidecar.value() != kind::REGULAR_FILE) {
                    return changed(name + ".meta");
                }
                CONJURE_TRY(read_entry(work, name + ".meta", to + ".meta", slot + ".meta"));
            } else if (sidecar.get_error().generic_code() != core::error_code::NOT_FOUND) {
                return sidecar.get_error();
            }
            roots.push_back({.from = name, .to = to, .folder = folder, .sidecar = sidecar.has_value()});
            return core::status::success();
        }

        // A font's glyph list, when there is one, gets the font's own number: the importer finds it by that name.
        [[nodiscard]] core::result<void> choose_root(
          plan &work, editor_context &context, const std::string &name, const std::string &glyphList, names &taken
        ) {
            auto &database = *context.asset_database();
            const auto base = work.location.assets;
            CONJURE_TRY(support::require_writable(context, "assets://" + name));
            const auto parent = paths::parent(name);
            for (auto part = parent; !part.empty(); part = paths::parent(part)) {
                CONJURE_TRY(moving::identity(base / native(part), true));
            }
            CONJURE_TRY_ASSIGN(const auto type, vfs::native_kind_of(base / native(name)));
            const bool folder = type == kind::DIRECTORY;
            CONJURE_TRY_ASSIGN(const auto entries, vfs::list_native_directory((base / native(name)).parent_path()));
            bool found = false;
            for (const auto &entry : entries) {
                const auto spelling = text(entry.path.lexically_relative(base));
                found = found || spelling == name;
                taken.insert(core::str::fold_case_unicode(spelling));
            }
            if (!found) {
                return changed(name);
            }
            const auto stem = folder ? std::string(paths::filename(name)) : moving::stem(database, name);
            auto candidate = stem;
            std::string to = {};
            for (;;) {
                advance_suffix(candidate, false);
                to = name;
                to.replace(name.size() - paths::filename(name).size(), stem.size(), candidate);
                CONJURE_TRY_ASSIGN(bool available, name_is_free(base, to, taken));
                if (available && !glyphList.empty()) {
                    CONJURE_TRY_ASSIGN(available, name_is_free(base, moving::glyph_list_of(to), taken));
                }
                if (available) {
                    break;
                }
            }
            CONJURE_TRY(add_root(work, context, name, to, folder));
            taken.insert(core::str::fold_case_unicode(to));
            if (!glyphList.empty()) {
                const auto listTo = moving::glyph_list_of(to);
                CONJURE_TRY(support::require_writable(context, "assets://" + glyphList));
                CONJURE_TRY(add_root(work, context, glyphList, listTo, false));
                taken.insert(core::str::fold_case_unicode(listTo));
            }
            return core::status::success();
        }

        [[nodiscard]] core::result<core::json::document> document(const plan &work, const std::string &name) {
            vfs::native_file_system files(work.location.assets, true);
            CONJURE_TRY_ASSIGN(const auto bytes, files.read_file(name));
            auto text = std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size());
            if (text.starts_with("\xef\xbb\xbf")) {
                text.remove_prefix(3);
            }
            auto parsed = core::json::document::parse(text);
            if (!parsed.has_value()) {
                return invalid_args(std::format(
                  "Repair {} before duplicating it. {}", name, parsed.get_error().message()
                ));
            }
            return parsed;
        }

        [[nodiscard]] std::string signature(const core::json::document &doc) {
            const auto canonical = doc.to_canonical_string();
            return std::format("{}-{:016x}", canonical.size(), core::hash::fnv1a64(canonical));
        }

        using id_map = std::map<std::string, std::string>;

        [[nodiscard]] core::result<void> update_pair(
          const plan &work, source &item, assets::asset_meta &meta, const std::map<std::string, id_map> &models
        ) {
            const auto stamp = meta.unknown.root()["modelPrefab"];
            const auto found = models.find(std::string(stamp["model"].as_string()));
            if (found == models.end()) {
                (void) meta.unknown.erase("modelPrefab");
                return core::status::success();
            }
            CONJURE_TRY_ASSIGN(auto original, document(work, item.path));
            if (!model_base::matches(original, stamp)) {
                return invalid_args(std::format("{} has been edited. Duplicate the prefab on its own.", item.path));
            }
            // Preserve object GUIDs and external materials. Only complete IDs in the
            // authenticated prefab that belong to this model change.
            auto generated = original.to_string();
            usize at = 0;
            constexpr usize UUID_WIDTH = 36;
            while ((at = generated.find('"', at)) != std::string::npos) {
                ++at;
                if (at + UUID_WIDTH < generated.size() && generated[at + UUID_WIDTH] == '"') {
                    const auto link = found->second.find(generated.substr(at, UUID_WIDTH));
                    if (link != found->second.end()) {
                        generated.replace(at, UUID_WIDTH, link->second);
                        at += UUID_WIDTH + 1;
                    }
                }
            }
            CONJURE_TRY_ASSIGN(auto result, core::json::document::parse(generated));
            auto updated = core::json::document::from_value(stamp);
            updated.set("model", found->second.find(found->first)->second);
            updated.set("prefab", meta.id.to_string());
            updated.set("content", signature(result));
            if (result.root().contains("modelBase")) {
                CONJURE_TRY(model_base::seal_copy(result, updated.root(), generated));
            }
            item.replacement = std::move(generated);
            meta.unknown.set("modelPrefab", updated);
            return core::status::success();
        }

        // A document that can't be read names no contract, so it doesn't stand in the way of a healthy one.
        [[nodiscard]] names contracts(const plan &work, const assets::asset_database &database) {
            names used = {};
            for (const auto &row : database.records()) {
                if (!row.is_sub_asset() && database.mounts()[row.mountIndex].name == "assets" &&
                    core::str::iends_with(row.relativePath, ".ui.json") &&
                    row.status != assets::asset_record_status::MISSING_SOURCE) {
                    const auto ui = document(work, row.relativePath);
                    if (ui.has_value()) {
                        used.insert(core::str::to_lower(ui.value().root()["contract"]["name"].as_string()));
                    }
                }
            }
            return used;
        }

        [[nodiscard]] core::result<void> assign_ids(plan &work, const assets::asset_database &database) {
            std::map<std::string, source *> files = {};
            std::map<std::string, assets::asset_meta> metas = {};
            std::map<std::string, id_map> models = {};
            names used = {};
            for (auto &item : work.sources) {
                files.emplace(item.path, &item);
                if (item.folder || core::str::iends_with(item.path, ".meta")) {
                    continue;
                }
                ++work.saved->files;
                if (core::str::iends_with(item.path, ".ui.json")) {
                    if (used.empty()) {
                        used = contracts(work, database);
                    }
                    CONJURE_TRY_ASSIGN(auto ui, document(work, item.path));
                    const auto name = ui.root()["contract"]["name"].as_string();
                    if (name.empty()) {
                        return changed(item.path);
                    }
                    std::string fresh(name);
                    do {
                        advance_suffix(fresh, true);
                    } while (!used.insert(core::str::to_lower(fresh)).second);
                    if (!ui.set_pointer("/contract/name", fresh)) {
                        return changed(item.path);
                    }
                    item.replacement = ui.to_string();
                }
                const auto old = database.find_by_path("assets://" + item.path);
                if (!old.has_value()) {
                    continue;   // A loose file with no sidecar stays a loose file.
                }
                const auto row = database.find(*old);
                if (!row || row->relativePath != item.path || row->is_sub_asset() ||
                    (row->status != assets::asset_record_status::OK &&
                     row->status != assets::asset_record_status::NO_IMPORTER)) {
                    return changed(item.path);
                }
                CONJURE_TRY_ASSIGN(auto meta, database.read_meta(*old));
                if (meta.id != *old || !work.original.contains(item.path + ".meta")) {
                    return changed(item.path);
                }
                item.originalId = *old;
                item.id = assets::asset_id::generate();
                meta.id = item.id;
                id_map links = {{old->to_string(), item.id.to_string()}};
                for (auto &part : meta.subAssets) {
                    const auto previous = part.id;
                    part.id = assets::asset_id::generate();
                    if (!links.emplace(previous.to_string(), part.id.to_string()).second) {
                        return changed(item.path);
                    }
                }
                if (model(item.path)) {
                    models.emplace(old->to_string(), std::move(links));
                }
                metas.emplace(item.path, std::move(meta));
            }
            for (auto &item : work.sources) {
                if (item.folder || !core::str::iends_with(item.path, ".meta")) {
                    continue;
                }
                const auto found = metas.find(item.path.substr(0, item.path.size() - 5));
                if (found == metas.end()) {
                    return invalid_args(std::format("Repair {} before copying this folder.", item.path));
                }
                auto &meta = found->second;
                if (meta.unknown.root().contains("modelPrefab")) {
                    CONJURE_TRY(update_pair(work, *files.find(found->first)->second, meta, models));
                }
                item.replacement = assets::serialize_asset_meta(meta);
            }
            return core::status::success();
        }

    }   // namespace

    core::result<std::string> first_free_name(editor_context &context, std::string stem, std::string_view ending) {
        const auto base = context.project()->assets_directory();
        const auto *database = context.asset_database();
        auto taken = database ? names_of_records(*database) : names{};
        const auto entries = vfs::list_native_directory((base / native(stem)).parent_path());
        if (entries.has_value()) {
            for (const auto &entry : entries.value()) {
                taken.insert(core::str::fold_case_unicode(text(entry.path.lexically_relative(base))));
            }
        }
        for (;;) {
            auto name = std::format("{}{}", stem, ending);
            CONJURE_TRY_ASSIGN(const bool available, name_is_free(base, name, taken));
            if (available) {
                return name;
            }
            advance_suffix(stem, false);
        }
    }

    core::error changed(std::string_view path) {
        return core::make_error(
          protocol_error_code::STALE_STATE, std::format("Check {} in Assets before trying Duplicate again.", path)
        );
    }

    core::result<void> check_available(editor_context &context, bool undoCopies) {
        auto *database = context.asset_database();
        if (!context.play().is_editing() || !database || !context.project() || database->vfs().is_read_only() ||
            !dynamic_cast<vfs::native_file_system *>(&database->vfs())) {
            return invalid_args("Stop Play and open a writable project before duplicating assets.");
        }
        const bool pending = context.imports().running() || database->deferred_imports().remaining != 0;
        if (database->has_open_batch() || (pending && !(undoCopies && database->importing_copies()))) {
            return core::make_error(protocol_error_code::BUSY, "Wait for asset imports to finish.");
        }
        return core::status::success();
    }

    core::result<void> check_inputs(const plan &work, editor_context &context) {
        CONJURE_TRY(check_available(context));
        const auto &database = *context.asset_database();
        if (work.location.project != context.project()->root_directory() ||
            work.location.assets != context.project()->assets_directory()) {
            return changed("the project");
        }
        const auto pending = ", " + context.pending_import_files() + ", ";
        for (const auto &item : work.saved->roots) {
            if (pending.find(", assets://" + item.from + ", ") != std::string::npos ||
                pending.find(", assets://" + item.from + "/") != std::string::npos) {
                return invalid_args(std::format("Apply or revert the import settings for {} first.", item.from));
            }
            CONJURE_TRY(support::require_writable(context, "assets://" + item.from));
            CONJURE_TRY(support::require_writable(context, "assets://" + item.to));
            CONJURE_TRY(vfs::move_native_entry_below(
              work.location.assets, native(item.from), native(item.to), vfs::native_move::CHECK
            ));
        }
        names used = {};
        for (const auto &item : work.sources) {
            const auto path = work.location.assets / native(item.path);
            CONJURE_TRY_ASSIGN(const auto now, moving::identity(path, item.folder));
            if (now != work.original.find(item.path)->second) {
                return changed(item.path);
            }
            if (item.folder) {
                CONJURE_TRY_ASSIGN(const auto contents, vfs::list_native_directory(path));
                for (const auto &child : contents) {
                    if (!work.original.contains(item.path + "/" + text(child.path.filename()))) {
                        return changed(item.path);
                    }
                }
            } else if (!core::str::iends_with(item.path, ".meta")) {
                const auto id = database.find_by_path("assets://" + item.path);
                if (id.value_or(assets::asset_id{}) != item.originalId) {
                    return changed(item.path);
                }
                if (id && context.has_scene() && context.is_open_scene(*id) && context.scene_dirty()) {
                    return invalid_args(std::format(
                      "Save {} before duplicating it.", moving::stem(database, item.path)
                    ));
                }
                if (id) {
                    CONJURE_TRY_ASSIGN(const auto meta, database.read_meta(*id));
                    if (meta.id != *id || database.contains(item.id)) {
                        return changed(item.path);
                    }
                }
                if (core::str::iends_with(item.path, ".ui.json")) {
                    if (used.empty()) {
                        used = contracts(work, database);
                    }
                    CONJURE_TRY_ASSIGN(const auto ui, core::json::document::parse(item.replacement));
                    if (used.contains(core::str::to_lower(ui.root()["contract"]["name"].as_string()))) {
                        return changed(item.target);
                    }
                }
            }
        }
        return core::status::success();
    }

    core::result<void> prepare(plan &work, editor_context &context, const core::json::value &pathsToCopy) {
        CONJURE_TRY(check_available(context));
        const auto &project = *context.project();
        work.location = {project.root_directory(), project.assets_directory(), project.file_name()};
        CONJURE_TRY(check_assets_folder(work.location));
        names roots = {};
        for (const auto value : pathsToCopy) {
            const auto path = value.as_string();
            if (!path.starts_with("assets://") || !moving::valid_name(path.substr(9)) ||
                core::str::iends_with(path, ".meta")) {
                return invalid_args("Choose assets or folders under assets://.");
            }
            roots.insert(std::string(path.substr(9)));
        }
        if (roots.empty()) {
            return invalid_args("Choose at least one asset to duplicate.");
        }
        const auto &database = *context.asset_database();
        CONJURE_TRY(add_pairs(database, roots));
        auto taken = names_of_records(database);
        std::map<std::string, std::string> glyphLists = {};
        for (const auto &name : roots) {
            if (!selected(roots, paths::parent(name))) {
                CONJURE_TRY_ASSIGN(auto list, moving::glyph_list_beside(work.location.assets, name));
                if (!list.empty()) {
                    glyphLists.emplace(name, std::move(list));
                }
            }
        }
        for (const auto &[font, list] : glyphLists) {
            roots.erase(list);
        }
        for (const auto &name : roots) {
            if (!selected(roots, paths::parent(name))) {
                CONJURE_TRY(choose_root(work, context, name, glyphLists[name], taken));
            }
        }
        CONJURE_TRY(assign_ids(work, database));
        CONJURE_TRY(check_inputs(work, context));
        for (const auto &file : work.sources) {
            work.saved->bytes += file.replacement.empty() ? file.size : static_cast<u64>(file.replacement.size());
        }
        auto &store = context.undo_payloads();
        CONJURE_TRY_ASSIGN(const auto session, store.move_session());
        work.saved->slot = store.reserve(undo_payload_use::REDO, "assets://" + work.saved->roots.front().to);
        const auto folder = session / native(work.saved->slot->name());
        CONJURE_TRY(vfs::create_native_directory(folder));
        work.stage = folder;
        return core::status::success();
    }

}   // namespace conjure::editor::duplicating
