#include "engine/script_asset_source.h"

#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/mount_table.h"

#include <algorithm>
#include <map>
#include <optional>
#include <utility>

using namespace conjure;
using namespace conjure::engine::csharp;

namespace {
    using tokens = std::span<const asset_token>;

    [[nodiscard]] std::string_view at(tokens words, usize index) noexcept {
        return index < words.size() ? words[index].text : std::string_view();
    }

    [[nodiscard]] std::optional<u64> half_id(std::string_view text) {
        while (!text.empty() && std::string_view("uUlL").find(text.back()) != std::string_view::npos) {
            text.remove_suffix(1);
        }
        const bool hex = core::str::istarts_with(text, "0x");
        const bool binary = core::str::istarts_with(text, "0b");
        std::string digits(text.substr(hex || binary ? 2 : 0));
        std::erase(digits, '_');
        return core::str::parse_integer<u64>(digits, hex ? 16 : (binary ? 2 : 10));
    }

    [[nodiscard]] usize after_type_arguments(tokens words, usize open) {
        usize depth = 1;
        for (usize i = open + 1; i < words.size() && words[i].text != ";"; ++i) {
            if (words[i].text == "<") {
                ++depth;
            } else if (words[i].text == ">") {
                --depth;
                if (depth == 0) {
                    return i + 1;
                }
            }
        }
        return words.size();
    }

    // Accept the same three receivers as Move. A suffix on another namespace or object
    // is not an engine call. The C# reader supplies the two colons of global:: separately.
    [[nodiscard]] usize path_argument(tokens words, usize start) {
        if ((start > 0 && at(words, start - 1) == ".") ||
            (start >= 2 && at(words, start - 1) == ":" && at(words, start - 2) == ":")) {
            return 0;
        }
        usize name = start;
        if (at(words, name) == "global" && at(words, name + 1) == ":" && at(words, name + 2) == ":") {
            name += 3;
        }
        if (at(words, name) == "Conjure" && at(words, name + 1) == ".") {
            name += 2;
        } else if (name != start) {
            return 0;
        }
        const auto receiver = at(words, name);
        usize dot = name + 1;
        if (receiver == "AssetRef" && at(words, dot) == "<") {
            dot = after_type_arguments(words, dot);
        } else if (receiver != "Prefab" && receiver != "Scene") {
            return 0;
        }
        const auto method = receiver == "Scene" ? "Load" : "Find";
        return at(words, dot) == "." && at(words, dot + 1) == method && at(words, dot + 2) == "(" ? dot + 3 : 0;
    }

    // Decode a literal or the start of an interpolated path. Stop at an escape we cannot
    // spell faithfully. In that case the prefix is useful for a warning, never for packing.
    [[nodiscard]] std::string literal(std::string_view text, bool &computed) {
        const usize quote = text.find('"');
        if (quote == std::string_view::npos || !text.ends_with('"') || text.size() < quote + 2) {
            computed = true;
            return {};
        }
        const bool verbatim = text.substr(0, quote).find('@') != std::string_view::npos;
        const bool interpolated = text.substr(0, quote).find('$') != std::string_view::npos;
        computed = computed || interpolated;
        text.remove_prefix(quote);
        const usize marks = !verbatim && text.starts_with("\"\"\"") ? text.find_first_not_of('"') : 1;
        if (marks == std::string_view::npos || marks > text.size() / 2) {
            computed = true;
            return {};
        }
        text = text.substr(marks, text.size() - 2 * marks);
        std::string result = {};
        for (usize index = 0; index < text.size(); ++index) {
            const char letter = text[index];
            if ((interpolated && letter == '{') || letter == '\n' || letter == '\r') {
                computed = true;
                break;
            }
            if (letter == '\\' && !verbatim && marks == 1) {
                if (index + 1 == text.size() || (text[index + 1] != '\\' && text[index + 1] != '"')) {
                    computed = true;
                    break;
                }
                ++index;
            } else if (letter == '"' && verbatim && index + 1 < text.size() && text[index + 1] == '"') {
                ++index;
            }
            result.push_back(text[index]);
        }
        return result;
    }

    [[nodiscard]] std::optional<core::uuid> literal_id(tokens words, usize name) {
        if (at(words, name + 1) != "(" || at(words, name + 3) != "," || at(words, name + 5) != ")") {
            return std::nullopt;
        }
        const auto high = half_id(at(words, name + 2));
        const auto low = half_id(at(words, name + 4));
        if (!high || !low) {
            return std::nullopt;
        }
        return core::uuid(*high, *low);
    }

    // Whole literals are uses everywhere, including inside calls, properties and local expressions.
    // They never produce warnings themselves. Only a project file that the cooker can pack will count.
    void collect_literal(tokens words, usize i, source_assets &assets) {
        const auto text = words[i].text;
        // Target-typed constructors occur in collections and properties too. The database
        // will reject pairs of numbers that are not the id of a packable asset.
        if (text == "AssetId" || text == "new") {
            if (const auto id = literal_id(words, i); id && !id->is_null()) {
                assets.sites.push_back({.line = words[i].line, .name = "AssetId", .id = *id});
            }
            return;
        }
        if (text.find('"') == std::string_view::npos ||
            (i > 0 && at(words, i - 1) == "+") || at(words, i + 1) == "+") {
            return;
        }
        bool computed = false;
        std::string path = literal(text, computed);
        if (computed) {
            return;
        }
        if (const auto id = core::uuid::parse(path); id && !id->is_null()) {
            assets.sites.push_back({.line = words[i].line, .name = "literal", .id = *id});
        } else if (core::vfs::mount_table::split(path)) {
            assets.sites.push_back({.line = words[i].line, .name = "literal", .path = std::move(path)});
        }
    }

    [[nodiscard]] bool ends_argument(std::string_view text) {
        return text == ")" || text == ",";
    }

    // A choice inside a method or an index doesn't bound the argument to this call.
    [[nodiscard]] usize outer_choice(tokens words, usize first) {
        usize depth = 0;
        for (usize i = first; i < words.size() && words[i].text != ";"; ++i) {
            const auto text = words[i].text;
            if (depth == 0 && ends_argument(text)) {
                break;
            }
            if (text == "(" || text == "[") {
                ++depth;
            } else if (depth > 0 && (text == ")" || text == "]")) {
                --depth;
            } else if (depth == 0 && text == "?") {
                return i;
            }
        }
        return 0;
    }

    [[nodiscard]] bool whole_asset(std::string_view text) {
        bool computed = false;
        const auto path = literal(text, computed);
        return !computed && (core::vfs::mount_table::split(path) || core::uuid::parse(path));
    }

    // Keep the declared name, not the subscript chosen at run time.
    [[nodiscard]] usize read_symbol(tokens words, usize index, std::string &symbol) {
        if (index >= words.size() || !words[index].name) {
            return index;
        }
        symbol = words[index++].text;
        while (index + 1 < words.size() && words[index].text == "." && words[index + 1].name) {
            symbol += ".";
            symbol += words[index + 1].text;
            index += 2;
        }
        if (at(words, index) == "[") {
            usize depth = 1;
            for (++index; index < words.size() && depth > 0; ++index) {
                if (words[index].text == "[") {
                    ++depth;
                } else if (words[index].text == "]") {
                    --depth;
                }
            }
        }
        return index;
    }

    [[nodiscard]] std::string interpolated_name(std::string_view text) {
        const auto quote = text.find('"');
        if (quote == std::string_view::npos || text.substr(0, quote).find('$') == std::string_view::npos ||
            !text.substr(quote + 1).starts_with('{')) {
            return {};
        }
        const auto end = text.find('}', quote + 2);
        if (end == std::string_view::npos) {
            return {};
        }
        return std::string(text.substr(quote + 2, end - quote - 2));
    }

    // A local shadows a field only to the end of its block. Never publish it to another method or file.
    using scopes = std::vector<asset_members>;

    [[nodiscard]] const asset_names *local_paths(const scopes &locals, std::string_view name) {
        for (auto scope = locals.rbegin(); scope != locals.rend(); ++scope) {
            if (const auto found = scope->find(name); found != scope->end()) {
                return &found->second;
            }
        }
        return nullptr;
    }

    // Scene.Load can name request and additive before path or scene, in either order.
    [[nodiscard]] usize path_value(tokens words, usize arg) {
        while (at(words, arg + 1) == ":") {
            const auto name = words[arg].text;
            const bool request = (name == "request" || name == "@request") && at(words, arg + 2) == "out";
            if (!request && name != "additive" && name != "@additive") {
                return arg + 2;
            }
            usize depth = 0;
            for (arg += 2; arg < words.size(); ++arg) {
                const auto text = words[arg].text;
                if (depth == 0 && text == "," && at(words, arg + 2) == ":") {
                    ++arg;
                    break;
                }
                if (text == "(" || text == "[") {
                    ++depth;
                } else if (text == ")" || text == "]") {
                    if (depth == 0) {
                        return words.size();
                    }
                    --depth;
                }
            }
        }
        return arg;
    }

    // AssetTypes.cs. An unrecognised or user-defined tag must still let a person choose a file.
    [[nodiscard]] std::string_view script_file_type(source_use use, std::string_view tag) noexcept {
        if (use == source_use::SCENE_LOAD) {
            return "conjure.scene.scene";
        }
        if (use == source_use::PREFAB_FIND) {
            return "conjure.scene.prefab";
        }
        constexpr std::pair<std::string_view, std::string_view> TYPES[] = {
          {"SceneAsset", "conjure.scene.scene"}, {"PrefabAsset", "conjure.scene.prefab"},
          {"TextureAsset", "conjure.renderer.texture"}, {"MeshAsset", "conjure.renderer.mesh"},
          {"MaterialAsset", "conjure.renderer.material"}, {"ModelAsset", "conjure.renderer.model"},
          {"EnvironmentAsset", "conjure.renderer.environment"}, {"AudioClipAsset", "conjure.audio.clip"},
          {"CollisionMeshAsset", "conjure.physics.collision_mesh"}
        };
        for (const auto &[name, type] : TYPES) {
            if (tag == name) {
                return type;
            }
        }
        return {};
    }

    void collect_call(
      tokens words,
      usize arg,
      const std::string &owner,
      const scopes &locals,
      source_assets &assets,
      std::map<usize, asset_site> &literals
    ) {
        const auto use = words[arg - 2].text == "Load" ? source_use::SCENE_LOAD :
          at(words, arg - 4) == "Prefab" ? source_use::PREFAB_FIND : source_use::ASSET_FIND;
        asset_site site = {
          .line = words[arg - 2].line,
          .name = use == source_use::SCENE_LOAD ? "Scene.Load" :
            use == source_use::PREFAB_FIND ? "Prefab.Find" : "AssetRef.Find",
          .use = use, .owner = owner,
          .fileType = script_file_type(use, arg >= 5 ? at(words, arg - 5) : std::string_view())
        };
        arg = path_value(words, arg);
        const bool whole = ends_argument(at(words, arg + 1));
        bool computed = !whole;
        site.path = literal(at(words, arg), computed);
        if (!computed) {
            if (core::vfs::mount_table::split(site.path)) {
                site.use = source_use::PATH_LITERAL;
                literals.emplace(arg, std::move(site));
            }
            return;
        }
        const auto token = at(words, arg);
        if (whole && token.starts_with('"') && !token.starts_with("\"\"\"")) {
            site.use = source_use::UNREADABLE_PATH;
            site.path = token;
            assets.sites.push_back(std::move(site));
            return;
        }
        if (const auto choice = outer_choice(words, arg); choice != 0) {
            if (at(words, choice + 2) == ":" && ends_argument(at(words, choice + 4)) &&
                whole_asset(at(words, choice + 1)) && whole_asset(at(words, choice + 3))) {
                return;
            }
            const usize colon = read_symbol(words, choice + 1, site.symbol);
            const usize end = read_symbol(words, colon + 1, site.alternative);
            if (at(words, colon) != ":" || site.symbol.empty() || !ends_argument(at(words, end)) ||
                site.alternative.empty()) {
                site.symbol.clear();
                site.alternative.clear();
            }
        } else {
            const usize end = read_symbol(words, arg, site.symbol);
            site.prefixOnly = at(words, end) == "+";
            if (!site.prefixOnly && !ends_argument(at(words, end))) {
                site.symbol.clear();
            }
            if (!site.symbol.empty()) {
                site.name += "(" + site.symbol + ")";
                if (site.prefixOnly && ends_argument(at(words, end + 2))) {
                    bool dynamic = false;
                    auto suffix = literal(at(words, end + 1), dynamic);
                    if (!dynamic) {
                        site.suffix = std::move(suffix);
                    }
                }
            } else if (site.path.empty()) {
                site.symbol = interpolated_name(at(words, arg));
                site.prefixOnly = !site.symbol.empty();
            }
        }
        if (!site.symbol.empty() && site.alternative.empty()) {
            if (const auto *paths = local_paths(locals, site.symbol)) {
                // Whole constants were already collected at the declaration.
                if (site.prefixOnly) {
                    site.symbol.clear();
                    for (const auto &path : *paths) {
                        site.path = path;
                        assets.sites.push_back(site);
                    }
                }
                return;
            }
        }
        assets.sites.push_back(std::move(site));
    }

    // The outer walk reads all the literals and path calls. The only extra question
    // here is whether an asset field needs a default from the compiled class.
    [[nodiscard]] bool known_initialiser(tokens words, usize first, bool list) {
        const auto start = at(words, first);
        if (start == "default" || start == "null" ||
            (start == "AssetId" && at(words, first + 1) == "." && at(words, first + 2) == "Null") ||
            (start == "Array" && at(words, first + 1) == "." && at(words, first + 2) == "Empty")) {
            return true;
        }
        for (usize i = first; i < words.size() && words[i].text != ";"; ++i) {
            const auto text = words[i].text;
            if (path_argument(words, i) != 0 || ((text == "AssetId" || text == "new") && literal_id(words, i))) {
                return true;
            }
            if (text.find('"') != std::string_view::npos) {
                bool computed = at(words, i + 1) == "+" || (i > first && at(words, i - 1) == "+");
                const std::string path = literal(text, computed);
                if (!computed && (core::uuid::parse(path) || core::vfs::mount_table::split(path))) {
                    return true;
                }
            }
            if (words[i].name && at(words, i + 1) == "(" && text != "new" &&
                (i == first || at(words, i - 1) != "new")) {
                return false;
            }
        }
        if (start == "new") {
            usize open = first + 1;
            if (at(words, open) != "(") {
                ++open;
                if (at(words, open) == "<") {
                    open = after_type_arguments(words, open);
                }
            }
            if (list && at(words, open) == "(" && at(words, open + 2) == ")" && half_id(at(words, open + 1))) {
                return true;    // new List<...>(capacity)
            }
            return (at(words, open) == "(" && at(words, open + 1) == ")") || at(words, open) == "[";
        }
        return (start == "[" && at(words, first + 1) == "]") || (start == "{" && at(words, first + 1) == "}");
    }

    void collect_declaration(
      tokens words,
      usize begin,
      usize equals,
      const std::string &owner,
      bool member,
      scopes &locals,
      source_assets &assets
    ) {
        bool isAsset = false;
        std::string_view fileType = {};
        bool list = false;
        bool isText = false;
        bool isConst = false;
        bool isStatic = false;
        bool readOnly = false;
        while (at(words, begin) == "[" && begin < equals) {
            while (begin < equals && words[begin].text != "]") {
                ++begin;
            }
            ++begin;
        }
        for (usize j = begin; j + 1 < equals; ++j) {
            const auto text = words[j].text;
            if (text == "=" || text == "(") {
                return;    // another expression, not a field declaration
            }
            if (text == "AssetRef" || text == "AssetId") {
                const auto previous = j == begin ? std::string_view() : at(words, j - 1);
                list = previous == "<" && j >= 2 && at(words, j - 2) == "List";
                isAsset = list || (previous != "," && previous != "<");
                if (text == "AssetRef" && at(words, j + 1) == "<") {
                    const usize end = after_type_arguments(words, j + 1);
                    if (end < equals) {
                        fileType = script_file_type(source_use::FIELD_DEFAULT, at(words, end - 2));
                    }
                }
            }
            isText = isText || text == "string" || text == "String";
            isConst = isConst || text == "const";
            isStatic = isStatic || text == "static";
            readOnly = readOnly || text == "readonly";
        }
        const auto &field = words[equals - 1];
        if (isText && (isConst || (isStatic && readOnly))) {
            bool computed = false;
            const std::string name(field.text);
            const auto remember = [&](std::string path) {
                auto &values = member ? assets.constants[owner + "." + name] : locals.back()[name];
                values.insert(std::move(path));
            };
            if (at(words, equals + 2) == ";") {
                auto path = literal(at(words, equals + 1), computed);
                if (!computed) {
                    remember(std::move(path));
                }
            } else if (at(words, equals + 2) == "+" && at(words, equals + 4) == ";") {
                // One hop within a block or class, for example Coin = Folder + "coin.prefab.json".
                const std::string prefix(at(words, equals + 1));
                const auto *paths = local_paths(locals, prefix);
                if (paths == nullptr) {
                    const auto base = assets.constants.find(owner + "." + prefix);
                    if (base == assets.constants.end()) {
                        return;
                    }
                    paths = &base->second;
                }
                const auto suffix = literal(at(words, equals + 3), computed);
                if (computed || prefix == name) {
                    return;
                }
                for (const auto &base : *paths) {
                    auto path = base + suffix;
                    assets.sites.push_back({.line = field.line, .name = name, .path = path});
                    remember(std::move(path));
                }
            }
        }
        if (member && isAsset && !known_initialiser(words, equals + 1, list)) {
            assets.sites.push_back({
              .line = field.line, .name = std::string(field.text), .use = source_use::FIELD_DEFAULT,
              .owner = owner, .fileType = fileType
            });
        }
    }
}

void conjure::engine::csharp::collect_source_assets(
  std::span<const asset_token> words,
  const std::map<usize, std::string> &types,
  source_assets &assets
) {
    usize begin = 0;
    usize depth = 0;
    usize grouping = 0;
    struct body {
        usize depth = 0;
        std::string owner = {};
        bool component = false;
    };
    const body top = {};
    std::vector<body> bodies = {};
    scopes locals = {};
    // A whole literal in a path call needs a diagnostic on a miss. Log text stays quiet.
    std::map<usize, asset_site> literals = {};
    for (usize i = 0; i < words.size(); ++i) {
        const auto text = words[i].text;
        const auto &current = bodies.empty() ? top : bodies.back();
        if (!literals.empty() && literals.begin()->first == i) {
            assets.sites.push_back(std::move(literals.begin()->second));
            literals.erase(literals.begin());
        } else {
            collect_literal(words, i, assets);
        }
        if (const usize arg = path_argument(words, i); arg != 0) {
            collect_call(words, arg, current.owner, locals, assets, literals);
        }
        if (text == "AssetRef" && at(words, i + 1) == "<") {
            usize next = after_type_arguments(words, i + 1);
            if (at(words, next) == ">") {
                ++next;    // List<AssetRef<T>>
            }
            if (at(words, next) == "?") {
                ++next;
            }
            if (at(words, next) == "[" && at(words, next + 1) == "]") {
                next += 2;
            }
            if (next < words.size() && words[next].name) {
                assets.references[current.owner].emplace(words[next].text);
            }
        }
        if ((text == "string" || text == "String") && i + 1 < words.size() && words[i + 1].name) {
            const bool constant = (i > 0 && at(words, i - 1) == "const") ||
              (i >= 2 && at(words, i - 1) == "readonly" && at(words, i - 2) == "static");
            if (!constant) {
                assets.strings[current.owner].emplace(words[i + 1].text);
            }
        }

        if (text == "(" || text == "[") {
            ++grouping;
        } else if ((text == ")" || text == "]") && grouping > 0) {
            --grouping;
        } else if (text == "{") {
            ++depth;
            locals.emplace_back();
            const auto type = types.find(i);
            if (type != types.end()) {
                body nested = {depth, type->second, false};
                for (usize j = begin; j < i; ++j) {
                    if (words[j].text == "EcsComponent" || words[j].text == "EcsComponentAttribute") {
                        nested.component = true;
                        assets.components.try_emplace(nested.owner);
                        break;
                    }
                }
                bodies.push_back(std::move(nested));
            }
            begin = i + 1;
        } else if (text == "}" || text == ";") {
            if (text == "}" && depth > 0) {
                locals.pop_back();
                if (!bodies.empty() && current.depth == depth) {
                    bodies.pop_back();
                }
                --depth;
            }
            begin = i + 1;
        } else if (!bodies.empty() && grouping == 0) {
            const bool member = current.depth == depth;
            if (member && current.component && text == "AssetId" && i + 1 < words.size() && words[i + 1].name) {
                // Match LayoutHash.NativeName, which lower-cases just the initial.
                for (usize part = i + 1; part < words.size() && words[part].name; part += 2) {
                    std::string field(words[part].text);
                    field.front() = core::str::to_lower(field.front());
                    assets.components[current.owner].insert(std::move(field));
                    if (at(words, part + 1) != ",") {
                        break;
                    }
                }
            }
            if (text == "=" && i > begin + 1 && words[i - 1].name &&
                at(words, i + 1) != "=" && at(words, i + 1) != ">") {
                collect_declaration(words, begin, i, current.owner, member, locals, assets);
            }
        }
    }
}
