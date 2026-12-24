#include "conjure/text/register.h"

#include "font_family_data.h"
#include "font_importers.h"

#include "conjure/text/text_layout.h"

#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/core/error.h"

#include <format>
#include <memory>
#include <string>
#include <utility>

// The text module's asset registration (register.h): the font type with its loader, pinned tofu fallback and export
// inspector, the two never-packed source types, and the three importers.

namespace conjure::text {

    namespace {

        // What the export lists for a licence type (docs/design/19_ui_system.md 12.1.10): the copyright line and the
        // licence and NOTICE texts, the family and source only, the document's notice if any, or nothing.
        enum class register_notice_kind : u8 {
            COPYRIGHT_AND_TEXT,
            NAME_ONLY,
            NOTICE_ONLY,
            NOTHING
        };

        [[nodiscard]] register_notice_kind register_notice_rule(font_licence_type type) noexcept {
            switch (type) {
                case font_licence_type::OFL_1_1:
                case font_licence_type::APACHE_2_0:
                case font_licence_type::MIT:
                case font_licence_type::UBUNTU_FONT_1_0:
                    return register_notice_kind::COPYRIGHT_AND_TEXT;
                case font_licence_type::CC0_1_0:
                    return register_notice_kind::NAME_ONLY;
                case font_licence_type::COMMERCIAL_EMBED:
                case font_licence_type::COMMERCIAL_BAKED:
                    return register_notice_kind::NOTICE_ONLY;
                case font_licence_type::COMMERCIAL_DESKTOP:
                case font_licence_type::UNDECLARED:
                case font_licence_type::COUNT:
                    break;
            }
            return register_notice_kind::NOTHING;
        }

        // 'text' without its final line ends.
        [[nodiscard]] std::string_view register_trim_line_ends(std::string_view text) noexcept {
            while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) {
                text.remove_suffix(1);
            }
            return text;
        }

        // The family's notice (register.h states the form); empty when the licence lists nothing.
        [[nodiscard]] std::string register_family_notice(const detail::font_family_head &head, std::string_view path) {
            const register_notice_kind rule = register_notice_rule(head.licenceType);
            const std::string_view notice = register_trim_line_ends(head.notice);
            const bool listsFamily =
              rule == register_notice_kind::COPYRIGHT_AND_TEXT || rule == register_notice_kind::NAME_ONLY;
            if (!listsFamily && notice.empty()) {
                return {};
            }
            std::string text = std::format("{} ({})\n{}", head.familyName, path, display_name(head.licenceType));
            if (rule == register_notice_kind::COPYRIGHT_AND_TEXT) {
                if (!head.copyright.empty()) {
                    text += std::format("\n{}", head.copyright);
                }
                const std::string_view licenceText = register_trim_line_ends(head.licenceText);
                if (!licenceText.empty()) {
                    text += std::format("\n\n{}", licenceText);
                }
                const std::string_view noticeText = register_trim_line_ends(head.noticeText);
                if (!noticeText.empty()) {
                    text += std::format("\n\n{}", noticeText);
                }
            }
            if (!notice.empty()) {
                text += std::format("\n\n{}", notice);
            }
            return text;
        }

        [[nodiscard]] assets::asset_export_inspection register_inspect_font(
          const assets::cooked_blob &blob,
          std::string_view assetPath
        ) {
            assets::asset_export_inspection inspection = {};
            const core::result<detail::font_family_head> head = detail::decode_font_family_head(blob.payload);
            if (!head.has_value()) {
                inspection.refusal = std::format("the cooked font cannot be read: {}", head.get_error().message());
                return inspection;
            }
            if (!head.value().missingFallback.empty()) {
                inspection.refusal = std::format(
                  "its fallback '{}' is not in the project: add that font document, or take it out of 'fallback'",
                  head.value().missingFallback
                );
                return inspection;
            }
            std::string notice = register_family_notice(head.value(), assetPath);
            if (!notice.empty()) {
                inspection.notices.push_back(std::move(notice));
            }
            if (head.value().mode == font_render_mode::DYNAMIC) {
                inspection.runtimeComponents.emplace_back(FREETYPE_COMPONENT);
            }
            return inspection;
        }

        // A type whose records are sources other assets read, never loaded or packed on their own.
        [[nodiscard]] assets::asset_type_desc register_source_type(std::string_view name) {
            assets::asset_type_desc desc = {};
            desc.id = assets::make_asset_type_id(name);
            desc.name = std::string(name);
            desc.flags = assets::asset_type_flags::EXCLUDE_FROM_PACK;
            return desc;
        }
    }

    core::result<void> register_asset_types(assets::asset_type_registry &types, assets::importer_registry &importers) {
        assets::asset_type_desc font = assets::make_asset_type_desc<font_family>(
          std::make_unique<detail::font_family_loader>(),
          detail::FONT_TYPE_VERSION,
          assets::asset_type_flags::COOK_WHEN_REFERENCED | assets::asset_type_flags::PINNED_FALLBACK |
            assets::asset_type_flags::RELOAD_WITH_DEPENDENCIES
        );
        font.exportInspector = &register_inspect_font;
        CONJURE_TRY(types.register_type(std::move(font)));
        CONJURE_TRY(types.register_type(register_source_type(FONT_FILE_TYPE_NAME)));
        CONJURE_TRY(types.register_type(register_source_type(FONT_LICENCE_TYPE_NAME)));

        CONJURE_TRY(importers.register_importer(std::make_unique<detail::font_importer>()));
        CONJURE_TRY(importers.register_importer(std::make_unique<detail::font_file_importer>()));
        CONJURE_TRY(importers.register_importer(std::make_unique<detail::font_licence_importer>()));
        return core::status::success();
    }
}
