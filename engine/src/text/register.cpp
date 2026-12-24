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

        // What a licence type lets a game ship of a font: its baked glyphs and its font program, the glyphs alone, or
        // nothing.
        enum class register_ship_kind : u8 {
            GLYPHS_AND_PROGRAM,
            GLYPHS_ONLY,
            NOTHING
        };

        // A licence type's row of 12.1.10's table.
        struct register_licence_rule {
            register_ship_kind ships = register_ship_kind::NOTHING;
            register_notice_kind notice = register_notice_kind::NOTHING;
        };

        [[nodiscard]] register_licence_rule register_rule_of(font_licence_type type) noexcept {
            switch (type) {
                case font_licence_type::OFL_1_1:
                case font_licence_type::APACHE_2_0:
                case font_licence_type::MIT:
                case font_licence_type::UBUNTU_FONT_1_0:
                    return {register_ship_kind::GLYPHS_AND_PROGRAM, register_notice_kind::COPYRIGHT_AND_TEXT};
                case font_licence_type::CC0_1_0:
                    return {register_ship_kind::GLYPHS_AND_PROGRAM, register_notice_kind::NAME_ONLY};
                case font_licence_type::COMMERCIAL_EMBED:
                    return {register_ship_kind::GLYPHS_AND_PROGRAM, register_notice_kind::NOTICE_ONLY};
                case font_licence_type::COMMERCIAL_BAKED:
                    return {register_ship_kind::GLYPHS_ONLY, register_notice_kind::NOTICE_ONLY};
                case font_licence_type::COMMERCIAL_DESKTOP:
                case font_licence_type::UNDECLARED:
                case font_licence_type::COUNT:
                    break;
            }
            return {};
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
            const register_notice_kind rule = register_rule_of(head.licenceType).notice;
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

        // Why an export must not ship the family, each reason with its fix (12.1.10, 12.1.16), joined with "; "; empty
        // when it may. The cook names the font document before it.
        [[nodiscard]] std::string register_family_refusal(const detail::font_family_head &head) {
            std::string reasons = {};
            const auto refuse = [&reasons](std::string_view reason) {
                reasons += reasons.empty() ? "" : "; ";
                reasons += reason;
            };
            const register_licence_rule rule = register_rule_of(head.licenceType);
            const std::string_view licence = display_name(head.licenceType);
            if (head.licenceType == font_licence_type::UNDECLARED) {
                refuse("its licence is not declared: set 'licence.type' in the font document");
            } else if (rule.ships == register_ship_kind::NOTHING) {
                refuse(std::format(
                  "its licence ({}) does not let a game ship the font: use another font, or set 'licence.type' to the "
                  "licence the game has",
                  licence
                ));
            } else if (rule.ships == register_ship_kind::GLYPHS_ONLY && head.mode == font_render_mode::DYNAMIC) {
                refuse(std::format(
                  "its licence ({}) does not let a game ship the font file, which a DYNAMIC font does: set "
                  "'render.mode' to RASTER or SDF",
                  licence
                ));
            }
            if (rule.notice == register_notice_kind::COPYRIGHT_AND_TEXT) {
                if (register_trim_line_ends(head.licenceText).empty()) {
                    refuse(std::format(
                      "its licence ({}) goes with the game, and the export has no text of it: set 'licence.file' to a "
                      "text file that holds it",
                      licence
                    ));
                }
                if (head.noticeFileUnread) {
                    refuse(
                      "the NOTICE file its licence names cannot be read: put the file back, or correct "
                      "'licence.noticeFile'"
                    );
                }
            }
            if (!head.missingFallback.empty()) {
                refuse(std::format(
                  "its fallback '{}' is not in the project: add that font document, or take it out of 'fallback'",
                  head.missingFallback
                ));
            }
            return reasons;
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
            inspection.refusal = register_family_refusal(head.value());
            if (!inspection.refusal.empty()) {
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

    core::result<void> register_asset_types(
      assets::asset_type_registry &types,
      assets::importer_registry &importers,
      core::jobs::job_system *jobs
    ) {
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

        CONJURE_TRY(importers.register_importer(std::make_unique<detail::font_importer>(jobs)));
        CONJURE_TRY(importers.register_importer(std::make_unique<detail::font_file_importer>()));
        CONJURE_TRY(importers.register_importer(std::make_unique<detail::font_licence_importer>()));
        return core::status::success();
    }
}
