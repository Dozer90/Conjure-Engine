#include "engine/export_font_use.h"

#include "conjure/engine/engine_error.h"

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_database.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/core/error.h"
#include "conjure/core/types.h"
#include "conjure/text/font_document.h"
#include "conjure/text/register.h"
#include "conjure/ui/register.h"
#include "conjure/ui/ui_document.h"

#include <algorithm>
#include <format>
#include <string_view>
#include <utility>

using namespace conjure;
using namespace conjure::engine;

namespace {

    // The asset paths of the engine's own content, and the project.json keys as the export's messages name them.
    constexpr std::string_view ENGINE_CONTENT = "engine://";

    /// <summary>
    /// What a text node is called in an export's messages: "node 'Score' of 'assets://ui/hud.ui.json'", or its id
    /// when it has no name. A caret steps up one level in the widget chain.
    /// </summary>
    [[nodiscard]] std::string export_node_text(const ui::text_node &node, std::string_view documentPath) {
        if (node.name.empty()) {
            return std::format("node {}{} of '{}'", std::string(node.levelsUp, '^'), node.nodeId, documentPath);
        }
        return std::format("node '{}' of '{}'", node.name, documentPath);
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

engine::detail::export_font_use::export_font_use(
  const assets::asset_database &database,
  const assets::asset_cache &cache,
  const export_font_settings &settings
) noexcept :
    mDatabase(&database),
    mCache(&cache),
    mSettings(settings) {}

/*===========================================================================*/
/*===========================================================================*/
// Public methods

core::result<std::vector<assets::asset_id>> engine::detail::export_font_use::extend(
  std::span<const assets::asset_id> closure
) {
    constexpr assets::asset_type_id DOCUMENT_TYPE = assets::make_asset_type_id(ui::UI_DOCUMENT_TYPE_NAME);
    mClosure.assign(closure.begin(), closure.end());
    mParts.clear();
    mDefaultUser.clear();
    mDefaultDocuments.clear();
    mNodes.clear();
    mHasOtherFont = false;
    std::string noFont = {};
    for (const assets::asset_id &id : closure) {
        const std::optional<assets::asset_record> record = mDatabase->find(id);
        if (!record.has_value()) {
            continue;
        }
        if (record->is_sub_asset()) {
            mParts[record->parentId].push_back(id);
        }
        if (id != mSettings.engineFont && is_font(id)) {
            mHasOtherFont = true;
        }
        // A member whose last import failed keeps its previous blob, and the cook fails it with that import's error:
        // reading the stale blob would report its old text in place of that error.
        if (record->type != DOCUMENT_TYPE || record->status != assets::asset_record_status::OK) {
            continue;
        }
        const std::string path = path_of(id);
        const core::result<assets::cooked_blob> blob = mCache->read(id);
        if (!blob.has_value()) {
            // A member without a cooked blob fails the cook itself.
            continue;
        }
        const core::result<std::vector<ui::text_node>> nodes = ui::read_text_nodes(blob.value().payload);
        if (!nodes.has_value()) {
            return refuse(std::format("reading the UI document '{}': {}", path, nodes.get_error().to_string()));
        }
        bool usesDefault = false;
        for (const ui::text_node &node : nodes.value()) {
            if (node.source == ui::text_family_source::LITERAL) {
                mNodes.try_emplace(node.family, export_node_text(node, path));
                continue;
            }
            if (mSettings.defaultFont.is_null()) {
                if (node.source == ui::text_family_source::BOUND) {
                    continue;       // The binding can supply a font at draw time.
                }
                noFont += std::format("{}{}", noFont.empty() ? "" : ", ", export_node_text(node, path));
                continue;
            }
            usesDefault = true;
            if (mDefaultUser.empty()) {
                mDefaultUser = export_node_text(node, path);
            }
        }
        if (usesDefault) {
            mDefaultDocuments.push_back(path);
        }
    }
    if (!noFont.empty()) {
        return refuse(std::format(
          "UI_NO_FONT: text with no font in {}; set a font on the node, or name a font document in {}",
          noFont,
          mSettings.projectFile + " ui.default_font"
        ));
    }
    std::sort(mDefaultDocuments.begin(), mDefaultDocuments.end());

    // A default family that joins now is another font to the next call, which then adds the engine font.
    std::vector<assets::asset_id> fonts = {};
    if (!mDefaultUser.empty()) {
        fonts.push_back(mSettings.defaultFont);
    }
    if (mHasOtherFont && !mSettings.engineFont.is_null()) {
        fonts.push_back(mSettings.engineFont);
    }
    return fonts;
}

bool engine::detail::export_font_use::default_cooked() const noexcept {
    return !mSettings.defaultFont.is_null() && is_cooked(mSettings.defaultFont);
}

bool engine::detail::export_font_use::engine_fallback_cooked() const noexcept {
    return mHasOtherFont && !mSettings.engineFont.is_null() && is_cooked(mSettings.engineFont);
}

void engine::detail::export_font_use::add_use(const assets::asset_id &id, std::string user) {
    mUses.emplace_back(id, std::move(user));
}

std::vector<assets::asset_id> engine::detail::export_font_use::cooked_engine_fonts() const {
    std::vector<assets::asset_id> fonts = {};
    for (const assets::asset_id &id : mClosure) {
        if (is_font(id) && path_of(id).starts_with(ENGINE_CONTENT)) {
            fonts.push_back(id);
        }
    }
    return fonts;
}

std::string engine::detail::export_font_use::named_by(const assets::asset_id &id) const {
    if (!is_cooked(id) || !is_font(id)) {
        return {};
    }
    if (const auto node = mNodes.find(id); node != mNodes.end()) {
        return std::format("{} names it", node->second);
    }
    if (const std::vector<std::string> documents = documents_naming(id); !documents.empty()) {
        return std::format("'{}' names it", documents.front());
    }
    const auto told = std::find_if(mUses.begin(), mUses.end(), [&id](const auto &use) { return use.first == id; });
    return told != mUses.end() ? std::format("{} names it", told->second) : std::string();
}

std::string engine::detail::export_font_use::reason_for(const assets::asset_id &id) const {
    if (!is_cooked(id) || !is_font(id)) {
        return {};
    }
    if (std::string named = named_by(id); !named.empty()) {
        return named;
    }
    if (id == mSettings.defaultFont && !mDefaultUser.empty()) {
        return std::format("it is the default font of {} ({} ui.default_font)", mDefaultUser, mSettings.projectFile);
    }
    // Of the fonts that reach it, the one text draws with: a font between them is only a step of its chain.
    const std::vector<assets::asset_id> reaching = fonts_falling_back_to(id);
    if (!reaching.empty()) {
        const auto primary = std::find_if(reaching.begin(), reaching.end(), [this](const assets::asset_id &font) {
            return !direct_uses(font).empty();
        });
        const assets::asset_id &named = primary != reaching.end() ? *primary : reaching.front();
        return std::format("it is a fallback of '{}'", path_of(named));
    }
    if (id == mSettings.engineFont && mHasOtherFont) {
        return std::format("{} ui.engine_font_fallback is true", mSettings.projectFile);
    }
    return {};
}

std::vector<std::string> engine::detail::export_font_use::users_of(const assets::asset_id &id) const {
    std::vector<std::string> users = {};
    std::vector<std::string> named = {};
    const auto add = [&users, &named](const asset_use &use, const std::string &fallbackOf) {
        if (std::find(named.begin(), named.end(), use.user) != named.end()) {
            return;
        }
        named.push_back(use.user);
        std::string through = use.key;
        if (!fallbackOf.empty()) {
            through += std::format("{}the fallback of '{}'", through.empty() ? "" : " and ", fallbackOf);
        }
        users.push_back(through.empty() ? use.user : std::format("{} through {}", use.user, through));
    };
    for (const asset_use &use : direct_uses(id)) {
        add(use, {});
    }
    if (is_font(id)) {
        for (const assets::asset_id &font : fonts_falling_back_to(id)) {
            const std::string fallbackOf = path_of(font);
            const std::vector<asset_use> uses = direct_uses(font);
            for (const asset_use &use : uses) {
                add(use, fallbackOf);
            }
            // Cooked for no use of its own, as in a project with no startup scene: the font is then the answer.
            if (uses.empty() && fonts_falling_back_to(font).empty()) {
                users.push_back(std::format("'{}', whose fallback it is", fallbackOf));
            }
        }
    }
    return users;
}

/*===========================================================================*/
/*===========================================================================*/
// Private methods

core::error engine::detail::export_font_use::refuse(std::string detail) {
    mRefusal = std::move(detail);
    return core::make_error(engine_error::EXPORT_FAILED, *mRefusal);
}

bool engine::detail::export_font_use::is_cooked(const assets::asset_id &id) const noexcept {
    return std::binary_search(mClosure.begin(), mClosure.end(), id);
}

bool engine::detail::export_font_use::is_font(const assets::asset_id &id) const {
    const std::optional<assets::asset_type_id> type = mDatabase->type_of(id);
    if (type.has_value()) {
        return *type == assets::make_asset_type_id(text::FONT_TYPE_NAME);
    }
    return path_of(id).ends_with(text::FONT_DOCUMENT_EXTENSION);
}

std::string engine::detail::export_font_use::path_of(const assets::asset_id &id) const {
    return mDatabase->asset_path_of(id).value_or(std::string());
}

std::vector<assets::asset_id> engine::detail::export_font_use::with_parts(const assets::asset_id &id) const {
    std::vector<assets::asset_id> ids = {id};
    if (const auto parts = mParts.find(id); parts != mParts.end()) {
        ids.insert(ids.end(), parts->second.begin(), parts->second.end());
    }
    return ids;
}

std::vector<std::string> engine::detail::export_font_use::documents_naming(const assets::asset_id &id) const {
    const bool isFont = is_font(id);
    const std::vector<assets::asset_id> own = with_parts(id);
    std::vector<std::string> paths = {};
    for (const assets::asset_id &named : own) {
        for (const assets::asset_id &user : mDatabase->dependents_of(named)) {
            const bool isOwn = std::find(own.begin(), own.end(), user) != own.end();
            if (is_cooked(user) && !isOwn && !(isFont && is_font(user))) {
                paths.push_back(path_of(user));
            }
        }
    }
    std::sort(paths.begin(), paths.end());
    paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
    return paths;
}

std::vector<engine::detail::export_font_use::asset_use> engine::detail::export_font_use::direct_uses(
  const assets::asset_id &id
) const {
    std::vector<asset_use> uses = {};
    for (const std::string &path : documents_naming(id)) {
        uses.push_back({std::format("'{}'", path), {}});
    }
    if (id == mSettings.defaultFont) {
        for (const std::string &path : mDefaultDocuments) {
            uses.push_back({std::format("'{}'", path), mSettings.projectFile + " ui.default_font"});
        }
    }
    const std::vector<assets::asset_id> own = with_parts(id);
    for (const auto &[used, user] : mUses) {
        if (std::find(own.begin(), own.end(), used) != own.end()) {
            uses.push_back({user, {}});
        }
    }
    if (id == mSettings.engineFont && mHasOtherFont) {
        uses.push_back({mSettings.projectFile + " ui.engine_font_fallback", {}});
    }
    return uses;
}

std::vector<assets::asset_id> engine::detail::export_font_use::fonts_falling_back_to(const assets::asset_id &id) const {
    std::vector<assets::asset_id> found = {id};
    for (usize next = 0; next < found.size(); ++next) {
        for (const assets::asset_id &user : mDatabase->dependents_of(found[next])) {
            if (is_cooked(user) && is_font(user) && std::find(found.begin(), found.end(), user) == found.end()) {
                found.push_back(user);
            }
        }
    }
    found.erase(found.begin());
    std::sort(found.begin(), found.end(), [this](const assets::asset_id &a, const assets::asset_id &b) {
        return path_of(a) < path_of(b);
    });
    return found;
}
