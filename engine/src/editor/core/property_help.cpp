#include "editor/core/property_help.h"

#include "editor/core/import_help.h"
#include "editor/core/property_help_texts.h"

#include "conjure/assets/asset_importer.h"
#include "conjure/core/json/value.h"
#include "conjure/core/reflect/field_info.h"
#include "conjure/core/reflect/type_info.h"

#include <span>

namespace conjure::editor::help {

    namespace {
        [[nodiscard]] std::string_view find(
          std::span<const help_entry> entries,
          std::string_view owner,
          std::string_view key
        ) noexcept {
            for (const help_entry &entry : entries) {
                if (entry.key == key && entry.owner == owner) {
                    return entry.text;
                }
            }
            return {};
        }
    }

    std::string_view field_text(const core::reflect::type_info &type, const core::reflect::field_info &field) noexcept {
        const std::string_view text = find(FIELD_TEXTS, type.name, field.name);
        return text.empty() ? std::string_view(field.attributes.tooltip) : text;
    }

    std::string_view setting_text(std::string_view section, std::string_view key) noexcept {
        return find(SETTING_TEXTS, section, key);
    }

    std::string_view preference_text(std::string_view key) noexcept {
        return find(PREFERENCE_TEXTS, std::string_view(), key);
    }
}

namespace conjure::editor {

    std::string_view import_setting_help(std::string_view importer, std::string_view key) noexcept {
        return help::find(help::IMPORT_SETTING_TEXTS, importer, key);
    }

    std::string_view import_disabled_help(std::string_view importer, std::string_view key) noexcept {
        return help::find(help::IMPORT_DISABLED_TEXTS, importer, key);
    }

    std::string_view import_fact_help(std::string_view importer, std::string_view key) noexcept {
        return help::find(help::IMPORT_FACT_TEXTS, importer, key);
    }

    core::json::document describe_import_settings(const assets::asset_importer &importer) {
        const core::json::document fields = importer.describe_settings();
        core::json::document result = core::json::document::array();
        for (const auto field : fields.root()) {
            const auto key = field["key"].as_string();
            const auto text = import_setting_help(importer.id(), key);
            auto row = core::json::document::from_value(field);
            row.set("tooltip", text.empty() ? field["tooltip"].as_string() : text);
            const auto disabled = import_disabled_help(importer.id(), key);
            if (!disabled.empty() && field["onlyWhile"].is_object()) {
                auto condition = core::json::document::from_value(field["onlyWhile"]);
                condition.set("text", disabled);
                row.set("onlyWhile", condition);
            }
            result.push_back(row);
        }
        return result;
    }
}
