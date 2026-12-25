#include "editor/core/property_help.h"

#include "editor/core/property_help_texts.h"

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
}
