#include "conjure/ui/ui_runtime.h"

#include "conjure/ui/log_category.h"
#include "conjure/ui/store.h"
#include "conjure/ui/ui_document.h"
#include "ui/capability_table.h"
#include "ui/elements/elements.h"
#include "ui/input_router.h"
#include "ui/layout.h"
#include "ui/model/binding_compiler.h"
#include "ui/model/program.h"
#include "ui/navigation.h"
#include "ui/paint.h"
#include "ui/runtime_parts.h"

#include "conjure/core/assert.h"
#include "conjure/core/bit_vector.h"
#include "conjure/core/error.h"
#include "conjure/core/log.h"
#include "conjure/core/platform_detect.h"
#include "conjure/platform/window.h"
#include "conjure/text/text_layout.h"

#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace conjure::ui {

    namespace {

        // How long a new scale must last before glyphs are rasterised ahead at it: while a window's edge is dragged,
        // every frame has another one, and laying out the labels that do not show for each would be wasted.
        constexpr u32 UI_RUNTIME_PREWARM_SETTLE_FRAMES = 10;

        core::error ui_runtime_wrong_thread() {
            return core::make_error(
              ui_error::WRONG_THREAD,
              "the game UI runtime is used only on the thread that created it"
            );
        }

        core::error ui_runtime_not_alive(instance_handle instance) {
            return core::make_error(ui_error::INSTANCE_NOT_ALIVE, "instance {:#x} is not alive", instance.to_u64());
        }

        core::error ui_runtime_no_context(context_id context) {
            return core::make_error(ui_error::CONTEXT_NOT_FOUND, "no UI context has id {}", static_cast<u32>(context));
        }

        core::result<void> ui_runtime_check_desc(const context_desc &desc) {
            if (desc.kind == context_kind::PANEL) {
                return core::make_error(ui_error::NOT_YET_SUPPORTED, "this build has no in-world panels");
            }
            if (desc.owningPlayer >= MAX_PLAYERS && desc.owningPlayer != PLAYER_ANY) {
                return core::make_error(
                  core::error_code::INVALID_ARGUMENT,
                  "a UI context belongs to one of the players 0 to {}, or to any, not to player {}",
                  MAX_PLAYERS - 1,
                  desc.owningPlayer
                );
            }
            const auto usable = [](f32 length) { return std::isfinite(length) && length > 0.0f; };
            if (!usable(desc.referenceSize.x) || !usable(desc.referenceSize.y)) {
                return core::make_error(
                  core::error_code::INVALID_ARGUMENT,
                  "a UI context's reference size {} x {} is not above 0 on both axes",
                  desc.referenceSize.x,
                  desc.referenceSize.y
                );
            }
            return {};
        }

        context_desc ui_runtime_game_desc(const context_desc &desc) {
            const bool usable = desc.kind == context_kind::GAME && ui_runtime_check_desc(desc).has_value();
            CONJURE_ASSERT(usable, "the game UI context is of kind GAME, with a valid player and reference size");
            return usable ? desc : context_desc{};
        }

        // Whether a hash is a contract's or that of one it extends: at most four compares.
        bool ui_runtime_matches(const contract &own, u64 hash) noexcept {
            const auto is_ancestor = [hash](const contract_ancestor &ancestor) { return ancestor.hash == hash; };
            return own.hash == hash || std::any_of(own.ancestors.begin(), own.ancestors.end(), is_ancestor);
        }

        // A converter's literal (select's values) as a value of its own kind.
        value_view ui_runtime_value_of(const detail::program_value &literal) noexcept {
            switch (literal.kind) {
                case detail::program_kind::BOOL:
                    return value_view::of_bool(literal.integer != 0);
                case detail::program_kind::INT:
                    return value_view::of_int(literal.integer);
                case detail::program_kind::FLOAT:
                    return value_view::of_float(literal.numbers[0]);
                case detail::program_kind::COLOUR:
                    return value_view::of_colour(
                      math::vec4(literal.numbers[0], literal.numbers[1], literal.numbers[2], literal.numbers[3])
                    );
                case detail::program_kind::STRING:
                    return value_view::of_string(literal.text);
                case detail::program_kind::ASSET:
                    return value_view::of_asset(literal.asset);
                case detail::program_kind::ENUM:
                case detail::program_kind::LOCALISED_TEXT:
                case detail::program_kind::ID:
                case detail::program_kind::DATETIME:
                case detail::program_kind::ANCHOR:
                case detail::program_kind::RECORD:
                case detail::program_kind::LIST:
                case detail::program_kind::DURATION:
                    break;      // no node property takes these
            }
            return value_view{};
        }

        // An INT or FLOAT value as a float (ratio's operands).
        f32 ui_runtime_number_of(const value_view &value) noexcept {
            return value.kind() == value_kind::INT ? static_cast<f32>(value.as_int()) : value.as_float();
        }

        // The engine's font provider, reporting once each family a label names that resolves to none (19 12.8: the
        // text draws as the tofu family, with one ERROR naming the fix).
        class ui_runtime_fonts final : public font_provider {
            private:
                const font_provider *mProvider = nullptr;
                mutable std::vector<assets::asset_id> mReported = {};

            public:
                void install(const font_provider *provider) noexcept {
                    mProvider = provider;
                    mReported.clear();
                }

                // The provider itself, which reports nothing: for text that does not draw yet.
                [[nodiscard]] const font_provider *installed() const noexcept {
                    return mProvider;
                }

                [[nodiscard]] const text::font_family *find_family(assets::asset_id family) const noexcept override {
                    if (mProvider == nullptr) {
                        return nullptr;
                    }
                    const text::font_family *found = mProvider->find_family(family);
                    if (found == nullptr) {
                        report(family);
                    }
                    return found;
                }

            private:
                void report(assets::asset_id family) const noexcept {
                    const auto reported = [family](assets::asset_id id) { return id == family; };
                    if (std::any_of(mReported.begin(), mReported.end(), reported)) {
                        return;
                    }
                    mReported.push_back(family);
                    if (family.is_null()) {
                        CONJURE_LOG_ERROR(
                          LOG_UI,
                          "a label with no font of its own finds no default font, so its text draws as boxes: set "
                          "ui.default_font in the project file, or give the label a font"
                        );
                        return;
                    }
                    CONJURE_LOG_ERROR(
                      LOG_UI,
                      "font {} that a label names resolves to no font family, so its text draws as boxes",
                      family
                    );
                }
        };
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // State

    struct ui_runtime::state final : detail::action_sink {
        /// <summary>
        /// The run-time side of one live instance: its elements, the bindings its published changes made dirty
        /// (10.10) and its live subscriptions per member index.
        /// </summary>
        struct instance_entry {
            struct binding_cause {
                change_method method = change_method::INDIRECT;
                u8 player = PLAYER_ANY;
            };

            instance_handle handle = {};
            std::optional<detail::element_tree> tree = {};
            core::bit_vector dirtyBindings = {};
            std::vector<binding_cause> causes = {};    // only when a converted slider needs the cause
            std::vector<u32> subscribers = {};
            contract facade = {};               // the document's: what its hash and its bases' hashes name
            f32 prewarmScale = 0.0f;            // the scale it is laid out at, as prewarm() saw it last; 0: not yet
            bool prewarmed = false;             // its glyphs were queued at that scale
            detail::exposed_elements exposed = {};
            core::bit_vector dirtySlots = {};   // the listed members of exposed elements that step 3 published
            detail::element_write_queue writes = {};
            detail::focus_map focus = {};
            bool resetFocus = true;
            bool warnedExit = false;
            bool initialised = false;           // 4.1 evaluated every binding once
            bool onBindList = false;
        };

        /// <summary>
        /// What step 3's publication tells step 4.2 and step 2: the dependents to evaluate, and a Changed
        /// occurrence for a member with a live subscription.
        /// </summary>
        class publication_sink final : public change_sink {
            private:
                state *mOwner = nullptr;

            public:
                explicit publication_sink(state &owner) noexcept :
                    mOwner(&owner) {}

            public:
                void on_published(const published_change &change) override;
        };

        /// <summary>
        /// One context with its run-time side (6.5): what it presents, the pointer over it and its last paint. One that
        /// was destroyed stays here with its slots, so a handle of its old instances is dead under its next use.
        /// </summary>
        struct context_state {
            ui_context context;
            detail::screen_manager manager = {};
            detail::input_router router = {};
            std::array<detail::navigation_input, MAX_PLAYERS> keys = {};
            math::vec2 lastPointer = {};
            bool pointerKnown = false;
            struct local_edit {
                element_handle handle = {};
                f32 value = 0.0f;
                u8 player = PLAYER_ANY;
            };

            std::vector<local_edit> localEdits = {};
            element_handle dragging = {};
            f32 grab = 0.0f;

            [[nodiscard]] bool dragging_thumb() const noexcept {
                return dragging.is_valid() && dragging == router.pressed();
            }

            detail::control_targets controls = {};
            bool inputChanged = false;
            bool stateChanged = false;
            bool rebuildHits = true;

            bool refresh_controls(const detail::pointer_state &mouse) {
                inputChanged = false;
                detail::control_targets next = {};
                if (takes_mouse()) {
                    next.hovered = dragging_thumb() ? dragging : router.target_at(mouse);
                    next.pressed = router.pressed();
                }
                if (const auto *screen = owner()) {
                    const u8 player = context.desc().owningPlayer;
                    const bool others = std::any_of(keys.begin() + 1, keys.end(), [](const auto &input) {
                        return input.active;
                    });
                    for (u8 i = 0; i < MAX_PLAYERS; ++i) {
                        const bool show = keys[i].active || (i == 0 && !others);
                        if (player != i && (player != PLAYER_ANY || !show)) {
                            continue;
                        }
                        if (!keys[i].pointerMode) {
                            next.focused[i] = screen->focus.current(*screen->tree, i);
                        }
                        next.held[i] = keys[i].confirm;
                    }
                }
                if (next == controls) {
                    return false;
                }
                controls = next;
                return true;
            }

            instance_entry *owner() noexcept {
                instance_entry *entry = find(manager.current().top());
                return entry != nullptr && entry->tree->program()->capture ? entry : nullptr;
            }

            bool backPending = false;

            // Keep every layer visible. Only the highest barrier and layers above it accept hits.
            [[nodiscard]] usize barrier() noexcept {
                const auto &stack = manager.current();
                for (usize at = stack.count; at > 0; --at) {
                    const auto *entry = find(stack.entries[at - 1]);
                    if (entry != nullptr && entry->tree->program()->blocksInput) {
                        return at;
                    }
                }
                return 0;
            }

            [[nodiscard]] bool reaches(instance_handle target) noexcept {
                const auto &stack = manager.current();
                for (usize at = stack.count; at > 0; --at) {
                    if (stack.entries[at - 1] == target) {
                        return true;
                    }
                    const auto *entry = find(stack.entries[at - 1]);
                    if (entry != nullptr && entry->tree->program()->blocksInput) {
                        break;
                    }
                }
                return false;
            }

            void cancel_navigation() noexcept {
                inputChanged = true;
                for (auto &input : keys) {
                    input.cancel();
                }
            }

            draw_data drawData = {};
            std::vector<instance_entry> instances = {};     // by instance slot
            bool repaint = true;                            // the last paint is stale whatever the trees say
            bool stale = false;                             // this frame's layout found something to paint
            bool live = true;

            context_state(context_id id, const context_desc &desc) :
                context(id, desc) {}

            [[nodiscard]] instance_entry *find(instance_handle instance) noexcept {
                if (instance.context() != context.id() || instance.slot() >= instances.size()) {
                    return nullptr;
                }
                instance_entry &entry = instances[instance.slot()];
                return entry.handle == instance && entry.tree.has_value() ? &entry : nullptr;
            }

            // Nothing is shown any more: no screen, no draw data and nothing for the pointer to find.
            void clear_presentation() noexcept {
                manager.clear();
                backPending = false;
                keys = {};
                pointerKnown = false;
                router.clear();
                dragging = {};
                localEdits.clear();
                drawData.clear();
                repaint = true;
            }

            // The mouse is player 0's, and a preview takes no input (6.5).
            [[nodiscard]] bool takes_mouse() const noexcept {
                const context_desc &desc = context.desc();
                const bool player = desc.owningPlayer == 0 || desc.owningPlayer == PLAYER_ANY;
                return live && player && desc.kind == context_kind::GAME;
            }
        };

        std::vector<std::unique_ptr<context_state>> contexts = {};      // by context id, less one; GAME first
        std::vector<context_id> ids = {};                               // the live ones
        text::layout_cache layouts = text::layout_cache(text::DEFAULT_LAYOUT_CACHE_ENTRIES);
        text::glyph_pool pool;
        text::glyph_pool_desc poolSettings = {};
        text::font_family fallback = {};
        core::jobs::job_system *jobs = nullptr;
        const image_metrics_provider *images = nullptr;
        ui_runtime_fonts fonts = {};
        detail::pointer_state pointer = {};
        platform::cursor_mode cursor = platform::cursor_mode::NORMAL;
        bool waitingForPointer = false;    // After unlocking, a modal still owns clicks until a real report.
        detail::event_queue events = {};
        detail::painter painter = {};
        std::vector<instance_handle> bindList = {};         // instances with work at 4.1 or 4.2; capacity kept
        std::vector<detail::element_tree *> presented = {};
        std::array<std::string, 2> formatted = {};          // fmt's outputs, alternating along a chain
        runtime_counters counters = {};
        publication_sink sink;
        u32 prewarmWait = 0;                                // frames until a changed scale counts as settled
        // What prewarm() gathers, empty between frames: the families of one tree's labels, then the lists to read, each
        // at its tree's scale. Kept, because MSVC's debug library allocates for every vector it constructs, an empty
        // one too.
        std::vector<text::font_family> prewarmFamilies = {};
        std::vector<u8> lookedUp = {};                      // the labels of the shown tree that paint looks up
        std::vector<std::pair<text::font_family, f32>> prewarmLists = {};

        explicit state(const runtime_desc &desc) :
            pool(desc.pool),
            poolSettings(desc.pool),
            jobs(desc.jobs),
            images(desc.images),
            sink(*this) {
            fonts.install(desc.fonts);
            contexts.push_back(std::make_unique<context_state>(GAME_CONTEXT, ui_runtime_game_desc(desc.game)));
            ids.push_back(GAME_CONTEXT);
        }

        [[nodiscard]] ui_context &game() const noexcept {
            return contexts.front()->context;
        }

        // Every context belongs to the thread that made the runtime.
        [[nodiscard]] bool on_thread() const noexcept {
            return game().is_owner_thread();
        }

        [[nodiscard]] context_state *find_context(context_id id) const noexcept {
            if (id == context_id::NONE || static_cast<usize>(id) > contexts.size()) {
                return nullptr;
            }
            context_state *found = contexts[static_cast<usize>(id) - 1u].get();
            return found->live ? found : nullptr;
        }

        [[nodiscard]] instance_entry *find(instance_handle instance) const noexcept {
            context_state *shown = find_context(instance.context());
            return shown != nullptr ? shown->find(instance) : nullptr;
        }

        // The live instance's store and contract, or nullptr.
        [[nodiscard]] const ui_instance *instance_of(instance_handle instance) const noexcept {
            const context_state *shown = find_context(instance.context());
            return shown != nullptr ? shown->context.find(instance) : nullptr;
        }

        void list_for_binding(instance_entry &entry) {
            if (!entry.onBindList) {
                entry.onBindList = true;
                bindList.push_back(entry.handle);
            }
        }

        [[nodiscard]] value_view convert(
          const detail::program_converter &converter,
          const value_view &value,
          const presentation_store &store,
          u32 &formats
        );

        /// <summary>
        /// The property of an exposed element Game code names: where it is, once every check has passed.
        /// </summary>
        struct element_target {
            instance_entry *entry = nullptr;
            u16 node = detail::PROGRAM_NONE;
            detail::element_member member = detail::element_member::VISIBLE;
        };

        [[nodiscard]] core::result<element_target> find_target(element_handle element, element_property property) const;

        void evaluate(instance_entry &entry, const presentation_store &store, u16 binding);
        void apply_writes(instance_entry &entry, const presentation_store &store);
        void bind();
        void lay_out(context_state &shown);
        void keep_glyph_pages(const context_state &shown) noexcept;
        void paint(context_state &shown, bool refit = false);
        [[nodiscard]] bool prewarm_scales_settled() noexcept;
        void prewarm();
        void click(element_handle clicked, u8 player);
        void edit_slider(context_state &shown, instance_entry &entry, u16 node, u8 player, detail::direction way);
        void advance(context_state &shown, instance_entry &entry, u8 player, detail::direction way);
        void slide_pointer(context_state &shown);
        void publish_sliders(context_state &shown);
        void apply_manager(context_state &shown);
        using operation = detail::screen_manager::operation;
        core::result<void> queue(operation what, instance_handle handle);
        void present(const detail::occurrence &place, const detail::program_action &action, bool &popped) override;
        bool cancel_drag();
        bool back(context_state &shown, u8 player);
        bool start(context_state &shown, u8 player);
        std::array<math::vec2, MAX_PLAYERS> sticks = {};
        std::bitset<MAX_PLAYERS> changedSticks = {};
        void settle_sticks();
        void use_navigation(u8 player);
        std::array<bool, MAX_PLAYERS> backHeld = {};
        bool escapeHeld = false;
        [[nodiscard]] context_state *navigation_owner(u8 player) const noexcept {
            for (const u8 wanted : {player, PLAYER_ANY}) {
                for (auto each = contexts.rbegin(); each != contexts.rend(); ++each) {
                    context_state &asked = **each;
                    const context_desc &desc = asked.context.desc();
                    if (asked.live && desc.kind == context_kind::GAME && desc.owningPlayer == wanted &&
                        !asked.context.surface_is_empty() && asked.owner() != nullptr) {
                        return &asked;
                    }
                }
            }
            return nullptr;
        }

        bool navigate(context_state &shown, u8 player, const platform::event &event);
        void drop_instance(context_state &shown, instance_handle instance);
        void invalidate_content() noexcept;
        void invalidate_fonts() noexcept;
    };

    void ui_runtime::state::publication_sink::on_published(const published_change &change) {
        context_state *shown = mOwner->find_context(change.instance.context());
        if (shown == nullptr) {
            return;
        }
        instance_entry *entry = shown->find(change.instance);
        if (entry == nullptr) {
            return;
        }
        const auto &program = *entry->tree->program();
        const bool fromControl = change.origin == change_origin::USER &&
          change.cause.placeNode < program.nodes.size() && program.nodes[change.cause.placeNode].slider.has_value();
        const auto player = fromControl ? entry->tree->elements()[change.cause.placeNode].editedBy :
          shown->context.desc().owningPlayer;
        const std::span<const u16> dependents = program.bindings_of(change.member);
        for (const u16 binding : dependents) {
            if (!entry->causes.empty()) {
                // A ratio can publish both inputs in one frame. Method and player can agree independently.
                auto &cause = entry->causes[binding];
                const bool dirty = entry->dirtyBindings.test(binding);
                cause.method = dirty && cause.method != change.cause.method
                  ? change_method::INDIRECT : change.cause.method;
                cause.player = dirty && cause.player != player ? PLAYER_ANY : player;
            }
            entry->dirtyBindings.set(binding);
        }
        // A tool or a reset may stage a member that a binding writes: the binding goes on writing the element (10.7).
        const detail::element_slot *slot = entry->exposed.slot_of(change.member);
        const bool shows = slot != nullptr && !entry->exposed.is_bound(slot->node, slot->member);
        if (shows) {
            entry->dirtySlots.set(entry->exposed.place_of(change.member));
        }
        if (shows || !dependents.empty()) {
            mOwner->list_for_binding(*entry);
        }
        const auto *instance = mOwner->instance_of(change.instance);
        const detail::occurrence place = {
          change.instance, shown->context.id(), change.member, change.cause.method, player
        };
        if (change.member < entry->subscribers.size() && entry->subscribers[change.member] != 0) {
            auto raised = place;
            if (instance && change.member < program.contract.properties.size() &&
                program.contract.properties[change.member].kind == detail::program_kind::FLOAT) {
                const auto &store = instance->store();
                raised.values = std::array{store.read_previous(change.member).as_float(),
                  store.read_published(change.member).as_float()};
            }
            mOwner->events.raise(raised);
            ++mOwner->counters.occurrencesQueued;
        }
        for (const auto binding : dependents) {
            const auto &bound = program.bindings[binding];
            if (bound.property == detail::node_property::VALUE && bound.converters.empty()) {
                mOwner->counters.occurrencesQueued += detail::run_routes(
                  program, bound.node, place, mOwner->events, *mOwner, detail::route_trigger::CHANGE
                );
            }
        }
    }

    value_view ui_runtime::state::convert(
      const detail::program_converter &converter,
      const value_view &value,
      const presentation_store &store,
      u32 &formats
    ) {
        switch (converter.operation) {
            case detail::program_converter::op::FMT: {
                static_assert(detail::admits(detail::capability_kind::CONVERTER, "fmt"), "the table lists fmt");
                std::string &out = formatted[formats % formatted.size()];
                ++formats;
                switch (value.kind()) {
                    case value_kind::BOOL:
                        detail::format_bool(converter.format, value.as_bool(), out);
                        break;
                    case value_kind::INT:
                        detail::format_int(converter.format, value.as_int(), out);
                        break;
                    case value_kind::FLOAT:
                        detail::format_float(converter.format, value.as_float(), out);
                        break;
                    case value_kind::STRING:
                        detail::format_text(converter.format, value.as_string(), out);
                        break;
                    default:
                        CONJURE_ASSERT(false, "fmt cannot format a {} value", value_kind_name(value.kind()));
                        return value_view::zero_of(value_kind::STRING);
                }
                return value_view::of_string(out);
            }
            case detail::program_converter::op::RATIO: {
                static_assert(detail::admits(detail::capability_kind::CONVERTER, "ratio"), "the table lists ratio");
                const f32 maximum = converter.ratioMember != detail::PROGRAM_NONE
                  ? ui_runtime_number_of(store.read_published(converter.ratioMember))
                  : converter.ratioValue;
                return value_view::of_float(detail::apply_ratio(ui_runtime_number_of(value), maximum));
            }
            case detail::program_converter::op::SELECT: {
                static_assert(detail::admits(detail::capability_kind::CONVERTER, "select"), "the table lists select");
                if (value.kind() == value_kind::ENUM) {
                    return ui_runtime_value_of(converter.cases[value.as_enum()]);   // the store holds no other value
                }
                return ui_runtime_value_of(value.as_bool() ? converter.whenTrue : converter.whenFalse);
            }
        }
        return value;
    }

    void ui_runtime::state::evaluate(instance_entry &entry, const presentation_store &store, u16 binding) {
        const detail::program_binding &bound = entry.tree->program()->bindings[binding];
        value_view value = store.read_published(bound.source);
        u32 formats = 0;
        for (const detail::program_converter &converter : bound.converters) {
            value = convert(converter, value, store, formats);
        }
        if (bound.property == detail::node_property::VALUE && !bound.converters.empty() &&
            entry.dirtyBindings.test(binding)) {
            const auto &node = entry.tree->program()->nodes[bound.node];
            const f32 level = node.slider->clamp(value.as_float());
            if (entry.tree->elements()[bound.node].sliderValue != level) {
                const detail::occurrence place = {
                  entry.handle, entry.handle.context(), NO_MEMBER, entry.causes[binding].method,
                  entry.causes[binding].player
                };
                counters.occurrencesQueued += detail::run_routes(
                  *entry.tree->program(), bound.node, place, events, *this, detail::route_trigger::CHANGE
                );
            }
        }
        // A decoded program's bindings suit their nodes (binding_valid), so apply refuses nothing here.
        CONJURE_UNUSED(entry.tree->apply(bound.node, bound.property, value));
        ++counters.bindingsEvaluated;
    }

    // 4.1: what step 3 published for the listed members of exposed elements, then the queue. No property is in both.
    void ui_runtime::state::apply_writes(instance_entry &entry, const presentation_store &store) {
        for (const usize place : entry.dirtySlots.set_bits()) {
            const member_index member = entry.exposed.member_at(place);
            const detail::element_slot &slot = entry.exposed.slot_at(place);
            // Its value has the member's kind, and the node has the member.
            CONJURE_UNUSED(
              entry.tree->apply(slot.node, detail::node_property_of(slot.member), store.read_published(member))
            );
        }
        entry.dirtySlots.reset_all();
        entry.writes.apply(*entry.tree);
    }

    core::result<ui_runtime::state::element_target> ui_runtime::state::find_target(
      element_handle element,
      element_property property
    ) const {
        if (!on_thread()) {
            return ui_runtime_wrong_thread();
        }
        instance_entry *entry = find(element.instance);
        if (entry == nullptr) {
            return ui_runtime_not_alive(element.instance);
        }
        CONJURE_TRY_ASSIGN(const u16 node, entry->tree->node_of(element));
        if (!entry->exposed.is_exposed(node)) {
            return core::make_error(
              ui_error::NOT_EXPOSED,
              "element {:#x} is not exposed in the document's contract",
              element.element
            );
        }
        const detail::element_member member = static_cast<detail::element_member>(property);
        if (!detail::has_element_member(entry->tree->program()->nodes[node], member)) {
            return core::make_error(
              ui_error::UNKNOWN_MEMBER,
              "element {:#x} has no property {}",
              element.element,
              static_cast<u32>(property)
            );
        }
        return element_target{.entry = entry, .node = node, .member = member};
    }

    void ui_runtime::state::bind() {
        for (const instance_handle handle : bindList) {
            instance_entry *entry = find(handle);
            const ui_instance *instance = instance_of(handle);
            if (entry == nullptr || instance == nullptr) {
                continue;
            }
            entry->onBindList = false;
            apply_writes(*entry, instance->store());
            if (!entry->initialised) {
                // 4.1: a new instance starts from current state, every binding evaluated once.
                entry->initialised = true;
                const usize bindings = entry->tree->program()->bindings.size();
                for (usize binding = 0; binding < bindings; ++binding) {
                    evaluate(*entry, instance->store(), static_cast<u16>(binding));
                }
            } else {
                for (const usize binding : entry->dirtyBindings.set_bits()) {
                    evaluate(*entry, instance->store(), static_cast<u16>(binding));
                }
            }
            entry->dirtyBindings.reset_all();
        }
        bindList.clear();
    }

    void ui_runtime::state::lay_out(context_state &shown) {
        ui_context &context = shown.context;
        shown.stale = false;
        if (context.surface_is_empty()) {
            // 6.5: the layout is kept, nothing is drawn, and the next non-empty surface paints again. A press armed
            // before the surface emptied never sees its release, so it is forgotten.
            shown.drawData.clear();
            shown.router.cancel_press();
            shown.cancel_navigation();
            shown.repaint = true;
            return;
        }
        static_assert(detail::admits(detail::capability_kind::SERVICE, "glyph_lookup"), "labels measure and draw");
        static_assert(detail::admits(detail::capability_kind::SERVICE, "document_assets"), "images and fonts size");
        const detail::layout_services layoutServices = {.text = {&layouts, &fonts}, .images = images};
        shown.stale = shown.repaint;
        const auto &stack = shown.manager.current();
        for (usize at = 0; at < stack.count; ++at) {
            instance_entry *screen = shown.find(stack.entries[at]);
            if (screen == nullptr) {
                continue;
            }
            const detail::layout_frame layoutFrame = detail::layout_frame_of(context, *screen->tree);
            if (detail::layout_tree(*screen->tree, layoutFrame, layoutServices)) {
                ++counters.layoutsRun;
            }
            shown.stale = shown.stale || screen->tree->needs_paint();
        }
        shown.rebuildHits = shown.stale;
        if (!shown.rebuildHits && shown.inputChanged) {
            shown.stale = shown.refresh_controls(pointer);
        }
        shown.stale = shown.stale || shown.stateChanged;
        shown.stateChanged = false;
    }

    // The pages a context draws from again this frame without looking its glyphs up.
    void ui_runtime::state::keep_glyph_pages(const context_state &shown) noexcept {
        for (const draw_command &command : shown.drawData.commands) {
            if (command.material == draw_material::COVERAGE_TEXT &&
                command.glyphs.from == glyph_page_ref::source::DYNAMIC_POOL) {
                pool.keep_page(command.glyphs.page);
            }
        }
    }

    void ui_runtime::state::paint(context_state &shown, bool refit) {
        const ui_context &context = shown.context;
        presented.clear();
        const auto &stack = shown.manager.current();
        for (usize at = 0; at < stack.count; ++at) {
            if (instance_entry *screen = shown.find(stack.entries[at])) {
                presented.push_back(&*screen->tree);
            }
        }
        const text::glyph_pool_stats &stats = pool.stats();
        const auto stand_ins = [&stats] {
            return stats.budgetFallbacks + stats.fullPoolTofu + stats.unansweredRequests;
        };
        const u64 standInsBefore = stand_ins();
        detail::paint_frame paintFrame = {
          .surface = context.layout_surface(),
          .target = context.desc().target,
        };
        const detail::paint_services paintServices = {
          .layouts = &layouts,
          .pool = refit ? nullptr : &pool,
          .jobs = jobs,
          .fonts = &fonts,
          .resident = refit ? &pool : nullptr,
        };
        if (shown.rebuildHits) {
            painter.collect_hits(presented, paintFrame, shown.router.hits());
            if (stack.count > 1) {
                const usize barrier = shown.barrier();
                const auto supporting = barrier != 0 ? stack.entries[barrier - 1] : stack.entries[0];
                shown.router.hits().filter([&](const detail::hit_entry &hit) {
                    return !shown.reaches(hit.element.instance) ||
                      (hit.element.instance != supporting && !hit.target.is_valid());
                });
            }
        }
        // Refit moves the hit rectangles for the next pump. Focus, held controls and hover belong to update.
        if (shown.rebuildHits && !refit) {
            shown.router.forget_lost_press();
            if (instance_entry *screen = shown.owner()) {
                screen->focus.refresh(*screen->tree, shown.router.hits(), screen->resetFocus);
                screen->resetFocus = false;
                const auto &program = *screen->tree->program();
                if (program.modal && !program.closeOnBack &&
                    program.backEvent == detail::PROGRAM_NONE && !screen->warnedExit) {
                    const auto &stops = screen->focus.stops;
                    if (std::none_of(program.routes.begin(), program.routes.end(), [&](const auto &route) {
                        return std::find(stops.begin(), stops.end(), route.node) != stops.end();
                    })) {
                        CONJURE_LOG_WARN(
                          LOG_UI, "Menu '{}' has no live exit button. Game code must close it.", program.contract.name
                        );
                        screen->warnedExit = true;
                    }
                }
                for (u8 player = 0; player < MAX_PLAYERS; ++player) {
                    auto &held = shown.keys[player].confirm;
                    if (held != screen->focus.current(*screen->tree, player)) {
                        held = {};
                    }
                }
            }
            shown.refresh_controls(pointer);
        }
        paintFrame.controls = shown.controls;
        painter.paint(presented, paintFrame, paintServices, shown.drawData, shown.router.hits(), true);
        counters.paintsRun += presented.size();
        // A glyph past the frame's rasterise budget or turned away by a full pool drew a stand-in, and one past its
        // request list nothing: paint again.
        // After refitting, next frame's regular paint settles focus and requests any newly visible glyph sizes.
        shown.repaint = refit || stand_ins() != standInsBefore;
    }

    // False while a tree's scale, its context's or its aspect frame's in it, is another than it was. The waiting glyphs
    // of every tree are forgotten then, so each is queued again once the scales have settled.
    bool ui_runtime::state::prewarm_scales_settled() noexcept {
        bool changed = false;
        for (const std::unique_ptr<context_state> &shown : contexts) {
            if (!shown->live || shown->context.surface_is_empty()) {
                continue;
            }
            for (instance_entry &entry : shown->instances) {
                if (!entry.tree.has_value()) {
                    continue;
                }
                const f32 scale = detail::layout_frame_of(shown->context, *entry.tree).scale;
                changed = changed || (scale != entry.prewarmScale && entry.prewarmScale != 0.0f);
                entry.prewarmScale = scale;
            }
        }
        if (changed) {
            prewarmWait = UI_RUNTIME_PREWARM_SETTLE_FRAMES;
            pool.forget_prewarms();
            for (const std::unique_ptr<context_state> &shown : contexts) {
                for (instance_entry &entry : shown->instances) {
                    entry.prewarmed = false;
                }
            }
        }
        if (prewarmWait > 0) {
            --prewarmWait;
            return false;
        }
        return true;
    }

    void ui_runtime::state::prewarm() {
        if (!prewarm_scales_settled()) {
            return;
        }
        const detail::paint_services services = {
          .layouts = &layouts,
          .pool = &pool,
          .jobs = jobs,
          .fonts = fonts.installed(),
        };
        for (const std::unique_ptr<context_state> &shown : contexts) {
            if (!shown->live || shown->context.surface_is_empty()) {
                continue;
            }
            for (instance_entry &entry : shown->instances) {
                if (!entry.tree.has_value() || entry.prewarmed) {
                    continue;
                }
                entry.prewarmed = true;
                lookedUp.clear();
                if (shown->manager.current().contains(entry.handle)) {
                    const detail::paint_frame frame = {
                      .surface = shown->context.layout_surface(),
                      .target = shown->context.desc().target,
                    };
                    painter.find_looked_up(*entry.tree, frame, lookedUp);
                }
                detail::prewarm_labels(*entry.tree, lookedUp, entry.prewarmScale, services, prewarmFamilies);
                for (const text::font_family &family : prewarmFamilies) {
                    prewarmLists.emplace_back(family, entry.prewarmScale);
                }
                prewarmFamilies.clear();
            }
        }
        // The labels of every context first, which text surely needs; the pool reads a list once at a scale.
        for (const auto &[family, scale] : prewarmLists) {
            pool.prewarm_closure(family, scale);
        }
        prewarmLists.clear();
        pool.start_prewarm(jobs);
    }

    core::result<void> ui_runtime::state::queue(operation what, instance_handle handle) {
        if (!on_thread()) {
            return ui_runtime_wrong_thread();
        }
        const auto *entry = find(handle);
        if (entry == nullptr) {
            return ui_runtime_not_alive(handle);
        }
        if (what != operation::HIDE && (what == operation::PUSH) != entry->tree->program()->modal) {
            return core::make_error(ui_error::WRONG_PRESENTATION, "use PushModal for menus and ShowScreen for screens");
        }
        const auto queued = find_context(handle.context())->manager.queue(what, handle);
        if (!queued.has_value()) {
            return queued.get_error();
        }
        return {};
    }

    namespace {
        // Work in double precision so even a range spanning both finite FLOAT extremes has a finite length.
        f32 ui_runtime_snap(const detail::slider_spec &spec, f64 requested) {
            const auto low = static_cast<f64>(spec.minimum);
            const auto high = static_cast<f64>(spec.maximum);
            const auto step = static_cast<f64>(spec.step);
            const auto position = std::clamp(requested, low, high);
            if (step == 0.0 || position == low || position == high) {
                return static_cast<f32>(position);
            }
            const auto below = low + std::floor((position - low) / step) * step;
            const auto above = std::min(high, below + step);
            return static_cast<f32>(position - below < above - position ? below : above);
        }

        f32 ui_runtime_step(const detail::slider_spec &spec, f32 current, bool right) {
            const auto distance = static_cast<f64>(spec.keyStep);
            const auto step = static_cast<f64>(spec.step);
            const auto value = static_cast<f64>(current);
            if (step == 0.0) {
                return ui_runtime_snap(spec, right ? value + distance : value - distance);
            }
            // A short final interval counts as one step in both directions. Never step over the penultimate stop.
            const auto low = static_cast<f64>(spec.minimum);
            const auto count = std::max(1.0, std::round(distance / step));
            const auto row = (value - low) / step;
            const auto nearest = std::round(row);
            const auto at = static_cast<f32>(low + nearest * step) == current ? nearest :
              (right ? std::floor(row) : std::ceil(row));
            return ui_runtime_snap(spec, low + (right ? at + count : at - count) * step);
        }
    }

    void ui_runtime::state::edit_slider(
      context_state &shown, instance_entry &entry, u16 node, u8 player, detail::direction way
    ) {
        const auto &program = *entry.tree->program();
        const auto &spec = *program.nodes[node].slider;
        auto &box = entry.tree->elements()[node];
        if (box.readOnly) {
            return;
        }
        const element_handle handle = entry.tree->handle_of(node);
        const bool bound = box.sliderSource != detail::PROGRAM_NONE;
        auto pending = shown.localEdits.end();
        f32 value = box.sliderValue;
        if (bound) {
            const auto read = shown.context.read(entry.handle, box.sliderSource);
            if (!read.has_value()) {
                return;
            }
            value = spec.clamp(read.value().as_float());
        } else {
            pending = std::find_if(shown.localEdits.begin(), shown.localEdits.end(), [&](const auto &item) {
                return item.handle == handle;
            });
            if (pending != shown.localEdits.end()) {
                value = pending->value;
            }
        }

        f32 next = value;
        if (way == detail::direction::NONE) {
            const auto hits = shown.router.hits().entries();
            const auto hit = std::find_if(hits.begin(), hits.end(), [&](const auto &item) {
                return item.element == handle;
            });
            if (hit == hits.end() || !hit->shape) {
                return;
            }
            const auto &shape = *hit->shape;
            const detail::slider_track track(shape.rect, spec, entry.tree->laid_out_scale());
            const f32 x = shape.fromSurface.apply(pointer.position).x;
            if (track.travel <= 0.0f || !std::isfinite(x)) {
                return;
            }
            if (shown.dragging != handle) {
                shown.dragging = handle;
                const f32 offset = x - track.centre(spec, value);
                if (std::abs(offset) <= track.radius) {
                    shown.grab = offset;
                    return;
                }
                shown.grab = 0.0f;
            }
            const auto fraction = static_cast<f64>((x - shown.grab - track.start) / track.travel);
            const auto low = static_cast<f64>(spec.minimum);
            next = ui_runtime_snap(spec, low + fraction * (static_cast<f64>(spec.maximum) - low));
        } else {
            next = ui_runtime_step(spec, value, way == detail::direction::RIGHT);
        }
        if (next == value) {
            return;
        }
        if (bound) {
            const change_cause cause = {
              .placeInstance = entry.handle.slot(), .placeNode = node, .method = change_method::DIRECT
            };
            const auto staged = shown.context.stage(
              entry.handle, box.sliderSource, value_view::of_float(next), change_origin::USER, cause
            );
            if (!staged.has_value()) {
                CONJURE_LOG_WARN(LOG_UI, "Slider {}: {}", program.nodes[node].id, staged.get_error().message());
                return;
            }
            box.editedBy = player;
        } else if (pending == shown.localEdits.end()) {
            shown.localEdits.push_back({handle, next, player});
        } else {
            pending->value = next;
            pending->player = player;
        }
        const detail::occurrence place = {entry.handle, shown.context.id(), NO_MEMBER, change_method::DIRECT, player};
        counters.occurrencesQueued += detail::run_routes(
          program, node, place, events, *this, detail::route_trigger::EDIT
        );
    }

    void ui_runtime::state::advance(
      context_state &shown, instance_entry &entry, u8 player, detail::direction way
    ) {
        const auto node = entry.focus.players[player].stop;
        if (node != detail::PROGRAM_NONE && entry.tree->program()->nodes[node].slider &&
            (way == detail::direction::LEFT || way == detail::direction::RIGHT)) {
            edit_slider(shown, entry, node, player, way);
            return;
        }
        entry.focus.move(*entry.tree, player, way);
    }

    void ui_runtime::state::slide_pointer(context_state &shown) {
        const auto handle = shown.router.pressed();
        auto *entry = shown.find(handle.instance);
        if (entry == nullptr) {
            return;
        }
        const auto node = entry->tree->node_of(handle);
        if (node.has_value() && entry->tree->program()->nodes[node.value()].slider) {
            edit_slider(shown, *entry, node.value(), 0, detail::direction::NONE);
        }
    }

    void ui_runtime::state::publish_sliders(context_state &shown) {
        for (const auto &item : shown.localEdits) {
            auto *entry = shown.find(item.handle.instance);
            if (entry == nullptr) {
                continue;
            }
            const auto node = entry->tree->node_of(item.handle);
            if (!node.has_value() || entry->tree->elements()[node.value()].sliderValue == item.value) {
                continue;
            }
            CONJURE_UNUSED(entry->tree->apply(node.value(), detail::node_property::VALUE,
              value_view::of_float(item.value)));
            const detail::occurrence place = {
              entry->handle, shown.context.id(), NO_MEMBER, change_method::DIRECT, item.player
            };
            counters.occurrencesQueued += detail::run_routes(
              *entry->tree->program(), node.value(), place, events, *this, detail::route_trigger::CHANGE
            );
        }
        shown.localEdits.clear();
    }

    bool ui_runtime::state::cancel_drag() {
        for (auto &each : contexts) {
            if (each->takes_mouse() && each->dragging_thumb()) {
                each->router.cancel_press();
                each->inputChanged = true;
                return true;
            }
        }
        return false;
    }

    bool ui_runtime::state::back(context_state &shown, u8 player) {
        if (shown.dragging_thumb()) {
            shown.router.cancel_press();
            shown.inputChanged = true;
            return true;
        }
        auto *entry = shown.owner();
        if (entry == nullptr) {
            return false;
        }
        if (shown.backPending) {
            return true;
        }
        const auto &program = *entry->tree->program();
        if (program.backEvent != detail::PROGRAM_NONE) {
            events.raise({entry->handle, shown.context.id(), program.backEvent, change_method::DIRECT, player});
            ++counters.occurrencesQueued;
        } else if (program.modal && program.closeOnBack) {
            const auto popped = shown.manager.queue(operation::POP, entry->handle);
            if (!popped.has_value()) {
                CONJURE_LOG_WARN(LOG_UI, "{}", popped.get_error().message());
            }
        } else {
            return false;
        }
        shown.backPending = true;
        return true;
    }

    bool ui_runtime::state::start(context_state &shown, u8 player) {
        const auto *entry = shown.find(shown.manager.current().top());
        if (entry == nullptr) {
            return false;
        }
        const auto &program = *entry->tree->program();
        if (std::none_of(program.routes.begin(), program.routes.end(), [](const auto &route) {
            return route.node == detail::PROGRAM_NONE;
        })) {
            return false;
        }
        const detail::occurrence place = {
          entry->handle, shown.context.id(), NO_MEMBER, change_method::DIRECT, player
        };
        counters.occurrencesQueued += detail::run_routes(program, detail::PROGRAM_NONE, place, events, *this);
        return true;
    }

    void ui_runtime::state::present(
      const detail::occurrence &place,
      const detail::program_action &action,
      bool &popped
    ) {
        auto &shown = *find_context(place.context);
        using op = detail::program_action::op;
        if (action.operation == op::SELECT || action.operation == op::CLEAR_SELECTION) {
            if (instance_entry *entry = shown.find(place.instance)) {
                auto &selected = entry->tree->elements()[action.node].selected;
                const bool on = action.operation == op::SELECT;
                shown.stateChanged = shown.stateChanged || selected != on;
                selected = on;
            }
        } else if (action.operation == op::BACK) {
            (void) back(shown, place.player);
        } else if (action.operation == op::POP) {
            const auto expected = popped ? instance_handle{} : shown.manager.modal();
            // Only a second pop in the same route may take the projected top.
            if (!popped && !expected.is_valid()) {
                return;
            }
            const auto closed = shown.manager.queue(operation::POP, expected);
            popped = closed.has_value() && closed.value();
            if (!closed.has_value()) {
                CONJURE_LOG_WARN(LOG_UI, "{}", closed.get_error().message());
            }
        } else {
            const auto what = action.operation == op::PUSH ? operation::PUSH :
              action.operation == op::SHOW ? operation::SHOW : operation::HIDE;
            const auto queued = queue(what, shown.context.find_registered(action.target));
            if (!queued.has_value()) {
                CONJURE_LOG_WARN(LOG_UI, "Cannot present '{}': {}", action.target, queued.get_error().message());
            }
        }
    }

    void ui_runtime::state::use_navigation(u8 player) {
        for (auto &each : contexts) {
            const auto &desc = each->context.desc();
            if (each->live && desc.kind == context_kind::GAME &&
                (desc.owningPlayer == player || desc.owningPlayer == PLAYER_ANY)) {
                auto &input = each->keys[player];
                each->inputChanged = each->inputChanged || input.pointerMode || !input.active;
                input.active = true;
                input.pointerMode = false;
            }
        }
    }

    // Judge both axes together at the end of the pump or before the next non-axis event. A following
    // confirm uses the new stop, never the intermediate direction between X and Y reports.
    void ui_runtime::state::settle_sticks() {
        if (changedSticks.none()) {
            return;
        }
        for (u8 player = 0; player < MAX_PLAYERS; ++player) {
            if (!changedSticks[player]) {
                continue;
            }
            const auto level = sticks[player];
            if (std::hypot(level.x, level.y) >= 0.50f) {
                use_navigation(player);
            }
            auto *receiver = navigation_owner(player);
            for (auto &each : contexts) {
                if (!each->live) {
                    continue;
                }
                auto &input = each->keys[player];
                input.stick = level;
                if (each.get() != receiver) {
                    input.cancel();
                    continue;
                }
                const auto way = input.deflect();
                if (way != detail::direction::NONE) {
                    each->inputChanged = true;
                    input.confirm = {};
                    advance(*each, *each->owner(), player, way);
                }
            }
        }
        changedSticks.reset();
    }

    bool ui_runtime::state::navigate(context_state &shown, u8 player, const platform::event &event) {
        using platform::button_action;
        using detail::direction;
        instance_entry *entry = shown.owner();
        if (entry == nullptr) {
            return false;
        }
        auto &input = shown.keys[player];
        direction way = direction::NONE;
        button_action edge = button_action::RELEASE;
        bool confirm = false;
        bool consume = false;
        platform::key code = platform::key::UNKNOWN;
        if (const auto *key = platform::event_as<platform::key_event>(event)) {
            code = key->keyCode;
            edge = key->action;
            confirm = code == platform::key::ENTER || code == platform::key::SPACE;
            const auto move = detail::key_direction(*key);
            if (move != direction::NONE) {
                const auto index = static_cast<usize>(code);
                if (edge != button_action::REPEAT) {
                    input.pressed[index] = edge == button_action::PRESS;
                }
                consume = edge != button_action::RELEASE;
                if (input.pressed[index]) {
                    way = move;
                }
            }
        } else if (const auto *pad = platform::event_as<platform::gamepad_button_event>(event)) {
            edge = pad->action;
            confirm = pad->button == platform::gamepad_button::A;
            const direction move = detail::pad_direction(pad->button);
            if (edge != button_action::REPEAT) {
                input.hold(move, edge == button_action::PRESS);
            }
            if (edge == button_action::PRESS) {
                way = move;
                consume = way != direction::NONE;
            }
        }
        if (way != direction::NONE || confirm) {
            shown.inputChanged = true;
        }
        if (way != direction::NONE) {
            input.pointerMode = false;
            input.confirm = {};
            advance(shown, *entry, player, way);
        }
        if (confirm) {
            const element_handle stop = entry->focus.current(*entry->tree, player);
            if (edge == button_action::PRESS) {
                input.confirm = stop;
                input.key = code;
            } else if (edge == button_action::RELEASE && code == input.key) {
                if (stop.is_valid() && input.confirm == stop) {
                    const u16 node = entry->focus.players[player].stop;
                    if (entry->tree->program()->nodes[node].slider) {
                        edit_slider(shown, *entry, node, player, direction::RIGHT);
                    } else {
                        click(stop, player);
                    }
                }
                input.confirm = {};
            }
            return edge != button_action::RELEASE;
        }
        return consume;
    }

    void ui_runtime::state::click(element_handle clicked, u8 player) {
        context_state *shown = find_context(clicked.instance.context());
        if (shown == nullptr) {
            return;
        }
        instance_entry *entry = shown->find(clicked.instance);
        if (entry == nullptr) {
            return;
        }
        const core::result<u16> node = entry->tree->node_of(clicked);
        if (!node.has_value()) {
            return;
        }
        const detail::occurrence place = {
          clicked.instance,
          shown->context.id(),
          NO_MEMBER,
          change_method::DIRECT,
          player,
        };
        counters.occurrencesQueued += detail::run_routes(
          *entry->tree->program(), node.value(), place, events, *this
        );
    }

    // The run-time side of an instance its context has destroyed.
    void ui_runtime::state::drop_instance(context_state &shown, instance_handle instance) {
        if (instance_entry *entry = shown.find(instance)) {
            *entry = instance_entry{};
        }
        events.release_instance(instance);
        if (shown.manager.forget(instance)) {
            shown.cancel_navigation();
            shown.router.cancel_press();
            shown.repaint = true;
        }
        if (shown.router.pressed().instance == instance) {
            shown.router.cancel_press();
        }
    }

    void ui_runtime::state::invalidate_content() noexcept {
        for (const std::unique_ptr<context_state> &shown : contexts) {
            for (instance_entry &entry : shown->instances) {
                if (entry.tree.has_value()) {
                    entry.tree->invalidate_content();
                }
            }
            shown->repaint = true;
        }
    }

    void ui_runtime::state::invalidate_fonts() noexcept {
        invalidate_content();
        for (const std::unique_ptr<context_state> &shown : contexts) {
            for (instance_entry &entry : shown->instances) {
                entry.prewarmed = false;
            }
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Constructors and destructors

    ui_runtime::ui_runtime(const runtime_desc &desc) :
        mState(std::make_unique<state>(desc)) {}

    ui_runtime::~ui_runtime() = default;

    /*===========================================================================*/
    /*===========================================================================*/
    // Contexts and providers

    ui_context &ui_runtime::game_context() noexcept {
        return mState->game();
    }

    ui_context *ui_runtime::find_context(context_id context) noexcept {
        state::context_state *found = mState->find_context(context);
        return found != nullptr ? &found->context : nullptr;
    }

    core::result<context_id> ui_runtime::create_context(const context_desc &desc) {
        state &owner = *mState;
        if (!owner.on_thread()) {
            return ui_runtime_wrong_thread();
        }
        CONJURE_TRY(ui_runtime_check_desc(desc));
        if (owner.ids.size() >= MAX_CONTEXTS) {
            return core::make_error(
              ui_error::LIMIT_REACHED,
              "the game UI runtime already has {} contexts",
              MAX_CONTEXTS
            );
        }
        const auto unused = std::find_if(
          owner.contexts.begin(),
          owner.contexts.end(),
          [](const std::unique_ptr<state::context_state> &each) { return !each->live; }
        );
        const context_id id = static_cast<context_id>(unused - owner.contexts.begin() + 1);
        if (unused != owner.contexts.end()) {
            (*unused)->context.reset(desc);
            (*unused)->live = true;
        } else {
            owner.contexts.push_back(std::make_unique<state::context_state>(id, desc));
        }
        auto &created = *owner.contexts[static_cast<usize>(id) - 1u];
        for (u8 i = 0; i < MAX_PLAYERS; ++i) {
            created.keys[i].stick = owner.sticks[i];
            created.keys[i].cancel();
        }
        owner.ids.insert(std::upper_bound(owner.ids.begin(), owner.ids.end(), id), id);
        return id;
    }

    core::result<void> ui_runtime::destroy_context(context_id context) {
        state &owner = *mState;
        if (!owner.on_thread()) {
            return ui_runtime_wrong_thread();
        }
        state::context_state *shown = owner.find_context(context);
        if (shown == nullptr) {
            return ui_runtime_no_context(context);
        }
        if (context == GAME_CONTEXT) {
            return core::make_error(
              core::error_code::INVALID_ARGUMENT,
              "the GAME context lives as long as the UI runtime"
            );
        }
        for (const state::instance_entry &entry : shown->instances) {
            const instance_handle instance = entry.handle;
            if (shown->context.is_alive(instance)) {
                CONJURE_TRY(shown->context.destroy_instance(instance));
                owner.drop_instance(*shown, instance);
            }
        }
        shown->clear_presentation();
        shown->live = false;
        std::erase(owner.ids, context);
        return {};
    }

    std::span<const context_id> ui_runtime::contexts() const noexcept {
        return mState->ids;
    }

    void ui_runtime::set_image_metrics_provider(const image_metrics_provider *provider) noexcept {
        CONJURE_ASSERT(mState->on_thread(), "ui_runtime::set_image_metrics_provider: not the owner thread");
        mState->images = provider;
        mState->invalidate_content();
    }

    void ui_runtime::set_font_provider(const font_provider *provider) noexcept {
        CONJURE_ASSERT(mState->on_thread(), "ui_runtime::set_font_provider: not the owner thread");
        mState->fonts.install(provider);
        mState->invalidate_fonts();
    }

    void ui_runtime::set_global_font_fallback(const text::font_family &family) noexcept {
        CONJURE_ASSERT(mState->on_thread(), "ui_runtime::set_global_font_fallback: not the owner thread");
        mState->fallback = family;
        mState->layouts.set_global_fallback(family);
        mState->invalidate_fonts();
    }

    void ui_runtime::invalidate_content() noexcept {
        CONJURE_ASSERT(mState->on_thread(), "ui_runtime::invalidate_content: not the owner thread");
        mState->invalidate_content();
    }

    void ui_runtime::invalidate_fonts() noexcept {
        CONJURE_ASSERT(mState->on_thread(), "ui_runtime::invalidate_fonts: not the owner thread");
        mState->invalidate_fonts();
    }

    const text::glyph_pool &ui_runtime::glyph_pool() const noexcept {
        return mState->pool;
    }

    void ui_runtime::set_surface(context_id context, const math::rect &surface) noexcept {
        CONJURE_ASSERT(mState->on_thread(), "ui_runtime::set_surface: not the owner thread");
        if (auto *shown = mState->find_context(context)) {
            shown->context.set_surface(surface);
            if (shown->context.surface_is_empty()) {
                shown->cancel_navigation();
                shown->router.cancel_press();
            }
        }
    }

    void ui_runtime::set_safe_area(context_id context, const insets &safeArea) noexcept {
        CONJURE_ASSERT(mState->on_thread(), "ui_runtime::set_safe_area: not the owner thread");
        if (ui_context *found = find_context(context)) {
            found->set_safe_area(safeArea);
        }
    }

    void ui_runtime::set_content_scale(f32 contentScale) noexcept {
        CONJURE_ASSERT(mState->on_thread(), "ui_runtime::set_content_scale: not the owner thread");
        for (const std::unique_ptr<state::context_state> &shown : mState->contexts) {
            shown->context.set_content_scale(contentScale);
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Instances

    core::result<instance_handle> ui_runtime::create_instance(context_id context, const ui_document &document) {
        state &owner = *mState;
        if (!owner.on_thread()) {
            return ui_runtime_wrong_thread();
        }
        state::context_state *shown = owner.find_context(context);
        if (shown == nullptr) {
            return ui_runtime_no_context(context);
        }
        const std::shared_ptr<const detail::ui_program> &program = document.program();
        if (program == nullptr) {
            return core::make_error(core::error_code::INVALID_ARGUMENT, "the UI document holds no program");
        }
        instance_desc desc = {};
        desc.document = document.id();
        desc.contractHash = document.contract_hash();
        desc.members = document.members();
        CONJURE_TRY_ASSIGN(const instance_handle instance, shown->context.create_instance(desc));
        if (instance.slot() >= shown->instances.size()) {
            shown->instances.resize(instance.slot() + 1u);
        }
        state::instance_entry &entry = shown->instances[instance.slot()];
        entry = state::instance_entry{};
        entry.handle = instance;
        entry.tree.emplace(instance, program);
        entry.dirtyBindings.resize(program->bindings.size());
        if (std::any_of(program->bindings.begin(), program->bindings.end(), [](const auto &binding) {
                return binding.property == detail::node_property::VALUE && !binding.converters.empty();
            })) {
            entry.causes.resize(program->bindings.size());
        }
        entry.subscribers.assign(program->contract.first_event() + program->contract.events.size(), 0u);
        entry.facade = document.contract();
        entry.exposed = detail::exposed_elements(*program);
        entry.dirtySlots.resize(entry.exposed.slot_count());
        entry.writes = detail::element_write_queue(program->contract.elements.empty() ? 0 : program->nodes.size());
        owner.list_for_binding(entry);
        return instance;
    }

    core::result<void> ui_runtime::destroy_instance(instance_handle instance) {
        state &owner = *mState;
        if (!owner.on_thread()) {
            return ui_runtime_wrong_thread();
        }
        state::context_state *shown = owner.find_context(instance.context());
        if (shown == nullptr) {
            return ui_runtime_not_alive(instance);
        }
        CONJURE_TRY(shown->context.destroy_instance(instance));
        owner.drop_instance(*shown, instance);
        return {};
    }

    void ui_runtime::destroy_all_instances() {
        state &owner = *mState;
        CONJURE_ASSERT(owner.on_thread(), "ui_runtime::destroy_all_instances: not the owner thread");
        for (const std::unique_ptr<state::context_state> &shown : owner.contexts) {
            if (!shown->live || shown->context.desc().kind == context_kind::PREVIEW) {
                continue;
            }
            owner.events.drop_context(shown->context.id());
            shown->context.destroy_all_instances();
            shown->instances.clear();
            shown->clear_presentation();
            shown->live = shown->context.id() == GAME_CONTEXT;
        }
        owner.backHeld = {};
        owner.escapeHeld = false;
        owner.sticks = {};
        owner.changedSticks.reset();
        std::erase_if(owner.ids, [&owner](context_id id) { return owner.find_context(id) == nullptr; });
        // The bind list stays: a preview's entry would never be listed again, and one that is gone is passed over.
    }

    core::result<void> ui_runtime::register_instance(
      context_id context,
      std::string_view name,
      instance_handle instance
    ) {
        if (ui_context *found = find_context(context)) {
            return found->register_instance(name, instance);
        }
        return ui_runtime_no_context(context);
    }

    instance_handle ui_runtime::find_registered(context_id context, std::string_view name) const noexcept {
        const state::context_state *found = mState->find_context(context);
        return found != nullptr ? found->context.find_registered(name) : instance_handle{};
    }

    bool ui_runtime::is_alive(instance_handle instance) const noexcept {
        return mState->instance_of(instance) != nullptr;
    }

    core::result<bool> ui_runtime::matches(instance_handle instance, u64 contractHash) const {
        const state::instance_entry *found = mState->find(instance);
        if (found == nullptr) {
            return ui_runtime_not_alive(instance);
        }
        return ui_runtime_matches(found->facade, contractHash);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Values

    namespace {

        change_cause ui_runtime_script_cause(instance_handle instance) noexcept {
            change_cause cause = {};
            cause.placeInstance = instance.slot();
            cause.method = change_method::SCRIPT;
            return cause;
        }

        // The facade's hash against the instance's and its bases' (19 8.8, 18.9), before any member index is read.
        core::error ui_runtime_mismatch(const contract &own, instance_handle instance, u64 hash) {
            return core::make_error(
              ui_error::CONTRACT_MISMATCH,
              "instance {:#x} has contract {:#x}; the caller was built against {:#x}: regenerate its UI code",
              instance.to_u64(),
              own.hash,
              hash
            );
        }
    }

    core::result<void> ui_runtime::set_value(
      instance_handle instance,
      u64 contractHash,
      member_index member,
      const value_view &value,
      u32 writerTag
    ) {
        state &owner = *mState;
        if (!owner.on_thread()) {
            return ui_runtime_wrong_thread();
        }
        const state::instance_entry *entry = owner.find(instance);
        if (entry == nullptr) {
            return ui_runtime_not_alive(instance);
        }
        if (!ui_runtime_matches(entry->facade, contractHash)) {
            return ui_runtime_mismatch(entry->facade, instance, contractHash);
        }
        member = entry->facade.own_index(contractHash, member);
        const detail::element_slot *slot = entry->exposed.slot_of(member);
        if (slot != nullptr && entry->exposed.is_bound(slot->node, slot->member)) {
            return detail::binding_owned(*entry->tree->program(), slot->node, slot->member);
        }
        const change_cause cause = ui_runtime_script_cause(instance);
        ui_context &context = owner.find_context(instance.context())->context;
        return context.stage(instance, member, value, change_origin::BACKEND, cause, writerTag);
    }

    core::result<value_view> ui_runtime::get_value(
      instance_handle instance,
      u64 contractHash,
      member_index member
    ) const {
        const state &owner = *mState;
        if (!owner.on_thread()) {
            return ui_runtime_wrong_thread();
        }
        const state::instance_entry *entry = owner.find(instance);
        if (entry == nullptr) {
            return ui_runtime_not_alive(instance);
        }
        if (!ui_runtime_matches(entry->facade, contractHash)) {
            return ui_runtime_mismatch(entry->facade, instance, contractHash);
        }
        member = entry->facade.own_index(contractHash, member);
        const detail::element_slot *slot = entry->exposed.slot_of(member);
        if (slot != nullptr && entry->exposed.is_bound(slot->node, slot->member)) {
            const detail::element_tree &tree = *entry->tree;
            return detail::shown_value(tree.elements()[slot->node], slot->member);
        }
        return owner.find_context(instance.context())->context.read(instance, member);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Finders and exposed elements

    param_lookup ui_runtime::find_param(instance_handle instance, std::string_view name) const {
        CONJURE_ASSERT(mState->on_thread(), "ui_runtime::find_param: not the owner thread");
        const state::instance_entry *entry = mState->find(instance);
        return entry != nullptr ? detail::find_exposed_property(*entry->tree->program(), name)
                                : param_lookup{.status = lookup_status::INSTANCE_NOT_ALIVE};
    }

    element_lookup ui_runtime::find_element(instance_handle instance, std::string_view path) const {
        CONJURE_ASSERT(mState->on_thread(), "ui_runtime::find_element: not the owner thread");
        static_assert(static_cast<u8>(element_type::PANEL) == static_cast<u8>(detail::node_type::PANEL));
        static_assert(static_cast<u8>(element_type::IMAGE) == static_cast<u8>(detail::node_type::IMAGE));
        static_assert(static_cast<u8>(element_type::LABEL) == static_cast<u8>(detail::node_type::LABEL));
        static_assert(static_cast<u8>(element_type::BUTTON) == static_cast<u8>(detail::node_type::BUTTON));
        const state::instance_entry *entry = mState->find(instance);
        if (entry == nullptr) {
            return {.status = lookup_status::INSTANCE_NOT_ALIVE};
        }
        const detail::ui_program &program = *entry->tree->program();
        const detail::node_lookup found = detail::find_exposed_node(program, path);
        if (found.status != lookup_status::OK) {
            return {.status = found.status};
        }
        const detail::program_node &node = program.nodes[found.node];
        const bool container = node.container.kind != detail::container_kind::NONE;
        return {
          .status = lookup_status::OK,
          .type = container ? element_type::CONTAINER : static_cast<element_type>(node.type),
          .element = entry->tree->handle_of(found.node),
        };
    }

    u32 ui_runtime::find_elements(
      instance_handle instance,
      std::string_view path,
      std::span<element_handle> elements
    ) const {
        // No repeat has rows in this version, so a path names one element at most.
        const element_lookup found = find_element(instance, path);
        if (found.status != lookup_status::OK) {
            return 0;
        }
        if (!elements.empty()) {
            elements.front() = found.element;
        }
        return 1;
    }

    u32 ui_runtime::find_instances(
      context_id context,
      u64 contractHash,
      std::span<instance_handle> instances
    ) const {
        CONJURE_ASSERT(mState->on_thread(), "ui_runtime::find_instances: not the owner thread");
        const state::context_state *shown = mState->find_context(context);
        if (shown == nullptr) {
            return 0;
        }
        u32 count = 0;
        for (const state::instance_entry &entry : shown->instances) {
            if (!shown->context.is_alive(entry.handle) || !ui_runtime_matches(entry.facade, contractHash)) {
                continue;
            }
            if (count < instances.size()) {
                instances[count] = entry.handle;
            }
            ++count;
        }
        return count;
    }

    core::result<void> ui_runtime::set_element(
      element_handle element,
      element_property property,
      const value_view &value,
      u32 writerTag
    ) {
        state &owner = *mState;
        CONJURE_TRY_ASSIGN(const state::element_target target, owner.find_target(element, property));
        state::instance_entry &entry = *target.entry;
        if (entry.exposed.is_bound(target.node, target.member)) {
            return detail::binding_owned(*entry.tree->program(), target.node, target.member);
        }
        const member_index member = entry.exposed.member_of(target.node, target.member);
        if (member != NO_MEMBER) {
            const change_cause cause = ui_runtime_script_cause(element.instance);
            ui_context &context = owner.find_context(element.instance.context())->context;
            return context.stage(element.instance, member, value, change_origin::BACKEND, cause, writerTag);
        }
        const value_kind kind = detail::kind_of(target.member);
        if (value.kind() != kind) {
            return core::make_error(
              ui_error::KIND_MISMATCH,
              "property {} of element {:#x} is {}, the value is {}",
              static_cast<u32>(property),
              element.element,
              value_kind_name(kind),
              value_kind_name(value.kind())
            );
        }
        CONJURE_TRY(check_value(value, 0, nullptr));
        CONJURE_TRY(entry.writes.put(target.node, target.member, value));
        owner.list_for_binding(entry);
        return {};
    }

    core::result<value_view> ui_runtime::get_element(element_handle element, element_property property) const {
        const state &owner = *mState;
        CONJURE_TRY_ASSIGN(const state::element_target target, owner.find_target(element, property));
        const state::instance_entry &entry = *target.entry;
        if (!entry.exposed.is_bound(target.node, target.member)) {
            const member_index member = entry.exposed.member_of(target.node, target.member);
            if (member != NO_MEMBER) {
                return owner.find_context(element.instance.context())->context.read(element.instance, member);
            }
            if (const std::optional<value_view> waiting = entry.writes.find(target.node, target.member)) {
                return *waiting;
            }
        }
        const detail::element_tree &tree = *entry.tree;
        return detail::shown_value(tree.elements()[target.node], target.member);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Subscriptions

    core::result<subscription_handle> ui_runtime::subscribe(const subscription_desc &desc) {
        state &owner = *mState;
        if (!owner.on_thread()) {
            return ui_runtime_wrong_thread();
        }
        state::instance_entry *entry = owner.find(desc.instance);
        if (entry == nullptr) {
            return ui_runtime_not_alive(desc.instance);
        }
        const u64 hash = desc.contractHash != 0 ? desc.contractHash : entry->facade.hash;
        if (!ui_runtime_matches(entry->facade, hash)) {
            return ui_runtime_mismatch(entry->facade, desc.instance, hash);
        }
        const member_index event = entry->facade.own_index(hash, desc.event);
        if (event >= entry->subscribers.size() || entry->exposed.slot_of(event) != nullptr) {
            return core::make_error(
              ui_error::UNKNOWN_MEMBER,
              "instance {:#x} has no event {}",
              desc.instance.to_u64(),
              desc.event
            );
        }
        const subscription_handle subscription = owner.events.subscribe(desc, event, desc.instance.context());
        ++entry->subscribers[event];
        return subscription;
    }

    core::result<void> ui_runtime::unsubscribe(subscription_handle subscription) {
        state &owner = *mState;
        if (!owner.on_thread()) {
            return ui_runtime_wrong_thread();
        }
        const std::optional<detail::ended_subscription> ended = owner.events.unsubscribe(subscription);
        if (!ended.has_value()) {
            return {};
        }
        state::instance_entry *entry = owner.find(ended->instance);
        if (entry != nullptr && ended->event < entry->subscribers.size()) {
            --entry->subscribers[ended->event];
        }
        return {};
    }

    void ui_runtime::clear_subscriptions() {
        state &owner = *mState;
        CONJURE_ASSERT(owner.on_thread(), "ui_runtime::clear_subscriptions: not the owner thread");
        owner.events.clear_subscriptions();
        for (const std::unique_ptr<state::context_state> &shown : owner.contexts) {
            for (state::instance_entry &entry : shown->instances) {
                std::fill(entry.subscribers.begin(), entry.subscribers.end(), 0u);
            }
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Screens and input

    void ui_runtime::state::apply_manager(context_state &shown) {
        auto &manager = shown.manager;
        if (manager.pending()) {
            const auto before = manager.current();
            counters.managerOperations += manager.apply();
            const auto &after = manager.current();
            if (before.top() != after.top()) {
                shown.cancel_navigation();
                shown.router.cancel_press();
            }
            for (usize i = 0; i < after.count; ++i) {
                if (!before.contains(after.entries[i])) {
                    if (auto *entry = shown.find(after.entries[i])) {
                        entry->resetFocus = true;
                        entry->warnedExit = false;
                    }
                }
            }
            shown.repaint = shown.repaint || before.count != after.count ||
              !std::equal(before.entries.begin(), before.entries.begin() + static_cast<isize>(before.count),
                after.entries.begin());
        }
    }

    core::result<void> ui_runtime::show_start_screen(instance_handle instance) {
        state &owner = *mState;
        if (!owner.on_thread()) {
            return ui_runtime_wrong_thread();
        }
        const auto *entry = owner.find(instance);
        if (entry == nullptr) {
            return ui_runtime_not_alive(instance);
        }
        auto &shown = *owner.find_context(instance.context());
        if (entry->tree->program()->widget || shown.manager.pending() || shown.manager.current().top().is_valid()) {
            return core::make_error(ui_error::WRONG_PRESENTATION, "choose a screen before opening any other UI");
        }
        CONJURE_TRY(show_screen(instance));
        // OnCreate can read or replace this base. Do not publish staged values or touch another context.
        owner.apply_manager(shown);
        return {};
    }

    core::result<void> ui_runtime::show_screen(instance_handle instance) {
        state &owner = *mState;
        if (!owner.on_thread()) {
            return ui_runtime_wrong_thread();
        }
        if (!is_alive(instance)) {
            return ui_runtime_not_alive(instance);
        }
        return owner.queue(state::operation::SHOW, instance);
    }

    core::result<void> ui_runtime::push_modal(instance_handle instance) {
        return mState->queue(state::operation::PUSH, instance);
    }

    core::result<void> ui_runtime::hide(instance_handle instance) {
        return mState->queue(state::operation::HIDE, instance);
    }

    core::result<bool> ui_runtime::pop_modal(instance_handle expected) {
        if (!mState->on_thread()) {
            return ui_runtime_wrong_thread();
        }
        auto *shown = mState->find_context(expected.is_valid() ? expected.context() : GAME_CONTEXT);
        if (shown != nullptr) {
            auto queued = shown->manager.queue(state::operation::POP, expected);
            if (!queued.has_value() || queued.value() || !expected.is_valid()) {
                return queued;
            }
        }
        CONJURE_LOG_WARN(LOG_UI, "NOT_TOP: the requested menu is no longer on top");
        return false;
    }

    instance_handle ui_runtime::top_modal(context_id context) const noexcept {
        const auto *shown = mState->find_context(context);
        return shown != nullptr ? shown->manager.modal() : instance_handle{};
    }

    instance_handle ui_runtime::active_screen(context_id context) const noexcept {
        const state::context_state *found = mState->find_context(context);
        return found != nullptr ? found->manager.screen() : instance_handle{};
    }

    void ui_runtime::set_cursor_mode(platform::cursor_mode mode) noexcept {
        state &owner = *mState;
        CONJURE_ASSERT(owner.on_thread(), "ui_runtime::set_cursor_mode: not the owner thread");
        if (owner.cursor == mode) {
            return;
        }
        owner.cursor = mode;
        if (mode == platform::cursor_mode::DISABLED) {
            owner.waitingForPointer = true;
            owner.pointer.inside = false;
        }
        for (auto &each : owner.contexts) {
            each->pointerKnown = false;
            if (mode == platform::cursor_mode::DISABLED) {
                each->router.cancel_press();
                each->inputChanged = true;
            }
        }
    }

    bool ui_runtime::route_event(const platform::event &event) {
        state &owner = *mState;
        CONJURE_ASSERT(owner.on_thread(), "ui_runtime::route_event: not the owner thread");
        const bool level = std::holds_alternative<platform::focus_event>(event) ||
          std::holds_alternative<platform::cursor_enter_event>(event);
        const platform::mouse_button_event *button = platform::event_as<platform::mouse_button_event>(event);
        const bool press = button != nullptr && button->action == platform::button_action::PRESS;
        const auto *connect = platform::event_as<platform::gamepad_connection_event>(event);
        const auto *focus = platform::event_as<platform::focus_event>(event);
        const auto *pad = platform::event_as<platform::gamepad_button_event>(event);
        const auto *axis = platform::event_as<platform::gamepad_axis_event>(event);
        if (axis != nullptr) {
            using platform::gamepad_axis;
            const u8 player = axis->gamepadIndex;
            if (player < MAX_PLAYERS && (axis->axis == gamepad_axis::LEFT_X || axis->axis == gamepad_axis::LEFT_Y)) {
                owner.sticks[player][axis->axis == gamepad_axis::LEFT_X ? 0 : 1] = axis->value;
                owner.changedSticks[player] = true;
            }
            return false;
        }
        owner.settle_sticks();
        const auto *key = platform::event_as<platform::key_event>(event);
        if (pad != nullptr || key != nullptr) {
            const u8 player = pad != nullptr ? pad->gamepadIndex : 0;
            if (player >= MAX_PLAYERS) {
                return false;
            }
            using platform::button_action;
            if ((key != nullptr ? key->action : pad->action) == button_action::PRESS) {
                owner.use_navigation(player);
            }
            auto *receiver = owner.navigation_owner(player);
            if ((key != nullptr && key->keyCode == platform::key::ESCAPE) ||
                (pad != nullptr && pad->button == platform::gamepad_button::B)) {
                bool &held = key != nullptr ? owner.escapeHeld : owner.backHeld[player];
                const auto action = key != nullptr ? key->action : pad->action;
                if (action == button_action::RELEASE) {
                    held = false;
                    return false;
                }
                if (!held && action == button_action::PRESS) {
                    held = (player == 0 && owner.cancel_drag()) ||
                      (receiver != nullptr && owner.back(*receiver, player));
                }
                return held;
            }
            if (pad != nullptr && pad->button == platform::gamepad_button::START &&
                pad->action == button_action::PRESS) {
                if (receiver != nullptr) {
                    return owner.start(*receiver, player);
                }
                for (const u8 wanted : {player, PLAYER_ANY}) {
                    for (auto each = owner.contexts.rbegin(); each != owner.contexts.rend(); ++each) {
                        const auto &desc = (*each)->context.desc();
                        if ((*each)->live && desc.kind == context_kind::GAME && desc.owningPlayer == wanted &&
                            !(*each)->context.surface_is_empty() && owner.start(**each, player)) {
                            return true;
                        }
                    }
                }
                return false;
            }
            return receiver != nullptr && owner.navigate(*receiver, player, event);
        }
        if (focus != nullptr && !focus->focused) {
            owner.escapeHeld = false;
            owner.backHeld = {};
        }
        if (connect != nullptr && !connect->connected && connect->gamepadIndex < MAX_PLAYERS) {
            owner.backHeld[connect->gamepadIndex] = false;
            owner.sticks[connect->gamepadIndex] = {};
        }
        const bool locked = owner.cursor == platform::cursor_mode::DISABLED;
        if (press && button->button != platform::mouse_button::LEFT && owner.cancel_drag()) {
            return true;
        }
        if (!locked) {
            owner.pointer.observe(event);
            if (std::holds_alternative<platform::mouse_move_event>(event) ||
                std::holds_alternative<platform::cursor_enter_event>(event)) {
                owner.waitingForPointer = false;
            }
        }
        bool consumed = false;
        for (auto each = owner.contexts.rbegin(); each != owner.contexts.rend(); ++each) {
            state::context_state &asked = **each;
            if (focus != nullptr && !focus->focused) {
                asked.cancel_navigation();
            }
            if (connect != nullptr && !connect->connected && connect->gamepadIndex < MAX_PLAYERS) {
                auto &input = asked.keys[connect->gamepadIndex];
                input.cancel();
                asked.inputChanged = true;
                // Player zero may still be navigating with the keyboard.
                if (connect->gamepadIndex != 0) {
                    input.active = false;
                }
                input.awaitCentre = false;
                input.stick = {};
            }
            if (!asked.takes_mouse()) {
                continue;
            }
            asked.inputChanged = true;
            if (level) {
                asked.pointerKnown = false;
            }
            if (asked.context.surface_is_empty() && !level) {
                // 6.5: an empty surface takes no pointer; a press armed before it emptied never clicks.
                asked.router.cancel_press();
                continue;
            }
            if (consumed && press) {
                asked.router.cancel_press();        // a context above took it
                continue;
            }
            const detail::route_outcome outcome = asked.router.route(event, owner.pointer);
            const auto *move = platform::event_as<platform::mouse_move_event>(event);
            const math::vec2 delta = owner.pointer.position - asked.lastPointer;
            const bool moved = move && asked.pointerKnown && std::hypot(delta.x, delta.y) > 4.0f;
            if (!locked && (press || moved || (move && !asked.pointerKnown))) {
                if (press || moved) {
                    asked.keys[0].pointerMode = true;
                    asked.keys[0].active = true;
                }
                asked.lastPointer = owner.pointer.position;
                asked.pointerKnown = true;
            }
            if (outcome.consumed && press) {
                asked.dragging = {};
                owner.slide_pointer(asked);
                state::instance_entry *menu = asked.owner();
                if (menu != nullptr && asked.router.pressed().instance == menu->handle) {
                    const auto node = menu->tree->node_of(asked.router.pressed());
                    if (node.has_value()) {
                        menu->focus.focus(*menu->tree, 0, node.value());
                        asked.keys[0].confirm = {};
                    }
                }
            }
            if (move && asked.dragging_thumb()) {
                owner.slide_pointer(asked);
            }
            if (outcome.clicked.is_valid() && outcome.clicked != asked.dragging &&
                asked.reaches(outcome.clicked.instance)) {
                owner.click(outcome.clicked, 0);
            }
            const bool overBarrier = asked.barrier() != 0 &&
              (locked || owner.waitingForPointer ||
                (owner.pointer.inside && asked.context.desc().surface.contains(owner.pointer.position)));
            const bool scroll = platform::event_as<platform::mouse_scroll_event>(event) != nullptr;
            consumed = consumed || outcome.consumed || (overBarrier && (press || scroll));
        }
        return consumed;
    }

    bool ui_runtime::captures_navigation() const noexcept {
        for (const auto &shown : mState->contexts) {
            if (shown->live && shown->context.desc().kind == context_kind::GAME &&
                !shown->context.surface_is_empty() && shown->owner() != nullptr) {
                return true;
            }
        }
        return false;
    }

    void ui_runtime::route_tick(f32 seconds) {
        mState->settle_sticks();
        for (const auto &shown : mState->contexts) {
            if (!shown->live || shown->context.surface_is_empty()) {
                continue;
            }
            state::instance_entry *entry = shown->owner();
            if (entry == nullptr) {
                continue;
            }
            for (u8 player = 0; player < MAX_PLAYERS; ++player) {
                auto &input = shown->keys[player];
                if (input.pad == detail::direction::NONE && input.axis == detail::direction::NONE &&
                    !input.confirm.is_valid()) {
                    continue;
                }
                if (mState->navigation_owner(player) != shown.get()) {
                    shown->inputChanged = true;
                    input.cancel();
                    continue;
                }
                const detail::direction step = input.repeat(seconds);
                if (step != detail::direction::NONE) {
                    shown->inputChanged = true;
                    input.pointerMode = false;
                    input.confirm = {};
                    mState->advance(*shown, *entry, player, step);
                }
            }
        }
    }

    bool ui_runtime::captures_pointer() const noexcept {
        const detail::pointer_state &pointer = mState->pointer;
        const bool unknown = mState->cursor == platform::cursor_mode::DISABLED || mState->waitingForPointer;
        const auto captures = [&pointer, unknown](const std::unique_ptr<state::context_state> &each) {
            return each->takes_mouse() && !each->context.surface_is_empty() &&
              (each->dragging_thumb() || each->router.captures_pointer(pointer) ||
                (each->barrier() != 0 &&
                  (unknown || (pointer.inside && each->context.desc().surface.contains(pointer.position)))));
        };
        return std::any_of(mState->contexts.begin(), mState->contexts.end(), captures);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Frame steps

    u32 ui_runtime::take_events(std::vector<event_delivery> &records, std::vector<std::byte> &payload) {
        CONJURE_ASSERT(mState->on_thread(), "ui_runtime::take_events: not the owner thread");
        return mState->events.take(records, payload);
    }

    u32 ui_runtime::publish(u64 frameIndex) {
        state &owner = *mState;
        CONJURE_ASSERT(owner.on_thread(), "ui_runtime::publish: not the owner thread");
        owner.settle_sticks();
        u32 changes = 0;
        for (const std::unique_ptr<state::context_state> &each : owner.contexts) {
            owner.apply_manager(*each);
            each->backPending = false;
            owner.publish_sliders(*each);
            owner.counters.instancesPublished += each->context.dirty_instances().size();
            changes += each->context.publish(frameIndex, owner.sink);
        }
        owner.counters.changesPublished += changes;
        const u32 dropped = owner.events.take_dropped();
        if (dropped != 0) {
            CONJURE_LOG_WARN(
              LOG_UI,
              "{} UI event occurrences were dropped, the oldest first: at most {} wait for Game code's dispatch",
              dropped,
              MAX_QUEUED_OCCURRENCES
            );
        }
        return changes;
    }

    void ui_runtime::update(f32 deltaSeconds) {
        state &owner = *mState;
        CONJURE_ASSERT(owner.on_thread(), "ui_runtime::update: not the owner thread");
        CONJURE_UNUSED(deltaSeconds);       // nothing animates in this build: no transitions, counters or timers
        owner.bind();
        owner.pool.begin_frame();
        for (const std::unique_ptr<state::context_state> &each : owner.contexts) {
            if (each->live) {
                owner.lay_out(*each);
            }
        }
        // What stays on the screen keeps its glyph pages before another context's text looks for room.
        for (const std::unique_ptr<state::context_state> &each : owner.contexts) {
            if (each->live && !each->stale) {
                owner.keep_glyph_pages(*each);
            }
        }
        for (const std::unique_ptr<state::context_state> &each : owner.contexts) {
            if (each->live && each->stale) {
                owner.paint(*each);
            }
        }
        owner.prewarm();
    }

    void ui_runtime::refit_surface(context_id context, const math::rect &surface) {
        state &owner = *mState;
        CONJURE_ASSERT(owner.on_thread(), "ui_runtime::refit_surface: not the owner thread");
        state::context_state *shown = owner.find_context(context);
        if (shown == nullptr || surface.is_empty() || shown->context.surface_is_empty() ||
            shown->context.layout_surface().size() == surface.size()) {
            return;
        }
        shown->context.set_surface(surface);
        if (shown->manager.current().top().is_valid()) {
            shown->repaint = true;
            owner.lay_out(*shown);
            owner.paint(*shown, true);
        }
    }

    const draw_data *ui_runtime::draw_data_of(context_id context) const noexcept {
        const state::context_state *found = mState->find_context(context);
        return found != nullptr ? &found->drawData : nullptr;
    }

    std::optional<surface_paint> ui_runtime::paint_surface(context_id context, math::rect surface) const {
        const state &owner = *mState;
        CONJURE_ASSERT(owner.on_thread(), "ui_runtime::paint_surface: not the owner thread");
        state::context_state *shown = owner.find_context(context);
        // The stack always holds its base, which names no screen while none is shown.
        if (shown == nullptr || surface.is_empty() || !shown->manager.current().top().is_valid()) {
            return std::nullopt;
        }

        context_desc desc = shown->context.desc();
        if (!desc.surface.is_empty()) {
            const math::vec2 scale = surface.size() / desc.surface.size();
            desc.safeArea.left *= scale.x;
            desc.safeArea.right *= scale.x;
            desc.safeArea.top *= scale.y;
            desc.safeArea.bottom *= scale.y;
        }
        desc.surface = surface;
        const ui_context display(context, desc);
        text::layout_cache layouts(text::DEFAULT_LAYOUT_CACHE_ENTRIES);
        layouts.set_global_fallback(owner.fallback);
        const font_provider *fonts = owner.fonts.installed();
        const detail::layout_services services = {.text = {&layouts, fonts}, .images = owner.images};
        const auto &stack = shown->manager.current();
        std::vector<detail::element_tree> copies = {};
        std::vector<detail::element_tree *> layers = {};
        copies.reserve(stack.count);
        layers.reserve(stack.count);
        for (usize at = 0; at < stack.count; ++at) {
            if (const state::instance_entry *screen = shown->find(stack.entries[at])) {
                detail::element_tree &tree = copies.emplace_back(screen->tree->copy_for_layout());
                CONJURE_UNUSED(detail::layout_tree(tree, detail::layout_frame_of(display, tree), services));
                layers.push_back(&tree);
            }
        }

        // A one-frame display cannot wait for later frames to finish its queue. Keep the same page and request
        // limits and rasteriser ownership, but let every queued glyph through in this pass.
        text::glyph_pool_desc settings = owner.poolSettings;
        settings.rasterisePerFrame = settings.requestCapacity;
        surface_paint result = {.glyphs = text::glyph_pool(settings)};
        result.glyphs.begin_frame();
        const detail::paint_frame frame = {.surface = surface, .controls = shown->controls};
        const detail::paint_services paint = {
            .layouts = &layouts, .pool = &result.glyphs, .jobs = owner.jobs, .fonts = fonts
        };
        detail::painter painter = {};
        detail::hit_list unused = {};
        painter.paint(layers, frame, paint, result.data, unused, true);
        return result;
    }

    const runtime_counters &ui_runtime::counters() const noexcept {
        return mState->counters;
    }
}
