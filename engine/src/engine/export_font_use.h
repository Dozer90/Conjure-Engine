#pragma once

#include "conjure/assets/asset_types.h"
#include "conjure/core/result.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Which fonts an export cooks beyond those its content names, and why it cooks each (docs/design/19_ui_system.md 12.8,
// 12.1.10, 12.1.16). A document that names a font has it as a dependency; the two fonts project.json can add have no
// such edge, so the export asks here.

namespace conjure::assets {
    class asset_cache;
    class asset_database;
}

namespace conjure::engine::detail {

    /// <summary>
    /// The fonts the "ui" section of project.json names, each null when it names none.
    /// </summary>
    struct export_font_settings {
        assets::asset_id defaultFont = {};      // ui.default_font
        assets::asset_id engineFont = {};       // the engine font while ui.engine_font_fallback is true
    };

    /// <summary>
    /// The font-use analysis of an export's cook, the part of its extendRoots that follows text. A text node of a
    /// cooked UI document that names no family uses the default font, so that family joins the cook only when such a
    /// node exists; with no default, such a node refuses the export (UI_NO_FONT) naming its document, its node and the
    /// fix. The engine font of ui.engine_font_fallback joins only when the cook holds another font: with no text there
    /// is nothing to fall back from. The answers below are about the closure of the last extend().
    /// </summary>
    class export_font_use {
        private:
            const assets::asset_database *mDatabase = nullptr;
            const assets::asset_cache *mCache = nullptr;
            export_font_settings mSettings = {};
            std::optional<std::string> mRefusal = {};           // what extend() failed with
            std::vector<assets::asset_id> mClosure = {};        // sorted
            std::string mDefaultUser = {};                      // the first node that uses the default
            std::vector<std::string> mDefaultDocuments = {};    // the paths of the documents with such a node, sorted
            bool mHasOtherFont = false;                         // a font that is not the engine font is cooked

        public:
            export_font_use(
              const assets::asset_database &database,
              const assets::asset_cache &cache,
              const export_font_settings &settings
            ) noexcept;

        public:
            /// <summary>
            /// The default family and the engine font when 'closure' (sorted) uses them. Fails with EXPORT_FAILED for
            /// text with no font and for a cooked document that cannot be read; refusal() then holds the message.
            /// </summary>
            [[nodiscard]] core::result<std::vector<assets::asset_id>> extend(std::span<const assets::asset_id> closure);

            /// <summary>
            /// What extend() refused the cook for; none when it did not.
            /// </summary>
            [[nodiscard]] const std::optional<std::string> &refusal() const noexcept {
                return mRefusal;
            }

            /// <summary>
            /// Whether the cook holds the default family, so the exported project.json may name it.
            /// </summary>
            [[nodiscard]] bool default_cooked() const noexcept;

            /// <summary>
            /// Whether the cook holds the engine font for ui.engine_font_fallback, so the exported project.json may
            /// turn it on.
            /// </summary>
            [[nodiscard]] bool engine_fallback_cooked() const noexcept;

            /// <summary>
            /// The first text node, in uuid order of its document, that uses the default family ("node 'Score' of
            /// 'assets://ui/hud.ui.json'"); empty when none does.
            /// </summary>
            [[nodiscard]] const std::string &default_user() const noexcept {
                return mDefaultUser;
            }

            /// <summary>
            /// The first use of the cooked font 'id' that no document names itself: the text of the default font, the
            /// font whose fallback chain reaches it, or ui.engine_font_fallback ("it is a fallback of
            /// 'assets://fonts/hud.font.json'"). Empty for any other asset.
            /// </summary>
            [[nodiscard]] std::string reason_for(const assets::asset_id &id) const;

            /// <summary>
            /// What makes the cook hold the asset 'id': the assets of the closure that name it, and for a font the
            /// documents that use it through ui.default_font or another font's fallback chain and
            /// ui.engine_font_fallback. Each asset is named once, the direct uses first; empty when nothing uses it.
            /// </summary>
            [[nodiscard]] std::vector<std::string> users_of(const assets::asset_id &id) const;

        private:
            [[nodiscard]] core::error refuse(std::string detail);
            [[nodiscard]] bool is_cooked(const assets::asset_id &id) const noexcept;

            /// <summary>
            /// Whether 'id' is a font document; one that was never imported has no type and is known by its name.
            /// </summary>
            [[nodiscard]] bool is_font(const assets::asset_id &id) const;
            [[nodiscard]] std::string path_of(const assets::asset_id &id) const;

            /// <summary>
            /// The paths of the cooked assets that name 'id' as a dependency, sorted; for a font without the fonts,
            /// which name it as a fallback.
            /// </summary>
            [[nodiscard]] std::vector<std::string> documents_naming(const assets::asset_id &id) const;

            /// <summary>
            /// The cooked fonts whose fallback chains reach the font 'id', sorted by path.
            /// </summary>
            [[nodiscard]] std::vector<assets::asset_id> fonts_falling_back_to(const assets::asset_id &id) const;
    };
}
