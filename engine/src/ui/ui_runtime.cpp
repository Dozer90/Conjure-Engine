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
#include "ui/paint.h"
#include "ui/runtime_parts.h"

#include "conjure/core/assert.h"
#include "conjure/core/bit_vector.h"
#include "conjure/core/error.h"
#include "conjure/core/log.h"
#include "conjure/core/platform_detect.h"
#include "conjure/text/text_layout.h"

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string>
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

        context_desc ui_runtime_game_desc(const context_desc &desc) {
            const bool usable = desc.kind == context_kind::GAME && desc.scalePolicy == scale_policy::MATCH_MIN;
            CONJURE_ASSERT(usable, "the game UI context is of kind GAME and scales MATCH_MIN");
            return usable ? desc : context_desc{};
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
                          "ui.default_font in project.json, or give the label a font"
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

    struct ui_runtime::state {
        /// <summary>
        /// The run-time side of one live instance: its elements, the bindings its published changes made dirty
        /// (10.10) and its live subscriptions per member index.
        /// </summary>
        struct instance_entry {
            instance_handle handle = {};
            std::optional<detail::element_tree> tree = {};
            core::bit_vector dirtyBindings = {};
            std::vector<u32> subscribers = {};
            bool prewarmed = false;             // its glyphs were queued at 'prewarmScale'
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

        ui_context game;
        text::layout_cache layouts = text::layout_cache(text::DEFAULT_LAYOUT_CACHE_ENTRIES);
        text::glyph_pool pool;
        core::jobs::job_system *jobs = nullptr;
        const image_metrics_provider *images = nullptr;
        ui_runtime_fonts fonts = {};
        detail::screen_manager manager = {};
        detail::event_queue events = {};
        detail::input_router router = {};
        detail::painter painter = {};
        draw_data drawData = {};
        std::vector<instance_entry> instances = {};         // by instance slot
        std::vector<instance_handle> bindList = {};         // instances with bindings to evaluate; capacity kept
        std::vector<detail::element_tree *> presented = {};
        std::array<std::string, 2> formatted = {};          // fmt's outputs, alternating along a chain
        runtime_counters counters = {};
        publication_sink sink;
        u64 paintedEvictions = 0;
        f32 prewarmScale = 0.0f;                            // the scale glyphs are rasterised ahead at; 0 for none yet
        u32 prewarmWait = 0;                                // frames until that scale counts as settled
        // The families whose prewarm lists prewarm() reads, empty between frames. Kept, because MSVC's debug library
        // allocates for every vector it constructs, an empty one too.
        std::vector<text::font_family> prewarmFamilies = {};
        bool repaint = true;                                // the last paint is stale whatever the trees say

        explicit state(const runtime_desc &desc) :
            game(GAME_CONTEXT, ui_runtime_game_desc(desc.game)),
            pool(desc.pool),
            jobs(desc.jobs),
            images(desc.images),
            sink(*this) {
            fonts.install(desc.fonts);
        }

        [[nodiscard]] instance_entry *find(instance_handle instance) noexcept {
            if (instance.context() != game.id() || instance.slot() >= instances.size()) {
                return nullptr;
            }
            instance_entry &entry = instances[instance.slot()];
            return entry.handle == instance && entry.tree.has_value() ? &entry : nullptr;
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

        void evaluate(instance_entry &entry, const presentation_store &store, u16 binding);
        void bind();
        void layout_and_paint();
        void prewarm();
        void click(element_handle clicked);
        void invalidate_content() noexcept;
        void invalidate_fonts() noexcept;
    };

    void ui_runtime::state::publication_sink::on_published(const published_change &change) {
        instance_entry *entry = mOwner->find(change.instance);
        if (entry == nullptr) {
            return;
        }
        const std::span<const u16> dependents = entry->tree->program()->bindings_of(change.member);
        for (const u16 binding : dependents) {
            entry->dirtyBindings.set(binding);
        }
        if (!dependents.empty()) {
            mOwner->list_for_binding(*entry);
        }
        if (change.member < entry->subscribers.size() && entry->subscribers[change.member] != 0) {
            mOwner->events.raise(detail::occurrence{
              change.instance,
              mOwner->game.id(),
              change.member,
              change.cause.method,
              mOwner->game.desc().owningPlayer,
            });
            ++mOwner->counters.occurrencesQueued;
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
        // A decoded program's bindings suit their nodes (binding_valid), so apply refuses nothing here.
        CONJURE_UNUSED(entry.tree->apply(bound.node, bound.property, value));
        ++counters.bindingsEvaluated;
    }

    void ui_runtime::state::bind() {
        for (const instance_handle handle : bindList) {
            instance_entry *entry = find(handle);
            const ui_instance *instance = game.find(handle);
            if (entry == nullptr || instance == nullptr) {
                continue;
            }
            entry->onBindList = false;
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

    void ui_runtime::state::layout_and_paint() {
        if (game.surface_is_empty()) {
            // 6.5: the layout is kept, nothing is drawn, and the next non-empty surface paints again. A press armed
            // before the surface emptied never sees its release, so it is forgotten.
            drawData.clear();
            router.cancel_press();
            repaint = true;
            return;
        }
        static_assert(detail::admits(detail::capability_kind::SERVICE, "glyph_lookup"), "labels measure and draw");
        static_assert(detail::admits(detail::capability_kind::SERVICE, "document_assets"), "images and fonts size");
        presented.clear();
        instance_entry *screen = find(manager.screen());
        const detail::layout_frame layoutFrame = {.surface = game.layout_surface(), .scale = game.scale()};
        const detail::layout_services layoutServices = {.text = {&layouts, &fonts}, .images = images};
        if (screen != nullptr) {
            presented.push_back(&*screen->tree);
            if (detail::layout_tree(*screen->tree, layoutFrame, layoutServices)) {
                ++counters.layoutsRun;
            }
        }
        const text::glyph_pool_stats &stats = pool.stats();
        const bool stale = repaint || (screen != nullptr && screen->tree->needs_paint()) ||
          stats.pageEvictions != paintedEvictions;
        if (!stale) {
            return;
        }
        const auto stand_ins = [&stats] {
            return stats.budgetFallbacks + stats.fullPoolTofu + stats.unansweredRequests;
        };
        const u64 standInsBefore = stand_ins();
        const detail::paint_frame paintFrame = {
          .surface = game.layout_surface(),
          .scale = game.scale(),
          .target = game.desc().target,
        };
        const detail::paint_services paintServices = {
          .layouts = &layouts,
          .pool = &pool,
          .jobs = jobs,
          .fonts = &fonts,
        };
        painter.paint(presented, paintFrame, paintServices, drawData, router.hits());
        router.forget_lost_press();
        counters.paintsRun += presented.size();
        paintedEvictions = stats.pageEvictions;
        // A glyph past the frame's rasterise budget or turned away by a full pool drew a stand-in, and one past its
        // request list nothing: paint again.
        repaint = stand_ins() != standInsBefore;
    }

    void ui_runtime::state::prewarm() {
        if (game.surface_is_empty()) {
            return;
        }
        const f32 scale = game.scale();
        if (scale != prewarmScale) {
            prewarmWait = prewarmScale == 0.0f ? 0 : UI_RUNTIME_PREWARM_SETTLE_FRAMES;
            prewarmScale = scale;
            pool.forget_prewarms();
            for (instance_entry &entry : instances) {
                entry.prewarmed = false;
            }
        }
        if (prewarmWait > 0) {
            --prewarmWait;
            return;
        }
        const instance_entry *screen = find(manager.screen());
        const detail::paint_services services = {
          .layouts = &layouts,
          .pool = &pool,
          .jobs = jobs,
          .fonts = fonts.installed(),
        };
        for (instance_entry &entry : instances) {
            if (entry.tree.has_value() && !entry.prewarmed) {
                entry.prewarmed = true;
                detail::prewarm_labels(*entry.tree, &entry == screen, scale, services, prewarmFamilies);
            }
        }
        for (const text::font_family &family : prewarmFamilies) {
            pool.prewarm_closure(family, scale);
        }
        prewarmFamilies.clear();
        pool.start_prewarm(jobs);
    }

    void ui_runtime::state::click(element_handle clicked) {
        instance_entry *entry = find(clicked.instance);
        if (entry == nullptr) {
            return;
        }
        const core::result<u16> node = entry->tree->node_of(clicked);
        if (!node.has_value()) {
            return;
        }
        const detail::occurrence place = {
          clicked.instance,
          game.id(),
          NO_MEMBER,
          change_method::DIRECT,
          game.desc().owningPlayer,
        };
        counters.occurrencesQueued += detail::run_click_routes(*entry->tree->program(), node.value(), place, events);
    }

    void ui_runtime::state::invalidate_content() noexcept {
        for (instance_entry &entry : instances) {
            if (entry.tree.has_value()) {
                entry.tree->invalidate_content();
            }
        }
        repaint = true;
    }

    void ui_runtime::state::invalidate_fonts() noexcept {
        invalidate_content();
        for (instance_entry &entry : instances) {
            entry.prewarmed = false;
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
        return mState->game;
    }

    ui_context *ui_runtime::find_context(context_id context) noexcept {
        return context == mState->game.id() ? &mState->game : nullptr;
    }

    void ui_runtime::set_image_metrics_provider(const image_metrics_provider *provider) noexcept {
        CONJURE_ASSERT(mState->game.is_owner_thread(), "ui_runtime::set_image_metrics_provider: not the owner thread");
        mState->images = provider;
        mState->invalidate_content();
    }

    void ui_runtime::set_font_provider(const font_provider *provider) noexcept {
        CONJURE_ASSERT(mState->game.is_owner_thread(), "ui_runtime::set_font_provider: not the owner thread");
        mState->fonts.install(provider);
        mState->invalidate_fonts();
    }

    void ui_runtime::set_global_font_fallback(const text::font_family &family) noexcept {
        CONJURE_ASSERT(mState->game.is_owner_thread(), "ui_runtime::set_global_font_fallback: not the owner thread");
        mState->layouts.set_global_fallback(family);
        mState->invalidate_fonts();
    }

    void ui_runtime::invalidate_content() noexcept {
        CONJURE_ASSERT(mState->game.is_owner_thread(), "ui_runtime::invalidate_content: not the owner thread");
        mState->invalidate_content();
    }

    void ui_runtime::invalidate_fonts() noexcept {
        CONJURE_ASSERT(mState->game.is_owner_thread(), "ui_runtime::invalidate_fonts: not the owner thread");
        mState->invalidate_fonts();
    }

    const text::glyph_pool &ui_runtime::glyph_pool() const noexcept {
        return mState->pool;
    }

    void ui_runtime::set_surface(context_id context, const math::rect &surface) noexcept {
        CONJURE_ASSERT(mState->game.is_owner_thread(), "ui_runtime::set_surface: not the owner thread");
        if (ui_context *found = find_context(context)) {
            found->set_surface(surface);
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Instances

    core::result<instance_handle> ui_runtime::create_instance(context_id context, const ui_document &document) {
        state &owner = *mState;
        if (!owner.game.is_owner_thread()) {
            return ui_runtime_wrong_thread();
        }
        if (context != owner.game.id()) {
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
        CONJURE_TRY_ASSIGN(const instance_handle instance, owner.game.create_instance(desc));
        if (instance.slot() >= owner.instances.size()) {
            owner.instances.resize(instance.slot() + 1u);
        }
        state::instance_entry &entry = owner.instances[instance.slot()];
        entry = state::instance_entry{};
        entry.handle = instance;
        entry.tree.emplace(instance, program);
        entry.dirtyBindings.resize(program->bindings.size());
        entry.subscribers.assign(program->contract.properties.size() + program->contract.events.size(), 0u);
        owner.list_for_binding(entry);
        return instance;
    }

    core::result<void> ui_runtime::destroy_instance(instance_handle instance) {
        state &owner = *mState;
        if (!owner.game.is_owner_thread()) {
            return ui_runtime_wrong_thread();
        }
        if (instance.context() != owner.game.id()) {
            return ui_runtime_not_alive(instance);
        }
        CONJURE_TRY(owner.game.destroy_instance(instance));
        if (state::instance_entry *entry = owner.find(instance)) {
            *entry = state::instance_entry{};
        }
        owner.events.release_instance(instance);
        if (owner.manager.forget(instance)) {
            owner.repaint = true;
        }
        if (owner.router.pressed().instance == instance) {
            owner.router.cancel_press();
        }
        return {};
    }

    void ui_runtime::destroy_all_instances() {
        state &owner = *mState;
        CONJURE_ASSERT(owner.game.is_owner_thread(), "ui_runtime::destroy_all_instances: not the owner thread");
        owner.game.destroy_all_instances();
        owner.instances.clear();
        owner.bindList.clear();
        owner.events.clear();
        owner.manager.clear();
        owner.router.cancel_press();
        owner.repaint = true;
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
        return context == mState->game.id() ? mState->game.find_registered(name) : instance_handle{};
    }

    bool ui_runtime::is_alive(instance_handle instance) const noexcept {
        return instance.context() == mState->game.id() && mState->game.is_alive(instance);
    }

    core::result<bool> ui_runtime::matches(instance_handle instance, u64 contractHash) const {
        const ui_instance *found = instance.context() == mState->game.id() ? mState->game.find(instance) : nullptr;
        if (found == nullptr) {
            return ui_runtime_not_alive(instance);
        }
        return found->matches(contractHash);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Values

    namespace {

        // The facade's hash against the instance's (19 8.8), before any member index is read.
        core::result<void> ui_runtime_check_contract(const ui_context &context, instance_handle instance, u64 hash) {
            const ui_instance *found = instance.context() == context.id() ? context.find(instance) : nullptr;
            if (found == nullptr) {
                return ui_runtime_not_alive(instance);
            }
            if (!found->matches(hash)) {
                return core::make_error(
                  ui_error::CONTRACT_MISMATCH,
                  "instance {:#x} has contract {:#x}; the caller was built against {:#x}: regenerate its UI code",
                  instance.to_u64(),
                  found->contract_hash(),
                  hash
                );
            }
            return {};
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
        if (!owner.game.is_owner_thread()) {
            return ui_runtime_wrong_thread();
        }
        CONJURE_TRY(ui_runtime_check_contract(owner.game, instance, contractHash));
        change_cause cause = {};
        cause.placeInstance = instance.slot();
        cause.method = change_method::SCRIPT;
        return owner.game.stage(instance, member, value, change_origin::BACKEND, cause, writerTag);
    }

    core::result<value_view> ui_runtime::get_value(
      instance_handle instance,
      u64 contractHash,
      member_index member
    ) const {
        const state &owner = *mState;
        if (!owner.game.is_owner_thread()) {
            return ui_runtime_wrong_thread();
        }
        CONJURE_TRY(ui_runtime_check_contract(owner.game, instance, contractHash));
        return owner.game.read(instance, member);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Subscriptions

    core::result<subscription_handle> ui_runtime::subscribe(const subscription_desc &desc) {
        state &owner = *mState;
        if (!owner.game.is_owner_thread()) {
            return ui_runtime_wrong_thread();
        }
        state::instance_entry *entry = owner.find(desc.instance);
        if (entry == nullptr) {
            return ui_runtime_not_alive(desc.instance);
        }
        if (desc.event >= entry->subscribers.size()) {
            return core::make_error(
              ui_error::UNKNOWN_MEMBER,
              "instance {:#x} has no event {}",
              desc.instance.to_u64(),
              desc.event
            );
        }
        const subscription_handle subscription = owner.events.subscribe(desc, owner.game.id());
        ++entry->subscribers[desc.event];
        return subscription;
    }

    core::result<void> ui_runtime::unsubscribe(subscription_handle subscription) {
        state &owner = *mState;
        if (!owner.game.is_owner_thread()) {
            return ui_runtime_wrong_thread();
        }
        const std::optional<subscription_desc> ended = owner.events.unsubscribe(subscription);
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
        CONJURE_ASSERT(owner.game.is_owner_thread(), "ui_runtime::clear_subscriptions: not the owner thread");
        owner.events.clear_subscriptions();
        for (state::instance_entry &entry : owner.instances) {
            std::fill(entry.subscribers.begin(), entry.subscribers.end(), 0u);
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Screens and input

    core::result<void> ui_runtime::show_screen(instance_handle instance) {
        state &owner = *mState;
        if (!owner.game.is_owner_thread()) {
            return ui_runtime_wrong_thread();
        }
        if (!is_alive(instance)) {
            return ui_runtime_not_alive(instance);
        }
        return owner.manager.queue_show_screen(instance);
    }

    instance_handle ui_runtime::active_screen(context_id context) const noexcept {
        return context == mState->game.id() ? mState->manager.screen() : instance_handle{};
    }

    bool ui_runtime::route_event(const platform::event &event) {
        state &owner = *mState;
        CONJURE_ASSERT(owner.game.is_owner_thread(), "ui_runtime::route_event: not the owner thread");
        const bool level = std::holds_alternative<platform::focus_event>(event) ||
          std::holds_alternative<platform::cursor_enter_event>(event);
        if (owner.game.surface_is_empty() && !level) {
            // 6.5: an empty surface takes no pointer; a press armed before it emptied never clicks.
            owner.router.cancel_press();
            return false;
        }
        const detail::route_outcome outcome = owner.router.route(event);
        if (outcome.clicked.is_valid()) {
            owner.click(outcome.clicked);
        }
        return outcome.consumed;
    }

    bool ui_runtime::captures_pointer() const noexcept {
        return !mState->game.surface_is_empty() && mState->router.captures_pointer();
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Frame steps

    u32 ui_runtime::take_events(std::vector<event_delivery> &records, std::vector<std::byte> &payload) {
        CONJURE_ASSERT(mState->game.is_owner_thread(), "ui_runtime::take_events: not the owner thread");
        return mState->events.take(records, payload);
    }

    u32 ui_runtime::publish(u64 frameIndex) {
        state &owner = *mState;
        CONJURE_ASSERT(owner.game.is_owner_thread(), "ui_runtime::publish: not the owner thread");
        const instance_handle shown = owner.manager.screen();
        owner.counters.managerOperations += owner.manager.apply(owner.game);
        if (owner.manager.screen() != shown) {
            owner.repaint = true;
        }
        owner.counters.instancesPublished += owner.game.dirty_instances().size();
        const u32 changes = owner.game.publish(frameIndex, owner.sink);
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
        CONJURE_ASSERT(owner.game.is_owner_thread(), "ui_runtime::update: not the owner thread");
        CONJURE_UNUSED(deltaSeconds);       // nothing animates in this build: no transitions, counters or timers
        owner.bind();
        owner.pool.begin_frame();
        owner.layout_and_paint();
        owner.prewarm();
    }

    const draw_data *ui_runtime::draw_data_of(context_id context) const noexcept {
        return context == mState->game.id() ? &mState->drawData : nullptr;
    }

    const runtime_counters &ui_runtime::counters() const noexcept {
        return mState->counters;
    }
}
