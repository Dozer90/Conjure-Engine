#pragma once

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/api.h"
#include "conjure/core/types.h"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The imports a windowed editor puts off at its start (code sweep F732). The engine imports the startup scene and what
// it uses, lists every other new or changed source in the asset database and never touches the list again; this object
// imports the rest between the editor's frames, a few milliseconds a frame, on the main thread. One slow file still
// holds its frame up for as long as its import takes, so a large one is named on screen first.
//
// What a load needs is imported before its turn by the asset manager's hook, whoever loads it. For something a person
// asked for that needs many listed files, or a large one, the editor waits instead (wait_for): a dialog shows how far
// the imports are and can cancel, and the action follows. Requests of protocol clients wait until the list is done
// (editor_context::tick), because a source that was never imported has no type yet.

namespace conjure::core {
    class clock;
}

namespace conjure::core::jobs {
    class job_system;
}

namespace conjure::editor {

    class event_broadcaster;

    /// <summary>
    /// An action that waits for listed imports, as its dialog shows it.
    /// </summary>
    struct import_wait_status {
        std::string_view title = {};    // "Importing assets before Play"
        u32 done = 0;
        u32 total = 0;                  // grows while the imports show what else is used
        bool isForClients = false;      // the imports are there; what clients asked for before runs first
    };

    class CONJURE_API background_imports {
        public:
            /// <summary>
            /// How long tick() goes on importing in one frame, and how long while an action waits, when nothing else
            /// happens in the window. At least one batch is imported either way.
            /// </summary>
            static constexpr f64 FRAME_SECONDS = 0.008;
            static constexpr f64 WAITING_FRAME_SECONDS = 0.1;

            /// <summary>
            /// A source of this size is named on screen for NAMED_TICKS frames before its import holds the window up,
            /// and an action that needs one shows its dialog.
            /// </summary>
            static constexpr u64 LARGE_SOURCE_BYTES = u64{16} * 1024 * 1024;
            static constexpr u32 NAMED_TICKS = 2;

            /// <summary>
            /// An action that needs more sources than this shows its dialog. No more than this, all small, are imported
            /// at once, and nothing flashes up.
            /// </summary>
            static constexpr usize A_HANDFUL = 5;

            /// <summary>
            /// An action that has its imports and waits this many frames for what clients asked for before shows its
            /// dialog.
            /// </summary>
            static constexpr u32 QUIET_TICKS = 30;

        private:
            struct waiting_action {
                std::string title = "";
                std::function<void()> then = {};
                assets::asset_id root = {};     // null: it needs every listed source
                u32 done = 0;
                u32 remaining = 0;
                u32 clientTicks = 0;            // how long it waits for clients' requests alone
                bool needsAll = false;          // no root, or requests wait for the whole list and go first
                bool isShown = false;
            };

            event_broadcaster *mEvents = nullptr;
            assets::asset_database *mDatabase = nullptr;
            core::jobs::job_system *mJobs = nullptr;
            const core::clock *mClock = nullptr;
            std::optional<waiting_action> mWaiting = std::nullopt;
            std::string mLargeName = "";        // "city.fbx (240 MB)", the next import; empty: none that large
            assets::asset_id mNamed = {};       // the source of mLargeName
            u32 mNamedTicks = 0;
            std::string mRefusal = "";          // see refuse_action()
            u32 mToldPercent = 100;             // what the last progress event said

        public:
            /// <summary>
            /// 'events' outlives this: the clients hear there how far the imports are.
            /// </summary>
            explicit background_imports(event_broadcaster &events);
            ~background_imports();

            background_imports(const background_imports &) = delete;
            background_imports &operator=(const background_imports &) = delete;

        public:
            /// <summary>
            /// Works on the list of 'database' from now on, null for none. An action that still waits is dropped:
            /// the engine it was meant for goes.
            /// </summary>
            void attach(assets::asset_database *database, core::jobs::job_system *jobs);

            /// <summary>
            /// The clock the time in a frame is measured with, which outlives this; null for core::default_clock().
            /// </summary>
            void set_clock(const core::clock *clock) noexcept {
                mClock = clock;
            }

            [[nodiscard]] const core::clock &clock() const noexcept;

            /// <summary>
            /// Imports the next listed sources, or those an action waits for, and carries the action out once it has
            /// them. The editor calls it every frame; it does nothing once the list is done. 'requestsWait': requests
            /// of protocol clients that go before the action wait for the whole list or have not ended yet. The action
            /// then needs the whole list too and happens in the first tick() without them.
            /// </summary>
            void tick(bool requestsWait);

            /// <summary>
            /// True while listed sources wait for their import.
            /// </summary>
            [[nodiscard]] bool running() const;

            /// <summary>
            /// How far the whole list is.
            /// </summary>
            [[nodiscard]] assets::deferred_import_progress progress() const;

            /// <summary>
            /// "city.fbx (240 MB)" while a large source is the next to be imported; empty otherwise.
            /// </summary>
            [[nodiscard]] const std::string &large_source() const noexcept {
                return mLargeName;
            }

            /// <summary>
            /// True when 'root' or something it is known to use is listed; for a null 'root', when anything is.
            /// </summary>
            [[nodiscard]] bool needs_imports(const assets::asset_id &root) const;

            /// <summary>
            /// Imports 'root' and all it uses first, everything for a null 'root', and calls 'then' in the tick() that
            /// finds nothing left, also when an import failed. 'title' heads the dialog, which shows only for more
            /// than A_HANDFUL sources or a large one. False, with nothing changed, while another action waits.
            /// </summary>
            [[nodiscard]] bool wait_for(std::string title, const assets::asset_id &root, std::function<void()> then);

            /// <summary>
            /// True while an action waits, whether or not its dialog shows.
            /// </summary>
            [[nodiscard]] bool has_waiting_action() const noexcept {
                return mWaiting.has_value();
            }

            /// <summary>
            /// True while an action waits that needs every listed source.
            /// </summary>
            [[nodiscard]] bool action_needs_all() const noexcept {
                return mWaiting.has_value() && mWaiting->root.is_null();
            }

            /// <summary>
            /// For an action that had to wait and then did not happen: why, in a sentence for the person. The window
            /// shows it as a message.
            /// </summary>
            void refuse_action(std::string reason) {
                mRefusal = std::move(reason);
            }

            /// <summary>
            /// What refuse_action() said, once; empty when there is nothing to say.
            /// </summary>
            [[nodiscard]] std::string take_refusal() {
                return std::exchange(mRefusal, std::string());
            }

            /// <summary>
            /// What the dialog of the waiting action shows; nullopt while it needs none.
            /// </summary>
            [[nodiscard]] std::optional<import_wait_status> shown_wait() const;

            /// <summary>
            /// Drops the action that waits: it does not happen. The imports go on in the background.
            /// </summary>
            void cancel_wait() noexcept {
                mWaiting.reset();
            }

        private:
            [[nodiscard]] assets::deferred_import_limits batch_limits() const;

            /// <summary>
            /// The sources to import next. For an action that waits: among what it needs, empty when it has all of it.
            /// </summary>
            [[nodiscard]] std::vector<assets::asset_id> next_batch(bool requestsWait);

            /// <summary>
            /// False while the largest source of the batch has yet to be on screen for NAMED_TICKS frames.
            /// </summary>
            [[nodiscard]] bool was_named(const std::vector<assets::asset_id> &batch);

            /// <summary>
            /// The record of the largest source among 'ids' when it is a large one.
            /// </summary>
            [[nodiscard]] std::optional<assets::asset_record> large_among(
              const std::vector<assets::asset_id> &ids
            ) const;
            void import_batch(const std::vector<assets::asset_id> &batch);
            void tell_clients();
    };
}
