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
#include <utility>

using namespace conjure;
using namespace conjure::engine;

namespace {

    /// <summary>
    /// What a text node is called in an export's messages: "node 'Score' of 'assets://ui/hud.ui.json'", or its id
    /// when it has no name.
    /// </summary>
    [[nodiscard]] std::string export_node_text(const ui::text_node &node, std::string_view documentPath) {
        if (node.name.empty()) {
            return std::format("node {} of '{}'", node.nodeId, documentPath);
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
    mDefaultUser.clear();
    mDefaultDocuments.clear();
    mHasOtherFont = false;
    std::string noFont = {};
    for (const assets::asset_id &id : closure) {
        const std::optional<assets::asset_record> record = mDatabase->find(id);
        if (!record.has_value()) {
            continue;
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
            if (node.source != ui::text_family_source::NONE) {
                continue;
            }
            if (mSettings.defaultFont.is_null()) {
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
          "UI_NO_FONT: text with no font in {}; set a font on the node, or name a font document in project.json "
          "ui.default_font",
          noFont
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

std::string engine::detail::export_font_use::reason_for(const assets::asset_id &id) const {
    // What a document names itself stays in the game whatever changes in the uses below.
    if (!is_cooked(id) || !is_font(id) || !documents_naming(id).empty()) {
        return {};
    }
    if (id == mSettings.defaultFont && !mDefaultUser.empty()) {
        return std::format("it is the default font of {} (project.json ui.default_font)", mDefaultUser);
    }
    // Of the fonts that reach it, the one text draws with: the font between them is only a step of its chain.
    const std::vector<assets::asset_id> reaching = fonts_falling_back_to(id);
    if (!reaching.empty()) {
        const auto drawsText = [this](const assets::asset_id &font) {
            return !documents_naming(font).empty() || (font == mSettings.defaultFont && !mDefaultUser.empty());
        };
        const auto primary = std::find_if(reaching.begin(), reaching.end(), drawsText);
        const assets::asset_id &named = primary != reaching.end() ? *primary : reaching.front();
        return std::format("it is a fallback of '{}'", path_of(named));
    }
    if (id == mSettings.engineFont && mHasOtherFont) {
        return "project.json ui.engine_font_fallback is true";
    }
    return {};
}

std::vector<std::string> engine::detail::export_font_use::users_of(const assets::asset_id &id) const {
    std::vector<std::string> users = {};
    std::vector<std::string> named = {};
    const auto add = [&users, &named](const std::string &path, std::string_view through) {
        if (std::find(named.begin(), named.end(), path) == named.end()) {
            named.push_back(path);
            users.push_back(std::format("'{}'{}", path, through));
        }
    };
    for (const std::string &path : documents_naming(id)) {
        add(path, "");
    }
    if (!is_font(id)) {
        return users;
    }
    if (id == mSettings.defaultFont) {
        for (const std::string &path : mDefaultDocuments) {
            add(path, " through project.json ui.default_font");
        }
    }
    for (const assets::asset_id &font : fonts_falling_back_to(id)) {
        const std::string fontPath = path_of(font);
        const std::string through = std::format(" through the fallback of '{}'", fontPath);
        const std::vector<std::string> documents = documents_naming(font);
        for (const std::string &path : documents) {
            add(path, through);
        }
        const bool isDefault = font == mSettings.defaultFont && !mDefaultDocuments.empty();
        if (isDefault) {
            for (const std::string &path : mDefaultDocuments) {
                add(path, through);
            }
        }
        // Nothing the analysis knows draws with it, so the font itself is the answer: always_include names it, say.
        if (documents.empty() && !isDefault && fonts_falling_back_to(font).empty()) {
            add(fontPath, ", whose fallback it is");
        }
    }
    if (id == mSettings.engineFont && mHasOtherFont) {
        users.emplace_back("project.json ui.engine_font_fallback");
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

std::vector<std::string> engine::detail::export_font_use::documents_naming(const assets::asset_id &id) const {
    const bool isFont = is_font(id);
    std::vector<std::string> paths = {};
    for (const assets::asset_id &user : mDatabase->dependents_of(id)) {
        if (is_cooked(user) && !(isFont && is_font(user))) {
            paths.push_back(path_of(user));
        }
    }
    std::sort(paths.begin(), paths.end());
    return paths;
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
