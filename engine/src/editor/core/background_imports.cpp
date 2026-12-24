#include "conjure/editor/background_imports.h"

#include "conjure/editor/event_broadcaster.h"
#include "conjure/editor/log_category.h"

#include "conjure/core/clock.h"
#include "conjure/core/json/document.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/log.h"

#include <algorithm>
#include <format>
#include <limits>
#include <utility>

namespace conjure::editor {

    namespace {
        constexpr u32 PERCENT = 100;
        constexpr u64 BYTES_PER_MEGABYTE = u64{1024} * 1024;
    }

    background_imports::background_imports(event_broadcaster &events) :
        mEvents(&events) {}

    background_imports::~background_imports() = default;

    void background_imports::attach(assets::asset_database *database, core::jobs::job_system *jobs) {
        mDatabase = database;
        mJobs = jobs;
        mWaiting.reset();
        mRefusal.clear();
        mLargeName.clear();
        mNamed = {};
        mNamedTicks = 0;
        mToldPercent = PERCENT;
    }

    const core::clock &background_imports::clock() const noexcept {
        return mClock != nullptr ? *mClock : core::default_clock();
    }

    bool background_imports::running() const {
        return mDatabase != nullptr && mJobs != nullptr && mDatabase->deferred_imports().remaining > 0;
    }

    assets::deferred_import_progress background_imports::progress() const {
        return mDatabase != nullptr ? mDatabase->deferred_imports() : assets::deferred_import_progress();
    }

    void background_imports::tick(bool requestsWait) {
        if (running() && mToldPercent == PERCENT) {
            // A new list: its end is told too when one frame is enough for all of it.
            mToldPercent = 0;
        }
        const core::stopwatch watch(clock());
        const f64 budget = mWaiting.has_value() ? WAITING_FRAME_SECONDS : FRAME_SECONDS;
        // What a waiting action needs is imported whole in this frame as long as it is little: no dialog says why the
        // action has not happened yet.
        for (bool goesOn = running(); goesOn;) {
            const std::vector<assets::asset_id> batch = next_batch(requestsWait);
            if (batch.empty() || !was_named(batch)) {
                break;
            }
            import_batch(batch);
            const bool isUnseen = mWaiting.has_value() && !mWaiting->isShown;
            goesOn = running() && (isUnseen || watch.elapsed_seconds() < budget);
        }
        if (!running()) {
            mLargeName.clear();
            mNamed = {};
        }
        tell_clients();
        if (mWaiting.has_value() && requestsWait && !running()) {
            // A file of commands can take long. The person sees then that the action still waits, and can cancel it.
            ++mWaiting->clientTicks;
            mWaiting->isShown = mWaiting->isShown || mWaiting->clientTicks >= QUIET_TICKS;
        }
        if (mWaiting.has_value() && !requestsWait && !needs_imports(mWaiting->root)) {
            // Taken out first: the action may be one that waits again.
            const std::function<void()> then = std::move(mWaiting->then);
            mWaiting.reset();
            then();
        }
    }

    bool background_imports::needs_imports(const assets::asset_id &root) const {
        return running() && (root.is_null() || !mDatabase->deferred_used_by(root).empty());
    }

    bool background_imports::wait_for(std::string title, const assets::asset_id &root, std::function<void()> then) {
        if (mWaiting.has_value()) {
            return false;
        }
        mWaiting.emplace(waiting_action{.title = std::move(title), .then = std::move(then), .root = root});
        return true;
    }

    std::optional<import_wait_status> background_imports::shown_wait() const {
        if (!mWaiting.has_value() || !mWaiting->isShown) {
            return std::nullopt;
        }
        if (mWaiting->needsAll) {
            const assets::deferred_import_progress all = progress();
            return import_wait_status{
              .title = mWaiting->title,
              .done = all.total - all.remaining,
              .total = all.total,
              .isForClients = mWaiting->clientTicks > 0,
            };
        }
        return import_wait_status{
          .title = mWaiting->title,
          .done = mWaiting->done,
          .total = mWaiting->done + mWaiting->remaining,
          .isForClients = mWaiting->clientTicks > 0,
        };
    }

    assets::deferred_import_limits background_imports::batch_limits() const {
        assets::deferred_import_limits limits = {};
        limits.sources = static_cast<usize>(mJobs->worker_count()) + 1;
        return limits;
    }

    std::vector<assets::asset_id> background_imports::next_batch(bool requestsWait) {
        if (!mWaiting.has_value()) {
            return mDatabase->next_deferred(batch_limits());
        }
        mWaiting->needsAll = mWaiting->root.is_null() || requestsWait;
        // Of everything, only as much as tells whether it is more than a handful.
        const std::vector<assets::asset_id> needed = mWaiting->needsAll ?
          mDatabase->next_deferred({.sources = A_HANDFUL + 1, .sourceBytes = std::numeric_limits<u64>::max()}) :
          mDatabase->deferred_used_by(mWaiting->root);
        mWaiting->remaining = static_cast<u32>(needed.size());
        const bool isLong = mWaiting->done + needed.size() > A_HANDFUL || large_among(needed).has_value();
        mWaiting->isShown = mWaiting->isShown || isLong;
        if (mWaiting->needsAll) {
            return mDatabase->next_deferred(batch_limits());
        }
        mDatabase->advance_deferred(needed);
        std::vector<assets::asset_id> batch = mDatabase->next_deferred(batch_limits());
        std::erase_if(batch, [&needed](const assets::asset_id &id) {
            return std::find(needed.begin(), needed.end(), id) == needed.end();
        });
        return batch;
    }

    std::optional<assets::asset_record> background_imports::large_among(
      const std::vector<assets::asset_id> &ids
    ) const {
        std::optional<assets::asset_record> largest = std::nullopt;
        for (const assets::asset_id &id : ids) {
            std::optional<assets::asset_record> record = mDatabase->find(id);
            if (record.has_value() && record->sourceSize >= LARGE_SOURCE_BYTES &&
                (!largest.has_value() || record->sourceSize > largest->sourceSize)) {
                largest = std::move(record);
            }
        }
        return largest;
    }

    bool background_imports::was_named(const std::vector<assets::asset_id> &batch) {
        const std::optional<assets::asset_record> large = large_among(batch);
        if (!large.has_value()) {
            mLargeName.clear();
            mNamed = {};
            return true;
        }
        if (mNamed == large->id) {
            ++mNamedTicks;
            return mNamedTicks >= NAMED_TICKS;
        }
        const std::string_view path = large->relativePath;
        mLargeName = std::format(
          "{} ({} MB)",
          path.substr(path.find_last_of('/') + 1),
          large->sourceSize / BYTES_PER_MEGABYTE
        );
        mNamed = large->id;
        mNamedTicks = 0;
        return false;
    }

    void background_imports::import_batch(const std::vector<assets::asset_id> &batch) {
        // The database logs a source that fails, and each leaves its list however its import ends.
        const core::result<assets::import_report> imported = mWaiting.has_value() ?
          mDatabase->import_deferred_for(batch, *mJobs) :
          mDatabase->import_deferred(batch_limits(), *mJobs);
        if (!imported.has_value()) {
            // Nothing left the list, and asking again every frame would only repeat the refusal.
            CONJURE_LOG_ERROR(
              LOG_EDITOR,
              "the imports stop here and go on at the next start: {}",
              imported.get_error().to_string()
            );
            mDatabase->stop_deferring_imports();
        }
        if (mWaiting.has_value()) {
            mWaiting->done += static_cast<u32>(batch.size());
            mWaiting->remaining -= std::min(mWaiting->remaining, static_cast<u32>(batch.size()));
        }
        mLargeName.clear();
        mNamed = {};
    }

    void background_imports::tell_clients() {
        const assets::deferred_import_progress all = progress();
        if (all.total == 0) {
            return;
        }
        const u32 done = all.total - all.remaining;
        const u32 percent = static_cast<u32>(u64{done} * PERCENT / all.total);
        if (percent == mToldPercent) {
            return;
        }
        mToldPercent = percent;
        mEvents->emit(editor_event::PROGRESS, core::json::object({
          {"operation", "assets.import"},
          {"fraction", static_cast<f32>(percent) / static_cast<f32>(PERCENT)},
          {"message", std::format("Importing {} / {}", done, all.total)},
          {"clientId", u32{0}},
        }));
    }
}
