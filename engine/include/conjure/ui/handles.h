#pragma once

#include "conjure/core/api.h"
#include "conjure/core/error.h"
#include "conjure/core/types.h"

#include <compare>
#include <string_view>
#include <type_traits>

// The game UI's identities and its error category (docs/design/19_ui_system.md 6.1, 6.5). An instance is named by an
// instance_handle, a core::slot_map key packed as generation << 32 | index: erase bumps the generation, 0 is never
// issued and a wrapped slot is retired, so a stale handle fails with INSTANCE_NOT_ALIVE and never aliases. Every call
// that takes a handle revalidates it.
//
//   const ui::instance_handle hud = context.find_registered("Gameplay");
//   if (!hud.is_valid()) { ... }                                   // an empty registration
//   const u64 managed = hud.to_u64();                              // what C# keeps (UiInstance)
//   CHECK(ui::instance_handle::from_u64(managed) == hud);

namespace conjure::ui {

    /// <summary>
    /// Failure conditions of the game UI runtime (19 6.1, 5.2, 4.3). Values are stable: the bindings map each to a
    /// status C# turns into an exception (8.7).
    /// </summary>
    enum class ui_error : u16 {
        NONE = 0,
        INSTANCE_NOT_ALIVE,     // a stale or never-issued instance handle
        ELEMENT_NOT_ALIVE,      // a stale element handle (elements arrive with the element tree)
        CONTEXT_NOT_FOUND,      // no context has the id
        ALREADY_REGISTERED,     // the context already holds a registration of that name
        READ_ONLY,              // a write its direction refuses: backend to OUTPUT, player or frontend to INPUT
        KIND_MISMATCH,          // the value's kind is not the member's
        CONTRACT_MISMATCH,      // the instance's contract hash is not the one the caller compiled against
        UNKNOWN_MEMBER,         // the member index is outside the instance's store
        WRONG_THREAD,           // a call from a thread other than the context's owner
        LIMIT_REACHED,          // a context already holds MAX_INSTANCES_PER_CONTEXT instances
        NOT_YET_SUPPORTED,      // a form this build of the runtime does not run yet (a later wave's kind or option)
        DOCUMENT_INVALID,       // a UI or registry document failed its schema; the diagnostics say where
        QUEUE_FULL,             // a context's manager queue, or an instance's element writes, are full this frame
        NOT_EXPOSED,            // the element is not exposed in the contract, so Game code does not reach it
        BINDING_OWNED,          // a binding of the document writes the property, so Game code only reads it
        WRONG_PRESENTATION,     // a modal cannot replace a screen, and a screen cannot be pushed
        ALREADY_PRESENTED,      // an earlier call already opened that menu
        COUNT
    };

    /// <summary>
    /// The stable upper-case enumerator name of a code ("INSTANCE_NOT_ALIVE"); "" for unknown values.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view ui_error_name(ui_error code) noexcept;

    /// <summary>
    /// A context's id (19 6.5). The runtime creates the GAME context as GAME_CONTEXT; 0 is never a context, and an id
    /// fits the 16 bits an instance_handle gives it.
    /// </summary>
    enum class context_id : u16 {
        NONE = 0,
        GAME = 1
    };

    /// <summary>
    /// The one GAME context of a runtime (19 6.5: id 1, player ANY, the whole game surface).
    /// </summary>
    inline constexpr context_id GAME_CONTEXT = context_id::GAME;

    /// <summary>
    /// The bits of instance_handle::index that hold the slot in the context's instance table; the bits above hold
    /// the context id, so a handle alone names its context (C# keeps only the packed u64).
    /// </summary>
    inline constexpr u32 INSTANCE_SLOT_BITS = 16;

    /// <summary>
    /// An instance of a UI document (19 6.1): its context and slot in the context's instance table, and the
    /// generation of that slot when the instance was created. The all-zero handle is null (an empty registration);
    /// generation 0 is never issued.
    /// </summary>
    struct instance_handle {
        u32 index = 0;          // the context id in the high 16 bits, the slot in the low 16
        u32 generation = 0;

        /// <summary>
        /// True for every handle a context has issued; false for the null handle. A valid handle may still be stale:
        /// ui_context::is_alive says whether its instance lives.
        /// </summary>
        [[nodiscard]] constexpr bool is_valid() const noexcept {
            return generation != 0;
        }

        /// <summary>
        /// The context that issued the handle (NONE for the null handle).
        /// </summary>
        [[nodiscard]] constexpr context_id context() const noexcept {
            return static_cast<context_id>(index >> INSTANCE_SLOT_BITS);
        }

        /// <summary>
        /// The slot in the context's instance table.
        /// </summary>
        [[nodiscard]] constexpr u32 slot() const noexcept {
            return index & ((1u << INSTANCE_SLOT_BITS) - 1u);
        }

        /// <summary>
        /// The packed form C# keeps (19 6.1): generation in the high 32 bits, index in the low.
        /// </summary>
        [[nodiscard]] constexpr u64 to_u64() const noexcept {
            return (static_cast<u64>(generation) << 32) | static_cast<u64>(index);
        }

        /// <summary>
        /// Inverse of to_u64().
        /// </summary>
        [[nodiscard]] static constexpr instance_handle from_u64(u64 packed) noexcept {
            return instance_handle{static_cast<u32>(packed & 0xFFFFFFFFull), static_cast<u32>(packed >> 32)};
        }

        [[nodiscard]] constexpr auto operator<=>(const instance_handle &) const noexcept = default;
        [[nodiscard]] constexpr bool operator==(const instance_handle &) const noexcept = default;
    };

    static_assert(sizeof(instance_handle) == 8, "instance_handle packs into 64 bits");
    static_assert(std::is_trivially_copyable_v<instance_handle>, "instance_handle crosses the native API by value");

    /// <summary>
    /// An element of an instance (19 6.1): the instance and a per-instance slot_map key of the element, packed as an
    /// instance_handle is. An authored node keeps its handle while its node lives; a removed one fails with
    /// ELEMENT_NOT_ALIVE.
    /// </summary>
    struct element_handle {
        instance_handle instance = {};
        u64 element = 0;

        /// <summary>
        /// True when both parts were issued; the element may still be stale.
        /// </summary>
        [[nodiscard]] constexpr bool is_valid() const noexcept {
            return instance.is_valid() && (element >> 32) != 0;
        }

        [[nodiscard]] constexpr bool operator==(const element_handle &) const noexcept = default;
    };

    /// <summary>
    /// A subscription a C# handler holds on an instance's event (19 8.5, 8.6), packed as an instance_handle is. The
    /// null handle is no subscription.
    /// </summary>
    struct subscription_handle {
        u32 index = 0;
        u32 generation = 0;

        /// <summary>
        /// True for every handle the runtime has issued.
        /// </summary>
        [[nodiscard]] constexpr bool is_valid() const noexcept {
            return generation != 0;
        }

        /// <summary>
        /// Generation in the high 32 bits, index in the low.
        /// </summary>
        [[nodiscard]] constexpr u64 to_u64() const noexcept {
            return (static_cast<u64>(generation) << 32) | static_cast<u64>(index);
        }

        /// <summary>
        /// Inverse of to_u64().
        /// </summary>
        [[nodiscard]] static constexpr subscription_handle from_u64(u64 packed) noexcept {
            return subscription_handle{static_cast<u32>(packed & 0xFFFFFFFFull), static_cast<u32>(packed >> 32)};
        }

        [[nodiscard]] constexpr bool operator==(const subscription_handle &) const noexcept = default;
    };

    /// <summary>
    /// An opaque render target the engine maps to a renderer target (19 6.5, 13.1), so conjure_ui stays free of
    /// renderer types. The null reference is the game view.
    /// </summary>
    struct renderer_target_ref {
        u64 id = 0;

        /// <summary>
        /// False for the null reference, the game view.
        /// </summary>
        [[nodiscard]] constexpr bool is_valid() const noexcept {
            return id != 0;
        }

        [[nodiscard]] constexpr bool operator==(const renderer_target_ref &) const noexcept = default;
    };

    /// <summary>
    /// A member's dense index in its instance's store (19 6.1): valid only under the contract hash it was resolved
    /// against.
    /// </summary>
    using member_index = u16;

    /// <summary>
    /// The member index that names no member.
    /// </summary>
    inline constexpr member_index NO_MEMBER = 0xFFFF;

    /// <summary>
    /// The node index that names no node: a change whose place is the instance itself (19 5.1).
    /// </summary>
    inline constexpr u16 NO_NODE = 0xFFFF;

    /// <summary>
    /// The instance slot that names no instance: a change with no place (19 5.1).
    /// </summary>
    inline constexpr u32 INVALID_INSTANCE_SLOT = 0xFFFFFFFF;

    /// <summary>
    /// Instances one context may hold in every configuration (19 17.1); a further create fails with LIMIT_REACHED.
    /// </summary>
    inline constexpr u32 MAX_INSTANCES_PER_CONTEXT = 4096;
}

CONJURE_DECLARE_ERROR_CATEGORY(conjure::ui::ui_error, "ui", conjure::ui::ui_error_name);
