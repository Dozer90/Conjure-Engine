#include "scene/scene_loader.h"

#include "scene/archive_tools.h"
#include "scene/scene_json.h"

#include "conjure/assets/assets_error.h"
#include "conjure/ecs/entity_archive.h"

#include <algorithm>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace conjure::scene::detail {

namespace {

    [[nodiscard]] std::string_view scene_loader_text_of(std::span<const std::byte> bytes) noexcept {
        return std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    }

    [[nodiscard]] core::error load_failure(const core::error &inner) {
        return core::make_error(assets::assets_error::LOAD_FAILED, inner.to_string());
    }

    /// <summary>
    /// Swaps 'archive' for a copy without the components 'componentIds' names; true when it held any. The archive
    /// was made const, so it is replaced rather than changed: dropping this reference destroys it, and the values
    /// with it, now, unless something else still shares it.
    /// </summary>
    [[nodiscard]] bool scene_loader_release(
      std::shared_ptr<const ecs::entity_archive> &archive,
      std::span<const u16> componentIds
    ) {
        if (archive == nullptr) {
            return false;
        }
        std::vector<ecs::component_id> components = {};
        components.reserve(componentIds.size());
        for (const u16 value : componentIds) {
            components.push_back(ecs::component_id{value});
        }
        std::optional<ecs::entity_archive> kept = archive->without_components(components);
        if (!kept.has_value()) {
            return false;
        }
        archive = std::make_shared<const ecs::entity_archive>(std::move(*kept));
        return true;
    }
}

/*===========================================================================*/
/*===========================================================================*/
// scene_asset_loader

scene_asset_loader::scene_asset_loader(const ecs::component_registry &registry) :
    mRegistry(&registry) {}

scene_asset_loader::~scene_asset_loader() {}

core::result<scene_document> scene_asset_loader::load_cpu_typed(
  const assets::load_context &context,
  std::span<const std::byte> payloadBytes
) const {
    // Runs on an asset job thread: keeps the component descriptions stable while the JSON is decoded
    // (01_ecs.md 2.2); a script hot reload waits for it or is refused.
    const ecs::registry_read_scope reading(*mRegistry);
    CONJURE_UNUSED(context);
    core::result<scene_document> parsed = parse_scene_text(scene_loader_text_of(payloadBytes), *mRegistry);
    if (!parsed.has_value()) {
        return load_failure(parsed.get_error());
    }
    return std::move(parsed).value();
}

core::result<scene_asset> scene_asset_loader::finalise_typed(
  const assets::finalise_context &context,
  scene_document &&intermediate
) const {
    CONJURE_UNUSED(context);
    return std::move(intermediate);
}

bool scene_asset_loader::release_component_values(
  assets::asset_payload &object,
  assets::asset_payload_stage stage,
  std::span<const u16> componentIds
) const {
    CONJURE_UNUSED(stage);
    scene_document *document = assets::payload_as<scene_document>(object);
    return document != nullptr && scene_loader_release(document->archive, componentIds);
}


/*===========================================================================*/
/*===========================================================================*/
// prefab_asset_loader

prefab_asset_loader::prefab_asset_loader(const ecs::component_registry &registry) :
    mRegistry(&registry) {}

prefab_asset_loader::~prefab_asset_loader() {}

core::result<prefab_asset> prefab_asset_loader::load_cpu_typed(
  const assets::load_context &context,
  std::span<const std::byte> payloadBytes
) const {
    // Runs on an asset job thread: keeps the component descriptions stable while the JSON is decoded
    // (01_ecs.md 2.2); a script hot reload waits for it or is refused.
    const ecs::registry_read_scope reading(*mRegistry);
    core::result<prefab_document> parsed = parse_prefab_text(scene_loader_text_of(payloadBytes), *mRegistry);
    if (!parsed.has_value()) {
        return load_failure(parsed.get_error());
    }
    prefab_asset asset = {};
    asset.name = std::move(parsed.value().name);
    asset.archive = std::move(parsed.value().archive);
    asset.id = context.id;
    const scene_component_ids ids = scene_component_ids::resolve(*mRegistry);
    asset.rootGuid = entry_guid(*asset.archive, 0, ids).value_or(core::uuid());
    asset.dependencies.assign(context.dependencies.begin(), context.dependencies.end());
    std::sort(asset.dependencies.begin(), asset.dependencies.end());
    return asset;
}

core::result<prefab_asset> prefab_asset_loader::finalise_typed(
  const assets::finalise_context &context,
  prefab_asset &&intermediate
) const {
    CONJURE_UNUSED(context);
    return std::move(intermediate);
}

bool prefab_asset_loader::release_component_values(
  assets::asset_payload &object,
  assets::asset_payload_stage stage,
  std::span<const u16> componentIds
) const {
    CONJURE_UNUSED(stage);
    prefab_asset *asset = assets::payload_as<prefab_asset>(object);
    if (asset == nullptr || !scene_loader_release(asset->archive, componentIds)) {
        return false;
    }
    // Keep this mark across failed reloads and further releases. Only a new decode supplies a complete copy.
    asset->componentValuesStripped = true;
    return true;
}
}
