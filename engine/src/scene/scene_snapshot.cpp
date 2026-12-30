#include "conjure/scene/scene_snapshot.h"

#include "scene/archive_tools.h"

#include "conjure/scene/components.h"
#include "conjure/scene/scene_error.h"
#include "conjure/scene/scene_serializer.h"

#include "conjure/core/assert.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/reflect/field_info.h"
#include "conjure/core/reflect/type_info.h"
#include "conjure/core/string_utils.h"
#include "conjure/ecs/ecs_error.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/serialization.h"

#include <algorithm>
#include <format>
#include <string>
#include <utility>
#include <vector>

namespace conjure::scene {

namespace {

    using core::reflect::field_info;
    using core::reflect::field_kind;
    using core::reflect::type_info;

    // The guid component, spelled apart from the parameters named guid that would hide it.
    using guid_component = conjure::scene::guid;

    /// <summary>
    /// Calls 'visit(pointer)' for every entity value of a reflected type, walking nested structs and fixed arrays
    /// the way the default serializer writes them (the editor's own externalisation walks the same shape).
    /// </summary>
    template <typename Visitor>
    void visit_entity_fields(const type_info &type, const std::string &prefix, Visitor &&visit) {
        for (const field_info &field : type.fields) {
            // Use the same token escaping as the live editor read, including inside arrays of structs.
            std::string pointer = prefix + "/";
            if (field.name.find_first_of("~/") == std::string::npos) {
                pointer += field.name;
            } else {
                pointer += core::str::replace_all(core::str::replace_all(field.name, "~", "~0"), "/", "~1");
            }
            if (field.kind == field_kind::ENTITY) {
                visit(pointer);
            } else if (field.kind == field_kind::STRUCT && field.structType != nullptr) {
                visit_entity_fields(*field.structType, pointer, visit);
            } else if (field.kind == field_kind::ARRAY) {
                for (u32 index = 0; index < field.arrayCount; ++index) {
                    const std::string element = std::format("{}/{}", pointer, index);
                    if (field.elementKind == field_kind::ENTITY) {
                        visit(element);
                    } else if (field.elementKind == field_kind::STRUCT && field.structType != nullptr) {
                        visit_entity_fields(*field.structType, element, visit);
                    }
                }
            }
        }
    }

    /// <summary>
    /// The live entity an archive's {"external":"<index>:<generation>"} names, or NULL_ENTITY when malformed.
    /// </summary>
    [[nodiscard]] ecs::entity parse_external(std::string_view text) noexcept {
        const usize colon = text.find(':');
        if (colon == std::string_view::npos) {
            return ecs::NULL_ENTITY;
        }
        const std::optional<u32> index = core::str::parse_integer<u32>(text.substr(0, colon));
        const std::optional<u32> generation = core::str::parse_integer<u32>(text.substr(colon + 1));
        if (!index.has_value() || !generation.has_value()) {
            return ecs::NULL_ENTITY;
        }
        return ecs::entity{*index, *generation};
    }

    /// <summary>
    /// The guid of an archive entry, given the registry's guid component id.
    /// </summary>
    [[nodiscard]] std::optional<core::uuid> guid_at(
      const ecs::entity_archive &archive,
      u32 entry,
      ecs::component_id guidId
    ) noexcept {
        const std::optional<guid_component> value = detail::read_component<guid_component>(archive, entry, guidId);
        if (!value.has_value() || value->value.is_null()) {
            return std::nullopt;
        }
        return value->value;
    }

    /// <summary>
    /// Writes a component through its serializer and parses the text back into a document.
    /// </summary>
    [[nodiscard]] core::result<core::json::document> write_json(const ecs::component_info &info, const void *bytes) {
        core::json::writer out = {};
        CONJURE_TRY(ecs::write_component_json(info, bytes, out));
        CONJURE_TRY_ASSIGN(core::json::document document, core::json::document::parse(out.finish()));
        if (!document.root().is_object()) {
            return core::json::document::object();
        }
        return document;
    }
}


/*===========================================================================*/
/*===========================================================================*/
// scene_snapshot

scene_snapshot::scene_snapshot(const ecs::component_registry &registry) noexcept :
    archive(registry) {}

scene_snapshot::~scene_snapshot() {}

void scene_snapshot::index_guids() {
    guidIndex.clear();
    const ecs::component_id guidId = archive.registry().id_of<guid_component>();
    if (!guidId.is_valid()) {
        return;
    }
    const u32 count = archive.entity_count();
    guidIndex.reserve(count);
    for (u32 entry = 0; entry < count; ++entry) {
        const std::optional<core::uuid> value = guid_at(archive, entry, guidId);
        if (value.has_value()) {
            guidIndex.push_back(snapshot_guid_entry{*value, entry});
        }
    }
    // Stable, so the first of two entries sharing a guid stays in front and wins the lookup.
    std::stable_sort(
      guidIndex.begin(),
      guidIndex.end(),
      [](const snapshot_guid_entry &left, const snapshot_guid_entry &right) {
          return left.guid < right.guid;
      }
    );
}

bool scene_snapshot::contains(const core::uuid &guid) const noexcept {
    return find_entry(guid).has_value();
}

std::optional<u32> scene_snapshot::find_entry(const core::uuid &guid) const noexcept {
    const auto found = std::lower_bound(
      guidIndex.begin(),
      guidIndex.end(),
      guid,
      [](const snapshot_guid_entry &row, const core::uuid &wanted) {
          return row.guid < wanted;
      }
    );
    if (found == guidIndex.end() || found->guid != guid) {
        return std::nullopt;
    }
    return found->entry;
}

std::optional<core::uuid> scene_snapshot::entry_guid(u32 entry) const noexcept {
    if (entry >= archive.entity_count()) {
        return std::nullopt;
    }
    const ecs::component_id guidId = archive.registry().id_of<guid_component>();
    if (!guidId.is_valid()) {
        return std::nullopt;
    }
    return guid_at(archive, entry, guidId);
}

std::vector<core::uuid> scene_snapshot::subtree_guids(const core::uuid &guid) const {
    std::vector<core::uuid> guids = {};
    const std::optional<u32> rootEntry = find_entry(guid);
    if (!rootEntry.has_value()) {
        return guids;
    }
    const ecs::component_id guidId = archive.registry().id_of<guid_component>();
    const std::vector<u32> parents = detail::archive_parents(archive, scene_component_ids::resolve(archive.registry()));
    // Parents precede their children in a captured archive, but a hand-built one need not keep that order: the walk
    // repeats until no entry joins, which is one pass for a capture.
    std::vector<bool> inside(archive.entity_count(), false);
    inside[*rootEntry] = true;
    bool grew = true;
    while (grew) {
        grew = false;
        for (u32 entry = 0; entry < parents.size(); ++entry) {
            if (inside[entry] || parents[entry] == detail::NO_ENTRY || !inside[parents[entry]]) {
                continue;
            }
            inside[entry] = true;
            grew = true;
        }
    }
    guids.push_back(guid);
    for (u32 entry = 0; entry < inside.size(); ++entry) {
        if (!inside[entry] || entry == *rootEntry) {
            continue;
        }
        const std::optional<core::uuid> member = guid_at(archive, entry, guidId);
        if (member.has_value()) {
            guids.push_back(*member);
        }
    }
    return guids;
}

bool scene_snapshot::has_component(const core::uuid &guid, ecs::component_id id) const noexcept {
    if (!id.is_valid()) {
        return false;
    }
    const std::optional<u32> entry = find_entry(guid);
    if (!entry.has_value()) {
        return false;
    }
    return archive.entries()[*entry].mask.test(id);
}

core::result<core::json::document> scene_snapshot::component_json(
  const core::uuid &guid,
  ecs::component_id id,
  const scene &live
) const {
    const std::optional<u32> entry = find_entry(guid);
    if (!entry.has_value()) {
        return core::make_error(scene_error::GUID_NOT_FOUND, "the snapshot holds no entity with guid {}", guid);
    }
    const ecs::component_registry &registry = archive.registry();
    if (!registry.is_registered(id)) {
        return core::make_error(ecs::ecs_error::UNKNOWN_COMPONENT, "component id {}", id.value);
    }
    const ecs::component_info &info = registry.info(id);
    if (!archive.entries()[*entry].mask.test(id)) {
        return core::make_error(
          ecs::ecs_error::COMPONENT_NOT_PRESENT,
          "the snapshot's entity {} had no '{}' component",
          guid.to_string(),
          info.name.view()
        );
    }
    if (info.is_tag()) {
        return core::json::document::object();
    }
    const ecs::archive_component *component = archive.find_component(*entry, id);
    std::vector<std::byte> converted = {};
    const core::result<std::span<const std::byte>> converting = component != nullptr
      ? ecs::current_bytes(info, *component, converted)
      : core::make_error(ecs::ecs_error::ARCHIVE_CORRUPT, "no bytes of '{}'", info.name.view());
    if (!converting.has_value()) {
        return core::make_error(
          ecs::ecs_error::ARCHIVE_CORRUPT,
          "the snapshot's entity {}: {}",
          guid.to_string(),
          converting.get_error().message()
        );
    }
    const std::span<const std::byte> bytes = converting.value();

    if (info.reflection == nullptr) {
        if (info.serializer.remapEntities == nullptr) {
            return write_json(info, bytes.data());
        }
        // The serializer owns the JSON form, so its references cannot become guid strings: they become the live
        // entities that carry the referenced entries' guids, which is how the live component writes them.
        ecs::entity_remap toLive = {};
        toLive.resize(archive.entity_count());
        for (const snapshot_guid_entry &row : guidIndex) {
            toLive.set(row.entry, live.find_guid(row.guid));
        }
        detail::component_image copy(info, bytes.data());
        info.serializer.remapEntities(copy.data(), toLive);
        return write_json(info, copy.data());
    }

    // Reflected: the archive writes a reference to an entry as its local index; the editor's live read writes
    // the guid of the referenced entity.
    CONJURE_TRY_ASSIGN(core::json::document document, write_json(info, bytes.data()));
    const ecs::component_id guidId = registry.id_of<guid_component>();
    visit_entity_fields(*info.reflection, "", [&](const std::string &pointer) {
        const core::json::value current = document.at_pointer(pointer);
        if (!current.is_valid() || current.is_null()) {
            return;
        }
        std::optional<core::uuid> referenced = std::nullopt;
        if (current.is_integer()) {
            const u64 local = current.as_u64();
            if (local < archive.entity_count() && guidId.is_valid()) {
                referenced = guid_at(archive, static_cast<u32>(local), guidId);
            }
        } else if (current.is_object()) {
            const ecs::entity external = parse_external(current["external"].as_string());
            if (!external.is_null() && live.contains(external)) {
                referenced = live.guid_of(external);
            }
        }
        const bool written = referenced.has_value() ? document.set_pointer(pointer, referenced->to_string())
                                                    : document.set_pointer(pointer, nullptr);
        CONJURE_VERIFY(written, "could not write the entity reference at '{}'", pointer);
    });
    return document;
}


/*===========================================================================*/
/*===========================================================================*/
// Free functions

core::result<scene_snapshot> capture(const scene &source) {
    scene_snapshot snapshot(source.world().registry());
    std::vector<ecs::entity> entities = {};
    const std::span<const root_entry> roots = source.roots();
    snapshot.rootEntries.reserve(roots.size());
    snapshot.rootOwners.reserve(roots.size());
    for (const root_entry &entry : roots) {
        snapshot.rootEntries.push_back(static_cast<u32>(entities.size()));
        snapshot.rootOwners.push_back(entry.owner);
        source.tree().collect_subtree(entry.entity, entities);
    }
    CONJURE_TRY_ASSIGN(
      snapshot.archive,
      ecs::entity_archive::capture(source.world(), entities, {.keepSerializerReferences = true})
    );
    // restore() would refuse this layer only after it cleared the scene: refuse it now, while nothing is lost.
    CONJURE_TRY(detail::check_layers(snapshot.archive, source.ids(), entities));
    snapshot.originals = std::move(entities);
    snapshot.settings = source.settings();
    snapshot.name = std::string(source.name());
    snapshot.structureVersion = source.structure_version();
    snapshot.index_guids();
    return snapshot;
}

core::result<void> restore(scene &target, const scene_snapshot &snapshot) {
    target.clear();
    target.set_settings(snapshot.settings);
    target.set_name(snapshot.name);
    if (snapshot.archive.entity_count() == 0) {
        return core::result<void>::success();
    }

    instantiate_options options = {};
    options.guids = guid_policy::KEEP;
    ecs::entity root = {};
    const core::result<instantiate_report> instantiated = target.instantiate_archive(
      detail::borrow_archive(snapshot.archive),
      1,
      options,
      std::span<ecs::entity>(&root, 1)
    );
    if (!instantiated.has_value()) {
        target.clear();
        return instantiated.get_error();
    }

    // The archive is in hierarchy order, so the new roots already follow the snapshot's root order;
    // their owners come from the parallel list.
    const std::vector<ecs::entity> &entities = instantiated.value().entities;
    std::vector<ecs::entity> ordered = {};
    for (usize slot = 0; slot < snapshot.rootEntries.size(); ++slot) {
        const u32 entry = snapshot.rootEntries[slot];
        if (entry >= entities.size()) {
            continue;
        }
        const ecs::entity entity = entities[entry];
        if (!target.root_owner(entity).has_value()) {
            continue;
        }
        ordered.push_back(entity);
        const scene_id owner = slot < snapshot.rootOwners.size() ? snapshot.rootOwners[slot] : SCENE_ID_AUTHORED;
        CONJURE_TRY(target.set_root_owner(entity, owner));
    }
    CONJURE_TRY(target.set_root_order(ordered));
    return core::result<void>::success();
}
}
