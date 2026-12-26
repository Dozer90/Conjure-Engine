#include "editor/ui/clip_kinds.h"
#include "editor/core/import_facts.h"
#include "editor/ui/cooked_files.h"

#include "conjure/editor/editor_context.h"

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/core/clock.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/vfs/native_file_system.h"

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
    #include "conjure/audio/audio_error.h"
    #include "conjure/audio/clip_asset.h"
#endif

#include <mutex>
#include <optional>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        // A clip whose files could not be read is read again after this.
        constexpr f64 CLIP_RETRY_SECONDS = 1.0;

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        /// <summary>
        /// True for a clip whose cooked file streams; false for one never imported or whose header is broken, nullopt
        /// where the file cannot be read.
        /// </summary>
        [[nodiscard]] std::optional<bool> is_streamed(
          const assets::asset_cache &cache,
          const assets::cooked_fact_reader &reader,
          const assets::asset_id &id,
          u64 payloadHash
        ) {
            if (payloadHash == 0) {
                return false;
            }
            const auto facts = read_import_facts(cache, reader, id, payloadHash);
            if (!facts.has_value()) {
                if (facts.get_error().is(audio::audio_error::INVALID_CLIP)) {
                    return false;
                }
                return std::nullopt;
            }
            for (const auto &fact : facts.value()) {
                if (fact.key == "storage") {
                    return fact.text == "streamed";
                }
            }
            return std::nullopt;
        }

        /// <summary>
        /// The clip's kind as its .meta chooses it or its cooked file implies it; UNKNOWN where one of them cannot be
        /// read.
        /// </summary>
        [[nodiscard]] clip_kind_shown read_kind(
          const cooked_place &place,
          const assets::cooked_fact_reader &reader,
          const assets::asset_id &id,
          u64 payloadHash,
          std::string_view metaPath
        ) {
            if (core::jobs::is_main_thread()) {
                return clip_kind_shown::UNKNOWN;
            }
            core::vfs::native_file_system files(place.root, true);
            const core::result<assets::asset_meta> meta = assets::read_asset_meta(files, metaPath);
            if (!meta.has_value()) {
                return clip_kind_shown::UNKNOWN;
            }
            const core::result<audio::clip_import_settings> settings =
              audio::clip_import_settings::from_json(meta.value().settings.root());
            if (settings.has_value() && settings.value().kind.has_value()) {
                return *settings.value().kind == audio::clip_kind::MUSIC ? clip_kind_shown::MUSIC :
                  clip_kind_shown::SOUND;
            }
            const assets::asset_cache cache(files, place.cacheRoot, place.platform);
            const std::optional<bool> streamed = is_streamed(cache, reader, id, payloadHash);
            if (!streamed.has_value()) {
                return clip_kind_shown::UNKNOWN;
            }
            return *streamed ? clip_kind_shown::MUSIC : clip_kind_shown::SOUND;
        }
#else
        [[nodiscard]] clip_kind_shown read_kind(
          const cooked_place &,
          const assets::cooked_fact_reader &,
          const assets::asset_id &,
          u64,
          std::string_view
        ) noexcept {
            return clip_kind_shown::SOUND;
        }
#endif
    }

    struct clip_kinds::reads {
        struct finished {
            assets::asset_id id = {};
            known_clip clip = {};
        };

        std::mutex mutex = {};
        std::vector<finished> done = {};        // guarded by mutex
        bool ended = false;                     // guarded by mutex: the job has read all it was given
    };

    clip_kinds::clip_kinds() :
        mReads(std::make_shared<reads>()) {}

    clip_kinds::~clip_kinds() = default;

    void clip_kinds::begin() {
        mWanted.clear();
        if (!mReading) {
            return;
        }
        std::vector<reads::finished> done = {};
        {
            const std::scoped_lock lock(mReads->mutex);
            if (!mReads->ended) {
                return;
            }
            done.swap(mReads->done);
            mReads->ended = false;
        }
        mReading = false;
        for (const reads::finished &read : done) {
            known_clip &clip = mClips[read.id];
            const clip_kind_shown last = clip.kind;
            clip = read.clip;
            if (clip.kind == clip_kind_shown::UNKNOWN) {
                clip.kind = last;
                clip.retryAt = core::default_clock().now_seconds() + CLIP_RETRY_SECONDS;
            }
        }
    }

    clip_kind_shown clip_kinds::kind_of(
      editor_context &context,
      const assets::asset_id &id,
      u64 settingsHash,
      u64 payloadHash
    ) {
        const auto known = mClips.find(id);
        const bool same = known != mClips.end() && known->second.settingsHash == settingsHash &&
          known->second.payloadHash == payloadHash;
        const bool fresh = same &&
          (known->second.retryAt == 0.0 || core::default_clock().now_seconds() < known->second.retryAt);
        if (!fresh && !mReading) {
            const assets::asset_database *database = context.asset_database();
            const std::optional<std::string> path =
              database != nullptr ? database->file_path_of(id) : std::optional<std::string>();
            if (path.has_value()) {
                mWanted.push_back({id, settingsHash, payloadHash, assets::meta_path_of(*path)});
            }
        }
        return known == mClips.end() ? clip_kind_shown::UNKNOWN : known->second.kind;
    }

    void clip_kinds::end(editor_context &context) {
        core::jobs::job_system *jobs = context.engine_context().jobs;
        const assets::asset_database *database = context.asset_database();
        if (mWanted.empty() || mReading || jobs == nullptr || database == nullptr || database->cache() == nullptr) {
            return;
        }
        std::optional<cooked_place> place = cooked_place_of(*database->cache());
        if (!place.has_value()) {
            return;
        }
        assets::cooked_fact_reader reader = {};
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        reader = database->importers().fact_reader(audio::CLIP_IMPORTER_ID);
#endif
        mReading = true;
        // LOW, as the panel's other jobs: a main-thread wait never runs it inside a frame.
        auto read = [
          shared = mReads, place = *std::move(place), wanted = std::exchange(mWanted, {}), reader = std::move(reader)
        ]() {
            std::vector<reads::finished> done = {};
            done.reserve(wanted.size());
            for (const wanted_clip &clip : wanted) {
                const clip_kind_shown kind = read_kind(place, reader, clip.id, clip.payloadHash, clip.metaPath);
                done.push_back({clip.id, {clip.settingsHash, clip.payloadHash, kind, 0.0}});
            }
            const std::scoped_lock lock(shared->mutex);
            shared->done = std::move(done);
            shared->ended = true;
        };
        (void) jobs->schedule(std::move(read), core::jobs::job_priority::LOW);
    }
}
