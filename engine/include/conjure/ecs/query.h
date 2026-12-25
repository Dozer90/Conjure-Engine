#pragma once

#include "conjure/ecs/archetype.h"
#include "conjure/ecs/chunk_view.h"
#include "conjure/ecs/component.h"

#include "conjure/core/api.h"
#include "conjure/core/containers/small_vector.h"
#include "conjure/core/types.h"

#include <span>
#include <utility>

// Queries (docs/design/01_ecs.md 2.4, 3.2, 4.4). A query is a value type that caches the archetypes
// matching its description and refreshes incrementally (new archetypes only). Iteration locks the
// world for its duration, so structural calls made from a callback fail with STRUCTURE_LOCKED and the
// callback must use a command_buffer instead.
//
// chunk_count, entity_count and matches refresh lazily before they answer, so they are deliberately
// non-const (01_ecs.md D12): a refresh appends to the cached matches, and hiding that behind mutable
// members would make two threads calling a const method on one query race on the cache.

namespace conjure::ecs {

    class component_registry;
    class system_context;
    class world;

    /// <summary>
    /// Matching archetypes a query stores inline before it touches the heap. A view built per system
    /// run (the documented context.view&lt;...&gt;().for_each idiom, system.h) therefore allocates
    /// nothing while it matches at most this many archetypes; beyond that the first refresh of each
    /// new query allocates once.
    /// </summary>
    inline constexpr usize QUERY_INLINE_MATCHES = 16;

    namespace detail {
        /// <summary>
        /// The registry a world was created on; lets headers that cannot include world.h build masks.
        /// </summary>
        [[nodiscard]] CONJURE_API const component_registry &registry_of(const world &target) noexcept;
    }

    /// <summary>
    /// What a query matches: archetypes in which every bit of 'with' is on and which hold none of
    /// 'without'; with a non-empty 'changed' mask a chunk is visited only when one of the listed columns
    /// changed after sinceVersion. A switched off component is still held, so 'without' excludes it too: the
    /// usual "all without T, add T" loop leaves an off T and its value alone. 'withoutEnabled' excludes the
    /// archetypes where one of its bits is on and keeps those where it is off. With includeSwitchedOff,
    /// 'with' asks only whether the component is held, and the chunk views hand out off columns too.
    /// 'optional' and 'writes' record what a view's pack reads when present and what it
    /// writes; the query itself does not consult them. Stamping follows the constness of the span a
    /// chunk_view hands out, and Debug write validation uses the bound system's system_desc.
    /// </summary>
    struct query_desc {
        component_mask with = {};
        component_mask without = {};
        component_mask withoutEnabled = {};
        component_mask optional = {};
        component_mask writes = {};
        component_mask changed = {};
        u64 sinceVersion = 0;
        bool includeSwitchedOff = false;
    };

    class CONJURE_API query {
        private:
            world *mWorld = nullptr;
            const component_registry *mRegistry = nullptr;
            const system_context *mContext = nullptr;       // the running system: stamp version, write checks
            query_desc mDesc = {};
            core::small_vector<archetype *, QUERY_INLINE_MATCHES> mMatches = {};
            u32 mSeenArchetypeCount = 0;

        public:
            query(world &target, query_desc desc);
            ~query();

            query(const query &) = default;
            query &operator=(const query &) = default;
            query(query &&) noexcept = default;
            query &operator=(query &&) noexcept = default;

        public:
            /// <summary>
            /// Invokes callable(chunk_view &) for every non-empty chunk of every matching archetype that
            /// passes the changed filter, under an iteration lock. Non-const spans acquired from the
            /// view stamp the run version of the system bound with bind_context(), otherwise the world
            /// version current when the iteration started.
            /// </summary>
            template <typename Callable>
            void for_each_chunk(Callable &&callable) {
                using callable_type = std::remove_reference_t<Callable>;
                callable_type *target = &callable;
                visit_chunks(
                  [](void *context, chunk_view &view) {
                      (*static_cast<callable_type *>(context))(view);
                  },
                  target
                );
            }

            /// <summary>
            /// Number of chunks the next iteration would visit. Refreshes lazily first (archetypes created
            /// since the last refresh join the cached matches), so it is non-const by design.
            /// </summary>
            [[nodiscard]] u32 chunk_count();

            /// <summary>
            /// Number of entities in the chunks the next iteration would visit. Refreshes lazily first, so it
            /// is non-const by design.
            /// </summary>
            [[nodiscard]] u32 entity_count();

            /// <summary>
            /// The chunk at a flat index over the visited chunks (bindings). An out-of-range index yields
            /// an invalid view. The caller holds world::lock_iteration() while using the result. The view
            /// stamps like for_each_chunk: the bound system's run version, else the current world version.
            /// </summary>
            [[nodiscard]] chunk_view chunk(u32 index);

            /// <summary>
            /// The matching archetypes. Refreshes lazily first, so it is non-const by design.
            /// </summary>
            [[nodiscard]] std::span<archetype *const> matches();

            /// <summary>
            /// The description this query was built from.
            /// </summary>
            [[nodiscard]] const query_desc &desc() const noexcept {
                return mDesc;
            }

            /// <summary>
            /// Replaces the description and forgets the cached matches.
            /// </summary>
            void reset(query_desc desc);

            /// <summary>
            /// Scans the archetypes created since the last refresh and caches the matching ones.
            /// </summary>
            void refresh();

            /// <summary>
            /// The world this query iterates.
            /// </summary>
            [[nodiscard]] world &owner() const noexcept {
                return *mWorld;
            }

            /// <summary>
            /// The registry of the world.
            /// </summary>
            [[nodiscard]] const component_registry &registry() const noexcept {
                return *mRegistry;
            }

            /// <summary>
            /// Attaches the running system: every chunk_view this query builds carries it, so a
            /// non-const span of a component the system did not declare as written asserts (Debug
            /// validation, 01_ecs.md 3.5), and non-const spans stamp the system's run version instead
            /// of the current world version, so the system never sees its own writes through its next
            /// since_version(). Set by system_context::view(); nullptr for plain world queries. The
            /// context must outlive the query's iterations.
            /// </summary>
            void bind_context(const system_context *context) noexcept {
                mContext = context;
            }

            /// <summary>
            /// The system bound with bind_context(), or nullptr.
            /// </summary>
            [[nodiscard]] const system_context *context() const noexcept {
                return mContext;
            }

            /// <summary>
            /// True when a chunk of a matching archetype passes the changed filter and is not empty.
            /// </summary>
            [[nodiscard]] bool chunk_passes(const archetype &owner, u32 chunkIndex) const noexcept;

        private:
            void visit_chunks(void (*visit)(void *context, chunk_view &view), void *context);
    };
}
