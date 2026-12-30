#include "engine/subsystems/ui_subsystem.h"

#include "conjure/engine/application.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_time.h"
#include "conjure/engine/log_category.h"
#include "conjure/engine/project.h"

#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_slot.h"
#include "conjure/core/assert.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/log.h"
#include "conjure/ecs/scheduler.h"
#include "conjure/ecs/system_phase.h"
#include "conjure/platform/window.h"
#include "conjure/text/font_document.h"
#include "conjure/text/glyph_pool.h"
#include "conjure/text/text_layout.h"
#include "conjure/ui/draw_data.h"
#include "conjure/ui/register.h"
#include "conjure/ui/ui_document.h"
#include "conjure/ui/ui_registry.h"
#include "conjure/ui/ui_runtime.h"
#include "conjure/ui/value.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "engine/subsystems/renderer_subsystem.h"

    #include "conjure/renderer/renderer.h"
    #include "conjure/renderer/texture_asset.h"
    #include "conjure/renderer/ui_draw_list.h"
    #include "conjure/text/glyph_atlas.h"
#endif

#include <algorithm>
#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

using namespace conjure;
using namespace conjure::engine;

// The draw data is copied into the renderer's list flat (docs/design/19_ui_system.md 13.2), its materials and the
// change methods by value, so each layout is pinned against the other side here, where both are in view.
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
static_assert(sizeof(ui::draw_vertex) == sizeof(renderer::ui_vertex), "draw_vertex and ui_vertex share one layout");
static_assert(offsetof(ui::draw_vertex, position) == offsetof(renderer::ui_vertex, position), "position offset");
static_assert(offsetof(ui::draw_vertex, uv) == offsetof(renderer::ui_vertex, uv), "uv offset");
static_assert(offsetof(ui::draw_vertex, colour) == offsetof(renderer::ui_vertex, colour), "colour offset");
static_assert(offsetof(ui::draw_vertex, params) == offsetof(renderer::ui_vertex, params), "params offset");
static_assert(std::is_trivially_copyable_v<ui::draw_vertex> && std::is_trivially_copyable_v<renderer::ui_vertex>);
static_assert(
  static_cast<u8>(ui::draw_material::SOLID) == static_cast<u8>(renderer::ui_material::SOLID)
  && static_cast<u8>(ui::draw_material::IMAGE) == static_cast<u8>(renderer::ui_material::IMAGE)
  && static_cast<u8>(ui::draw_material::SDF_TEXT) == static_cast<u8>(renderer::ui_material::SDF_TEXT)
  && static_cast<u8>(ui::draw_material::COVERAGE_TEXT) == static_cast<u8>(renderer::ui_material::COVERAGE_TEXT),
  "ui::draw_material converts to renderer::ui_material by value"
);
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
static_assert(
  static_cast<u8>(ui::change_method::DIRECT) == static_cast<u8>(conjure_ui_change_method::DIRECT)
  && static_cast<u8>(ui::change_method::SCRIPT) == static_cast<u8>(conjure_ui_change_method::SCRIPT)
  && static_cast<u8>(ui::change_method::INDIRECT) == static_cast<u8>(conjure_ui_change_method::INDIRECT)
  && static_cast<u8>(ui::change_method::TOOL) == static_cast<u8>(conjure_ui_change_method::TOOL)
  && static_cast<u8>(ui::change_method::RESET) == static_cast<u8>(conjure_ui_change_method::RESET),
  "ui::change_method converts to conjure_ui_change_method by value"
);
static_assert(
  static_cast<usize>(conjure_ui_event_status::RELEASED) + 1 == ui_event_counters{}.returnedByStatus.size(),
  "ui_event_counters counts every conjure_ui_event_status"
);
#endif

namespace {

    [[nodiscard]] math::rect ui_subsystem_surface_rect(math::vec2 size) noexcept {
        return math::rect{math::vec2(0.0f), size};
    }

    [[nodiscard]] math::vec2 ui_subsystem_to_vec2(math::uvec2 size) noexcept {
        return math::vec2(static_cast<f32>(size.x), static_cast<f32>(size.y));
    }
}

/*===========================================================================*/
/*===========================================================================*/
// ui_event_queue

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING

ui_subsystem::ui_event_queue::ui_event_queue(ui::ui_runtime &runtime) :
    mRuntime(&runtime) {
}

ui_subsystem::ui_event_queue::~ui_event_queue() = default;

scripting::ui_event_batch ui_subsystem::ui_event_queue::take_ui_events() {
    const u32 count = mRuntime->take_events(mDeliveries, mPayload);
    mRecords.resize(count);
    for (u32 index = 0; index < count; ++index) {
        const ui::event_delivery &delivery = mDeliveries[index];
        conjure_ui_event_record &record = mRecords[index];
        record = {};
        record.instance = delivery.instance.to_u64();
        record.context = static_cast<u32>(delivery.context);
        record.member = delivery.event;
        record.subscription = delivery.managedSlot;
        record.subscription_generation = delivery.managedGeneration;
        record.payload_offset = delivery.payloadOffset;
        record.payload_size = delivery.payloadSize;
        record.call_id = 0;
        record.player = delivery.player;
        record.method = static_cast<u8>(delivery.method);
        record.status = static_cast<u8>(
          delivery.released ? conjure_ui_event_status::RELEASED : conjure_ui_event_status::PENDING
        );
    }
    mCounters.recordsTaken += count;
    const std::span<const u8> payload(reinterpret_cast<const u8 *>(mPayload.data()), mPayload.size());
    return scripting::ui_event_batch{.records = std::span<conjure_ui_event_record>(mRecords), .payload = payload};
}

void ui_subsystem::ui_event_queue::ui_events_dispatched(
  std::span<const conjure_ui_event_record> records,
  i32 result
) {
    CONJURE_UNUSED(result);
    for (const conjure_ui_event_record &record : records) {
        const usize status = record.status;
        if (status < mCounters.returnedByStatus.size()) {
            ++mCounters.returnedByStatus[status];
        }
    }
}

#endif

/*===========================================================================*/
/*===========================================================================*/
// Providers

ui_subsystem::texture_metrics::texture_metrics(const assets::asset_manager &assets) noexcept :
    mAssets(&assets) {
}

std::optional<ui::image_metrics> ui_subsystem::texture_metrics::find_image(assets::asset_id image) const noexcept {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    const assets::asset_slot *slot = mAssets->find_slot(image);
    if (slot == nullptr
        || slot->type.load(std::memory_order_acquire) != assets::asset_type_traits<renderer::texture_asset>::id()) {
        return std::nullopt;
    }
    const auto *texture = static_cast<const renderer::texture_asset *>(slot->object.load(std::memory_order_acquire));
    if (texture == nullptr) {
        return std::nullopt;
    }
    ui::image_metrics metrics = {};
    metrics.width = texture->width();
    metrics.height = texture->height();
    metrics.colourSpace = texture->colour_space() == renderer::texture_colour_space::LINEAR
      ? ui::image_colour_space::LINEAR
      : ui::image_colour_space::SRGB;
    return metrics;
#else
    CONJURE_UNUSED(image);
    return std::nullopt;
#endif
}

ui_subsystem::loaded_fonts::loaded_fonts(
  const assets::asset_manager &assets,
  const text::font_family *fallback,
  assets::asset_id defaultFont
) noexcept :
    mAssets(&assets),
    mFallback(fallback),
    mDefaultFont(defaultFont) {
}

const text::font_family *ui_subsystem::loaded_fonts::find_family(assets::asset_id family) const noexcept {
    const assets::asset_id wanted = family.is_null() ? mDefaultFont : family;
    if (wanted.is_null()) {
        return nullptr;
    }
    const assets::asset_slot *slot = mAssets->find_slot(wanted);
    if (slot == nullptr) {
        return nullptr;
    }
    const auto *loaded = static_cast<const text::font_family *>(slot->object.load(std::memory_order_acquire));
    if (loaded != nullptr
        && slot->type.load(std::memory_order_acquire) == assets::asset_type_traits<text::font_family>::id()) {
        return loaded;
    }
    return mFallback;
}

/*===========================================================================*/
/*===========================================================================*/
// ui_subsystem

ui_subsystem::ui_subsystem(engine_services &services) :
    mServices(&services) {
}

ui_subsystem::~ui_subsystem() = default;

std::string_view ui_subsystem::name() const noexcept {
    return "ui";
}

core::result<void> ui_subsystem::startup(engine_context &context) {
    mContext = &context;
    CONJURE_TRY(ui::register_asset_types(mServices->assetManager->types(), mServices->importers));

    ui::runtime_desc desc = {};
    if (context.project != nullptr) {
        const ui_text_settings &budgets = context.project->description().ui.text;
        desc.pool.pages = budgets.dynamicPoolPages;
        desc.pool.rasterisePerFrame = budgets.rasterisePerFrame;
    }
    // Only an application that holds conjure_freetype rasterises with it; another one's text draws nothing.
    desc.pool.installedRasteriser = mServices->holdsFreetype;
    desc.jobs = &mServices->jobs;
    mRuntime = std::make_unique<ui::ui_runtime>(desc);
    context.ui = mRuntime.get();

    // Only a game with a UI routes events through it.
    if (context.project != nullptr && !context.project->description().ui.registry.empty()) {
        install_router();
    }
    return core::result<void>::success();
}

core::result<void> ui_subsystem::post_startup(engine_context &context) {
    assets::asset_manager &assets = *mServices->assetManager;
    if (context.app != nullptr) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        mRenderer = renderer_subsystem::find(context.app->subsystems());
#endif
    }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    if (mServices->renderer != nullptr) {
        mImages = std::make_unique<texture_metrics>(assets);
        mRuntime->set_image_metrics_provider(mImages.get());
    }
#endif

    mFonts = std::make_unique<loaded_fonts>(assets, assets.fallback<text::font_family>(), assets::asset_id{});
    mRuntime->set_font_provider(mFonts.get());
    const ui_project_settings settings =
      context.project != nullptr ? context.project->description().ui : ui_project_settings{};
    use_default_font(settings.defaultFont);
    mSubscription = assets.subscribe([this](const assets::asset_event &event) {
        this->handle_asset_event(event);
    });

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    if (mServices->scripting != nullptr) {
        mEventQueue = std::make_unique<ui_event_queue>(*mRuntime);
        mServices->scripting->set_ui_event_source(mEventQueue.get());
    }
#endif

    if (!context.config->editor) {
        CONJURE_TRY(start_game(settings));
    }
    return core::result<void>::success();
}

core::result<void> ui_subsystem::register_systems(ecs::scheduler &scheduler, engine_context &context) {
    CONJURE_UNUSED(context);
    const core::string_id renderSync = core::string_id::intern("engine.render_sync");
    const core::string_id audioSync = core::string_id::intern("engine.audio_sync");

    ecs::system_desc publish = {};
    publish.name = core::string_id::intern(SYSTEM_PUBLISH);
    publish.phase = ecs::system_phase::SYNC;
    publish.flags = ecs::system_flags::MAIN_THREAD | ecs::system_flags::RUNS_WHILE_PAUSED;
    publish.before.push_back(renderSync);
    publish.before.push_back(audioSync);
    publish.run = [this](ecs::system_context &systemContext) {
        this->publish(systemContext);
    };
    CONJURE_TRY(scheduler.add_system(std::move(publish)));

    ecs::system_desc update = {};
    update.name = core::string_id::intern(SYSTEM_UPDATE);
    update.phase = ecs::system_phase::SYNC;
    update.flags = ecs::system_flags::EXCLUSIVE | ecs::system_flags::RUNS_WHILE_PAUSED;
    update.after.push_back(core::string_id::intern(SYSTEM_PUBLISH));
    update.before.push_back(audioSync);
    update.run = [this](ecs::system_context &systemContext) {
        this->update(systemContext);
    };
    CONJURE_TRY(scheduler.add_system(std::move(update)));

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    if (mServices->renderer != nullptr) {
        ecs::system_desc extract = {};
        extract.name = core::string_id::intern(SYSTEM_EXTRACT);
        extract.phase = ecs::system_phase::EXTRACT;
        extract.flags = ecs::system_flags::MAIN_THREAD | ecs::system_flags::RUNS_WHILE_PAUSED;
        extract.run = [this](ecs::system_context &) {
            if (mServices->extractTarget != nullptr) {
                this->extract(*mServices->extractTarget);
            }
        };
        CONJURE_TRY(scheduler.add_system(std::move(extract)));
    }
#endif
    return core::result<void>::success();
}

void ui_subsystem::shutdown(engine_context &context) {
    if (mInstalledRouter && context.app != nullptr && context.app->current_ui_event_router() == this) {
        context.app->set_ui_event_router(nullptr);
    }
    mInstalledRouter = false;
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    // The scripting subsystem stops first and usually has destroyed its runtime by now.
    if (mServices->scripting != nullptr && mEventQueue != nullptr) {
        mServices->scripting->set_ui_event_source(nullptr);
    }
    mEventQueue.reset();
#endif
    if (mSubscription.is_valid() && mServices->assetManager != nullptr) {
        mServices->assetManager->unsubscribe(mSubscription);
    }
    mSubscription = {};
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    mDisplays.clear();
    release_display_pages();
    while (!mFontTextures.empty()) {
        release_font_pages(mFontTextures.back().font);
    }
    mFontTextures.shrink_to_fit();
#endif
    if (mRuntime != nullptr) {
        mRuntime->destroy_all_instances();
        mRuntime->set_font_provider(nullptr);
        mRuntime->set_image_metrics_provider(nullptr);
    }
    mDocuments.clear();
    mRegistry = {};
    mDefaultFontHold = {};
    mEngineFontHold = {};
    context.ui = nullptr;
    mRuntime.reset();
    mFonts.reset();
    mDefaultFontPath.clear();
    mDefaultFontId = {};
    mImages.reset();
    mRenderer = nullptr;
    mContext = nullptr;
    mGameStarted = false;
    mGameListExtracted = false;
    mHadSurface = false;
    mScreenTaken = false;
    mMissedMove.reset();
}

bool ui_subsystem::route_event(const platform::event &event) {
    if (mRuntime == nullptr) {
        return false;
    }
    // The pump has applied every event to the window before the first one is routed, so its screen serves them all.
    refresh_surface();
    mScreenTaken = true;
    const platform::mouse_move_event *move = platform::event_as<platform::mouse_move_event>(event);
    if (mSurfaceEmpty) {
        // The runtime drops its hover on a cursor leave and an armed press on a focus loss, surface or not.
        const platform::cursor_enter_event *enter = platform::event_as<platform::cursor_enter_event>(event);
        if (move != nullptr) {
            mMissedMove = *move;
        } else if (enter != nullptr && !enter->entered) {
            mMissedMove.reset();
        }
        // A release or disconnect must still retire a hold from the last visible frame.
        const auto *key = platform::event_as<platform::key_event>(event);
        const auto *pad = platform::event_as<platform::gamepad_button_event>(event);
        const bool level = platform::event_as<platform::focus_event>(event) != nullptr || enter != nullptr ||
          platform::event_as<platform::gamepad_connection_event>(event) != nullptr ||
          platform::event_as<platform::gamepad_axis_event>(event) != nullptr ||
          (key && key->action == platform::button_action::RELEASE) ||
          (pad && pad->action == platform::button_action::RELEASE);
        return level && mRuntime->route_event(event);
    }
    if (move != nullptr) {
        mMissedMove.reset();
        return mRuntime->route_event(to_surface_event(event));
    }
    route_missed_move();
    return mRuntime->route_event(event);
}

ui_capture_flags ui_subsystem::settle_capture_flags() {
    if (mRuntime == nullptr) {
        return ui_capture_flags::NONE;
    }
    refresh_surface();
    mScreenTaken = false;
    route_missed_move();
    if (mSurfaceEmpty) {
        return ui_capture_flags::NONE;
    }
    ui_capture_flags flags = mRuntime->captures_pointer() ? ui_capture_flags::POINTER : ui_capture_flags::NONE;
    if (mRuntime->captures_navigation()) {
        flags |= ui_capture_flags::KEYBOARD | ui_capture_flags::GAMEPAD;
        if (mContext->time != nullptr &&
            (mContext->app == nullptr || mContext->app->current_simulation_mode() != simulation_mode::PAUSED)) {
            mRuntime->route_tick(mContext->time->unscaledDeltaTime);
        }
    }
    return flags;
}

core::result<void> ui_subsystem::start_game(const ui_project_settings &settings) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "ui_subsystem::start_game is main-thread only");
    if (mGameStarted || mRuntime == nullptr) {
        return core::result<void>::success();
    }
    const std::string &registryPath = settings.registry;
    if (registryPath.empty()) {
        return core::result<void>::success();
    }
    assets::asset_manager &assets = *mServices->assetManager;
    const std::optional<assets::asset_id> registryId = assets.find(registryPath);
    if (!registryId.has_value()) {
        const std::string_view file = mContext != nullptr && mContext->project != nullptr
          ? std::string_view(mContext->project->file_name()) : "project file";
        return core::make_error(
          core::error_code::NOT_FOUND,
          std::format("ui: the UI registry '{}' ({} ui.registry) is not a known asset", registryPath, file)
        );
    }
    CONJURE_TRY_ASSIGN(
      assets::asset_handle registry,
      assets.load_blocking(*registryId, assets::blocking_load_warning::EXPECTED)
    );
    const ui::registry_asset *entries = registry.get<ui::registry_asset>();
    if (entries == nullptr) {
        return core::make_error(
          core::error_code::INVALID_STATE,
          std::format("ui: '{}' did not load as a UI registry", registryPath)
        );
    }
    use_default_font(settings.defaultFont);
    hold_default_font();
    hold_engine_font(settings.engineFontFallback);
    mRuntime->game_context().set_scaling(settings.scalePolicy, settings.referenceSize);
    install_router();

    for (const ui::registry_instance &entry : entries->instances) {
        if (entry.create != ui::registry_create::STARTUP) {
            continue;
        }
        const core::result<assets::asset_handle> loaded =
          assets.load_blocking(entry.document, assets::blocking_load_warning::EXPECTED);
        const ui::ui_document *document = loaded.has_value() ? loaded.value().get<ui::ui_document>() : nullptr;
        if (document == nullptr) {
            CONJURE_LOG_ERROR(
              LOG_ENGINE,
              "ui: '{}' of the UI registry creates no instance: its document {} did not load{}",
              entry.name,
              entry.document,
              loaded.has_value() ? std::string() : std::format(" ({})", loaded.get_error().to_string())
            );
            continue;
        }
        const core::result<ui::instance_handle> created = mRuntime->create_instance(ui::GAME_CONTEXT, *document);
        if (!created.has_value()) {
            CONJURE_LOG_ERROR(
              LOG_ENGINE,
              "ui: '{}' of the UI registry creates no instance: {}",
              entry.name,
              created.get_error().to_string()
            );
            continue;
        }
        const core::result<void> registered =
          mRuntime->register_instance(ui::GAME_CONTEXT, entry.name, created.value());
        if (!registered.has_value()) {
            CONJURE_LOG_ERROR(
              LOG_ENGINE,
              "ui: '{}' of the UI registry is not registered: {}",
              entry.name,
              registered.get_error().to_string()
            );
            CONJURE_UNUSED(mRuntime->destroy_instance(created.value()));
            continue;
        }
        mDocuments.push_back(loaded.value());
    }
    if (!entries->startScreen.empty()) {
        const auto first = mRuntime->find_registered(ui::GAME_CONTEXT, entries->startScreen);
        if (!first.is_valid() || !mRuntime->show_start_screen(first).has_value()) {
            CONJURE_LOG_WARN(
              LOG_ENGINE,
              "ui: '{}' cannot start with '{}'. Choose a registered screen. Starting without one.",
              registryPath,
              entries->startScreen
            );
        }
    }
    mRegistry = std::move(registry);
    mGameStarted = true;
    // The rule counts from here: a surface the frames before Play had (the editor's first frame on the window, or an
    // edit frame with the Game panel showing) is not this game's.
    mHadSurface = false;
    return core::result<void>::success();
}

void ui_subsystem::stop_game() {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "ui_subsystem::stop_game is main-thread only");
    if (mRuntime != nullptr) {
        mRuntime->destroy_all_instances();
        hold_engine_font(false);
    }
    mMissedMove.reset();
    mDocuments.clear();
    mRegistry = {};
    mDefaultFontHold = {};
    mGameStarted = false;
    // Each Play is a new game: its instances lay out before their first picture. The clearing list still goes out.
    mHadSurface = false;
}

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

renderer::gpu_texture_id ui_subsystem::font_page(u64 family, u16 page) const noexcept {
    const auto loaded = std::ranges::find(mFontTextures, family, &font_textures::family);
    if (loaded == mFontTextures.end() || page >= loaded->pages.size()) {
        return renderer::gpu_texture_id();
    }
    return loaded->pages[page];
}

#endif

ui_event_counters ui_subsystem::event_counters() const noexcept {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    if (mEventQueue != nullptr) {
        return mEventQueue->counters();
    }
#endif
    return ui_event_counters{};
}

ui_subsystem *ui_subsystem::find(std::span<const std::unique_ptr<engine_subsystem>> subsystems) noexcept {
    for (const std::unique_ptr<engine_subsystem> &subsystem : subsystems) {
        ui_subsystem *found = dynamic_cast<ui_subsystem *>(subsystem.get());
        if (found != nullptr) {
            return found;
        }
    }
    return nullptr;
}

/*===========================================================================*/
/*===========================================================================*/
// Private methods

void ui_subsystem::install_router() noexcept {
    // A router a host installed first stays.
    if (!mInstalledRouter && mContext != nullptr && mContext->app != nullptr
        && mContext->app->current_ui_event_router() == nullptr) {
        mContext->app->set_ui_event_router(this);
        mInstalledRouter = true;
    }
}

void ui_subsystem::use_default_font(const std::string &path) {
    if (mFonts == nullptr) {
        return;
    }
    // The same path resolves again while it names no known asset: the font may have been created since.
    const bool samePath = path == mDefaultFontPath;
    if (samePath && (path.empty() || !mDefaultFontId.is_null())) {
        return;
    }
    mDefaultFontPath = path;
    assets::asset_id defaultFont = {};
    if (!path.empty()) {
        defaultFont = mServices->assetManager->find(path).value_or(assets::asset_id{});
        if (defaultFont.is_null() && !samePath) {
            CONJURE_LOG_ERROR(LOG_ENGINE, "ui: ui.default_font '{}' is not a known asset; it draws as tofu", path);
        }
    }
    if (samePath && defaultFont.is_null()) {
        return;
    }
    mDefaultFontId = defaultFont;
    mFonts->set_default_font(defaultFont);
    mRuntime->invalidate_fonts();
}

void ui_subsystem::hold_default_font() {
    mDefaultFontHold = {};
    if (mDefaultFontId.is_null()) {
        // Empty, or already reported by use_default_font.
        return;
    }
    core::result<assets::asset_handle> loaded =
      mServices->assetManager->load_blocking(mDefaultFontId, assets::blocking_load_warning::EXPECTED);
    if (!loaded.has_value()) {
        CONJURE_LOG_ERROR(
          LOG_ENGINE,
          "ui: ui.default_font '{}' did not load ({}); text with no font of its own draws as tofu",
          mDefaultFontPath,
          loaded.get_error().to_string()
        );
        return;
    }
    if (loaded.value().get<text::font_family>() == nullptr) {
        CONJURE_LOG_ERROR(
          LOG_ENGINE,
          "ui: ui.default_font '{}' is not a font document; text with no font of its own draws as tofu",
          mDefaultFontPath
        );
        return;
    }
    mDefaultFontHold = std::move(loaded).value();
}

void ui_subsystem::hold_engine_font(bool wanted) {
    const bool held = mEngineFontHold.is_bound();
    mEngineFontHold = {};
    if (wanted) {
        assets::asset_manager &assets = *mServices->assetManager;
        const std::optional<assets::asset_id> font = assets.find(text::ENGINE_FONT_DOCUMENT);
        if (!font.has_value()) {
            CONJURE_LOG_ERROR(
              LOG_ENGINE,
              "ui: ui.engine_font_fallback is on and the engine font '{}' is not a known asset; a character no font of "
              "a text has draws as tofu",
              text::ENGINE_FONT_DOCUMENT
            );
        } else {
            core::result<assets::asset_handle> loaded =
              assets.load_blocking(*font, assets::blocking_load_warning::EXPECTED);
            if (loaded.has_value()) {
                mEngineFontHold = std::move(loaded).value();
            } else {
                CONJURE_LOG_ERROR(
                  LOG_ENGINE,
                  "ui: ui.engine_font_fallback is on and the engine font did not load ({}); a character no font of a "
                  "text has draws as tofu",
                  loaded.get_error().to_string()
                );
            }
        }
    }
    if (held || mEngineFontHold.is_bound()) {
        use_engine_font();
    }
}

void ui_subsystem::use_engine_font() {
    const text::font_family *family = mEngineFontHold.get<text::font_family>();
    mRuntime->set_global_font_fallback(family != nullptr ? *family : text::font_family{});
}

void ui_subsystem::refresh_surface() noexcept {
    const game_ui_surface fallback = {};
    const game_ui_surface &surface =
      mContext != nullptr && mContext->app != nullptr ? mContext->app->current_game_ui_surface() : fallback;

    // The game's whole picture, as scripts and camera picking see it. Taking it asks the window several questions,
    // each a round trip to the server on X11, so an event pump takes it once.
    if (!mScreenTaken) {
        mScreen = mContext != nullptr && mContext->app != nullptr ? mContext->app->current_game_screen()
          : game_screen_of(mServices->window.get());
    }
    const math::rect wholePicture = ui_subsystem_surface_rect(ui_subsystem_to_vec2(mScreen.pixels));

    mPictureMapped = surface.mode == game_ui_surface_mode::PICTURE;
    mPictureTarget = surface.pictureTarget;
    math::rect rect = {};
    if (surface.mode == game_ui_surface_mode::WINDOW) {
        rect = wholePicture;
    } else if (!surface.is_empty()) {
        rect = ui_subsystem_surface_rect(surface.surfaceSize);
    }
    mSurfaceEmpty = surface.is_empty() || rect.is_empty();
    // A context that never had a surface lays out against the whole picture, so a layout exists before the first one.
    mSurfaceRect = mSurfaceEmpty && !mHadSurface ? wholePicture : rect;
    if (mRuntime != nullptr) {
        if (mServices->window != nullptr) {
            mRuntime->set_cursor_mode(mServices->window->current_cursor_mode());
        }
        mRuntime->set_surface(ui::GAME_CONTEXT, mSurfaceEmpty && mHadSurface ? math::rect{} : mSurfaceRect);
    }
}

void ui_subsystem::route_missed_move() {
    if (!mSurfaceEmpty && mMissedMove.has_value()) {
        CONJURE_UNUSED(mRuntime->route_event(to_surface_event(platform::event(*mMissedMove))));
        mMissedMove.reset();
    }
}

platform::event ui_subsystem::to_surface_event(const platform::event &event) const noexcept {
    const platform::mouse_move_event *move = platform::event_as<platform::mouse_move_event>(event);
    CONJURE_ASSERT(move != nullptr, "to_surface_event maps pointer moves only");
    platform::mouse_move_event mapped = *move;
    if (mPictureMapped && mContext != nullptr && mContext->app != nullptr) {
        mapped.position = mContext->app->current_game_ui_surface().to_surface(move->position);
    } else {
        mapped.position = mScreen.to_pixels(move->position);
    }
    return platform::event(mapped);
}

void ui_subsystem::handle_asset_event(const assets::asset_event &event) {
    const bool changed = event.kind == assets::asset_event_kind::LOADED
      || event.kind == assets::asset_event_kind::RELOADED || event.kind == assets::asset_event_kind::UNLOADED;
    if (!changed || mRuntime == nullptr) {
        return;
    }
    const bool font = event.type == assets::asset_type_traits<text::font_family>::id();
    bool measured = false;
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    if (font && event.kind == assets::asset_event_kind::UNLOADED) {
        release_font_pages(event.id);
    } else if (font) {
        upload_font_pages(event.id);
    }
    measured = event.type == assets::asset_type_traits<renderer::texture_asset>::id();
#endif
    if (mEngineFontHold.is_bound() && event.id == mEngineFontHold.id()) {
        // A reload made another family.
        use_engine_font();
    }
    if (font) {
        mRuntime->invalidate_fonts();
    } else if (measured) {
        mRuntime->invalidate_content();
    }
}

void ui_subsystem::publish(ecs::system_context &systemContext) {
    mScreenTaken = false;
    refresh_surface();
    mRuntime->set_content_scale(mScreen.uiScale);
    mRuntime->publish(systemContext.frame().frameIndex);
}

void ui_subsystem::update(ecs::system_context &systemContext) {
    mRuntime->update(systemContext.delta_time());
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    if (mServices->renderer != nullptr) {
        paint_displays();
    }
#endif
    if (!mSurfaceEmpty) {
        mHadSurface = true;
    }
}

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

void ui_subsystem::upload_font_pages(assets::asset_id font) {
    if (mServices->renderer == nullptr) {
        return;
    }
    // A font that is gone again draws as the tofu family, which has no pages.
    const text::font_family *family = mFonts->find_family(font);
    const auto held = std::ranges::find(mFontTextures, font, &font_textures::font);
    if (family != nullptr && held != mFontTextures.end() && held->family == family->identity()) {
        return;
    }
    release_font_pages(font);
    if (family == nullptr) {
        return;
    }
    // A DYNAMIC family has no pages: its glyphs are in the pool's.
    const text::glyph_atlas atlas(*family);
    if (atlas.page_count() == 0) {
        return;
    }
    font_textures uploaded = {.font = font, .family = family->identity()};
    uploaded.pages.reserve(atlas.page_count());
    for (u32 page = 0; page < atlas.page_count(); ++page) {
        // Under no asset id: a reload's pages are other textures, and the old ones go with the old payload.
        uploaded.pages.push_back(
          mServices->renderer->upload_glyph_page(
            assets::asset_id{},
            atlas.page_size(),
            atlas.page_size(),
            std::as_bytes(atlas.page_pixels(static_cast<u16>(page)))
          )
        );
    }
    mFontTextures.push_back(std::move(uploaded));
}

void ui_subsystem::release_font_pages(assets::asset_id font) {
    const auto held = std::ranges::find(mFontTextures, font, &font_textures::font);
    if (held == mFontTextures.end()) {
        return;
    }
    if (mServices->renderer != nullptr) {
        for (const renderer::gpu_texture_id page : held->pages) {
            mServices->renderer->release_texture(page);
        }
    }
    mFontTextures.erase(held);
}

// Take each display's state at SYNC. No live layout, element, or glyph pool is borrowed across phases.
void ui_subsystem::paint_displays() {
    mDisplays.clear();
    renderer::renderer &drawing = *mServices->renderer;
    for (const auto &view : drawing.submitted_views()) {
        if (!has_flag(view.flags, renderer::view_flags::GAME_UI) || !view.target.is_valid()) {
            continue;
        }
        const auto *target = drawing.get_render_target(view.target);
        if (target == nullptr) {
            continue;
        }
        auto area = view.viewport;
        const auto size = target->size();
        if (area.is_empty()) {
            area = {0, 0, size.x, size.y};
        }
        if (area.x >= size.x || area.y >= size.y) {
            continue;
        }
        const auto pixels = ui_subsystem_to_vec2({
          std::min(area.width, size.x - area.x), std::min(area.height, size.y - area.y)
        });
        const auto *game = mRuntime->find_context(ui::GAME_CONTEXT);
        for (const auto id : mRuntime->contexts()) {
            const auto *context = mRuntime->find_context(id);
            if (context == nullptr || context->desc().kind != ui::context_kind::GAME ||
              context->desc().target.is_valid()) {
                continue;
            }
            math::rect surface = ui_subsystem_surface_rect(pixels);
            if (id != ui::GAME_CONTEXT) {
                // Preserve a player's share of the picture, then lay out afresh within that share.
                if (context->surface_is_empty() || game == nullptr || !game->has_layout_surface()) {
                    continue;
                }
                const auto &whole = game->layout_surface();
                const math::vec2 scale = pixels / whole.size();
                surface.min = (context->surface().min - whole.min) * scale;
                surface.max = (context->surface().max - whole.min) * scale;
            }
            auto paint = mRuntime->paint_surface(id, surface);
            if (paint && !paint->data.commands.empty()) {
                mDisplays.push_back({view.target, {area.x, area.y}, std::move(*paint)});
            }
        }
    }
}

void ui_subsystem::release_display_pages() {
    if (mServices->renderer != nullptr) {
        for (const auto page : mDisplayPages) {
            if (page.is_valid()) {
                mServices->renderer->release_texture(page);
            }
        }
    }
    mDisplayPages.clear();
}

void ui_subsystem::extract_displays(renderer::render_scene &target) {
    release_display_pages();
    for (const auto &display : mDisplays) {
        if (mServices->renderer->get_render_target(display.target) == nullptr) {
            continue;
        }
        // No asset id means a fresh texture. Page zero on one display must never overwrite another's.
        const usize first = mDisplayPages.size();
        const auto &pool = display.picture.glyphs;
        for (u32 page = 0; page < pool.page_count(); ++page) {
            mDisplayPages.push_back(mServices->renderer->upload_glyph_page(
              {}, text::GLYPH_POOL_PAGE_SIZE, text::GLYPH_POOL_PAGE_SIZE,
              std::as_bytes(pool.page_pixels(static_cast<u16>(page)))
            ));
        }
        auto &list = target.add_ui_list();
        list.target = display.target;
        fill_list(list, display.picture.data, display.origin, std::span(mDisplayPages).subspan(first));
    }
    mDisplays.clear();
}

void ui_subsystem::extract(renderer::render_scene &target) {
    const text::glyph_pool &pool = mRuntime->glyph_pool();
    if (mRenderer != nullptr) {
        for (const u16 page : pool.dirty_pages()) {
            CONJURE_UNUSED(mRenderer->upload_ui_glyph_page(page, pool.page_pixels(page)));
        }
        mRenderer->release_ui_glyph_pages(pool.page_count());
    }

    if (!mDisplays.empty() || !mDisplayPages.empty()) {
        extract_displays(target);
    }

    // Only onto a real picture: a host's target, a headless runtime's off-screen target or a windowed runtime's
    // swapchain. The editor's swapchain is its own back buffer, never the game's.
    renderer::render_target_id picture = {};
    bool hasPicture = false;
    if (mPictureTarget != 0) {
        picture = renderer::render_target_id::from_u64(mPictureTarget);
        hasPicture = true;
    } else if (mRenderer != nullptr && mRenderer->game_picture_target().is_valid()) {
        picture = mRenderer->game_picture_target();
        hasPicture = true;
    } else {
        hasPicture = !mContext->config->editor && mServices->swapchain != nullptr;
    }
    if (!hasPicture || mSurfaceEmpty) {
        mGameListExtracted = false;
        return;
    }
    // A list for each context the picture shows, a player's part of a split screen for one (6.5), in the order they lie
    // over one another. A preview has a target of its own, which its host draws.
    const bool hadList = mGameListExtracted;
    mGameListExtracted = false;
    for (const ui::context_id id : mRuntime->contexts()) {
        const ui::ui_context *context = mRuntime->find_context(id);
        const ui::draw_data *paint = mRuntime->draw_data_of(id);
        const bool onPicture =
          context != nullptr && context->desc().kind == ui::context_kind::GAME && !context->desc().target.is_valid();
        if (onPicture && paint != nullptr && !paint->commands.empty()) {
            renderer::ui_draw_list &list = target.add_ui_list();
            list.target = picture;
            list.gamePicture = true;
            const math::uvec2 origin = mPictureTarget == 0 ? mScreen.targetOrigin : math::uvec2(0);
            fill_list(list, *paint, origin);
            mGameListExtracted = true;
        }
    }
    // With nothing to draw, one empty list clears what the last ones drew and then no list is extracted.
    if (!mGameListExtracted && hadList) {
        renderer::ui_draw_list &list = target.add_ui_list();
        list.target = picture;
        list.gamePicture = true;
    }
}

void ui_subsystem::fill_list(
  renderer::ui_draw_list &list,
  const ui::draw_data &paint,
  math::uvec2 origin,
  std::span<const renderer::gpu_texture_id> pages
) const {
    // The game lays out from (0, 0). A framed picture starts further into its target.
    const math::vec2 offset = math::vec2(origin);
    list.viewport = paint.viewport;
    list.viewport.x += origin.x;
    list.viewport.y += origin.y;
    list.vertices.resize(paint.vertices.size());
    for (usize index = 0; index < paint.vertices.size(); ++index) {
        const ui::draw_vertex &source = paint.vertices[index];
        list.vertices[index] = renderer::ui_vertex{source.position + offset, source.uv, source.colour, source.params};
    }
    list.indices.assign(paint.indices.begin(), paint.indices.end());
    list.commands.resize(paint.commands.size());
    for (usize index = 0; index < paint.commands.size(); ++index) {
        const ui::draw_command &source = paint.commands[index];
        renderer::ui_draw_command &command = list.commands[index];
        command = {};
        command.clip = math::rect{source.clip.min + offset, source.clip.max + offset};
        command.firstIndex = source.firstIndex;
        command.indexCount = source.indexCount;
        command.material = static_cast<renderer::ui_material>(source.material);
        switch (source.material) {
            case ui::draw_material::SOLID:
                break;
            case ui::draw_material::IMAGE:
                command.texture = mServices->renderer->find_texture(source.texture);
                break;
            case ui::draw_material::SDF_TEXT:
            case ui::draw_material::COVERAGE_TEXT:
                if (source.glyphs.from == ui::glyph_page_ref::source::FONT_PAGE) {
                    command.texture = font_page(source.glyphs.family, source.glyphs.page);
                } else if (list.gamePicture && mRenderer != nullptr) {
                    command.texture = mRenderer->ui_glyph_page(source.glyphs.page);
                } else if (source.glyphs.page < pages.size()) {
                    command.texture = pages[source.glyphs.page];
                }
                command.nearest = source.glyphs.nearest;
                if (source.material == ui::draw_material::SDF_TEXT && source.effect < paint.effects.size()) {
                    command.edgeGain = paint.effects[source.effect].edgeGain;
                }
                break;
        }
    }
}

#endif
