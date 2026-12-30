#include "ui_assets.h"
#include "conjure/ui/register.h"
#include "conjure/ui/ui_registry.h"

#include "model/document.h"
#include "model/json_reader.h"
#include "model/program.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/error.h"
#include "conjure/core/hash.h"
#include "conjure/core/vfs/path_utils.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

// The importers (ui_assets.h). All are deterministic: the output depends only on the source text and the project's
// asset paths.

namespace conjure::ui::detail {

    namespace {

        constexpr std::array<std::string_view, 1> IMPORTER_DOCUMENT_EXTENSIONS = {UI_DOCUMENT_EXTENSION};
        constexpr std::array<std::string_view, 1> IMPORTER_REGISTRY_EXTENSIONS = {UI_REGISTRY_EXTENSION};
        constexpr std::array<std::string_view, 1> IMPORTER_CONTRACTS_EXTENSIONS = {UI_CONTRACTS_EXTENSION};

        [[nodiscard]] std::string_view importer_text_of(std::span<const std::byte> bytes) noexcept {
            return std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size());
        }

        void importer_write_u32(std::vector<std::byte> &bytes, u32 value) {
            for (u32 shift = 0; shift < 32; shift += 8) {
                bytes.push_back(static_cast<std::byte>((value >> shift) & 0xFFu));
            }
        }

        void importer_write_u64(std::vector<std::byte> &bytes, u64 value) {
            importer_write_u32(bytes, static_cast<u32>(value & 0xFFFFFFFFull));
            importer_write_u32(bytes, static_cast<u32>(value >> 32));
        }

        // The line of a registration's "asset" member, for a diagnostic the parsed registry cannot place.
        [[nodiscard]] u32 importer_registry_asset_line(json_reader &reader, usize index) noexcept {
            yyjson_val *root = reader.root();
            yyjson_val *instances = root != nullptr ? yyjson_obj_get(root, "instances") : nullptr;
            yyjson_val *entry = instances != nullptr ? yyjson_arr_get(instances, index) : nullptr;
            if (entry == nullptr || !yyjson_is_obj(entry)) {
                return 0;
            }
            yyjson_obj_iter iterator = yyjson_obj_iter_with(entry);
            yyjson_val *key = nullptr;
            while ((key = yyjson_obj_iter_next(&iterator)) != nullptr) {
                if (yyjson_equals_str(key, "asset")) {
                    return reader.line_of(key, 0);
                }
            }
            return 0;
        }
    }

    std::string_view ui_document_importer::id() const noexcept {
        return UI_DOCUMENT_IMPORTER_ID;
    }

    u32 ui_document_importer::version() const noexcept {
        return UI_DOCUMENT_IMPORTER_VERSION;
    }

    std::span<const std::string_view> ui_document_importer::extensions() const noexcept {
        return IMPORTER_DOCUMENT_EXTENSIONS;
    }

    core::result<assets::import_output> ui_document_importer::import(assets::import_context &context) const {
        const std::string_view sourcePath = context.source_path();
        std::vector<ui_diagnostic> diagnostics = {};
        // A base is a side file: a change of it imports this document again.
        const document_source bases = [&context](std::string_view path) -> core::result<std::string> {
            // Read first, so that a base that is not there yet is waited for.
            CONJURE_TRY_ASSIGN(const std::vector<std::byte> bytes, context.read_side_file(path));
            if (!context.find_asset_by_path(path).has_value()) {
                // Windows opens it in any letter case, and then no change of it would be noticed.
                return core::make_error(core::error_code::NOT_FOUND, "no asset has this path; its letter case counts");
            }
            return std::string(importer_text_of(bytes));
        };
        core::result<parsed_document> parsed = parse_document(
          importer_text_of(context.source_bytes()),
          sourcePath,
          diagnostics,
          bases
        );
        if (!parsed.has_value()) {
            return std::move(parsed).get_error();
        }
        CONJURE_TRY(check_supported(parsed.value(), sourcePath, diagnostics));
        for (const ui_diagnostic &warning : parsed.value().warnings) {
            // One in a base's text names its file; the report names this document's.
            const std::string file =
              warning.file.empty() || warning.file == sourcePath ? std::string() : warning.file + ":";
            context.add_warning(
              std::format("{}{}: {} at '{}': {}", file, warning.line, warning.code, warning.pointer, warning.message)
            );
        }
        const asset_resolver resolver = [&context](std::string_view path) { return context.find_asset_by_path(path); };
        core::result<ui_program> resolved = resolve_document(
          std::move(parsed).value(),
          resolver,
          sourcePath,
          diagnostics
        );
        if (!resolved.has_value()) {
            return std::move(resolved).get_error();
        }
        ui_program program = std::move(resolved).value();

        assets::imported_asset primary = {};
        primary.displayName = program.contract.name;
        primary.type = assets::asset_type_traits<ui_document>::id();
        // A document naming itself (an image path to its own file) is no dependency of itself, in the asset or in
        // the cooked program.
        const auto is_self = [self = context.primary_id()](const core::uuid &dependency) { return dependency == self; };
        std::erase_if(program.dependencies, is_self);
        primary.dependencies = program.dependencies;
        primary.payload = encode_program(program);

        assets::import_output output = {};
        output.assets.push_back(std::move(primary));
        return output;
    }

    std::string_view ui_registry_importer::id() const noexcept {
        return UI_REGISTRY_IMPORTER_ID;
    }

    u32 ui_registry_importer::version() const noexcept {
        return UI_REGISTRY_IMPORTER_VERSION;
    }

    std::span<const std::string_view> ui_registry_importer::extensions() const noexcept {
        return IMPORTER_REGISTRY_EXTENSIONS;
    }

    core::result<assets::import_output> ui_registry_importer::import(assets::import_context &context) const {
        const std::string_view sourcePath = context.source_path();
        const std::string_view text = importer_text_of(context.source_bytes());
        std::vector<ui_diagnostic> diagnostics = {};
        core::result<registry_document> parsed = parse_registry_document(text, diagnostics, sourcePath);
        if (!parsed.has_value()) {
            return std::move(parsed).get_error();
        }

        registry_asset registry = {};
        registry.startScreen = std::move(parsed.value().startScreen);
        // Read again only to place a missing document's diagnostic, once, the first time one is missing.
        std::vector<ui_diagnostic> lineDiagnostics = {};
        std::optional<json_reader> lineReader = std::nullopt;
        for (usize index = 0; index < parsed.value().instances.size(); ++index) {
            const registry_entry &entry = parsed.value().instances[index];
            const std::optional<assets::asset_id> document = context.find_asset_by_path(entry.asset);
            if (!document || document->is_null()) {
                if (!lineReader) {
                    lineReader.emplace(text, sourcePath, lineDiagnostics);
                }
                diagnostics.push_back(ui_diagnostic{
                  .code = "UI_ASSET_NOT_FOUND",
                  .file = std::string(sourcePath),
                  .pointer = std::format("/instances/{}/asset", index),
                  .line = importer_registry_asset_line(*lineReader, index),
                  .message = std::format("no asset has the path '{}'", entry.asset),
                });
                continue;
            }
            registry.instances.push_back(registry_instance{
              .name = entry.name,
              .document = *document,
              .create = entry.create,
            });
        }
        if (!diagnostics.empty()) {
            return document_error(diagnostics);
        }

        assets::imported_asset primary = {};
        primary.displayName = std::string(core::vfs::path_utils::stem(sourcePath));
        primary.type = assets::asset_type_traits<registry_asset>::id();
        for (const registry_instance &instance : registry.instances) {
            if (instance.document != context.primary_id()) {
                primary.dependencies.push_back(instance.document);
            }
        }
        std::sort(primary.dependencies.begin(), primary.dependencies.end());
        primary.dependencies.erase(
          std::unique(primary.dependencies.begin(), primary.dependencies.end()),
          primary.dependencies.end()
        );
        primary.payload = encode_registry(registry);

        assets::import_output output = {};
        output.assets.push_back(std::move(primary));
        return output;
    }

    std::vector<std::byte> encode_registry(const registry_asset &registry) {
        std::vector<std::byte> bytes = {};
        importer_write_u32(bytes, UI_REGISTRY_COOKED_MAGIC);
        importer_write_u32(bytes, registry.startScreen.empty() ? UI_REGISTRY_COOKED_VERSION : UI_REGISTRY_WITH_START);
        importer_write_u32(bytes, static_cast<u32>(registry.instances.size()));
        for (const registry_instance &instance : registry.instances) {
            importer_write_u32(bytes, static_cast<u32>(instance.name.size()));
            for (const char character : instance.name) {
                bytes.push_back(static_cast<std::byte>(character));
            }
            importer_write_u64(bytes, instance.document.high());
            importer_write_u64(bytes, instance.document.low());
            bytes.push_back(static_cast<std::byte>(instance.create));
        }
        if (!registry.startScreen.empty()) {
            importer_write_u32(bytes, static_cast<u32>(registry.startScreen.size()));
            for (const char character : registry.startScreen) {
                bytes.push_back(static_cast<std::byte>(character));
            }
        }
        return bytes;
    }

    std::string_view ui_contracts_importer::id() const noexcept {
        return UI_CONTRACTS_IMPORTER_ID;
    }

    u32 ui_contracts_importer::version() const noexcept {
        return UI_CONTRACTS_IMPORTER_VERSION;
    }

    std::span<const std::string_view> ui_contracts_importer::extensions() const noexcept {
        return IMPORTER_CONTRACTS_EXTENSIONS;
    }

    bool ui_contracts_importer::never_packed() const noexcept {
        return true;
    }

    core::result<assets::import_output> ui_contracts_importer::import(assets::import_context &context) const {
        const std::string hash = std::format("{:016x}", core::hash::fnv1a64(context.source_bytes()));
        const std::span<const std::byte> payload = std::as_bytes(std::span<const char>(hash));
        assets::imported_asset primary = {};
        primary.displayName = std::string(core::vfs::path_utils::stem(context.source_path()));
        primary.type = assets::make_asset_type_id(UI_CONTRACTS_TYPE_NAME);
        primary.payload.assign(payload.begin(), payload.end());

        assets::import_output output = {};
        output.assets.push_back(std::move(primary));
        return output;
    }
}
