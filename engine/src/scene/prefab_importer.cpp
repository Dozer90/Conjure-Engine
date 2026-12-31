#include "scene/prefab_importer.h"

#include "scene/archive_tools.h"
#include "scene/prefab_join.h"
#include "scene/scene_json.h"

#include "conjure/scene/prefab.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/register.h"
#include "conjure/scene/scene_serializer.h"

#include "conjure/assets/assets_error.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/string_id.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/ecs/component.h"

#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace conjure::scene::detail {

namespace {

    constexpr std::array<std::string_view, 1> SCENE_EXTENSIONS = {SCENE_FILE_EXTENSION};
    constexpr std::array<std::string_view, 1> PREFAB_EXTENSIONS = {PREFAB_FILE_EXTENSION};

    [[nodiscard]] std::string_view text_of(std::span<const std::byte> bytes) noexcept {
        return std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    }

    [[nodiscard]] core::error import_failure(const assets::import_context &context, const core::error &inner) {
        return core::make_error(
          assets::assets_error::IMPORT_FAILED,
          std::format("{}: {}", context.source_path(), inner.to_string())
        );
    }

    [[nodiscard]] std::vector<std::byte> bytes_of(const std::string &text) {
        const std::byte *begin = reinterpret_cast<const std::byte *>(text.data());
        return std::vector<std::byte>(begin, begin + text.size());
    }

    [[nodiscard]] assets::import_output finish_import(
      assets::import_context &context,
      const std::vector<std::string> &unresolved,
      std::vector<assets::asset_id> dependencies,
      std::string payload,
      assets::asset_type_id type
    ) {
        for (const std::string &name : unresolved) {
            context.add_warning(std::format("unknown component '{}' preserved verbatim", name));
        }
        const auto self = std::remove(dependencies.begin(), dependencies.end(), context.primary_id());
        dependencies.erase(self, dependencies.end());

        assets::imported_asset primary = {};
        primary.displayName = std::string(core::vfs::path_utils::stem(context.source_path()));
        primary.type = type;
        primary.dependencies = std::move(dependencies);
        primary.payload = bytes_of(payload);

        assets::import_output output = {};
        output.assets.push_back(std::move(primary));
        return output;
    }

    [[nodiscard]] assets::import_output finish_import(
      assets::import_context &context,
      const ecs::entity_archive &archive,
      std::string payload,
      assets::asset_type_id type
    ) {
        return finish_import(context, unresolved_names(archive), collect_asset_refs(archive), std::move(payload), type);
    }

    /// <summary>
    /// The names of the components a version 2 file gives a part whose type the registry cannot read at the
    /// moment, sorted, each once. The key that switches a component off counts as its component.
    /// </summary>
    [[nodiscard]] std::vector<std::string> unreadable_names(
      const prefab_file &file,
      const ecs::component_registry &registry
    ) {
        std::set<std::string> names = {};
        const auto take = [&](std::string_view key) {
            const std::string_view name =
              key.ends_with(ecs::OFF_TAG_SUFFIX) ? key.substr(0, key.size() - ecs::OFF_TAG_SUFFIX.size()) : key;
            const ecs::component_id id = registry.find(core::string_id::from_hash(core::hash::fnv1a64(name)));
            if (!id.is_valid() || id.value == 0 || registry.info(id).name.view() != name ||
                !registry.is_available(id)) {
                names.emplace(name);
            }
        };
        for (const file_entity &entity : file.entities) {
            for (const auto [key, item] : entity.components.root().members()) {
                take(key);
            }
        }
        for (const file_change &change : file.changes) {
            for (const auto [key, item] : change.components.root().members()) {
                take(key);
            }
        }
        return std::vector<std::string>(names.begin(), names.end());
    }

    /// <summary>
    /// Imports the text of a file that holds prefabs, or nullopt for a text that is not version 2.
    /// </summary>
    [[nodiscard]] std::optional<core::result<assets::import_output>> import_nested(
      assets::import_context &context,
      const core::json::value &in,
      const ecs::component_registry &registry,
      prefab_file_kind kind,
      assets::asset_type_id type
    ) {
        core::result<std::optional<prefab_file>> nested = read_nested_text(in, kind, context.source_path());
        if (!nested.has_value()) {
            return core::result<assets::import_output>(import_failure(context, nested.get_error()));
        }
        if (!nested.value().has_value()) {
            return std::nullopt;
        }
        const prefab_file &file = *nested.value();
        // A file that holds itself is a circle of one. Its own id is no dependency (finish_import), so nothing
        // after this would find it: the copy would come up empty, as if the prefab were missing.
        const assets::asset_id self = context.primary_id();
        const bool holdsItself =
          std::any_of(file.instances.begin(), file.instances.end(), [&](const file_instance &instance) {
              return !self.is_null() && instance.prefab == self;
          }) ||
          std::any_of(file.changes.begin(), file.changes.end(), [&](const file_change &change) {
              return !self.is_null() && change.prefab.has_value() && *change.prefab == self;
          });
        if (holdsItself) {
            return core::result<assets::import_output>(core::make_error(
              assets::assets_error::CYCLIC_DEPENDENCY,
              "{}: the file holds a copy of itself, so it can never load. Take the instance that names {} out of "
              "the file's text",
              context.source_path(),
              self
            ));
        }
        // A value that does not read fails here, where the last good import stays in use, and not when the
        // asset is put together.
        const core::result<void> readable = check_file_values(file, registry);
        if (!readable.has_value()) {
            return core::result<assets::import_output>(import_failure(context, readable.get_error()));
        }
        core::result<std::string> written = write_prefab_file(file);
        if (!written.has_value()) {
            return core::result<assets::import_output>(import_failure(context, written.get_error()));
        }
        return core::result<assets::import_output>(finish_import(
          context,
          unreadable_names(file, registry),
          file_asset_ids(file, registry),
          std::move(written).value(),
          type
        ));
    }
}

/*===========================================================================*/
/*===========================================================================*/
// scene_importer

scene_importer::scene_importer(const ecs::component_registry &registry) :
    mRegistry(&registry) {}

scene_importer::~scene_importer() {}

std::string_view scene_importer::id() const noexcept {
    return SCENE_IMPORTER_ID;
}

u32 scene_importer::version() const noexcept {
    return VERSION;
}

std::span<const std::string_view> scene_importer::extensions() const noexcept {
    return SCENE_EXTENSIONS;
}

core::result<assets::import_output> scene_importer::import(assets::import_context &context) const {
    const core::result<core::json::document> text = core::json::document::parse(text_of(context.source_bytes()));
    if (!text.has_value()) {
        return import_failure(context, text.get_error());
    }
    const assets::asset_type_id type = assets::asset_type_traits<scene_asset>::id();
    std::optional<core::result<assets::import_output>> nested =
      import_nested(context, text.value().root(), *mRegistry, prefab_file_kind::SCENE, type);
    if (nested.has_value()) {
        return std::move(*nested);
    }
    const core::result<scene_document> parsed = scene_serializer::parse_document(text.value().root(), *mRegistry);
    if (!parsed.has_value()) {
        return import_failure(context, parsed.get_error());
    }
    core::json::writer out = {};
    const core::result<void> written = scene_serializer::write_document(parsed.value(), out);
    if (!written.has_value()) {
        return import_failure(context, written.get_error());
    }
    return finish_import(context, *parsed.value().archive, out.finish(), type);
}


/*===========================================================================*/
/*===========================================================================*/
// prefab_importer

prefab_importer::prefab_importer(const ecs::component_registry &registry) :
    mRegistry(&registry) {}

prefab_importer::~prefab_importer() {}

std::string_view prefab_importer::id() const noexcept {
    return PREFAB_IMPORTER_ID;
}

u32 prefab_importer::version() const noexcept {
    return VERSION;
}

std::span<const std::string_view> prefab_importer::extensions() const noexcept {
    return PREFAB_EXTENSIONS;
}

core::result<assets::import_output> prefab_importer::import(assets::import_context &context) const {
    const core::result<core::json::document> text = core::json::document::parse(text_of(context.source_bytes()));
    if (!text.has_value()) {
        return import_failure(context, text.get_error());
    }
    const assets::asset_type_id type = assets::asset_type_traits<prefab_asset>::id();
    std::optional<core::result<assets::import_output>> nested =
      import_nested(context, text.value().root(), *mRegistry, prefab_file_kind::PREFAB, type);
    if (nested.has_value()) {
        return std::move(*nested);
    }
    const core::result<prefab_document> parsed = scene_serializer::parse_prefab(text.value().root(), *mRegistry);
    if (!parsed.has_value()) {
        return import_failure(context, parsed.get_error());
    }
    core::json::writer out = {};
    const core::result<void> written = scene_serializer::write_prefab(parsed.value(), out);
    if (!written.has_value()) {
        return import_failure(context, written.get_error());
    }
    return finish_import(context, *parsed.value().archive, out.finish(), type);
}
}
