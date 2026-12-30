#include "editor/core/commands/asset_move.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/game_ui/game_ui_codegen.h"
#include "conjure/editor/editor_context.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/json/document.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/engine/project.h"
#include "conjure/ui/ui_document.h"

#include <algorithm>
#include <charconv>
#include <format>
#include <iterator>
#include <span>
#include <tuple>
#include <vector>

namespace conjure::editor::moving {

    namespace {

        namespace paths = core::vfs::path_utils;
        using core::str::iends_with;

        [[nodiscard]] std::string translate(const changes &plan, std::string_view value) {
            const bool qualified = value.starts_with("assets://");
            const auto name = qualified ? value.substr(9) : value;
            const auto split = name.find('#');
            const auto found = plan.names.find(paths::normalize(name.substr(0, split)));
            if (found == plan.names.end()) {
                return std::string(value);
            }
            std::string result = qualified ? "assets://" : "";
            result += found->second;
            if (split != std::string_view::npos) {
                result += name.substr(split);
            }
            return result;
        }

        [[nodiscard]] std::string relative_to(std::string_view owner, std::string_view resource) {
            const auto parent = native(paths::parent(owner));
            return parent.empty() ? std::string(resource) : text(native(resource).lexically_relative(parent));
        }

        [[nodiscard]] std::string decode_uri(std::string_view uri) {
            std::string result = {};
            for (usize i = 0; i < uri.size(); ++i) {
                if (uri[i] == '%' && i + 2 < uri.size()) {
                    u32 byte = 0;
                    const char *begin = uri.data() + i + 1;
                    const auto decoded = std::from_chars(begin, begin + 2, byte, 16);
                    if (decoded.ec == std::errc{} && decoded.ptr == begin + 2) {
                        result.push_back(static_cast<char>(byte));
                        i += 2;
                        continue;
                    }
                }
                result.push_back(uri[i]);
            }
            return result;
        }

        [[nodiscard]] std::string encode_uri(std::string_view path) {
            std::string result = {};
            for (const char c : path) {
                if (core::str::is_alnum(c) || std::string_view("-._~/").find(c) != std::string_view::npos) {
                    result.push_back(c);
                } else {
                    result += std::format("%{:02X}", static_cast<unsigned char>(c));
                }
            }
            return result;
        }

        // An importer may have resolved another spelling on a case-insensitive volume.
        // Only follow a folded spelling when it names exactly one of the moving files.
        [[nodiscard]] std::string side_destination(const changes &plan, std::string_view path) {
            const auto exact = plan.names.find(std::string(path));
            if (exact != plan.names.end()) {
                return exact->second;
            }
            const auto other = plan.foldedFiles.find(core::str::fold_case_unicode(path));
            if (other != plan.foldedFiles.end() && !other->second.empty()) {
                return other->second;
            }
            return std::string(path);
        }

        [[nodiscard]] std::string uri_after_move(
          const changes &plan,
          std::string_view owner,
          std::string_view uri
        ) {
            if (uri.empty() || uri.starts_with("data:") || uri.find("://") != std::string_view::npos) {
                return std::string(uri);
            }
            const auto decoded = decode_uri(uri);
            const auto resource = paths::normalize(paths::join(paths::parent(owner), decoded));
            if (plan.observe) {
                plan.observe(resource, {});
            }
            const auto next = side_destination(plan, resource);
            const auto moved = destination(plan, owner);
            if (paths::normalize(paths::join(paths::parent(moved), decoded)) == next) {
                return std::string(uri);
            }
            return encode_uri(relative_to(moved, next));
        }

        [[nodiscard]] usize end_quote(std::string_view source, usize start) {
            for (usize cursor = start + 1; cursor < source.size(); ++cursor) {
                if (source[cursor] == source[start]) {
                    return cursor + 1;
                }
                if (source[cursor] == '\\') {
                    ++cursor;
                }
            }
            return source.size();
        }

        // Visit string values in source order. Skip the JSON keys. Substituting only changed
        // string tokens preserves whitespace, unknown fields, number spellings, and the BOM.
        struct splicer {
            std::string_view input = {};
            usize cursor = 0;
            usize copied = 0;
            usize lastString = 0;
            std::string output = "";

            bool visit(core::json::value old, core::json::value next) {
                if (old.is_object()) {
                    for (const auto field : old.members()) {
                        if (!visit(field.item, next[field.key])) {
                            return false;
                        }
                    }
                } else if (old.is_array()) {
                    // A cleared explicit export root leaves the list. Consume the original text
                    // elements in source order and replace only the interior of that string array.
                    if (next.is_array() && next.size() < old.size()) {
                        usize begin = 0;
                        for (const auto element : old) {
                            if (!element.is_string() || !visit(element, element)) {
                                return false;
                            }
                            if (begin == 0) {
                                begin = lastString;
                            }
                        }
                        const auto array = core::json::document::from_value(next).to_string();
                        output.append(input.substr(copied, begin - copied));
                        output.append(array, 1, array.size() - 2);
                        copied = cursor;
                        return true;
                    }
                    usize index = 0;
                    for (const auto item : old) {
                        if (!visit(item, next[index++])) {
                            return false;
                        }
                    }
                } else if (old.is_string()) {
                    while (cursor < input.size()) {
                        const auto first = input.find('"', cursor);
                        if (first == std::string_view::npos) {
                            return false;
                        }
                        cursor = end_quote(input, first);
                        const auto rest = core::str::trim_left(input.substr(cursor));
                        if (!rest.starts_with(':')) {
                            lastString = first;
                            if (old.as_string() != next.as_string()) {
                                output.append(input.substr(copied, first - copied));
                                output += core::json::document::from_value(next).to_string();
                                copied = cursor;
                            }
                            return true;
                        }
                    }
                    return false;
                }
                return true;
            }
        };

        [[nodiscard]] core::result<void> unreadable(
          changes &plan,
          const std::string &name,
          const core::error &error
        ) {
            if (plan.observe || name.empty() || plan.names.contains(name)) {
                return error;
            }
            plan.warnings.push_back(std::format("Check {} for paths. Conjure could not read it.", name));
            plan.uses.push_back({.file = name});
            return core::status::success();
        }

        [[nodiscard]] core::result<void> patch_document(
          changes &plan,
          const std::string &name,
          std::string source,
          const assets::asset_database *database = nullptr
        ) {
            std::string_view json = source;
            if (json.starts_with("\xEF\xBB\xBF")) {
                json.remove_prefix(3);
            }
            auto read = core::json::document::parse(json);
            if (!read.has_value()) {
                if (plan.observe) {
                    return read.get_error();
                }
                return unreadable(plan, name, support::invalid_args(std::format(
                  "Repair {} before moving assets. {}", name.empty() ? plan.root.projectFile : name,
                  read.get_error().message()
                )));
            }
            const auto root = read.value().root();
            auto next = core::json::document::from_value(root);
            bool changed = false;
            const auto update = [&](std::string_view pointer, bool uri = false) -> core::result<void> {
                const auto old = root.at_pointer(pointer).as_string();
                if (!old.empty()) {
                    if (plan.observe && !uri) {
                        plan.observe(old, pointer);
                    }
                    const auto value = uri ? uri_after_move(plan, name, old) : translate(plan, old);
                    if (value != old) {
                        if (!next.set_pointer(pointer, value)) {
                            return support::invalid_args(std::format("Cannot update {} in {}", pointer, name));
                        }
                        changed = true;
                    }
                }
                return core::status::success();
            };
            if (name.empty()) {
                CONJURE_TRY(update("/startup_scene"));
                // One that is no asset path is another tool's (project::read_icon): what it names lies elsewhere.
                if (engine::project::read_icon(root["icon"]).has_value()) {
                    CONJURE_TRY(update("/icon"));
                }
                CONJURE_TRY(update("/ui/registry"));
                CONJURE_TRY(update("/ui/default_font"));
                for (usize i = 0; i < root["assets"]["always_include"].size(); ++i) {
                    CONJURE_TRY(update(std::format("/assets/always_include/{}", i)));
                }
            } else if (iends_with(name, ".gltf")) {
                for (const auto group : {"images", "buffers"}) {
                    for (usize i = 0; i < root[group].size(); ++i) {
                        CONJURE_TRY(update(std::format("/{}/{}/uri", group, i), true));
                    }
                }
            } else if (iends_with(name, ".uiregistry.json")) {
                for (usize i = 0; i < root["instances"].size(); ++i) {
                    CONJURE_TRY(update(std::format("/instances/{}/asset", i)));
                }
            } else {
                const auto bases = database ? game_ui::document_reader(*database) : conjure::ui::ui_source_reader{};
                const auto sites = conjure::ui::document_asset_pointers(
                  json, "assets://" + name, bases, plan.inherited, plan.required
                );
                if (!sites.has_value()) {
                    return unreadable(plan, name, sites.get_error());
                }
                for (const auto &site : sites.value()) {
                    CONJURE_TRY(update(site));
                }
            }
            if (!changed) {
                return core::status::success();
            }
            CONJURE_TRY_ASSIGN(auto result, splice_document(source, next, name));
            plan.documents.push_back({name, std::move(source), std::move(result)});
            return core::status::success();
        }

        // Only recognise a whole receiver. A suffix such as MyScene.Load and an
        // unrelated generic call after AssetRef<T> do not identify an engine load.
        [[nodiscard]] bool path_call(std::span<const std::string_view> tokens) {
            const auto take = [&](std::string_view token) {
                if (tokens.empty() || tokens.back() != token) {
                    return false;
                }
                tokens = tokens.first(tokens.size() - 1);
                return true;
            };
            bool reordered = false;
            if (take(":")) {
                if (!take("path") && !take("@path")) {
                    return false;
                }
                if (take(",")) {
                    // Scene.Load(request: out answer, additive: Check(a, b), path: ...).
                    // Only the outer argument list counts.
                    usize depth = 0;
                    const auto before = tokens;
                    while (!tokens.empty()) {
                        const auto next = tokens.back();
                        if (next == ")") {
                            ++depth;
                        } else if (next == "(") {
                            if (depth == 0) {
                                break;
                            }
                            --depth;
                        }
                        tokens = tokens.first(tokens.size() - 1);
                    }
                    const auto first = before.subspan(tokens.size());
                    if (first.size() < 3 || first[1] != ":") {
                        return false;
                    }
                    const bool request = (first[0] == "request" || first[0] == "@request") && first[2] == "out";
                    if (!request && first[0] != "additive" && first[0] != "@additive") {
                        return false;
                    }
                    reordered = true;
                }
            }
            if (!take("(")) {
                return false;
            }
            if (take("Load")) {
                if (!take(".") || !take("Scene")) {
                    return false;
                }
            } else if (!reordered && take("Find") && take(".")) {
                if (!take("Prefab")) {
                    if (!take(">")) {
                        return false;
                    }
                    usize depth = 1;
                    while (!tokens.empty() && depth != 0) {
                        if (take("<")) {
                            --depth;
                        } else if (take(">")) {
                            ++depth;
                        } else {
                            tokens = tokens.first(tokens.size() - 1);
                        }
                    }
                    if (depth != 0 || !take("AssetRef")) {
                        return false;
                    }
                }
            } else {
                return false;
            }
            if (take(".")) {
                if (!take("Conjure")) {
                    return false;
                }
                if (take("::") && !take("global")) {
                    return false;
                }
            }
            return !take(".") && !take("::");
        }

        [[nodiscard]] usize skip_trivia(std::string_view source, usize i) {
            while (i < source.size()) {
                const auto rest = source.substr(i);
                if (core::str::is_space(source[i])) {
                    ++i;
                } else if (rest.starts_with("//")) {
                    i = std::min(source.size(), source.find('\n', i));
                } else if (rest.starts_with("/*")) {
                    const auto end = source.find("*/", i + 2);
                    i = end == std::string_view::npos ? source.size() : end + 2;
                } else {
                    break;
                }
            }
            return i;
        }

        // The same spelling fits a regular, a verbatim, and a raw literal, so the quotes around it can stay.
        [[nodiscard]] bool plain_literal(std::string_view path) {
            return std::ranges::none_of(path, [](char c) {
                return c == '"' || c == '\\' || static_cast<unsigned char>(c) < 0x20;
            });
        }

        // Lists each literal path that moves, and prepares the script with only those literals changed.
        void inspect_script(
          changes &plan,
          const std::string &name,
          std::string_view source,
          const assets::asset_id &scriptId
        ) {
            std::vector<std::string_view> prefix = {};
            std::string rewritten = {};
            usize copied = 0;
            usize counted = 0;
            usize line = 1;
            const auto identifier = [](char c) {
                return core::str::is_alnum(c) || c == '_' || c == '@' || static_cast<unsigned char>(c) >= 0x80;
            };
            usize i = source.starts_with("\xEF\xBB\xBF") ? 3 : 0;
            while (i < source.size()) {
                i = skip_trivia(source, i);
                if (i == source.size()) {
                    break;
                }
                const auto rest = source.substr(i);
                const bool verbatim = rest.starts_with("@\"");
                const bool raw = rest.starts_with("\"\"\"");
                if (source[i] != '"' && source[i] != '\'' && !verbatim) {
                    const auto start = i;
                    if (source[i] == ';' || source[i] == '{' || source[i] == '}') {
                        prefix.clear();
                        ++i;
                    } else {
                        if (identifier(source[i])) {
                            do {
                                ++i;
                            } while (i < source.size() && identifier(source[i]));
                        } else {
                            i += rest.starts_with("::") ? usize(2) : usize(1);
                        }
                        prefix.push_back(source.substr(start, i - start));
                    }
                    continue;
                }
                const auto start = i;
                i += verbatim ? 1 : 0;
                const auto first = i;
                std::string path = {};
                usize begin = first + 1;
                usize end = 0;
                if (raw) {
                    const auto last = source.find("\"\"\"", first + 3);
                    if (last == std::string_view::npos) {
                        break;
                    }
                    begin = first + 3;
                    end = last;
                    path = source.substr(begin, end - begin);
                    i = last + 3;
                } else if (verbatim) {
                    ++i;
                    while (i < source.size()) {
                        if (source[i] == '"') {
                            ++i;
                            if (i == source.size() || source[i] != '"') {
                                break;
                            }
                        }
                        path += source[i++];
                    }
                    end = i - 1;
                } else {
                    i = end_quote(source, first);
                    end = i - 1;
                    if (source[first] == '"' && path_call(prefix)) {
                        const auto parsed = core::json::document::parse(source.substr(first, i - first));
                        if (parsed.has_value()) {
                            path = parsed.value().root().as_string();
                        }
                    }
                }
                if (plan.observe && !path.empty() && path_call(prefix)) {
                    plan.observe(path, {});
                }
                const auto next = path.empty() || !path_call(prefix) ? path : translate(plan, path);
                if (next != path) {
                    const auto tail = skip_trivia(source, i);
                    const bool whole = tail < source.size() && (source[tail] == ')' || source[tail] == ',');
                    const bool rewrites = whole && plain_literal(next) && source.substr(end).starts_with('"');
                    if (rewrites) {
                        rewritten.append(source.substr(copied, begin - copied));
                        rewritten += next;
                        copied = end;
                        ++plan.scriptPaths;
                    }
                    // Include intervening comments and strings, counting each byte at most once.
                    line += static_cast<usize>(std::ranges::count(source.substr(counted, start - counted), '\n'));
                    counted = start;
                    plan.uses.push_back({name, line, path, rewrites});
                    if (whole) {
                        plan.warnings.push_back(std::format(
                          "{}, line {}, loads {} by its path.", name, line, paths::filename(path)
                        ));
                    } else {
                        plan.warnings.push_back(std::format(
                          "{}, line {}, builds a path from {}. Change it by hand.", name, line, paths::filename(path)
                        ));
                    }
                }
                // The next named argument can follow a call containing a literal of its own.
                prefix.push_back(source.substr(start, i - start));
            }
            if (copied != 0) {
                rewritten += source.substr(copied);
                plan.scripts.push_back({name, std::string(source), std::move(rewritten), scriptId});
            }
        }

        // Only the model importer tracks both buffers and images used by textures. It can miss an image
        // no texture uses. The collision importer only tracks buffers, so inspect its JSON on every move.
        // Check the source stamp in case the watcher has not yet delivered an outside edit.
        [[nodiscard]] bool needs_gltf_read(
          editor_context &context,
          const changes &plan,
          const assets::asset_database &database,
          const assets::asset_record &record
        ) {
            if (record.importerId != "conjure.renderer.gltf" || plan.names.contains(record.relativePath) ||
                record.status != assets::asset_record_status::OK || database.is_stale(record.id)) {
                return true;
            }
            for (const auto &path : database.side_files_of(record.id)) {
                if (path.starts_with("assets://")) {
                    const auto relative = std::string_view(path).substr(9);
                    if (side_destination(plan, relative) != relative) {
                        return true;
                    }
                }
            }
            const auto stat = context.filesystem().stat("assets://" + record.relativePath);
            return !stat.has_value() || !stat.value().isRegular || stat.value().size != record.sourceSize ||
              static_cast<i64>(stat.value().writeTimeNanoseconds) != record.sourceWriteTime;
        }

        // Walk only the moved ancestors. Even an optional file absent from the move list (such as
        // a font's glyph list) keeps its place relative to a source in the same moved folder.
        [[nodiscard]] bool move_together(const changes &plan, std::string_view source, std::string_view side) {
            for (auto folder = paths::parent(source); !folder.empty(); folder = paths::parent(folder)) {
                if (!plan.names.contains(std::string(folder))) {
                    break;
                }
                if (side.size() > folder.size() && side[folder.size()] == '/' && side.starts_with(folder)) {
                    return true;
                }
            }
            return false;
        }

        [[nodiscard]] core::result<void> check_layout(
          const changes &plan,
          const assets::asset_database &database,
          const assets::asset_record &record
        ) {
            const auto &name = record.relativePath;
            const auto moved = destination(plan, name);
            const auto glyphList = core::str::fold_case_unicode(glyph_list_of(name));
            const auto unsupported = [&](std::string_view other) {
                return support::invalid_args(std::format("Keep {} and {} together. Moving them breaks a path.",
                  name, other));
            };
            for (const auto &path : database.side_files_of(record.id)) {
                if (path.starts_with("assets://")) {
                    const auto relative = std::string_view(path).substr(9);
                    if (move_together(plan, name, relative)) {
                        continue;
                    }
                    const auto next = side_destination(plan, relative);
                    if (!glyphList.empty() && core::str::fold_case_unicode(relative) == glyphList) {
                        // The importer asks for this one by the font's name, also while there is none.
                        const bool follows = core::str::fold_case_unicode(next) ==
                          core::str::fold_case_unicode(glyph_list_of(moved));
                        CONJURE_TRY_ASSIGN(const auto present, glyph_list_beside(plan.root.assets, name));
                        if (!follows && !present.empty()) {
                            return unsupported(relative);
                        }
                        continue;
                    }
                    if (core::str::fold_case_unicode(relative_to(name, relative)) !=
                        core::str::fold_case_unicode(relative_to(moved, next))) {
                        return unsupported(relative);
                    }
                }
            }
            if (iends_with(name, ".font.json")) {
                for (const auto &font : database.dependencies_of(record.id)) {
                    const auto path = database.asset_path_of(font);
                    if (path.has_value() && translate(plan, *path) != *path) {
                        return unsupported(*path);
                    }
                }
            }
            return core::status::success();
        }

    }   // namespace

    core::result<std::string> splice_document(
      const std::string &source, const core::json::document &next, std::string_view name
    ) {
        std::string_view json = source;
        if (json.starts_with("\xEF\xBB\xBF")) {
            json.remove_prefix(3);
        }
        CONJURE_TRY_ASSIGN(const auto parsed, core::json::document::parse(json));
        splicer rewrite = {.input = json};
        rewrite.output.append(source, 0, source.size() - json.size());
        if (!rewrite.visit(parsed.root(), next.root())) {
            return support::invalid_args(std::format("Cannot safely edit '{}'", name));
        }
        rewrite.output += json.substr(rewrite.copied);
        const auto check = core::json::document::parse(
          std::string_view(rewrite.output).substr(source.size() - json.size())
        );
        if (!check.has_value() || check.value() != next) {
            return support::invalid_args(std::format("Cannot safely edit '{}'", name));
        }
        return std::move(rewrite.output);
    }

    std::string glyph_list_of(std::string_view name) {
        constexpr std::string_view FONT = ".font.json";
        if (paths::filename(name).size() <= FONT.size() || !iends_with(name, FONT)) {
            return {};
        }
        return std::string(name.substr(0, name.size() - FONT.size())) + ".glyphs.json";
    }

    core::result<std::string> glyph_list_beside(const std::filesystem::path &assets, std::string_view name) {
        const auto wanted = glyph_list_of(name);
        if (wanted.empty()) {
            return std::string{};
        }
        const auto file = assets / native(wanted);
        const auto type = core::vfs::native_kind_of(file);
        if (!type.has_value()) {
            if (type.get_error().generic_code() == core::error_code::NOT_FOUND) {
                return std::string{};
            }
            return type.get_error();
        }
        if (type.value() == core::vfs::native_entry_kind::DIRECTORY) {
            return std::string{};
        }
        // A volume that ignores case also finds another spelling. The records use the one on disk.
        CONJURE_TRY_ASSIGN(const auto entries, core::vfs::list_native_directory(file.parent_path()));
        std::string found = wanted;
        for (const auto &entry : entries) {
            const auto spelled = paths::join(paths::parent(wanted), text(entry.path.filename()));
            if (spelled == wanted) {
                return wanted;
            }
            if (core::str::fold_case_unicode(spelled) == core::str::fold_case_unicode(wanted)) {
                found = spelled;
            }
        }
        return found;
    }

    std::string destination(const changes &plan, std::string_view relative) {
        const auto found = plan.names.find(std::string(relative));
        return found == plan.names.end() ? std::string(relative) : found->second;
    }

    core::result<void> visit_paths(
      changes &plan,
      const std::string &name,
      const std::string &source,
      const assets::asset_database *database
    ) {
        if (core::str::iends_with(name, ".cs")) {
            inspect_script(plan, name, source, {});
            return core::status::success();
        }
        return patch_document(plan, name, source, database);
    }

    core::result<void> gather_references(editor_context &context, changes &plan) {
        CONJURE_TRY_ASSIGN(auto project, read_document(plan.root, ""));
        CONJURE_TRY(patch_document(plan, "", std::move(project)));
        const auto &database = *context.asset_database();
        for (const auto &record : database.records()) {
            if (record.is_sub_asset() || database.mounts()[record.mountIndex].name != "assets" ||
                record.status == assets::asset_record_status::MISSING_SOURCE) {
                continue;
            }
            const auto &name = record.relativePath;
            if (iends_with(name, ".cs")) {
                const auto source = read_document(plan.root, name);
                if (source.has_value()) {
                    inspect_script(plan, name, source.value(), record.id);
                } else {
                    plan.warnings.push_back(std::format("Check {} for paths. Conjure could not read it.", name));
                    plan.uses.push_back({.file = name});
                }
            } else if (editable(name)) {
                if (iends_with(name, ".gltf") && !needs_gltf_read(context, plan, database, record)) {
                    continue;
                }
                auto source = read_document(plan.root, name);
                if (!source.has_value()) {
                    CONJURE_TRY(unreadable(plan, name, source.get_error()));
                    continue;
                }
                CONJURE_TRY(patch_document(plan, name, std::move(source).value(), &database));
            } else {
                CONJURE_TRY(check_layout(plan, database, record));
            }
        }
        if (plan.updateScripts) {
            plan.documents.insert(
              plan.documents.end(),
              std::make_move_iterator(plan.scripts.begin()),
              std::make_move_iterator(plan.scripts.end())
            );
            plan.scripts.clear();
        }
        std::ranges::sort(plan.warnings);
        std::ranges::sort(plan.uses, {}, [](const path_use &use) { return std::tie(use.file, use.line); });
        std::ranges::sort(plan.documents, {}, &replacement::name);
        return core::status::success();
    }

}   // namespace conjure::editor::moving
