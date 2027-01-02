#pragma once

#include "conjure/ecs/component.h"
#include "conjure/ecs/ecs_error.h"
#include "conjure/ecs/entity_labels.h"
#include "conjure/ecs/serialization.h"

#include "conjure/core/api.h"
#include "conjure/core/event.h"
#include "conjure/core/reflect/type_id.h"
#include "conjure/core/reflect/type_info.h"
#include "conjure/core/reflect/type_registry.h"
#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

// The component registry (docs/design/01_ecs.md 2.2, 4.2).
//
// One explicit registry object; worlds hold a non-owning reference to it and must be destroyed before
// it. Ids are assigned per name in registration order and never reused, so re-registering a name
// yields the same id (or NAME_CONFLICT when the layout differs). The constructor registers
// unresolved_components as id 0.
//
// A type registered with component_flags::SWITCHABLE brings a second entry, the tag "<name>:off" (TAG |
// EDITOR_HIDDEN, saved like any tag). component_info::offTag and component_info::switches link the two.
// Both appear at once, or neither when only one id is left. SWITCHABLE is not part of the layout: a
// registration that differs only there returns the existing id, and the type keeps what it has.

namespace conjure::ecs {

    class world;
    class component_registry;
    struct component_type_desc;

    /// <summary>
    /// One field of a runtime-described (C#) component.
    /// </summary>
    struct dynamic_field_desc {
        core::string_id name = {};
        core::reflect::type_id type = {};       // a primitive, math type, or type_id_of<entity>()
        u32 offset = 0;
    };

    /// <summary>
    /// A runtime-described component type. DYNAMIC | TRIVIAL are forced on; the alignment must be a
    /// power of two in [1, 16].
    /// </summary>
    struct dynamic_component_desc {
        core::string_id name = {};
        u32 size = 0;
        u32 alignment = 1;
        std::span<const dynamic_field_desc> fields = {};
        std::span<const std::byte> defaultValue = {};
        component_flags flags = component_flags::NONE;
    };

    /// <summary>
    /// RAII token for a reader of component descriptions that runs off the worlds' owner thread, such as an
    /// asset loader decoding scene or prefab JSON on a job thread. While one is alive the registry is not
    /// quiescent, so redefine_dynamic answers REGISTRY_BUSY instead of replacing a description under the
    /// reader. While another thread holds a registry_redefinition_scope, the constructor waits for it to end.
    /// Hold it for as long as any component_info read through the registry is used. Non-copyable and
    /// non-movable; the registry must outlive it.
    /// </summary>
    class CONJURE_API registry_read_scope {
        private:
            const component_registry *mRegistry = nullptr;

        public:
            /// <summary>
            /// Opens a read on 'registry', after any redefinition held by another thread has ended.
            /// </summary>
            explicit registry_read_scope(const component_registry &registry);

            ~registry_read_scope();

            registry_read_scope(const registry_read_scope &) = delete;
            registry_read_scope &operator=(const registry_read_scope &) = delete;
            registry_read_scope(registry_read_scope &&) = delete;
            registry_read_scope &operator=(registry_read_scope &&) = delete;
    };

    /// <summary>
    /// RAII token that keeps a registry quiescent across a hot reload made of several steps (scripting's
    /// remove_from_all -> redefine_dynamic -> add_raw): new registry_read_scope readers on other threads wait
    /// until it is released, so a redefinition inside it cannot be refused halfway. Taken with
    /// component_registry::hold_for_redefinition(). Movable; the moved-from scope releases nothing.
    /// </summary>
    class CONJURE_API registry_redefinition_scope {
        private:
            friend class component_registry;

            const component_registry *mRegistry = nullptr;

            explicit registry_redefinition_scope(const component_registry &registry) noexcept;

        public:
            /// <summary>
            /// A scope that holds nothing.
            /// </summary>
            registry_redefinition_scope() noexcept = default;

            ~registry_redefinition_scope();

            registry_redefinition_scope(const registry_redefinition_scope &) = delete;
            registry_redefinition_scope &operator=(const registry_redefinition_scope &) = delete;

            registry_redefinition_scope(registry_redefinition_scope &&other) noexcept;
            registry_redefinition_scope &operator=(registry_redefinition_scope &&other) noexcept;

        public:
            /// <summary>
            /// Releases the hold now and wakes the waiting readers; later destruction does nothing.
            /// </summary>
            void release() noexcept;

            /// <summary>
            /// True while this scope holds the registry.
            /// </summary>
            [[nodiscard]] bool is_active() const noexcept {
                return mRegistry != nullptr;
            }
    };

    /// <summary>
    /// Owns the component_info of every registered type. Thread-safe: every method takes the registry
    /// mutex except info(), is_registered(), count() and types(), which read the pre-reserved,
    /// append-only vector guarded by the atomic count. redefine_dynamic, rebind_ops and detach_ops are the
    /// exceptions to that lock-free read: they change a description in place, so they run only at a quiescent
    /// point (see is_quiescent()). Non-copyable and non-movable (worlds and caches hold its address).
    /// </summary>
    class CONJURE_API component_registry {
        private:
            friend class world;
            friend class registry_read_scope;
            friend class registry_redefinition_scope;

            u32 mSerial = 0;                                                // process-unique, from an atomic counter
            std::vector<component_info> mTypes = {};                        // reserved to MAX_COMPONENTS, append-only
            std::atomic<u32> mCount = 0;
            std::unordered_map<core::string_id, component_id> mByName = {};
            std::vector<std::unique_ptr<core::reflect::type_info>> mDynamicTypes = {};
            std::vector<std::unique_ptr<core::reflect::enum_info>> mDynamicEnums = {};   // nested enums of copies
            mutable std::vector<world *> mWorlds = {};     // bookkeeping, not type state: worlds hold a const &
            mutable std::mutex mMutex = {};
            mutable std::condition_variable mRedefinitionEnded = {};   // readers wait here while one is held
            mutable u32 mReadScopes = 0;                   // open registry_read_scopes, under mMutex
            mutable std::thread::id mRedefinitionHolder = {};          // the holding thread, or none; mMutex
            component_mask mUnavailable = {};              // types detach_ops left without code, under mMutex
            std::atomic<u32> mUnavailableCount = 0;        // bits set in mUnavailable: the lock-free answer at 0
            core::event<const component_info &> mOnRegistered = {};
            core::event<const component_info &> mOnRedefined = {};
            entity_labels mLabels = {};

        public:
            component_registry();
            ~component_registry();

            component_registry(const component_registry &) = delete;
            component_registry &operator=(const component_registry &) = delete;
            component_registry(component_registry &&) = delete;
            component_registry &operator=(component_registry &&) = delete;

        public:
            /// <summary>
            /// How messages name the entities of the worlds with these components. Set while the components are
            /// registered, before a world uses them.
            /// </summary>
            void set_labels(const entity_labels &labels) noexcept {
                mLabels = labels;
            }

            [[nodiscard]] const entity_labels &labels() const noexcept {
                return mLabels;
            }

            /// <summary>
            /// Registers a C++ type named with CONJURE_COMPONENT. Size, alignment, TAG/TRIVIAL flags and
            /// the lifecycle hooks come from the type, the reflection description from
            /// core::reflect::type_info_of (required unless the type is TRANSIENT or a tag), the entity
            /// and asset-reference field offsets and the default serializer from the description.
            /// Re-registering a name with the same layout and flags returns the existing id;
            /// NAME_CONFLICT otherwise. The registered type keeps its default bytes: when the second
            /// registration would start a component from other values (other member initialisers), a
            /// WARN names the component, on every registration path. COMPONENT_LIMIT_REACHED,
            /// COMPONENT_TOO_LARGE, BAD_ALIGNMENT and UNSUPPORTED_FIELD as documented in 01_ecs.md 6.
            /// INVALID_ARGUMENT for a tag or a TRANSIENT type that is SWITCHABLE (a tag has no value to
            /// keep, and the state of a type that is never saved would be saved alone).
            /// archiveEntityOffset optionally names one unreflected entity in memory. Capture, spawn, and Play
            /// snapshots remap it, but file writers, readers, and property views never see it. INVALID_ARGUMENT
            /// if it lies outside the component, is misaligned, or overlaps a reflected field.
            /// The Add Component group and optional short title are presentation only. First registration wins.
            /// </summary>
            template <named_component ComponentType>
            [[nodiscard]] core::result<component_id> register_component(
              component_flags flags = component_flags::NONE,
              std::string_view menuGroup = "Plugin",
              std::string_view menuTitle = {},
              std::optional<usize> archiveEntityOffset = std::nullopt
            ) {
                using plain_type = std::remove_cvref_t<ComponentType>;
                static_assert(!std::is_polymorphic_v<plain_type>, "components must be plain data types");

                component_info info = {};
                info.name = core::string_id(component_name<plain_type>::VALUE);
                info.menuGroup = core::string_id::intern(menuGroup.empty() ? "Plugin" : menuGroup);
                if (!menuTitle.empty()) {
                    info.menuTitle = core::string_id::intern(menuTitle);
                }
                info.flags = derive_component_flags<plain_type>(flags);
                info.size = std::is_empty_v<plain_type> ? 0u : static_cast<u32>(sizeof(plain_type));
                info.alignment = static_cast<u32>(alignof(plain_type));
                info.ops = make_component_ops<plain_type>();
                info.defaultValue = default_component_bytes<plain_type>();
                if constexpr (core::reflect::reflected_struct<plain_type>) {
                    info.reflection = core::reflect::type_info_of<plain_type>();
                    if (!has_flag(info.flags, component_flags::TRANSIENT)) {
                        info.serializer = make_default_serializer<plain_type>();
                    }
                }
                return register_info(std::move(info), archiveEntityOffset);
            }

            /// <summary>
            /// Registers a type from a module extension record (component_type_desc.h). The reflection
            /// description is deep-copied into the registry, nested struct and enum descriptions
            /// included, so the module may unload; so are the record's starting values (defaultValue),
            /// which a new component of a type without a constructor hook is copied from. A record
            /// whose starting values have a pointer without a size, a size without a pointer, a size
            /// other than the component's, or stand beside a constructDefault hook is
            /// INVALID_ARGUMENT. A name that is registered already keeps the starting values it has,
            /// like its code; when the record brings other ones, one WARN says so (rebind_ops is how
            /// a type takes those of another binary). The record's serializer hooks are copied as given:
            /// null for a reflected type (describe_component leaves them null and the registry's
            /// reflection walker serialises the deep copy, so nothing points into the module), while a
            /// type without reflection must supply writeJson and readJson (UNSUPPORTED_FIELD otherwise).
            /// A record whose size and TAG flag disagree (size 0 without TAG, or TAG with a non-zero
            /// size) is INVALID_ARGUMENT.
            /// </summary>
            [[nodiscard]] core::result<component_id> register_described(const component_type_desc &desc);

            /// <summary>Register with a named Add Component group without extending the module ABI record.</summary>
            [[nodiscard]] core::result<component_id> register_described(
              const component_type_desc &desc,
              std::string_view menuGroup
            );

            /// <summary>
            /// Registers a runtime-described type. Builds a reflection description from the fields,
            /// forces DYNAMIC | TRIVIAL and accepts an alignment in {1, 2, 4, 8, 16}. Same conflict
            /// and limit rules as register_component; for a dynamic type the fields are part of the
            /// layout, so re-registering a known name whose fields differ (order, name, type or offset)
            /// is NAME_CONFLICT even with the same size and alignment. redefine_dynamic replaces the
            /// description of such a type. A description without fields (size 0) is a tag and is never
            /// SWITCHABLE, whatever its flags say.
            /// </summary>
            [[nodiscard]] core::result<component_id> register_dynamic(const dynamic_component_desc &desc);

            /// <summary>
            /// Replaces the layout of a dynamic type while keeping its id (hot reload). It overwrites the
            /// type's component_info in place, which info() and types() hand out lock-free, so it runs
            /// only at a quiescent point (01_ecs.md 2.2): on the owner thread of every world created on
            /// this registry, with each of them unlocked, and while no other thread holds or reads a
            /// component_info of the type. REGISTRY_BUSY, and nothing changes, when a live world is
            /// locked for iteration or owned by another thread, while a registry_read_scope is open, or
            /// while another thread holds a registry_redefinition_scope. COMPONENT_IN_USE while any live world
            /// holds an instance (checked under the registry lock together with the quiescent check, right
            /// before the swap), UNKNOWN_COMPONENT for an id that is not dynamic, NAME_CONFLICT when the
            /// new description carries a different name. The worlds re-lay out their empty archetypes
            /// that contain the type, then on_redefined fires. The superseded reflection description is
            /// kept for the registry's lifetime (archives, inspector caches and script mirrors may still
            /// point at it), so every redefinition keeps one description alive. A type that becomes
            /// SWITCHABLE gets its off tag here (COMPONENT_LIMIT_REACHED, and nothing changes, when no id
            /// is left for it), and one that stops being it keeps the tag's id for a later return.
            /// </summary>
            [[nodiscard]] core::result<void> redefine_dynamic(component_id id, const dynamic_component_desc &desc);

            /// <summary>
            /// Gives a type registered from a module record (register_described) the code of another binary
            /// while keeping its id: the lifecycle ops, the serializer hooks, the reflection description and the
            /// starting values of 'desc' replace the type's own (07_modules.md 3.6, code sweep A14-3). The
            /// engine's module consumer calls it when a module loads a type whose supplier has closed, so a
            /// module rebuilt with other member initialisers starts new components from the new values after its
            /// reload; components that exist keep the values they have. A module loaded again, by a
            /// hot reload or after an unload, brings that code at new addresses, and a re-registration of the
            /// name keeps the old ones. The description is deep-copied as register_described copies it; the
            /// superseded copy stays alive for the registry's lifetime. A type detach_ops made unavailable is
            /// available again afterwards, then on_redefined fires with the new description. It overwrites the
            /// component_info in place, so it runs only at a quiescent point, as redefine_dynamic does:
            /// REGISTRY_BUSY, and nothing changes, otherwise. UNKNOWN_COMPONENT for an id that is not
            /// registered, is unresolved_components or is DYNAMIC; NAME_CONFLICT when 'desc' names another type
            /// or differs in size, alignment or flags; COMPONENT_IN_USE when the type is unavailable, is not
            /// TRIVIAL and a live world holds an instance (bytes no code made); the layout errors of
            /// register_described (UNSUPPORTED_FIELD, BAD_ALIGNMENT, INVALID_ARGUMENT) for 'desc'. The caller
            /// vouches that the new code reads values the old code made: the layout is the same.
            /// SWITCHABLE may differ. A type that gains it gets its off tag (COMPONENT_LIMIT_REACHED, and
            /// nothing changes, when no id is left). A type that loses it is switched on again wherever it is
            /// off, in every world on this registry, so nothing stays off that nobody can switch on.
            /// </summary>
            [[nodiscard]] core::result<void> rebind_ops(component_id id, const component_type_desc &desc);

            /// <summary>
            /// Takes the code of a module out of a type before the module's binary closes (code sweep A14-3):
            /// the lifecycle ops and the serializer hooks are cleared, so nothing calls into the unloaded
            /// library, and the type becomes unavailable until rebind_ops gives it code again. A world refuses
            /// to place an entity in an archetype that holds an unavailable type (UNKNOWN_COMPONENT), so no new
            /// instance is made, and read_archive_json keeps the type's data as an unresolved component. The
            /// id, name, layout and reflection description stay. It writes the component_info in place, so it
            /// runs only at a quiescent point (REGISTRY_BUSY, and nothing changes, otherwise). UNKNOWN_COMPONENT
            /// for an id that is not registered, is unresolved_components or is DYNAMIC; COMPONENT_IN_USE while
            /// a live world holds an instance of a type that is not TRIVIAL (strip them first: their destructor
            /// is the module's). A type that is unavailable already is a success.
            /// </summary>
            [[nodiscard]] core::result<void> detach_ops(component_id id);

            /// <summary>
            /// True when 'id' names a registered type that detach_ops did not make unavailable. Lock-free while
            /// no type is unavailable.
            /// </summary>
            [[nodiscard]] bool is_available(component_id id) const;

            /// <summary>
            /// The lowest id of 'mask' whose type is unavailable (detach_ops), INVALID when there is none.
            /// Lock-free while no type is unavailable.
            /// </summary>
            [[nodiscard]] component_id first_unavailable(const component_mask &mask) const;

            /// <summary>
            /// 'mask' without the off tags that say nothing: those whose type is not in the mask, and those
            /// whose type is not SWITCHABLE any more. Worlds place entities only in archetypes of tidied
            /// masks. Lock-free.
            /// </summary>
            [[nodiscard]] component_mask tidied(const component_mask &mask) const noexcept;

            /// <summary>
            /// The types of 'mask' that are on: 'mask' without every type whose off tag is in it. Lock-free.
            /// </summary>
            [[nodiscard]] component_mask active_mask(const component_mask &mask) const noexcept;

            /// <summary>
            /// The id of a C++ type, INVALID when it is not registered here. Cached per type and
            /// registry serial, so the lookup costs one atomic load after the first call.
            /// </summary>
            template <named_component ComponentType>
            [[nodiscard]] component_id id_of() const noexcept {
                using plain_type = std::remove_cvref_t<ComponentType>;
                std::atomic<u64> &cache = component_type_cache<plain_type>::slot();
                const u64 packed = cache.load(std::memory_order_acquire);
                if (static_cast<u32>(packed >> 16) == mSerial) {
                    return component_id{static_cast<u16>(packed & 0xFFFFu)};
                }

                const component_id found = find(core::string_id(component_name<plain_type>::VALUE));
                if (found.is_valid()) {
                    cache.store((static_cast<u64>(mSerial) << 16) | found.value, std::memory_order_release);
                }
                return found;
            }

            /// <summary>
            /// The id registered under 'name', or INVALID.
            /// </summary>
            [[nodiscard]] component_id find(core::string_id name) const noexcept;

            /// <summary>
            /// The description of a registered id. Asserts and returns the unresolved_components
            /// description for an id that is not registered. Lock-free.
            /// </summary>
            [[nodiscard]] const component_info &info(component_id id) const noexcept;

            /// <summary>
            /// True when 'id' names a registered type. Lock-free.
            /// </summary>
            [[nodiscard]] bool is_registered(component_id id) const noexcept {
                return id.is_valid() && id.value < mCount.load(std::memory_order_acquire);
            }

            /// <summary>
            /// Number of registered types, unresolved_components included. Lock-free.
            /// </summary>
            [[nodiscard]] u32 count() const noexcept {
                return mCount.load(std::memory_order_acquire);
            }

            /// <summary>
            /// Every registered type in id order (editor and test enumeration, R32). The view stays
            /// valid for the registry's lifetime; it grows with later registrations.
            /// </summary>
            [[nodiscard]] std::span<const component_info> types() const noexcept;

            /// <summary>
            /// The process-unique serial of this registry (never 0).
            /// </summary>
            [[nodiscard]] u32 serial() const noexcept {
                return mSerial;
            }

            /// <summary>
            /// True when any live world created on this registry holds an instance of 'id'.
            /// </summary>
            [[nodiscard]] bool has_instances(component_id id) const;

            /// <summary>
            /// True when redefine_dynamic may run on the calling thread: every live world created on this
            /// registry is unlocked and owned by the calling thread, no registry_read_scope is open, and no
            /// other thread holds a registry_redefinition_scope. A snapshot: an off-thread reader may open
            /// a scope right after it; hold_for_redefinition() keeps the answer true.
            /// </summary>
            [[nodiscard]] bool is_quiescent() const;

            /// <summary>
            /// Holds the registry quiescent for the calling thread until the returned scope is released:
            /// new registry_read_scope readers on other threads wait, so a multi-step hot reload (empty the
            /// type, redefine_dynamic, add the instances back) cannot be refused after it has emptied the
            /// type. REGISTRY_BUSY, and nothing is held, when the registry is not quiescent (is_quiescent())
            /// or a redefinition is already held. Release it promptly: off-thread loaders wait on it.
            /// </summary>
            [[nodiscard]] core::result<registry_redefinition_scope> hold_for_redefinition() const;

            /// <summary>
            /// True when the calling thread holds this registry's redefinition (hold_for_redefinition). A step
            /// that can run inside a larger held operation, such as a managed component redefinition inside a
            /// module reload the application holds (code sweep A14-3), checks it instead of asking for a
            /// second hold, which is refused.
            /// </summary>
            [[nodiscard]] bool holds_redefinition() const;

            /// <summary>
            /// Fires once per new registration, on the registering thread, after the registry lock
            /// is released.
            /// </summary>
            [[nodiscard]] core::event<const component_info &> &on_registered() noexcept {
                return mOnRegistered;
            }

            /// <summary>
            /// Fires once per successful redefine_dynamic or rebind_ops, on the calling thread, after the
            /// registry lock is released (and, for redefine_dynamic, after the worlds have re-laid out their
            /// archetypes), with the new description. Caches keyed by the type (editor inspectors, bindings)
            /// refresh here.
            /// </summary>
            [[nodiscard]] core::event<const component_info &> &on_redefined() noexcept {
                return mOnRedefined;
            }

        private:
            [[nodiscard]] core::result<component_id> register_info(
              component_info info, std::optional<usize> archiveEntityOffset = std::nullopt
            );
            [[nodiscard]] core::result<void> check_off_tag_room(const component_info &info, u32 firstFreeId) const;
            void push_off_tag(component_info &type);
            component_id add_missing_off_tag(component_id id);
            [[nodiscard]] core::result<void> validate_layout(const component_info &info) const;
            [[nodiscard]] core::result<void> collect_field_offsets(component_info &info) const;
            [[nodiscard]] core::result<std::unique_ptr<core::reflect::type_info>> build_dynamic_type(
              const dynamic_component_desc &desc
            ) const;
            void attach_world(world *target) const;
            void detach_world(world *target) const;
            [[nodiscard]] bool is_quiescent_locked() const;
            void open_read_scope() const;
            void close_read_scope() const;
            void release_redefinition() const noexcept;
            [[nodiscard]] bool has_instances_locked(component_id id) const;
    };

    /// <summary>
    /// The fields of 'from', an earlier description of a runtime-described type, whose values the type as it is
    /// now cannot take: it has no field of that name with the same type.
    /// </summary>
    [[nodiscard]] CONJURE_API std::vector<std::string> dropped_fields(
      const core::reflect::type_info &from,
      const component_info &to
    );

    /// <summary>
    /// A component written with 'from', as the redefined type 'to' lays it out: each field with the same name and
    /// type keeps its value wherever it lies now, a dropped one is left out and a new one has its default value
    /// (redefine_dynamic, 01_ecs.md 2.2).
    /// </summary>
    [[nodiscard]] CONJURE_API std::vector<std::byte> convert_component(
      const core::reflect::type_info &from,
      std::span<const std::byte> bytes,
      const component_info &to
    );
}
