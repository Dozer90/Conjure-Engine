#include "conjure/scripting/script_assets.h"

#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/error.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/types.h"
#include "conjure/core/vfs/path_utils.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>

// The script source type and its importer (script_assets.h).

namespace conjure::scripting {

    namespace {

        constexpr u32 SCRIPT_SOURCE_IMPORTER_VERSION = 1;
        constexpr std::array<std::string_view, 1> SCRIPT_SOURCE_EXTENSIONS = {SCRIPT_SOURCE_EXTENSION};

        // The lines of a text as an editor counts them: its line ends, and a last line that has none.
        [[nodiscard]] u64 script_line_count(std::span<const std::byte> source) noexcept {
            constexpr std::byte LINE_END = static_cast<std::byte>('\n');
            const u64 ends = static_cast<u64>(std::count(source.begin(), source.end(), LINE_END));
            return source.empty() || source.back() == LINE_END ? ends : ends + 1;
        }

        class script_source_importer final : public assets::asset_importer {
            public:
                [[nodiscard]] std::string_view id() const noexcept override {
                    return SCRIPT_SOURCE_IMPORTER_ID;
                }

                [[nodiscard]] u32 version() const noexcept override {
                    return SCRIPT_SOURCE_IMPORTER_VERSION;
                }

                [[nodiscard]] std::span<const std::string_view> extensions() const noexcept override {
                    return SCRIPT_SOURCE_EXTENSIONS;
                }

                [[nodiscard]] bool never_packed() const noexcept override {
                    return true;
                }

                [[nodiscard]] core::result<assets::import_output> import(
                  assets::import_context &context
                ) const override {
                    const std::span<const std::byte> source = context.source_bytes();
                    core::json::document facts = core::json::document::object();
                    facts.set("hash", std::format("{:016x}", core::hash::fnv1a64(source)));
                    facts.set("lines", script_line_count(source));
                    const std::string text = facts.to_canonical_string();
                    const std::span<const std::byte> payload = std::as_bytes(std::span<const char>(text));

                    assets::imported_asset script = {};
                    script.displayName = std::string(core::vfs::path_utils::stem(context.source_path()));
                    script.type = assets::make_asset_type_id(SCRIPT_SOURCE_TYPE_NAME);
                    script.payload.assign(payload.begin(), payload.end());

                    assets::import_output output = {};
                    output.assets.push_back(std::move(script));
                    return output;
                }
        };
    }

    core::result<void> register_asset_types(assets::asset_type_registry &types, assets::importer_registry &importers) {
        assets::asset_type_desc script = {};
        script.id = assets::make_asset_type_id(SCRIPT_SOURCE_TYPE_NAME);
        script.name = std::string(SCRIPT_SOURCE_TYPE_NAME);
        script.flags = assets::asset_type_flags::EXCLUDE_FROM_PACK;
        CONJURE_TRY(types.register_type(std::move(script)));
        CONJURE_TRY(importers.register_importer(std::make_unique<script_source_importer>()));
        return core::status::success();
    }
}
