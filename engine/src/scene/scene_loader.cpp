#include "scene/scene_loader.h"

#include "scene/archive_tools.h"
#include "scene/prefab_join.h"
#include "scene/prefab_ties.h"
#include "scene/scene_json.h"

#include "conjure/scene/log_category.h"
#include "conjure/scene/scene_error.h"

#include "conjure/assets/asset_ref.h"
#include "conjure/assets/assets_error.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/ecs/entity_archive.h"

#include <algorithm>
#include <format>
#include <memory>
#include <optional>
#include <string>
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

    [[nodiscard]] core::error finalise_failure(const core::error &inner) {
        return core::make_error(assets::assets_error::FINALISE_FAILED, inner.to_string());
    }

    /// <summary>
    /// The prefabs a file is joined with: its dependencies, each loaded or failed by the time finalise runs, and
    /// the prefabs inside those, at any depth. A file names only the prefabs it holds itself, but a path in it
    /// goes through the ones inside them (the rim of the wheel of the car), and the join asks for each on the way.
    /// </summary>
    struct loaded_prefabs {
        std::span<const assets::asset_handle> handles = {};
        bool incomplete = false;                           // one of them lost values when a module unloaded

        [[nodiscard]] static std::shared_ptr<const joined_tree> find(void *user, const assets::asset_id &prefab) {
            loaded_prefabs &from = *static_cast<loaded_prefabs *>(user);
            constexpr assets::asset_type_id PREFAB = assets::asset_type_traits<prefab_asset>::id();
            std::vector<const prefab_asset *> open = {};
            for (const assets::asset_handle &handle : from.handles) {
                if (handle.type() != PREFAB) {
                    continue;
                }
                const prefab_asset *asset = handle.get<prefab_asset>();
                if (handle.id() != prefab) {
                    if (asset != nullptr) {
                        open.push_back(asset);
                    }
                    continue;
                }
                if (asset == nullptr) {
                    return nullptr;
                }
                from.incomplete = from.incomplete || asset->componentValuesStripped;
                return asset->tree;
            }
            // Not held by the file itself: one inside a prefab it holds. Two prefabs can name each other for a
            // while (one loaded while the other had failed), so each is looked at once. Only the names of such a
            // prefab are used here. Its values came with the prefab that holds it, which says itself whether it
            // is whole.
            std::vector<assets::asset_id> seen = {};
            while (!open.empty()) {
                const prefab_asset *outer = open.back();
                open.pop_back();
                for (const assets::asset_ref<prefab_asset> &inner : outer->joinedWith) {
                    if (std::find(seen.begin(), seen.end(), inner.id()) != seen.end()) {
                        continue;
                    }
                    seen.push_back(inner.id());
                    const prefab_asset *asset = inner.get();
                    if (inner.id() == prefab) {
                        return asset != nullptr ? asset->tree : nullptr;
                    }
                    if (asset != nullptr) {
                        open.push_back(asset);
                    }
                }
            }
            return nullptr;
        }
    };

    /// <summary>
    /// Tells the manager what the join found, when the manager asked.
    /// </summary>
    void note_join(const assets::finalise_context &context, const joined_file &joined) {
        if (context.notes == nullptr) {
            return;
        }
        context.notes->tookStrippedValues = joined.incomplete;
        context.notes->reportedMissing = joined.missing;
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

core::result<joined_file> join_with(
  const prefab_file &file,
  const prefab_lookup &prefabs,
  const ecs::component_registry &registry
) {
    const std::string_view kind = file.kind == prefab_file_kind::SCENE ? "scene" : "prefab";
    CONJURE_TRY_ASSIGN(join_result joined, join(file, prefabs, registry));
    if (!joined.missing.empty()) {
        CONJURE_LOG_WARN(
          LOG_SCENE,
          "{} '{}': {} prefab(s) it holds are missing or failed to load, the first is {}. Their copies are empty "
          "until the prefab is back",
          kind,
          file.name,
          joined.missing.size(),
          joined.missing.front()
        );
    }
    const scene_component_ids ids = scene_component_ids::resolve(registry);
    ecs::entity_archive tied = tied_archive(joined.tree, registry);
    repair_rotations(tied, ids, kind, file.name);
    const u32 unknown = count_unresolved(tied);
    if (unknown > 0) {
        CONJURE_LOG_WARN(LOG_SCENE, "{} '{}' preserves {} unknown component(s)", kind, file.name, unknown);
    }
    std::shared_ptr<joined_tree> tree = std::make_shared<joined_tree>(std::move(joined.tree));
    tree->archive = std::make_shared<const ecs::entity_archive>(std::move(tied));
    joined_file made = {};
    made.tree = std::move(tree);
    made.missing = std::move(joined.missing);
    made.unapplied = std::move(joined.unapplied);
    made.switches = std::move(joined.switches);
    made.wentWithRemoved = std::move(joined.wentWithRemoved);
    return made;
}

core::result<joined_file> join_with_loaded(
  const prefab_file &file,
  std::span<const assets::asset_handle> prefabs,
  const ecs::component_registry &registry
) {
    loaded_prefabs loaded = {.handles = prefabs};
    const prefab_lookup lookup = {.find = &loaded_prefabs::find, .user = &loaded};
    CONJURE_TRY_ASSIGN(joined_file joined, join_with(file, lookup, registry));
    joined.incomplete = loaded.incomplete;
    return joined;
}

}   // namespace conjure::scene::detail

conjure::scene::prefab_lookup conjure::scene::published_prefabs(assets::asset_manager *assets) noexcept {
    const auto find = [](void *user, const assets::asset_id &prefab) -> std::shared_ptr<const joined_tree> {
        assets::asset_manager *manager = static_cast<assets::asset_manager *>(user);
        if (manager == nullptr || prefab.is_null()) {
            return nullptr;
        }
        const assets::asset_handle handle = manager->make_handle(prefab);
        if (!handle.is_bound() || handle.type() != assets::asset_type_traits<prefab_asset>::id()) {
            return nullptr;
        }
        const prefab_asset *asset = handle.get<prefab_asset>();
        return asset != nullptr ? asset->tree : nullptr;
    };
    return {.find = find, .user = assets};
}

namespace conjure::scene::detail {

scene_document joined_scene(prefab_file &&file, const joined_file &joined, const ecs::component_registry &registry) {
    scene_document document = {};
    document.name = std::move(file.name);
    document.settings = std::move(file.settings);
    document.archive = joined.tree->archive;
    // The roots stand in the joined archive in the order the file gives them.
    const scene_component_ids ids = scene_component_ids::resolve(registry);
    for (const u32 root : archive_roots(*document.archive, ids)) {
        const std::optional<core::uuid> id = entry_guid(*document.archive, root, ids);
        if (id.has_value()) {
            document.roots.push_back(*id);
        }
    }
    return document;
}

core::result<opened_scene> read_scene_text(
  std::string_view text,
  std::string_view fileName,
  const ecs::component_registry &registry,
  assets::asset_manager *assets,
  std::vector<assets::asset_handle> *outPrefabs,
  bool tieOlder
) {
    CONJURE_TRY_ASSIGN(const core::json::document parsed, core::json::document::parse(text));
    CONJURE_TRY_ASSIGN(
      std::optional<prefab_file> nested,
      read_nested_text(parsed.root(), prefab_file_kind::SCENE, fileName)
    );
    if (!nested.has_value() && !tieOlder) {
        return open_scene_document(parsed.root(), fileName, prefab_lookup{}, registry);
    }
    std::vector<assets::asset_id> named = {};
    opened_scene plain = {};
    if (!nested.has_value()) {
        // A scene from before version 2: the prefabs its copies name are loaded too, and it is tied to them.
        CONJURE_TRY_ASSIGN(plain, open_scene_document(parsed.root(), fileName, prefab_lookup{}, registry));
        const scene_component_ids ids = scene_component_ids::resolve(registry);
        const std::span<const ecs::archive_entry> entries = plain.document.archive->entries();
        for (u32 entry = 0; entry < entries.size(); ++entry) {
            const std::optional<prefab_instance> marker =
              read_component<prefab_instance>(*plain.document.archive, entry, ids.prefabInstance);
            if (marker.has_value()) {
                named.push_back(marker->prefab.id());
            }
        }
    } else {
        for (const file_instance &instance : nested->instances) {
            named.push_back(instance.prefab);
        }
        for (const file_change &change : nested->changes) {
            if (change.prefab.has_value()) {
                named.push_back(*change.prefab);
            }
        }
    }
    std::sort(named.begin(), named.end());
    named.erase(std::unique(named.begin(), named.end()), named.end());
    // The caller's contract is to have the scene when the call returns, so the loads are not reported as a hitch.
    std::vector<assets::asset_handle> prefabs = {};
    for (const assets::asset_id &prefab : named) {
        if (assets == nullptr || prefab.is_null()) {
            continue;
        }
        core::result<assets::asset_handle> loaded =
          assets->load_blocking(prefab, assets::blocking_load_warning::EXPECTED);
        if (loaded.has_value()) {
            prefabs.push_back(std::move(loaded).value());
            continue;
        }
        // A prefab that is only late is not missing: the scene fails to open, and does not come up without it.
        if (loaded.get_error().is(assets::assets_error::TIMEOUT)) {
            return loaded.get_error();
        }
        // A new version that failed leaves the last good one in use, as for a scene that loads as an asset.
        assets::asset_handle last = assets->make_handle(prefab);
        if (last.is_bound() && last.type() == assets::asset_type_traits<prefab_asset>::id() &&
            last.get<prefab_asset>() != nullptr) {
            prefabs.push_back(std::move(last));
        }
    }
    loaded_prefabs loaded = {.handles = prefabs};
    const prefab_lookup lookup = {.find = &loaded_prefabs::find, .user = &loaded};
    opened_scene opened = {};
    if (nested.has_value()) {
        CONJURE_TRY_ASSIGN(opened, join_scene_file(std::move(*nested), lookup, registry));
    } else {
        opened = tie_older_scene(std::move(plain), fileName, lookup, registry);
    }
    if (outPrefabs != nullptr) {
        *outPrefabs = prefabs;
    }
    if (loaded.incomplete) {
        return core::make_error(
          scene_error::LOAD_FAILED,
          "Scene '{}' holds a prefab that is incomplete after a code module changed. Repair or rebuild the module, "
          "then open the scene again.",
          fileName
        );
    }
    return opened;
}

/*===========================================================================*/
/*===========================================================================*/
// scene_asset_loader

scene_asset_loader::scene_asset_loader(const ecs::component_registry &registry) :
    mRegistry(&registry) {}

scene_asset_loader::~scene_asset_loader() {}

core::result<staged_scene> scene_asset_loader::load_cpu_typed(
  const assets::load_context &context,
  std::span<const std::byte> payloadBytes
) const {
    // Runs on an asset job thread: keeps the component descriptions stable while the JSON is decoded
    // (01_ecs.md 2.2); a script hot reload waits for it or is refused.
    const ecs::registry_read_scope reading(*mRegistry);
    core::result<core::json::document> text = core::json::document::parse(scene_loader_text_of(payloadBytes));
    if (!text.has_value()) {
        return load_failure(text.get_error());
    }
    staged_scene staged = {};
    core::result<std::optional<prefab_file>> nested =
      read_nested_text(text.value().root(), prefab_file_kind::SCENE, std::format("scene {}", context.id));
    if (!nested.has_value()) {
        return load_failure(nested.get_error());
    }
    if (nested.value().has_value()) {
        staged.file = std::move(nested).value();
        return staged;
    }
    core::result<scene_document> parsed = scene_serializer::parse_document(text.value().root(), *mRegistry);
    if (!parsed.has_value()) {
        return load_failure(parsed.get_error());
    }
    staged.document = std::move(parsed).value();
    return staged;
}

core::result<scene_asset> scene_asset_loader::finalise_typed(
  const assets::finalise_context &context,
  staged_scene &&intermediate
) const {
    if (!intermediate.file.has_value()) {
        return std::move(intermediate.document);
    }
    core::result<joined_file> joined = join_with_loaded(*intermediate.file, context.dependencies, *mRegistry);
    if (!joined.has_value()) {
        return finalise_failure(joined.get_error());
    }
    note_join(context, joined.value());
    return joined_scene(std::move(*intermediate.file), joined.value(), *mRegistry);
}

bool scene_asset_loader::release_component_values(
  assets::asset_payload &object,
  assets::asset_payload_stage stage,
  std::span<const u16> componentIds
) const {
    if (stage == assets::asset_payload_stage::INTERMEDIATE) {
        staged_scene *staged = assets::payload_as<staged_scene>(object);
        return staged != nullptr && scene_loader_release(staged->document.archive, componentIds);
    }
    scene_document *document = assets::payload_as<scene_document>(object);
    return document != nullptr && scene_loader_release(document->archive, componentIds);
}


/*===========================================================================*/
/*===========================================================================*/
// prefab_asset_loader

prefab_asset_loader::prefab_asset_loader(const ecs::component_registry &registry) :
    mRegistry(&registry) {}

prefab_asset_loader::~prefab_asset_loader() {}

namespace {
    /// <summary>
    /// A file's text as one number, never 0: another text gives another number, as far as 64 bits can tell.
    /// </summary>
    [[nodiscard]] u64 number_of_text(std::span<const std::byte> text) noexcept {
        const u64 length = text.size();
        const u64 number = core::hash::fnv1a64(std::as_bytes(std::span(&length, 1)), core::hash::fnv1a64(text));
        return number != 0 ? number : 1;
    }

    /// <summary>
    /// Writes into the asset's tree what it was made from (joined_tree::madeFrom): the file's text, and with
    /// 'inside' the number of each prefab the file was joined with. The tree stays without a number when one of
    /// those prefabs has none, is missing, or has lost values: nothing says then that two such trees are the same.
    /// </summary>
    void note_made_from(prefab_asset &asset, u64 text, std::span<const assets::asset_handle> inside) {
        if (asset.tree == nullptr) {
            return;
        }
        u64 madeFrom = text;
        for (const assets::asset_handle &dependency : inside) {
            if (dependency.type() != assets::asset_type_traits<prefab_asset>::id()) {
                continue;
            }
            const prefab_asset *inner = dependency.get<prefab_asset>();
            if (inner == nullptr || inner->tree == nullptr || inner->componentValuesStripped ||
                inner->tree->madeFrom == 0) {
                return;
            }
            const assets::asset_id id = dependency.id();
            madeFrom = core::hash::fnv1a64(std::as_bytes(std::span(&id, 1)), madeFrom);
            madeFrom = core::hash::fnv1a64(std::as_bytes(std::span(&inner->tree->madeFrom, 1)), madeFrom);
        }
        if (madeFrom == 0) {
            madeFrom = 1;
        }
        // The loader made the tree a moment ago, and nobody else has it yet. One that is shared is copied.
        if (asset.tree.use_count() == 1) {
            std::const_pointer_cast<joined_tree>(asset.tree)->madeFrom = madeFrom;
            return;
        }
        std::shared_ptr<joined_tree> own = std::make_shared<joined_tree>(*asset.tree);
        own->madeFrom = madeFrom;
        asset.tree = std::move(own);
    }
}

core::result<staged_prefab> prefab_asset_loader::load_cpu_typed(
  const assets::load_context &context,
  std::span<const std::byte> payloadBytes
) const {
    // Runs on an asset job thread: keeps the component descriptions stable while the JSON is decoded
    // (01_ecs.md 2.2); a script hot reload waits for it or is refused.
    const ecs::registry_read_scope reading(*mRegistry);
    core::result<core::json::document> text = core::json::document::parse(scene_loader_text_of(payloadBytes));
    if (!text.has_value()) {
        return load_failure(text.get_error());
    }
    staged_prefab staged = {};
    staged.text = number_of_text(payloadBytes);
    staged.asset.id = context.id;
    staged.asset.dependencies.assign(context.dependencies.begin(), context.dependencies.end());
    std::sort(staged.asset.dependencies.begin(), staged.asset.dependencies.end());
    core::result<std::optional<prefab_file>> nested =
      read_nested_text(text.value().root(), prefab_file_kind::PREFAB, std::format("prefab {}", context.id));
    if (!nested.has_value()) {
        return load_failure(nested.get_error());
    }
    if (nested.value().has_value()) {
        staged.file = std::move(nested).value();
        return staged;
    }
    core::result<prefab_document> parsed = scene_serializer::parse_prefab(text.value().root(), *mRegistry);
    if (!parsed.has_value()) {
        return load_failure(parsed.get_error());
    }
    staged.asset.name = std::move(parsed.value().name);
    staged.asset.archive = std::move(parsed.value().archive);
    const scene_component_ids ids = scene_component_ids::resolve(*mRegistry);
    staged.asset.rootGuid = entry_guid(*staged.asset.archive, 0, ids).value_or(core::uuid());
    // Every part is this file's own, so the table needs no prefab and is made here.
    staged.asset.tree = plain_tree(staged.asset.archive, *mRegistry);
    // Unless the file holds copies of prefabs: those are tied to their prefabs once the prefabs are loaded.
    if (ties::older_prefab_holds_copies(text.value().root())) {
        core::result<prefab_document> older =
          ties::parse_older_prefab(text.value().root(), std::format("prefab {}", context.id), *mRegistry);
        if (!older.has_value()) {
            return load_failure(older.get_error());
        }
        staged.older = std::move(older.value().archive);
    }
    return staged;
}

namespace {
    /// <summary>
    /// The asset of a version 2 file, joined with the prefabs it holds.
    /// </summary>
    [[nodiscard]] core::result<prefab_asset> joined_prefab(
      const assets::finalise_context &context,
      prefab_asset asset,
      const prefab_file &file,
      const ecs::component_registry &registry
    ) {
        CONJURE_TRY_ASSIGN(joined_file joined, join_with_loaded(file, context.dependencies, registry));
        note_join(context, joined);
        for (const assets::asset_handle &dependency : context.dependencies) {
            if (dependency.type() == assets::asset_type_traits<prefab_asset>::id()) {
                asset.joinedWith.push_back(dependency.ref<prefab_asset>());
            }
        }
        const scene_component_ids ids = scene_component_ids::resolve(registry);
        const ecs::entity_archive &archive = *joined.tree->archive;
        CONJURE_TRY(check_prefab_roots(archive, ids, "prefab '{}'", file.name));
        CONJURE_TRY(check_unique_guids(archive, ids));
        asset.name = file.name;
        asset.archive = joined.tree->archive;
        asset.tree = std::move(joined.tree);
        asset.rootGuid = entry_guid(archive, 0, ids).value_or(core::uuid());
        // A prefab inside that lost values when a module unloaded leaves this one as incomplete as itself.
        asset.componentValuesStripped = joined.incomplete;
        return asset;
    }
}

core::result<prefab_asset> prefab_asset_loader::finalise_typed(
  const assets::finalise_context &context,
  staged_prefab &&intermediate
) const {
    prefab_asset asset = std::move(intermediate.asset);
    if (intermediate.file.has_value()) {
        core::result<prefab_asset> made = joined_prefab(context, std::move(asset), *intermediate.file, *mRegistry);
        if (!made.has_value()) {
            return finalise_failure(made.get_error());
        }
        note_made_from(made.value(), intermediate.text, context.dependencies);
        return made;
    }
    // Every part of a file from before version 2 is its own, until it is tied: its text says all of it.
    note_made_from(asset, intermediate.text, {});
    if (intermediate.older == nullptr) {
        return asset;
    }
    // A file from before version 2 that holds copies of prefabs is tied to them now that they are loaded, and goes
    // on as the text it has today: its copies follow their prefabs. While one of those prefabs is missing, or the
    // parts can't be tied, they stay the file's own parts, as they were read.
    loaded_prefabs loaded = {.handles = context.dependencies};
    const prefab_lookup lookup = {.find = &loaded_prefabs::find, .user = &loaded};
    core::result<prefab_file> text =
      older_file_text(intermediate.older, prefab_file_kind::PREFAB, asset.name, lookup, *mRegistry);
    core::result<prefab_asset> tied = text.has_value() ?
      joined_prefab(context, asset, text.value(), *mRegistry) : core::result<prefab_asset>(text.get_error());
    if (tied.has_value()) {
        note_made_from(tied.value(), intermediate.text, context.dependencies);
        return tied;
    }
    if (!tied.get_error().is(scene_error::PREFAB_NOT_LOADED)) {
        CONJURE_LOG_WARN(
          LOG_SCENE,
          "prefab '{}' is an older file, and its parts could not be tied to the prefabs it holds, so they are "
          "its own parts: {}",
          asset.name,
          tied.get_error().message()
        );
    }
    return asset;
}

bool prefab_asset_loader::release_component_values(
  assets::asset_payload &object,
  assets::asset_payload_stage stage,
  std::span<const u16> componentIds
) const {
    prefab_asset *asset = nullptr;
    if (stage == assets::asset_payload_stage::INTERMEDIATE) {
        staged_prefab *staged = assets::payload_as<staged_prefab>(object);
        asset = staged != nullptr ? &staged->asset : nullptr;
    } else {
        asset = assets::payload_as<prefab_asset>(object);
    }
    if (stage == assets::asset_payload_stage::INTERMEDIATE) {
        // What waits to be tied loses the same values.
        staged_prefab *staged = assets::payload_as<staged_prefab>(object);
        if (staged != nullptr) {
            (void) scene_loader_release(staged->older, componentIds);
        }
    }
    if (asset == nullptr || !scene_loader_release(asset->archive, componentIds)) {
        return false;
    }
    // The tree shares the archive: a copy of it takes the new one, so the old archive is dropped here.
    if (asset->tree != nullptr) {
        std::shared_ptr<joined_tree> tree = std::make_shared<joined_tree>(*asset->tree);
        tree->archive = asset->archive;
        asset->tree = std::move(tree);
    }
    // Keep this mark across failed reloads and further releases. Only a new decode supplies a complete copy.
    asset->componentValuesStripped = true;
    return true;
}
}
