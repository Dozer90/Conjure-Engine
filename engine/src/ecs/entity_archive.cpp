#include "conjure/ecs/entity_archive.h"

#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/world.h"

#include "conjure/core/assert.h"
#include "conjure/core/containers/flat_hash_map.h"

#include <algorithm>
#include <cstring>
#include <format>
#include <utility>

using namespace conjure;
using namespace conjure::ecs;

/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

component_payload::component_payload() noexcept = default;

component_payload::~component_payload() = default;

component_payload::component_payload(component_payload &&other) noexcept :
    mPlace(other.mPlace),
    mOutside(std::move(other.mOutside)),
    mSize(std::exchange(other.mSize, 0u)) {}

component_payload &component_payload::operator=(component_payload &&other) noexcept {
    if (this != &other) {
        mPlace = other.mPlace;
        mOutside = std::move(other.mOutside);
        mSize = std::exchange(other.mSize, 0u);
    }
    return *this;
}

core::result<std::span<const std::byte>> conjure::ecs::current_bytes(
  const component_info &info,
  const archive_component &component,
  std::vector<std::byte> &converted
) {
    const bool isRedefined = component.layout != nullptr && component.layout != info.reflection;
    const usize expected = isRedefined ? component.layout->size : info.is_tag() ? 0u : info.size;
    if (component.bytes.size() != expected) {
        return core::make_error(
          ecs_error::ARCHIVE_CORRUPT,
          std::format("payload of '{}' has {} bytes, expected {}", info.name, component.bytes.size(), expected)
        );
    }
    if (!isRedefined) {
        return std::span<const std::byte>(component.bytes);
    }
    converted = convert_component(*component.layout, component.bytes, info);
    return std::span<const std::byte>(converted);
}

entity_archive::entity_archive(const component_registry &registry, archive_source source) noexcept :
    mRegistry(&registry),
    mSource(source) {}

entity_archive::~entity_archive() {
    destroy_payloads();
}

entity_archive::entity_archive(entity_archive &&other) noexcept :
    mRegistry(other.mRegistry),
    mSource(other.mSource),
    mEntries(std::move(other.mEntries)) {
    other.mEntries.clear();
}

entity_archive &entity_archive::operator=(entity_archive &&other) noexcept {
    if (this != &other) {
        destroy_payloads();
        mRegistry = other.mRegistry;
        mSource = other.mSource;
        mEntries = std::move(other.mEntries);
        other.mEntries.clear();
    }
    return *this;
}


/*===========================================================================*/
/*===========================================================================*/
// Public methods

component_payload component_payload::zeroed(const component_info &info) {
    return storage(info.size, info.alignment, info.is_trivial());
}

component_payload component_payload::copy_of(const component_info &info, const void *object) {
    component_payload bytes = zeroed(info);
    if (bytes.empty()) {
        return bytes;
    }
    if (info.ops.copy != nullptr) {
        info.ops.copy(bytes.data(), object, 1);
    } else {
        std::memcpy(bytes.data(), object, info.size);
    }
    return bytes;
}

component_payload component_payload::plain(std::span<const std::byte> value, usize alignment) {
    component_payload bytes = storage(value.size(), alignment, true);
    if (!value.empty()) {
        std::memcpy(bytes.data(), value.data(), value.size());
    }
    return bytes;
}

component_payload component_payload::plain_copy() const {
    component_payload bytes = {};
    bytes.mSize = mSize;
    if (mOutside != nullptr) {
        bytes.resize(mSize);
        std::memcpy(bytes.data(), data(), mSize);
    } else {
        bytes.mPlace = mPlace;
    }
    return bytes;
}

void component_payload::resize(usize size) {
    mOutside = size != 0 ? std::make_unique<std::byte[]>(size) : nullptr;
    mSize = static_cast<u32>(size);
}

void component_payload::clear() noexcept {
    mOutside.reset();
    mSize = 0;
}

core::result<entity_archive> entity_archive::capture(
  const world &source,
  std::span<const entity> entities,
  archive_options options
) {
    if (source.is_locked()) {
        return core::make_error(ecs_error::STRUCTURE_LOCKED, "entity_archive::capture while the world is locked");
    }
    const component_registry &registry = source.registry();
    entity_archive archive(registry);

    core::flat_hash_map<entity, u32> localIndex = {};
    localIndex.reserve(entities.size());
    for (usize index = 0; index < entities.size(); ++index) {
        if (!source.is_alive(entities[index])) {
            return core::make_error(ecs_error::ENTITY_NOT_ALIVE, "entity {} is not alive", entities[index]);
        }
        localIndex.try_emplace(entities[index], static_cast<u32>(index));
    }

    archive.mEntries.reserve(entities.size());
    for (const entity target : entities) {
        archive_entry entry = {};
        const component_mask mask = source.mask_of(target);
        const u32 held = mask.count();
        entry.components.reserve(options.only != nullptr ? std::min(held, options.only->count()) : held);
        mask.for_each_set([&](component_id id) {
            if (options.only != nullptr && !options.only->test(id)) {
                return;
            }
            const component_info &info = registry.info(id);
            if (info.is_transient()) {
                return;
            }
            archive_component component = {};
            component.id = id;
            component.layout = has_flag(info.flags, component_flags::DYNAMIC) ? info.reflection : nullptr;
            if (!info.is_tag()) {
                component.bytes = component_payload::copy_of(info, source.get_raw(target, id));
            }
            entry.mask.set(id);
            entry.components.push_back(std::move(component));
        });
        archive.mEntries.push_back(std::move(entry));
    }

    // Internal references become local indices; external ones null unless kept. Reflection-less types
    // that store references of their own (R29 script sets) rewrite them through their hook with the
    // same table world::instantiate applies on the way back. Indexed, so each hook lookup is a binary
    // search instead of a scan over every captured entity.
    const bool keep = options.keepExternalReferences || options.keepSerializerReferences;
    std::optional<entity_remap> table = {};         // most scenes hold no such type
    for (archive_entry &entry : archive.mEntries) {
        for (archive_component &component : entry.components) {
            const component_info &info = registry.info(component.id);
            if (info.reflection == nullptr && info.serializer.remapEntities != nullptr && !info.is_tag()) {
                if (!table.has_value()) {
                    table.emplace(
                      std::vector<entity>(entities.begin(), entities.end()),
                      keep ? entity_remap::policy::PRESERVE : entity_remap::policy::SAVE_LOCAL
                    );
                    table->index_targets();
                }
                info.serializer.remapEntities(component.bytes.data(), *table);
            }
            for (const u32 offset : info.entityFieldOffsets) {
                entity reference = {};
                std::memcpy(&reference, component.bytes.data() + offset, sizeof(entity));
                if (reference.is_null()) {
                    continue;
                }
                const auto found = localIndex.find(reference);
                if (found != localIndex.end()) {
                    reference = entity::archive_local(found->second);
                } else if (!options.keepExternalReferences) {
                    reference = NULL_ENTITY;
                }
                std::memcpy(component.bytes.data() + offset, &reference, sizeof(entity));
            }
        }
    }
    return archive;
}

core::result<void> entity_archive::validate() const {
    const u32 count = entity_count();
    std::vector<std::byte> converted = {};
    for (u32 index = 0; index < mEntries.size(); ++index) {
        const archive_entry &entry = mEntries[index];
        component_mask seen = {};
        for (const archive_component &component : entry.components) {
            if (!mRegistry->is_registered(component.id)) {
                return core::make_error(
                  ecs_error::ARCHIVE_CORRUPT,
                  std::format("entry {}: unregistered component id", index)
                );
            }
            if (!entry.mask.test(component.id)) {
                return core::make_error(
                  ecs_error::ARCHIVE_CORRUPT,
                  std::format("entry {}: component missing from the mask", index)
                );
            }
            if (seen.test(component.id)) {
                return core::make_error(ecs_error::ARCHIVE_CORRUPT, "entry {}: duplicate component", index);
            }
            seen.set(component.id);

            const component_info &info = mRegistry->info(component.id);
            const core::result<std::span<const std::byte>> bytes = current_bytes(info, component, converted);
            if (!bytes.has_value()) {
                return core::make_error(
                  ecs_error::ARCHIVE_CORRUPT,
                  std::format("entry {}: {}", index, bytes.get_error().message())
                );
            }
            for (const u32 offset : info.entityFieldOffsets) {
                entity reference = {};
                std::memcpy(&reference, bytes.value().data() + offset, sizeof(entity));
                if (reference.is_archive_local() && reference.index >= count) {
                    return core::make_error(
                      ecs_error::ARCHIVE_CORRUPT,
                      std::format(
                        "entry {}: local reference {} is outside the archive of {} entries",
                        index,
                        reference.index,
                        count
                      )
                    );
                }
            }
        }
        if (seen != entry.mask) {
            return core::make_error(ecs_error::ARCHIVE_CORRUPT, "entry {}: mask bit without a component", index);
        }
    }
    return core::result<void>::success();
}

void entity_archive::push_entry(archive_entry entry) {
    for (archive_component &component : entry.components) {
        if (component.layout == nullptr && mRegistry->is_registered(component.id)) {
            const component_info &info = mRegistry->info(component.id);
            component.layout = has_flag(info.flags, component_flags::DYNAMIC) ? info.reflection : nullptr;
        }
    }
    mEntries.push_back(std::move(entry));
}

void entity_archive::reserve(usize count) {
    mEntries.reserve(count);
}

std::span<std::byte> entity_archive::mutable_component_bytes(u32 entryIndex, component_id id) noexcept {
    if (entryIndex >= mEntries.size() || !mRegistry->is_registered(id) || !mRegistry->info(id).is_trivial()) {
        return {};
    }
    for (archive_component &component : mEntries[entryIndex].components) {
        if (component.id == id) {
            return component.bytes;
        }
    }
    return {};
}

std::span<const std::byte> entity_archive::component_bytes(u32 entryIndex, component_id id) const noexcept {
    const archive_component *component = find_component(entryIndex, id);
    return component != nullptr ? std::span<const std::byte>(component->bytes) : std::span<const std::byte>();
}

const archive_component *entity_archive::find_component(u32 entryIndex, component_id id) const noexcept {
    if (entryIndex >= mEntries.size()) {
        return nullptr;
    }
    const std::vector<archive_component> &components = mEntries[entryIndex].components;
    const auto found = std::ranges::find(components, id, &archive_component::id);
    return found != components.end() ? &*found : nullptr;
}


std::optional<entity_archive> entity_archive::without_components(std::span<const component_id> components) const {
    component_mask left = {};
    for (const component_id id : components) {
        if (mRegistry->is_registered(id)) {
            left.set(id);
            // The switch goes with its component.
            if (mRegistry->info(id).offTag.is_valid()) {
                left.set(mRegistry->info(id).offTag);
            }
        }
    }
    const bool holds = std::any_of(mEntries.begin(), mEntries.end(), [&left](const archive_entry &entry) {
        return entry.mask.contains_any(left);
    });
    if (!holds) {
        return std::nullopt;
    }

    entity_archive copy(*mRegistry, mSource);
    copy.mEntries.reserve(mEntries.size());
    for (const archive_entry &entry : mEntries) {
        archive_entry kept = {};
        kept.mask = entry.mask & ~left;
        kept.components.reserve(entry.components.size());
        for (const archive_component &component : entry.components) {
            if (left.test(component.id)) {
                continue;
            }
            archive_component value = {};
            value.id = component.id;
            value.layout = component.layout;
            if (!component.bytes.empty()) {
                // Guarded as destroy_payloads is: an id the registry does not know has no ops to run.
                const component_info *info =
                  mRegistry->is_registered(component.id) ? &mRegistry->info(component.id) : nullptr;
                value.bytes = info != nullptr && info->ops.copy != nullptr
                  ? component_payload::copy_of(*info, component.bytes.data()) : component.bytes.plain_copy();
            }
            kept.components.push_back(std::move(value));
        }
        copy.mEntries.push_back(std::move(kept));
    }
    return copy;
}


/*===========================================================================*/
/*===========================================================================*/
// Private methods

component_payload component_payload::storage(usize size, usize alignment, bool isPlain) {
    component_payload bytes = {};
    if (isPlain && size <= PLACE_SIZE && alignment <= PLACE_ALIGNMENT) {
        bytes.mSize = static_cast<u32>(size);
    } else {
        bytes.resize(size);
    }
    return bytes;
}

void entity_archive::destroy_payloads() noexcept {
    for (archive_entry &entry : mEntries) {
        for (archive_component &component : entry.components) {
            if (component.bytes.empty() || !mRegistry->is_registered(component.id)) {
                continue;
            }
            const component_info &info = mRegistry->info(component.id);
            if (info.ops.destruct != nullptr) {
                info.ops.destruct(component.bytes.data(), 1);
            }
            component.bytes.clear();
        }
    }
    mEntries.clear();
}
