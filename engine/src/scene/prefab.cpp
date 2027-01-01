#include "conjure/scene/prefab.h"

#include "scene/archive_tools.h"
#include "scene/prefab_join.h"

#include "conjure/scene/entity_label.h"
#include "conjure/scene/log_category.h"
#include "conjure/scene/prefab_nested.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/assert.h"
#include "conjure/core/delegate.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/log.h"
#include "conjure/ecs/command_buffer.h"
#include "conjure/ecs/serialization.h"
#include "conjure/ecs/view.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace conjure::scene {

using name_component = ::conjure::scene::name;

namespace {

    // A flat v1 subtree does not tell us which file owns a nested instance or its parts.
    [[nodiscard]] ecs::entity flat_owner(const scene &source, ecs::entity root, ecs::entity member) {
        for (u32 step = 0; step < MAX_HIERARCHY_DEPTH && !member.is_null(); ++step) {
            if (member == root) {
                return root;
            }
            if (source.world().has_raw(member, source.ids().prefabInstance)) {
                break;
            }
            member = source.tree().parent_of(member);
        }
        return ecs::NULL_ENTITY;
    }

    [[nodiscard]] core::error not_instance(ecs::entity root) {
        return core::make_error(scene_error::NOT_A_PREFAB_INSTANCE, "entity {} carries no prefab_instance", root);
    }

    [[nodiscard]] core::error not_loaded(ecs::entity root, const assets::asset_id &id) {
        return core::make_error(scene_error::PREFAB_NOT_LOADED, "the prefab {} of entity {} is not resident", id, root);
    }

    /// <summary>
    /// The instance's marker is written by hand, so no bind pass reports the prefab it names.
    /// </summary>
    void report_prefab(scene &target, const assets::asset_id &id) {
        if (target.assets() != nullptr && !id.is_null()) {
            target.on_assets_bound().emit(std::span<const assets::asset_id>(&id, 1));
        }
    }

    [[nodiscard]] core::error incomplete_prefab(const assets::asset_id &id) {
        return core::make_error(
          scene_error::PREFAB_NOT_LOADED,
          "prefab {} is missing component values after a code module changed. Wait for the prefab to load again "
          "or repair the module and retry.",
          id
        );
    }

    /// <summary>
    /// Canonical JSON text of one component image, or nullopt when the type cannot be serialised.
    /// </summary>
    [[nodiscard]] std::optional<std::string> component_text(const ecs::component_info &info, const void *bytes) {
        core::json::writer out = {};
        const core::result<void> written = ecs::write_component_json(info, bytes, out);
        if (!written.has_value()) {
            return std::nullopt;
        }
        return out.finish();
    }

    /// <summary>
    /// Rewrites references in a deep copy so both sides can be compared in the asset's index space.
    /// </summary>
    [[nodiscard]] detail::component_image remapped_image(
      const ecs::component_info &info,
      const std::vector<std::byte> &bytes,
      const ecs::entity_remap &remap
    ) {
        detail::component_image image(info, bytes.empty() ? nullptr : bytes.data());
        for (const u32 offset : info.entityFieldOffsets) {
            if (offset + sizeof(ecs::entity) > image.size()) {
                continue;
            }
            ecs::entity reference = {};
            std::memcpy(&reference, image.data() + offset, sizeof(ecs::entity));
            reference = remap.resolve(reference);
            std::memcpy(image.data() + offset, &reference, sizeof(ecs::entity));
        }
        if (info.reflection == nullptr && info.serializer.remapEntities != nullptr && image.size() > 0) {
            info.serializer.remapEntities(image.data(), remap);
        }
        return image;
    }

    [[nodiscard]] const ecs::archive_component *find_component(
      const ecs::archive_entry &entry,
      ecs::component_id id
    ) noexcept {
        for (const ecs::archive_component &component : entry.components) {
            if (component.id == id) {
                return &component;
            }
        }
        return nullptr;
    }

    /// <summary>
    /// What instantiating 'asset' under 'parentEntity' (null = a scene root) would reject, checked before
    /// revert destroys the instance it replaces: the archive, its single root, the depth limit and the
    /// layer range.
    /// </summary>
    [[nodiscard]] core::result<void> check_reinstantiable(
      const scene &target,
      const prefab_asset &asset,
      ecs::entity parentEntity
    ) {
        const scene_component_ids &ids = target.ids();
        CONJURE_TRY(asset.archive->validate());
        CONJURE_TRY(detail::check_prefab_roots(*asset.archive, ids, "prefab {}", asset.id));
        CONJURE_TRY_ASSIGN(const detail::archive_shape shape, detail::compute_archive_shape(*asset.archive, ids));
        const u32 baseDepth =
          parentEntity.is_null() ? 0u : static_cast<u32>(target.tree().depth_of(parentEntity)) + 1u;
        u32 height = 0;
        for (const u8 depth : shape.depth) {
            height = std::max<u32>(height, depth);
        }
        if (baseDepth + height >= MAX_HIERARCHY_DEPTH) {
            return core::make_error(scene_error::HIERARCHY_TOO_DEEP, "prefab {} would reach depth {} under entity {}",
              asset.id, baseDepth + height, label_of(target.world(), parentEntity));
        }
        return detail::check_layers(*asset.archive, ids);
    }

    [[nodiscard]] core::result<ecs::entity_archive> capture_prefab(const scene &source, ecs::entity root) {
        CONJURE_TRY_ASSIGN(auto archive, scene_serializer::capture_subtree(source, root));
        CONJURE_TRY(detail::check_prefab_roots(archive, source.ids(), "the subtree of entity {}", root));
        return archive;
    }
}

namespace prefab {

core::result<prefab_document> build_document(const scene &source, ecs::entity root, std::string_view name) {
    CONJURE_TRY_ASSIGN(auto archive, capture_prefab(source, root));
    const auto marker = source.ids().prefabInstance;
    if (archive.find_component(0, marker) != nullptr) {
        archive = detail::clone_archive(archive, [&](u32 index, ecs::archive_entry &entry) {
            if (index == 0) {
                detail::remove_entry_component(archive.registry(), entry, marker);
            }
        });
    }
    prefab_document document = {};
    document.name = std::string(name);
    document.archive = std::make_shared<const ecs::entity_archive>(std::move(archive));
    return document;
}

ecs::entity link_owner(const scene &source, ecs::entity member) noexcept {
    const auto *link = source.world().get<prefab_link>(member);
    if (link == nullptr) {
        return ecs::NULL_ENTITY;
    }
    const auto owner = link->owner;
    if (owner.is_null()) {
        return instance_root_of(source, member);
    }
    if (!source.contains(owner) || !source.world().has_raw(owner, source.ids().prefabInstance)) {
        return ecs::NULL_ENTITY;
    }
    return owner == member || source.tree().is_ancestor_of(owner, member) ? owner : ecs::NULL_ENTITY;
}

prefab_link link_for_create(const scene &source, ecs::entity root, ecs::entity member, const core::uuid &id) {
    if (member != root) {
        return {id, flat_owner(source, root, member)};
    }
    const auto owner = link_owner(source, root);
    if (!owner.is_null() && owner != root) {
        const auto *asset = source.world().get<prefab_instance>(owner)->prefab.get();
        const auto *link = source.world().get<prefab_link>(root);
        if (asset != nullptr && asset->archive != nullptr && !link->assetGuid.is_null()) {
            for (u32 entry = 1; entry < asset->archive->entity_count(); ++entry) {
                if (detail::entry_guid(*asset->archive, entry, source.ids()) == link->assetGuid) {
                    return {link->assetGuid, owner};
                }
            }
        }
    }
    return {id, root};
}

core::result<void> mark_instance(scene &target, ecs::entity root, assets::asset_ref<prefab_asset> asset) {
    if (!target.contains(root)) {
        return core::make_error(scene_error::INVALID_ENTITY, "mark_instance: entity {} is not alive", root);
    }
    ecs::world &world = target.world();
    std::vector<ecs::entity> entities = {};
    target.tree().collect_subtree(root, entities);
    ecs::command_buffer commands(world);
    for (const ecs::entity entity : entities) {
        CONJURE_TRY_ASSIGN(const core::uuid id, target.ensure_guid(entity));
        const auto next = link_for_create(target, root, entity, id);
        if (auto *link = world.get<prefab_link>(entity)) {
            *link = next;
        } else {
            commands.add<prefab_link>(entity, next);
        }
    }
    prefab_instance *instance = world.get<prefab_instance>(root);
    if (instance != nullptr) {
        instance->prefab = asset;
    } else {
        commands.add<prefab_instance>(root, prefab_instance{asset});
    }
    const ecs::flush_report report = world.flush(commands);
    CONJURE_UNUSED(report);
    report_prefab(target, asset.id());
    return core::result<void>::success();
}

core::result<ecs::entity> instantiate(scene &target, const prefab_asset &asset, const instantiate_options &options) {
    ecs::entity root = {};
    CONJURE_TRY(instantiate_many(target, asset, 1, options, std::span<ecs::entity>(&root, 1)));
    return root;
}

core::result<void> instantiate_many(
  scene &target,
  const prefab_asset &asset,
  u32 count,
  const instantiate_options &options,
  std::span<ecs::entity> outRoots
) {
    if (asset.archive == nullptr) {
        return core::make_error(scene_error::PREFAB_NOT_LOADED, "the prefab asset {} has no archive", asset.id);
    }
    if (asset.componentValuesStripped) {
        return incomplete_prefab(asset.id);
    }
    if (outRoots.size() < count) {
        return core::error(core::error_code::INVALID_ARGUMENT, "instantiate_many needs one root slot per instance");
    }
    const scene_component_ids &ids = target.ids();
    CONJURE_TRY(detail::check_prefab_roots(*asset.archive, ids, "prefab {}", asset.id));
    instantiate_options fixed = options;
    fixed.guids = guid_policy::REGENERATE_ALL;
    CONJURE_TRY_ASSIGN(
      const instantiate_report report,
      target.instantiate_archive(asset.archive, count, fixed, outRoots)
    );

    // An older file can name the prefab it was copied from in both root marks. Write both for
    // the asset being placed. Keep existing links below the root, including nested instances.
    ecs::world &world = target.world();
    const u32 entryCount = asset.archive->entity_count();
    ecs::command_buffer commands(world);
    for (u32 copy = 0; copy < count; ++copy) {
        const ecs::entity root = report.entities[static_cast<usize>(copy) * entryCount];
        for (u32 entry = 0; entry < entryCount; ++entry) {
            const ecs::entity entity = report.entities[static_cast<usize>(copy) * entryCount + entry];
            // Every link names the copy it belongs to, as far as a flat file tells. The root's link is written
            // anew with it, and a link below the root keeps the entry it names.
            const auto owner = flat_owner(target, root, entity);
            auto *link = world.get<prefab_link>(entity);
            if (link != nullptr) {
                link->owner = owner;
            }
            if (entry == 0 || link == nullptr) {
                const std::optional<core::uuid> entryId = detail::entry_guid(*asset.archive, entry, ids);
                if (entryId.has_value()) {
                    commands.add<prefab_link>(entity, prefab_link{*entryId, owner});
                }
            }
        }
        assets::asset_ref<prefab_asset> reference(asset.id);
        if (target.assets() != nullptr && !asset.id.is_null()) {
            reference = target.assets()->bind<prefab_asset>(asset.id);
        }
        commands.add<prefab_instance>(root, prefab_instance{reference});
    }
    const ecs::flush_report flushed = world.flush(commands);
    CONJURE_UNUSED(flushed);
    report_prefab(target, asset.id);
    return core::result<void>::success();
}

core::result<void> place_copies(
  scene &target,
  const prefab_asset &asset,
  std::span<const core::uuid> guids,
  const instantiate_options &options,
  std::span<ecs::entity> outRoots
) {
    if (asset.tree == nullptr || asset.tree->archive == nullptr || asset.tree->table.empty()) {
        return core::make_error(scene_error::PREFAB_NOT_LOADED, "the prefab asset {} has no table of its parts",
          asset.id);
    }
    if (asset.componentValuesStripped) {
        return incomplete_prefab(asset.id);
    }
    if (outRoots.size() < guids.size()) {
        return core::error(core::error_code::INVALID_ARGUMENT, "place_copies needs one root slot per copy");
    }
    if (guids.empty()) {
        return core::result<void>::success();
    }
    const ecs::component_registry &registry = target.world().registry();
    const scene_component_ids &ids = target.ids();

    // The join reserves a top node, and NO_ENTRY cannot name a node. The world also needs a free
    // index for each entry. Check by division before allocating or multiplying the two file counts.
    const usize available = NO_ENTRY - std::max(1u, target.world().entity_count());
    if (guids.size() > available / asset.tree->table.size()) {
        return core::make_error(
          scene_error::PREFAB_TOO_LARGE,
          "Cannot place {} copies of a prefab with {} parts each. The scene cannot hold that many parts.",
          guids.size(),
          asset.tree->table.size()
        );
    }
    // A text that holds nothing but the copies, joined as a scene's file is. A copy's root has the name and the
    // transform its entry gives it, so the entries say what the prefab's root has.
    const ecs::entity_archive &parts = *asset.tree->archive;
    const std::optional<name_component> rootName = detail::read_component<name_component>(parts, 0, ids.name);
    core::json::document rootTransform = core::json::document::object();
    const std::optional<local_transform> pose =
      detail::read_component<local_transform>(parts, 0, ids.localTransform);
    if (pose.has_value()) {
        const std::optional<std::string> written = component_text(registry.info(ids.localTransform), &*pose);
        if (!written.has_value()) {
            return core::make_error(
              scene_error::BAD_FORMAT, "the transform of the root of prefab {} cannot be written", asset.id
            );
        }
        CONJURE_TRY_ASSIGN(rootTransform, core::json::document::parse(*written));
    }
    prefab_file text = {};
    text.kind = prefab_file_kind::SCENE;
    text.name = asset.name;
    std::unordered_map<core::uuid, usize> slots = {};
    slots.reserve(guids.size());
    text.instances.reserve(guids.size());
    for (usize index = 0; index < guids.size(); ++index) {
        if (!slots.emplace(guids[index], index).second) {
            return core::make_error(
              scene_error::DUPLICATE_GUID, "'{}': the guid {} is there twice among its parts and instances",
              asset.name, guids[index]
            );
        }
        file_instance copy = {};
        copy.guid = guids[index];
        copy.prefab = asset.id;
        copy.name = rootName.has_value() ? rootName->value.to_string() : std::string{};
        copy.transform = core::json::document::from_value(rootTransform.root());
        copy.place.order = static_cast<u32>(index + 1) * 1024;
        text.instances.push_back(std::move(copy));
    }
    // The prefab is the one that was handed in, also when its slot publishes another meanwhile.
    struct placed {
        const prefab_asset *asset = nullptr;
        prefab_lookup published = {};

        [[nodiscard]] static std::shared_ptr<const joined_tree> find(void *user, const assets::asset_id &prefab) {
            const placed &self = *static_cast<const placed *>(user);
            if (prefab == self.asset->id) {
                return self.asset->tree;
            }
            return self.published.find != nullptr ? self.published.find(self.published.user, prefab) : nullptr;
        }
    };
    placed source = {.asset = &asset, .published = published_prefabs(target.assets())};
    const prefab_lookup lookup = {.find = &placed::find, .user = &source};
    CONJURE_TRY_ASSIGN(join_result joined, join(text, lookup, registry));
    // The join gives each part the guid its path derives. One that an entity of the scene carries already (a part
    // that was dragged out of an earlier copy with the same guid keeps its own) takes the next free one of the same
    // chain, and the text lists it, as a scene's file does.
    std::unordered_set<core::uuid> taken = {};
    for (usize entry = 0; entry < joined.tree.table.size(); ++entry) {
        const std::optional<core::uuid> given =
          detail::entry_guid(*joined.tree.archive, static_cast<u32>(entry), ids);
        if (given.has_value()) {
            taken.insert(*given);
        }
    }
    const u64 tries = u64{target.world().entity_count()} + joined.tree.table.size() + 1;
    for (usize entry = 0; entry < joined.tree.table.size(); ++entry) {
        const prefab_path &path = joined.tree.table[entry].path;
        const std::optional<core::uuid> given =
          detail::entry_guid(*joined.tree.archive, static_cast<u32>(entry), ids);
        if (path.size() < 2 || !given.has_value() || target.find_guid(*given).is_null()) {
            continue;
        }
        core::uuid candidate = *given;
        for (u64 attempt = 0; attempt < tries; ++attempt) {
            candidate = instance_member_guid(candidate, path.ids.back(), 0);
            if (target.find_guid(candidate).is_null() && !taken.contains(candidate)) {
                break;
            }
        }
        taken.insert(candidate);
        text.guids.push_back(listed_guid{.part = path, .guid = candidate});
    }
    if (!text.guids.empty()) {
        CONJURE_TRY_ASSIGN(joined, join(text, lookup, registry));
    }
    const std::shared_ptr<const ecs::entity_archive> tied =
      std::make_shared<const ecs::entity_archive>(detail::tied_archive(joined.tree, registry));

    instantiate_options fixed = options;
    fixed.guids = guid_policy::KEEP;
    ecs::entity first = ecs::NULL_ENTITY;
    CONJURE_TRY_ASSIGN(
      const instantiate_report report,
      target.instantiate_archive(tied, 1, fixed, std::span<ecs::entity>(&first, 1))
    );
    // The markers are in the archive, and the scene binds them to their assets as it does for a file it opens.
    const usize entries = std::min(joined.tree.table.size(), report.entities.size());
    for (usize entry = 0; entry < entries; ++entry) {
        const prefab_path &path = joined.tree.table[entry].path;
        if (path.size() != 1) {
            continue;
        }
        const auto found = slots.find(path.ids.front());
        if (found != slots.end()) {
            outRoots[found->second] = report.entities[entry];
        }
    }
    report_prefab(target, asset.id);
    return core::result<void>::success();
}

core::result<void> adopt_deferred(scene &target, ecs::entity root) {
    const std::span<const ecs::entity> announced = target.pending_adoption(root);
    if (announced.empty()) {
        return core::make_error(scene_error::INVALID_ENTITY, "adopt_deferred: entity {} is not an announced copy",
          root);
    }
    ecs::world &world = target.world();
    if (!world.is_alive(root)) {
        target.release_adoption(root);
        return core::make_error(scene_error::INVALID_ENTITY, "adopt_deferred: the copy rooted at {} was not created",
          root);
    }
    // The copy is released first: the announcement keeps the guid observer away from its entities, and set_guid
    // below indexes the fresh guids itself. The span lives in the announcement, so copy it out first.
    const std::vector<ecs::entity> entities(announced.begin(), announced.end());
    target.release_adoption(root);
    ecs::command_buffer commands(world);
    core::result<void> outcome = core::result<void>::success();
    for (const ecs::entity entity : entities) {
        if (!world.is_alive(entity)) {
            continue;
        }
        const auto owner = flat_owner(target, root, entity);
        auto *link = world.get<prefab_link>(entity);
        if (link != nullptr) {
            link->owner = owner;
        }
        const guid *identity = world.get<const guid>(entity);
        if (identity == nullptr) {
            continue;
        }
        const core::uuid entryGuid = identity->value;
        if (!entryGuid.is_null() && (entity == root || link == nullptr)) {
            commands.add<prefab_link>(entity, prefab_link{entryGuid, owner});
        }
        // A fresh guid for every entity, a null one included (REGENERATE_ALL, as instantiate does).
        outcome = target.set_guid(entity, core::uuid::generate());
        if (!outcome.has_value()) {
            break;
        }
    }
    // The links recorded so far land even when a guid was refused, so no command is left behind.
    const ecs::flush_report flushed = world.flush(commands);
    CONJURE_UNUSED(flushed);
    return outcome;
}

ecs::entity instance_root_of(const scene &source, ecs::entity entity) noexcept {
    const scene_component_ids &ids = source.ids();
    ecs::entity current = entity;
    for (u32 step = 0; step < MAX_HIERARCHY_DEPTH && !current.is_null() && source.contains(current); ++step) {
        if (source.world().has_raw(current, ids.prefabInstance)) {
            return current;
        }
        current = source.tree().parent_of(current);
    }
    return ecs::NULL_ENTITY;
}

core::result<prefab_diff> diff(const scene &source, ecs::entity root) {
    const ecs::world &world = source.world();
    const scene_component_ids &ids = source.ids();
    const prefab_instance *instance = world.get<prefab_instance>(root);
    if (instance == nullptr) {
        return not_instance(root);
    }
    prefab_asset *asset = instance->prefab.get();
    if (asset == nullptr || asset->archive == nullptr) {
        return not_loaded(root, instance->prefab.id());
    }
    if (asset->componentValuesStripped) {
        const core::error failure = incomplete_prefab(asset->id);
        // A successful module rebuild also strips the old copy while its replacement is in flight.
        if (instance->prefab.state() == assets::asset_state::LOADED && !asset->warnedAboutOverrides) {
            asset->warnedAboutOverrides = true;
            CONJURE_LOG_WARN(LOG_SCENE, "Cannot compare overrides: {}", failure.message());
        }
        return failure;
    }
    const ecs::entity_archive &assetArchive = *asset->archive;
    // A live scene link is an override even though Apply cannot put it in the prefab file.
    CONJURE_TRY_ASSIGN(
      const ecs::entity_archive instanceArchive,
      scene_serializer::capture_subtree(source, root, {.keepSerializerReferences = true})
    );
    std::vector<ecs::entity> instanceEntities = {};
    source.tree().collect_subtree(root, instanceEntities);

    // Match entries through the prefab_link guids.
    std::unordered_map<core::uuid, u32> assetByGuid = {};
    for (u32 entry = 0; entry < assetArchive.entity_count(); ++entry) {
        const std::optional<core::uuid> id = detail::entry_guid(assetArchive, entry, ids);
        if (id.has_value()) {
            assetByGuid.emplace(*id, entry);
        }
    }
    const u32 instanceCount = instanceArchive.entity_count();
    std::vector<u32> matched(instanceCount, NO_ENTRY);
    std::vector<core::uuid> linkGuids(instanceCount);
    std::vector<bool> assetSeen(assetArchive.entity_count(), false);
    ecs::entity_remap remap(
      {},
      ecs::entity_remap::policy::COMPARE_LIVE,
      core::delegate<bool(ecs::entity)>::bind<&ecs::world::is_alive>(&world)
    );
    remap.resize(instanceCount);
    for (u32 entry = 0; entry < instanceCount; ++entry) {
        const std::optional<prefab_link> link =
          detail::read_component<prefab_link>(instanceArchive, entry, ids.prefabLink);
        if (!link.has_value() || link->assetGuid.is_null() ||
          link_owner(source, instanceEntities[entry]).is_null()) {
            continue;
        }
        linkGuids[entry] = link->assetGuid;
        const auto found = assetByGuid.find(link->assetGuid);
        if (found == assetByGuid.end() || assetSeen[found->second]) {
            continue;
        }
        matched[entry] = found->second;
        assetSeen[found->second] = true;
        remap.set(entry, ecs::entity::archive_local(found->second));
    }

    const ecs::component_registry &registry = world.registry();
    const std::span<const ecs::archive_entry> instanceEntries = instanceArchive.entries();
    const std::span<const ecs::archive_entry> assetEntries = assetArchive.entries();
    const bool persisted = assetArchive.source() == ecs::archive_source::PERSISTED;
    ecs::entity_remap assetRemap(
      {},
      persisted ? ecs::entity_remap::policy::COMPARE_FILE : ecs::entity_remap::policy::COMPARE_LIVE
    );
    prefab_diff result = {};
    for (u32 entry = 0; entry < instanceCount; ++entry) {
        if (matched[entry] == NO_ENTRY) {
            entity_diff added = {};
            added.assetGuid = linkGuids[entry];
            added.instanceEntity = instanceEntities[entry];
            added.kind = entity_diff_kind::ADDED;
            result.entries.push_back(std::move(added));
            continue;
        }
        const ecs::archive_entry &instanceEntry = instanceEntries[entry];
        const ecs::archive_entry &assetEntry = assetEntries[matched[entry]];
        std::vector<core::string_id> changed = {};
        const ecs::component_mask combined = instanceEntry.mask | assetEntry.mask;
        combined.for_each_set([&](ecs::component_id id) {
            if (id == ids.guid || id == ids.prefabLink || id == ids.prefabInstance) {
                return;
            }
            const ecs::component_info &info = registry.info(id);
            if (info.is_transient() || info.switches.is_valid()) {
                return;
            }
            // A changed switch belongs to the same override as the value, even when both differ.
            if (info.is_switchable() && instanceEntry.mask.test(info.offTag) != assetEntry.mask.test(info.offTag)) {
                changed.push_back(info.name);
                return;
            }
            const ecs::archive_component *mine = find_component(instanceEntry, id);
            const ecs::archive_component *theirs = find_component(assetEntry, id);
            if (mine == nullptr || theirs == nullptr) {
                changed.push_back(info.name);
                return;
            }
            if (id == ids.parent) {
                parent myLink = {};
                parent theirLink = {};
                std::memcpy(&myLink, mine->bytes.data(), sizeof(parent));
                std::memcpy(&theirLink, theirs->bytes.data(), sizeof(parent));
                const ecs::entity myParent = remap.resolve(myLink.value);
                if (!(myParent == theirLink.value) || myLink.siblingIndex != theirLink.siblingIndex) {
                    changed.push_back(info.name);
                }
                return;
            }
            if (info.is_tag()) {
                return;
            }
            const detail::component_image image = remapped_image(info, mine->bytes, remap);
            const std::optional<std::string> myText = component_text(info, image.data());
            std::optional<std::string> theirText = {};
            if (info.reflection == nullptr && info.serializer.remapEntities != nullptr) {
                // Both images can carry redundant marks for empty links. Let the serializer compare
                // private copies in the asset's index space, applying file rules only to a saved asset.
                if (assetRemap.size() == 0) {
                    assetRemap.resize(assetArchive.entity_count());
                    for (u32 index = 0; index < assetRemap.size(); ++index) {
                        assetRemap.set(index, ecs::entity::archive_local(index));
                    }
                }
                const detail::component_image saved = remapped_image(info, theirs->bytes, assetRemap);
                theirText = component_text(info, saved.data());
            } else {
                theirText = component_text(info, theirs->bytes.data());
            }
            if (!myText.has_value() || !theirText.has_value() || *myText != *theirText) {
                changed.push_back(info.name);
            }
        });
        if (!changed.empty()) {
            entity_diff modified = {};
            modified.assetGuid = linkGuids[entry];
            modified.instanceEntity = instanceEntities[entry];
            modified.kind = entity_diff_kind::MODIFIED;
            modified.components = std::move(changed);
            result.entries.push_back(std::move(modified));
        }
    }
    for (u32 entry = 0; entry < assetArchive.entity_count(); ++entry) {
        if (assetSeen[entry]) {
            continue;
        }
        entity_diff removed = {};
        removed.assetGuid = detail::entry_guid(assetArchive, entry, ids).value_or(core::uuid());
        removed.kind = entity_diff_kind::REMOVED;
        result.entries.push_back(std::move(removed));
    }
    return result;
}

core::result<void> revert(scene &target, ecs::entity root) {
    ecs::world &world = target.world();
    const prefab_instance *instance = world.get<const prefab_instance>(root);
    if (instance == nullptr) {
        return not_instance(root);
    }
    const prefab_asset *asset = instance->prefab.get();
    if (asset == nullptr || asset->archive == nullptr) {
        return not_loaded(root, instance->prefab.id());
    }
    if (asset->componentValuesStripped) {
        return incomplete_prefab(asset->id);
    }
    const std::optional<core::uuid> rootGuid = target.guid_of(root);
    const core::string_id rootName = target.name_of(root);
    const bool hasName = world.has_raw(root, target.ids().name);
    const std::optional<math::transform> rootLocal = target.local_transform_of(root);
    const ecs::entity parentEntity = target.tree().parent_of(root);
    const u32 index = parentEntity.is_null() ? APPEND_CHILD : target.tree().sibling_index(root);
    const std::optional<scene_id> owner = target.root_owner(root);
    u32 rootPosition = index;
    if (parentEntity.is_null()) {
        const std::span<const root_entry> roots = target.roots();
        for (u32 slot = 0; slot < roots.size(); ++slot) {
            if (roots[slot].entity == root) {
                rootPosition = slot;
                break;
            }
        }
    }
    // Everything the re-instantiation could reject is checked while the instance still exists.
    CONJURE_TRY(check_reinstantiable(target, *asset, parentEntity));

    // The asset payload stays resident across the destroy: keep the archive alive by value.
    const prefab_asset kept = *asset;
    CONJURE_TRY(target.destroy_now(root));

    instantiate_options options = {};
    options.parent = parentEntity;
    options.index = rootPosition;
    options.owner = owner.value_or(scene_id{});
    if (hasName) {
        options.rootName = rootName;
    }
    if (rootLocal.has_value()) {
        options.rootTransform = local_transform::from_transform(*rootLocal);
    }
    CONJURE_TRY_ASSIGN(const ecs::entity created, instantiate(target, kept, options));
    if (rootGuid.has_value()) {
        CONJURE_TRY(target.set_guid(created, *rootGuid));
    }
    return core::result<void>::success();
}

core::result<prefab_document> apply(const scene &source, ecs::entity root) {
    const ecs::world &world = source.world();
    const scene_component_ids &ids = source.ids();
    const prefab_instance *instance = world.get<prefab_instance>(root);
    if (instance == nullptr) {
        return not_instance(root);
    }
    // Apply drops the root marker in the same pass that assigns entry guids.
    CONJURE_TRY_ASSIGN(const auto captured, capture_prefab(source, root));
    const ecs::component_registry &registry = world.registry();
    prefab_document document = {};
    document.name = source.name_of(root).view();
    // A v1 file can contain repeated links. The first in hierarchy order keeps the guid.
    std::unordered_set<core::uuid> usedLinks = {};
    document.archive = std::make_shared<const ecs::entity_archive>(
      detail::clone_archive(captured, [&](u32 index, ecs::archive_entry &entry) {
          const auto link = detail::read_component<prefab_link>(captured, index, ids.prefabLink);
          // An external handle is already null in the archive. Consult the live link before adopting
          // a part that a script moved here from a different instance.
          const auto id = detail::entry_guid(captured, index, ids);
          const bool keepLink = link && !link->assetGuid.is_null() &&
            (!id || !link_owner(source, source.find_guid(*id)).is_null()) && usedLinks.insert(link->assetGuid).second;
          const core::uuid entryGuid = keepLink ? link->assetGuid : core::uuid::generate();
          detail::set_entry_component(entry, ids.guid, guid{entryGuid});
          detail::set_entry_component(entry, ids.prefabLink, prefab_link{entryGuid});
          if (index == 0) {
              detail::remove_entry_component(registry, entry, ids.prefabInstance);
          }
      })
    );
    return document;
}

u32 refresh_instances(scene &target, const assets::asset_id &prefab, bool onlyUnmodified) {
    std::vector<ecs::entity> candidates = {};
    target.world().view<const prefab_instance>().for_each([&](ecs::entity entity, const prefab_instance &instance) {
        if (instance.prefab.id() == prefab) {
            candidates.push_back(entity);
        }
    });
    u32 reverted = 0;
    for (const ecs::entity root : candidates) {
        if (!target.contains(root)) {
            continue;
        }
        if (onlyUnmodified) {
            const core::result<prefab_diff> changes = diff(target, root);
            if (!changes.has_value() || !changes.value().empty()) {
                continue;
            }
        }
        if (revert(target, root).has_value()) {
            ++reverted;
        }
    }
    return reverted;
}

core::result<void> unpack(scene &target, ecs::entity root, bool recursive) {
    ecs::world &world = target.world();
    const scene_component_ids &ids = target.ids();
    if (!world.has_raw(root, ids.prefabInstance)) {
        return not_instance(root);
    }
    ecs::command_buffer commands(world);
    core::small_vector<ecs::entity, 64> stack = {};
    stack.push_back(root);
    while (!stack.empty()) {
        const ecs::entity current = stack.back();
        stack.pop_back();
        const ecs::component_mask mask = world.mask_of(current);
        const bool nestedRoot = !(current == root) && mask.test(ids.prefabInstance);
        if (nestedRoot && !recursive) {
            continue;
        }
        if (mask.test(ids.prefabInstance)) {
            commands.remove_raw(current, ids.prefabInstance);
        }
        if (mask.test(ids.prefabLink)) {
            commands.remove_raw(current, ids.prefabLink);
        }
        for (const ecs::entity child : target.tree().children_of(current)) {
            stack.push_back(child);
        }
    }
    const ecs::flush_report report = world.flush(commands);
    CONJURE_UNUSED(report);
    return core::result<void>::success();
}
}


/*===========================================================================*/
/*===========================================================================*/
// prefab_builder

prefab_builder::prefab_builder(const ecs::component_registry &registry) :
    mRegistry(&registry),
    mIds(scene_component_ids::resolve(registry)) {}

prefab_builder::~prefab_builder() {
    destroy_images();
}

u32 prefab_builder::add_node(u32 parentIndex, std::string_view name, const local_transform &transform) {
    node added = {};
    added.parentIndex = parentIndex;
    added.name = core::string_id(name);
    added.transform = transform;
    mNodes.push_back(std::move(added));
    return static_cast<u32>(mNodes.size() - 1);
}

core::result<void> prefab_builder::add_component_json(
  u32 nodeIndex,
  core::string_id component,
  const core::json::value &value
) {
    if (nodeIndex >= mNodes.size()) {
        return core::make_error(scene_error::BUILDER_INVALID, "node {} does not exist", nodeIndex);
    }
    const ecs::component_id id = mRegistry->find(component);
    if (!id.is_valid() || id == detail::UNRESOLVED_COMPONENTS_ID) {
        return core::make_error(
          ecs::ecs_error::UNKNOWN_COMPONENT,
          "component '" + component.to_string() + "' is not registered"
        );
    }
    if (is_reserved(id)) {
        return core::make_error(scene_error::BUILDER_INVALID, "component '{}' is owned by the builder", component);
    }
    const ecs::component_info &info = mRegistry->info(id);
    if (info.is_tag()) {
        return add_tag(nodeIndex, id);
    }
    // A fresh image (zeroed bytes) default-constructed in place, or the registered default value.
    detail::component_image image(info, nullptr);
    if (info.ops.constructDefault != nullptr) {
        info.ops.constructDefault(image.data(), 1);
    } else if (!info.defaultValue.empty()) {
        std::memcpy(image.data(), info.defaultValue.data(), info.size);
    }
    CONJURE_TRY(ecs::read_component_json(info, image.data(), value));
    std::vector<node_component> &components = mNodes[nodeIndex].components;
    for (node_component &existing : components) {
        if (existing.id == id) {
            if (info.ops.destruct != nullptr) {
                info.ops.destruct(existing.bytes.data(), 1);
            }
            existing.bytes = image.release();
            return core::result<void>::success();
        }
    }
    components.push_back(node_component{id, image.release()});
    return core::result<void>::success();
}

core::result<void> prefab_builder::add_component_raw(
  u32 nodeIndex,
  ecs::component_id component,
  std::span<const std::byte> bytes
) {
    if (nodeIndex >= mNodes.size()) {
        return core::make_error(scene_error::BUILDER_INVALID, "node {} does not exist", nodeIndex);
    }
    if (!mRegistry->is_registered(component) || component == detail::UNRESOLVED_COMPONENTS_ID) {
        return core::make_error(ecs::ecs_error::UNKNOWN_COMPONENT, "component id is not registered");
    }
    if (is_reserved(component)) {
        return core::make_error(scene_error::BUILDER_INVALID, "component {} is owned by the builder", component.value);
    }
    const ecs::component_info &info = mRegistry->info(component);
    if (info.is_tag()) {
        return add_tag(nodeIndex, component);
    }
    if (bytes.size() != info.size) {
        return core::make_error(scene_error::BUILDER_INVALID, "component '{}' needs {} bytes, {} given", info.name,
          info.size, bytes.size());
    }
    detail::component_image image(info, bytes.data());
    std::vector<node_component> &components = mNodes[nodeIndex].components;
    for (node_component &existing : components) {
        if (existing.id == component) {
            if (info.ops.destruct != nullptr) {
                info.ops.destruct(existing.bytes.data(), 1);
            }
            existing.bytes = image.release();
            return core::result<void>::success();
        }
    }
    components.push_back(node_component{component, image.release()});
    return core::result<void>::success();
}

core::result<void> prefab_builder::add_tag(u32 nodeIndex, ecs::component_id component) {
    if (nodeIndex >= mNodes.size()) {
        return core::make_error(scene_error::BUILDER_INVALID, "node {} does not exist", nodeIndex);
    }
    if (!mRegistry->is_registered(component) || component == detail::UNRESOLVED_COMPONENTS_ID) {
        return core::make_error(ecs::ecs_error::UNKNOWN_COMPONENT, "component id is not registered");
    }
    if (is_reserved(component)) {
        return core::make_error(scene_error::BUILDER_INVALID, "component {} is owned by the builder", component.value);
    }
    if (!mRegistry->info(component).is_tag()) {
        return core::make_error(scene_error::BUILDER_INVALID, "component '{}' is not a tag",
          mRegistry->info(component).name);
    }
    std::vector<ecs::component_id> &tags = mNodes[nodeIndex].tags;
    if (std::find(tags.begin(), tags.end(), component) == tags.end()) {
        tags.push_back(component);
    }
    return core::result<void>::success();
}

core::result<prefab_document> prefab_builder::build(std::string_view name) const {
    const u32 count = static_cast<u32>(mNodes.size());
    u32 rootCount = 0;
    for (const node &entry : mNodes) {
        if (entry.parentIndex == NO_PARENT) {
            ++rootCount;
        } else if (entry.parentIndex >= count) {
            return core::make_error(scene_error::BUILDER_INVALID, "node parent {} does not exist", entry.parentIndex);
        }
    }
    if (rootCount != 1) {
        return core::make_error(scene_error::BUILDER_INVALID, "a prefab needs exactly one root node, {} given",
          rootCount);
    }

    // Hierarchy order: the root, then depth first with children in insertion order.
    std::vector<std::vector<u32>> childLists(count);
    u32 root = 0;
    for (u32 index = 0; index < count; ++index) {
        if (mNodes[index].parentIndex == NO_PARENT) {
            root = index;
        } else {
            childLists[mNodes[index].parentIndex].push_back(index);
        }
    }
    std::vector<u32> order = {};
    std::vector<u32> position(count, NO_ENTRY);
    std::vector<u32> stack = {root};
    while (!stack.empty()) {
        const u32 current = stack.back();
        stack.pop_back();
        position[current] = static_cast<u32>(order.size());
        order.push_back(current);
        const std::vector<u32> &list = childLists[current];
        for (usize slot = list.size(); slot > 0; --slot) {
            stack.push_back(list[slot - 1]);
        }
    }
    if (order.size() != count) {
        return core::make_error(scene_error::BUILDER_INVALID, "node parents form a cycle");
    }
    for (const u32 index : order) {
        u32 depth = 0;
        u32 current = index;
        while (mNodes[current].parentIndex != NO_PARENT) {
            current = mNodes[current].parentIndex;
            ++depth;
        }
        if (depth >= MAX_HIERARCHY_DEPTH) {
            return core::make_error(scene_error::HIERARCHY_TOO_DEEP, "node {} sits at depth {}", index, depth);
        }
    }

    ecs::entity_archive archive(*mRegistry);
    for (const u32 index : order) {
        const node &source = mNodes[index];
        ecs::archive_entry entry = {};
        const core::uuid id = core::uuid::generate();
        detail::set_entry_component(entry, mIds.guid, guid{id});
        detail::set_entry_component(entry, mIds.name, name_component{source.name});
        detail::set_entry_component(entry, mIds.localTransform, source.transform);
        detail::set_entry_component(entry, mIds.prefabLink, prefab_link{id});
        if (source.parentIndex != NO_PARENT) {
            parent link = {};
            link.value = ecs::entity::archive_local(position[source.parentIndex]);
            const std::vector<u32> &siblings = childLists[source.parentIndex];
            link.siblingIndex = static_cast<u32>(std::find(siblings.begin(), siblings.end(), index) - siblings.begin());
            detail::set_entry_component(entry, mIds.parent, link);
        }
        for (const node_component &component : source.components) {
            const ecs::component_info &info = mRegistry->info(component.id);
            detail::component_image image(info, component.bytes.data());
            ecs::archive_component copy = {};
            copy.id = component.id;
            copy.bytes = image.release();
            entry.components.push_back(std::move(copy));
            entry.mask.set(component.id);
        }
        for (const ecs::component_id tagId : source.tags) {
            ecs::archive_component copy = {};
            copy.id = tagId;
            entry.components.push_back(std::move(copy));
            entry.mask.set(tagId);
        }
        std::sort(entry.components.begin(), entry.components.end(),
          [](const ecs::archive_component &left, const ecs::archive_component &right) {
              return left.id.value < right.id.value;
          });
        archive.push_entry(std::move(entry));
    }
    CONJURE_TRY(archive.validate());

    prefab_document document = {};
    document.name = std::string(name);
    document.archive = std::make_shared<const ecs::entity_archive>(std::move(archive));
    return document;
}

bool prefab_builder::is_reserved(ecs::component_id id) const noexcept {
    // Everything build() writes from the node itself: a second copy through add_component_* would make
    // the entry carry the component twice (ARCHIVE_CORRUPT at build) instead of BUILDER_INVALID now.
    const bool structural = id == mIds.parent || id == mIds.children || id == mIds.guid || id == mIds.prefabLink;
    const bool authored = id == mIds.name || id == mIds.localTransform;
    const bool companion = id == mIds.worldTransform || id == mIds.renderWorldTransform || id == mIds.transformState
      || id == mIds.transformDirty || id == mIds.inactive;
    if (structural || authored || companion) {
        return true;
    }
    for (u32 level = 1; level < MAX_HIERARCHY_DEPTH; ++level) {
        if (id == mIds.depth[level]) {
            return true;
        }
    }
    return false;
}

void prefab_builder::destroy_images() noexcept {
    for (node &entry : mNodes) {
        for (node_component &component : entry.components) {
            if (component.bytes.empty()) {
                continue;
            }
            const ecs::component_info &info = mRegistry->info(component.id);
            if (info.ops.destruct != nullptr) {
                info.ops.destruct(component.bytes.data(), 1);
            }
            component.bytes.clear();
        }
    }
    mNodes.clear();
}
}
