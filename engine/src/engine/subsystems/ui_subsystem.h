#pragma once

#include "engine/engine_services.h"

#include "conjure/engine/engine_subsystem.h"
#include "conjure/engine/game_screen.h"
#include "conjure/engine/ui_event_router.h"

#include "conjure/assets/asset_manager.h"
#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/ecs/system.h"
#include "conjure/platform/event.h"
#include "conjure/ui/providers.h"
#include "conjure/ui/ui_runtime.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/gpu_ids.h"
    #include "conjure/renderer/render_scene.h"
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/native_api.h"
    #include "conjure/scripting/script_runtime.h"
#endif

#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The game UI's place in the engine (docs/design/19_ui_system.md 4, 6.5, 17.3): startup after the renderer
// subsystem (06 3.4) creates the ui_runtime, publishes it as engine_context::ui and registers the UI asset types
// before post_startup's asset scan. In a project with ui.registry, unless a host installed its own router first, the
// subsystem is the application's ui_event_router (frame step 3): route_event hands every event the layers did not
// consume to the runtime, pointer positions mapped into the game UI surface's pixels, and the runtime consumes only
// the press edges an interactive element acts on, never a level event or a release (D34); settle_capture_flags
// reports POINTER while the pointer is over an interactive element. Its three systems bind steps 3 to 5 of 19 4.1:
//
//   engine.ui_publish   SYNC     MAIN_THREAD | RUNS_WHILE_PAUSED, before engine.render_sync and engine.audio_sync
//   engine.ui_update    SYNC     EXCLUSIVE | RUNS_WHILE_PAUSED, after engine.ui_publish, before engine.audio_sync
//   engine.ui_extract   EXTRACT  MAIN_THREAD | RUNS_WHILE_PAUSED, only with a renderer: uploads the glyph pool's
//                                dirty pages and copies the draw data of each context on the game picture (the
//                                GAME one and the players' of a split screen) into render_scene::uiLists, on its target
//
// The baked pages of a RASTER or SDF font become textures when the font loads or reloads and go when its payload does,
// on the asset events; a draw command names them by the payload's identity (font_page).
//
// The surface (application::current_game_ui_surface) decides where the GAME context lays out and draws: WINDOW is the
// game's whole picture (the window's framebuffer, or a headless runtime's off-screen target, without the bars of the
// project's aspect ratio: the extraction moves the paint to the picture's place in its target), PICTURE the Game
// panel's target, HIDDEN nowhere. A context that has not had a non-empty surface since start_game lays out against the
// WINDOW one, so a layout exists before the first picture; while the surface is empty only focus and cursor enter or
// leave events reach the runtime (they drop its hover and an armed press), the capture flags stay NONE and nothing is
// extracted; the last move is kept and routed when the surface shows again. A list is extracted only onto a real
// picture: the swapchain of a windowed runtime, the off-screen target of a headless one, or the target a host named.
// The editor's back buffer is never one, so an editor extracts only for a host's picture. With no camera the renderer
// clears that picture under the UI (13.4); once the UI paints nothing, one empty list clears it a last time and then no
// list is extracted.
//
// In a runtime (engine_config::editor false) post_startup calls start_game with the project's ui settings: it loads
// the registry ui.registry names and creates its STARTUP instances, before the startup scene and so before
// scripting's first flush; a runtime with no startup scene (a title screen with no camera) creates them too. The
// editor (engine_config::editor true) creates none there: its game contexts exist only while a game runs,
// application::start_game_ui() (Play, before scripts start) and stop_game_ui() (Stop, after scripts stop) calling
// start_game() and stop_game(). The editor edits its own copy of the project, so Play hands over those settings:
// start_game resolves ui.default_font from them and installs the router when the project gained ui.registry after
// startup. Without ui.registry nothing is created, nothing is extracted and no event is routed.
//
// With scripting, post_startup installs the subsystem's ui_event_queue as the script runtime's UI event source
// (script_runtime::set_ui_event_source) and shutdown removes it. scripting.ui_dispatch calls take_ui_events, which
// drains the runtime's queue (ui_runtime::take_events) into kept-capacity buffers and maps each delivery to a
// conjure_ui_event_record: RELEASED for a subscription whose instance is gone, PENDING otherwise, call_id 0. The
// statuses managed writes back feed nothing back into the runtime; the queue only counts them.

namespace conjure::engine {

    class renderer_subsystem;
    struct ui_project_settings;

    /// <summary>
    /// What the UI event queue has handed to scripting and what came back (the RELEASED and PENDING records it
    /// wrote, and the status of each record ui_events_dispatched returned).
    /// </summary>
    struct ui_event_counters {
        u64 recordsTaken = 0;
        std::array<u64, 6> returnedByStatus = {};      // indexed by conjure_ui_event_status
    };

    class ui_subsystem final : public engine_subsystem, public ui_event_router {
        public:
            static constexpr std::string_view SYSTEM_PUBLISH = "engine.ui_publish";
            static constexpr std::string_view SYSTEM_UPDATE = "engine.ui_update";
            static constexpr std::string_view SYSTEM_EXTRACT = "engine.ui_extract";

        private:
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            /// <summary>
            /// The game UI's events as scripting.ui_dispatch takes them (19 8.5). Every buffer keeps its capacity, so
            /// a steady frame allocates nothing. Main thread, UPDATE.
            /// </summary>
            class ui_event_queue final : public scripting::ui_event_source {
                private:
                    ui::ui_runtime *mRuntime = nullptr;
                    std::vector<ui::event_delivery> mDeliveries = {};       // ui_runtime::take_events' records
                    std::vector<std::byte> mPayload = {};                   // ui_runtime::take_events' payload blob
                    std::vector<conjure_ui_event_record> mRecords = {};     // one per delivery, handed to managed
                    ui_event_counters mCounters = {};

                public:
                    explicit ui_event_queue(ui::ui_runtime &runtime);
                    ~ui_event_queue() override;

                public:
                    [[nodiscard]] scripting::ui_event_batch take_ui_events() override;
                    void ui_events_dispatched(std::span<const conjure_ui_event_record> records, i32 result) override;

                    [[nodiscard]] const ui_event_counters &counters() const noexcept {
                        return mCounters;
                    }
            };
#endif

            /// <summary>
            /// Image sizes from the renderer's loaded texture assets (19 11.2): an image that is not loaded yet
            /// measures as none.
            /// </summary>
            class texture_metrics final : public ui::image_metrics_provider {
                private:
                    const assets::asset_manager *mAssets = nullptr;

                public:
                    explicit texture_metrics(const assets::asset_manager &assets) noexcept;

                public:
                    [[nodiscard]] std::optional<ui::image_metrics> find_image(
                      assets::asset_id image
                    ) const noexcept override;
            };

            /// <summary>
            /// Font families from the asset manager (19 12.8): the null id is ui.default_font; a family that is
            /// loading, reloading or failed draws with the tofu fallback; one nothing has asked for is none.
            /// </summary>
            class loaded_fonts final : public ui::font_provider {
                private:
                    const assets::asset_manager *mAssets = nullptr;
                    const text::font_family *mFallback = nullptr;
                    assets::asset_id mDefaultFont = {};

                public:
                    loaded_fonts(
                      const assets::asset_manager &assets,
                      const text::font_family *fallback,
                      assets::asset_id defaultFont
                    ) noexcept;

                public:
                    [[nodiscard]] const text::font_family *find_family(assets::asset_id family) const noexcept override;

                    void set_default_font(assets::asset_id defaultFont) noexcept {
                        mDefaultFont = defaultFont;
                    }
            };

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            /// <summary>
            /// The textures of one loaded RASTER or SDF font: a texture for each page of its payload.
            /// </summary>
            struct font_textures {
                assets::asset_id font = {};
                u64 family = 0;                                     // font_family::identity() of the payload
                std::vector<renderer::gpu_texture_id> pages = {};
            };
#endif

        private:
            engine_services *mServices = nullptr;
            engine_context *mContext = nullptr;             // set at startup, cleared at shutdown
            std::unique_ptr<ui::ui_runtime> mRuntime = nullptr;
            std::unique_ptr<texture_metrics> mImages = nullptr;     // only with a renderer
            std::unique_ptr<loaded_fonts> mFonts = nullptr;
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            std::unique_ptr<ui_event_queue> mEventQueue = nullptr;  // installed while the script runtime exists
#endif
            renderer_subsystem *mRenderer = nullptr;        // the application's renderer subsystem, or nullptr
            assets::asset_subscription mSubscription = {};
            std::string mDefaultFontPath = {};              // the ui.default_font mFonts resolved
            assets::asset_id mDefaultFontId = {};           // what it resolved to; null when empty or not known
            assets::asset_handle mDefaultFontHold = {};     // that family, resident while the game's instances exist
            assets::asset_handle mEngineFontHold = {};      // the engine font, held while it is the global fallback
            assets::asset_handle mRegistry = {};            // held while the game's instances exist
            std::vector<assets::asset_handle> mDocuments = {};
            std::optional<platform::mouse_move_event> mMissedMove = {};     // the last one with the surface empty
            math::rect mSurfaceRect = {};                   // the rectangle the GAME context lays out in this frame
            game_screen mScreen = {};                       // the game's screen; maps pointers in WINDOW mode
            bool mScreenTaken = false;                      // mScreen is this event pump's
            u64 mPictureTarget = 0;                         // the surface's render target; 0 = the game's own picture
            bool mSurfaceEmpty = false;                     // the application's surface shows no picture
            bool mPictureMapped = false;                    // PICTURE mode: pointers map through the surface
            bool mHadSurface = false;                       // a non-empty surface since start_game
            bool mInstalledRouter = false;
            bool mGameStarted = false;                      // the registry's STARTUP instances exist
            bool mGameListExtracted = false;                // the last extraction wrote a non-empty GAME list
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            struct display_paint {
                renderer::render_target_id target = {};
                math::uvec2 origin = {};
                ui::surface_paint picture = {};
            };

            std::vector<display_paint> mDisplays = {};             // independent views from SYNC to EXTRACT
            std::vector<renderer::gpu_texture_id> mDisplayPages = {}; // retained until the frame has drawn
            std::vector<font_textures> mFontTextures = {};  // the loaded fonts with baked pages; a handful at most
#endif

        public:
            explicit ui_subsystem(engine_services &services);
            ~ui_subsystem() override;

        public:
            [[nodiscard]] std::string_view name() const noexcept override;
            [[nodiscard]] core::result<void> startup(engine_context &context) override;
            [[nodiscard]] core::result<void> post_startup(engine_context &context) override;
            [[nodiscard]] core::result<void> register_systems(
              ecs::scheduler &scheduler,
              engine_context &context
            ) override;
            void shutdown(engine_context &context) override;

            [[nodiscard]] bool route_event(const platform::event &event) override;
            [[nodiscard]] ui_capture_flags settle_capture_flags() override;

            /// <summary>
            /// Creates the GAME context's STARTUP instances from the registry named by 'settings' (19 17.3), routes
            /// events to them and draws text that names no family with the settings' default font, which is loaded
            /// and held resident before the first instance exists (19 12.8); one that does not load is logged once
            /// and that text draws the tofu family. With the settings' engineFontFallback the engine font is held
            /// too, and draws the characters no other font of a text has (19 12.1.16). The GAME context takes the
            /// settings' scale policy and reference size (19 11.3). Succeeds and creates nothing
            /// without a registry or when they exist already. Fails with NOT_FOUND, the registry load's error or
            /// INVALID_STATE for an asset that is not a UI registry, creating nothing; a document that fails to load is
            /// logged and creates no instance. Main thread only.
            /// </summary>
            [[nodiscard]] core::result<void> start_game(const ui_project_settings &settings);

            /// <summary>
            /// Destroys every game context's instances with their subscriptions and queued occurrences (19 17.3);
            /// the next start_game lays out before its first picture again. Safe when nothing was started. Main
            /// thread only.
            /// </summary>
            void stop_game();

            /// <summary>
            /// True when the last extraction wrote a list of the game with at least one command: the editor's Game
            /// panel shows the picture for it when no camera draws the game.
            /// </summary>
            [[nodiscard]] bool has_game_list() const noexcept {
                return mGameListExtracted;
            }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            /// <summary>
            /// The texture of a baked page of a loaded RASTER or SDF font (19 13.2), by the identity of its payload; an
            /// invalid id once that payload was replaced or unloaded, and for a font without pages. Main thread.
            /// </summary>
            [[nodiscard]] renderer::gpu_texture_id font_page(u64 family, u16 page) const noexcept;
#endif

            /// <summary>
            /// The UI event queue's counts; all zero without scripting.
            /// </summary>
            [[nodiscard]] ui_event_counters event_counters() const noexcept;

            /// <summary>
            /// The UI subsystem among an application's subsystems (application::subsystems()), or nullptr when
            /// there is none.
            /// </summary>
            [[nodiscard]] static ui_subsystem *find(
              std::span<const std::unique_ptr<engine_subsystem>> subsystems
            ) noexcept;

        private:
            void install_router() noexcept;
            void use_default_font(const std::string &path);
            void hold_default_font();
            void hold_engine_font(bool wanted);
            void use_engine_font();
            void refresh_surface() noexcept;
            void route_missed_move();       // once the surface shows again, so that the runtime knows where it is
            [[nodiscard]] platform::event to_surface_event(const platform::event &event) const noexcept;
            void handle_asset_event(const assets::asset_event &event);
            void publish(ecs::system_context &systemContext);
            void update(ecs::system_context &systemContext);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            void upload_font_pages(assets::asset_id font);
            void release_font_pages(assets::asset_id font);
            void extract(renderer::render_scene &target);
            void paint_displays();
            void release_display_pages();
            void extract_displays(renderer::render_scene &target);
            void fill_list(
              renderer::ui_draw_list &list,
              const ui::draw_data &paint,
              math::uvec2 origin,
              std::span<const renderer::gpu_texture_id> pages = {}
            ) const;
#endif
    };
}
