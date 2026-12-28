#pragma once

#include "conjure/assets/asset_types.h"
#include "conjure/core/result.h"

#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

// Which fonts an export cooks beyond those its content names, and why it cooks each asset it says something about
// (docs/design/19_ui_system.md 12.8, 12.1.10, 12.1.15, 12.1.16). A document that names a font has it as a dependency;
// the two fonts project.json can add have no such edge, so the export asks here.

namespace conjure::assets {
    class asset_cache;
    class asset_database;
}

namespace conjure::engine::detail {

    /// <summary>
    /// The fonts the "ui" section of project.json names, each null when it names none.
    /// </summary>
    struct export_font_settings {
        std::string projectFile = {};
        assets::asset_id defaultFont = {};      // ui.default_font
        assets::asset_id engineFont = {};       // the engine font while ui.engine_font_fallback is true
    };

    /// <summary>
    /// The font-use analysis of an export's cook, the part of its extendRoots that follows text. A text node of a
    /// cooked UI document that names no family uses the default font, so that family joins the cook only when such a
    /// node exists; with no default, such a node refuses the export (UI_NO_FONT) naming its document, its node and the
    /// fix. A bound family can use the default if available but does not require one. The engine font of
    /// ui.engine_font_fallback joins only when the cook holds another font: with no text there
    /// is nothing to fall back from. The answers below are about the closure of the last extend().
    /// </summary>
    class export_font_use {
        private:
            const assets::asset_database *mDatabase = nullptr;
            const assets::asset_cache *mCache = nullptr;
            export_font_settings mSettings = {};
            std::optional<std::string> mRefusal = {};           // what extend() failed with
            std::vector<assets::asset_id> mClosure = {};        // sorted
            std::map<assets::asset_id, std::vector<assets::asset_id>> mParts = {};      // of the closure, by primary
            std::string mDefaultUser = {};                      // the first node that uses the default
            std::vector<std::string> mDefaultDocuments = {};    // the paths of the documents with such a node, sorted
            std::map<assets::asset_id, std::string> mNodes = {};    // the first text node that names each font
            bool mHasOtherFont = false;                         // a font that is not the engine font is cooked
            // What else names an asset (add_use), in the order it was told.
            std::vector<std::pair<assets::asset_id, std::string>> mUses = {};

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
            /// Tells what names the asset 'id' and is no dependency of a cooked asset: a key of project.json
            /// ("project.json assets.always_include"), or the script field that holds it.
            /// </summary>
            void add_use(const assets::asset_id &id, std::string user);

            /// <summary>
            /// The engine's own fonts the cook holds, in uuid order.
            /// </summary>
            [[nodiscard]] std::vector<assets::asset_id> cooked_engine_fonts() const;

            /// <summary>
            /// The first text node, other cooked asset or add_use() that names the font 'id' itself, as the end of
            /// "... because" ("node 'Score' of 'assets://ui/hud.ui.json' names it"); empty when none does.
            /// </summary>
            [[nodiscard]] std::string named_by(const assets::asset_id &id) const;

            /// <summary>
            /// The first use found of the cooked font 'id', as the end of "... because": named_by(), since the font
            /// stays in the game with that whatever changes in the others, then the text of the default font, the font
            /// whose fallback chain reaches it, or ui.engine_font_fallback ("it is a fallback of
            /// 'assets://fonts/hud.font.json'"). Empty for an asset that is no font.
            /// </summary>
            [[nodiscard]] std::string reason_for(const assets::asset_id &id) const;

            /// <summary>
            /// What makes the cook hold the asset 'id': the assets of the closure that name it or, for a primary, one
            /// of its parts (a scene names the meshes of a model), and the add_use()s; for a font also the documents
            /// that use it through ui.default_font, everything that uses a font whose fallback chain reaches it, and
            /// ui.engine_font_fallback. Each user is named once, the direct ones first. The startup scene, a module's
            /// content and the assets of a project with no startup scene are cooked as such: with no other use, they
            /// have none here.
            /// </summary>
            [[nodiscard]] std::vector<std::string> users_of(const assets::asset_id &id) const;

        private:
            /// <summary>
            /// Something that uses an asset, and the project.json key it does so through; empty for none.
            /// </summary>
            struct asset_use {
                std::string user = {};
                std::string key = {};
            };

        private:
            [[nodiscard]] core::error refuse(std::string detail);
            [[nodiscard]] bool is_cooked(const assets::asset_id &id) const noexcept;

            /// <summary>
            /// Whether 'id' is a font document; one that was never imported has no type and is known by its name.
            /// </summary>
            [[nodiscard]] bool is_font(const assets::asset_id &id) const;
            [[nodiscard]] std::string path_of(const assets::asset_id &id) const;

            /// <summary>
            /// 'id' and, for a primary, its cooked parts: what other assets name when they use the file.
            /// </summary>
            [[nodiscard]] std::vector<assets::asset_id> with_parts(const assets::asset_id &id) const;

            /// <summary>
            /// The paths of the cooked assets that name 'id' or a part of it as a dependency, sorted, without its own
            /// parts; for a font without the fonts, which name it as a fallback.
            /// </summary>
            [[nodiscard]] std::vector<std::string> documents_naming(const assets::asset_id &id) const;

            /// <summary>
            /// The uses of 'id' but those through another font's fallback chain.
            /// </summary>
            [[nodiscard]] std::vector<asset_use> direct_uses(const assets::asset_id &id) const;

            /// <summary>
            /// The cooked fonts whose fallback chains reach the font 'id', sorted by path.
            /// </summary>
            [[nodiscard]] std::vector<assets::asset_id> fonts_falling_back_to(const assets::asset_id &id) const;
    };
}
