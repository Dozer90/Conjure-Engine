#pragma once

#include "conjure/assets/asset_types.h"
#include "conjure/core/types.h"

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Whether an audio clip is music or a sound to the person making the game (#383), as the Assets panel shows it.
//
// - The person's own choice is the clip's import setting "kind" (audio::clip_import_settings::kind). Without one a clip
//   that is streamed is music and any other a sound; its cooked file says which it is. Nothing is ever written for it.
// - Both are read by a job, for the clips on screen alone: a row asks as it is drawn (kind_of()), end() starts one job
//   for all that asked, and the answer is there some frames later. It is kept until the clip's settings or its cooked
//   file change. A read that failed (a file that is just being written, or is gone) is no answer: the last kind stays,
//   and the clip is read again after a second.
//
// Private to conjure_editor_ui. Main thread only; the job holds what it needs, so the object may go while it runs.

namespace conjure::editor {
    class editor_context;
}

namespace conjure::editor::ui {

    enum class clip_kind_shown : u8 {
        UNKNOWN,            // not read yet
        SOUND,
        MUSIC
    };

    class clip_kinds final {
        private:
            struct reads;

            struct known_clip {
                u64 settingsHash = 0;           // of the record the kind was read for
                u64 payloadHash = 0;
                clip_kind_shown kind = clip_kind_shown::UNKNOWN;
                f64 retryAt = 0.0;              // on the default clock: the read failed; 0: it is an answer
            };

            struct wanted_clip {
                assets::asset_id id = {};
                u64 settingsHash = 0;
                u64 payloadHash = 0;
                std::string metaPath = "";      // in the database's file system
            };

            std::shared_ptr<reads> mReads;
            std::map<assets::asset_id, known_clip> mClips = {};
            std::vector<wanted_clip> mWanted = {};      // asked for this frame and not known
            bool mReading = false;

        public:
            clip_kinds();
            ~clip_kinds();

            clip_kinds(const clip_kinds &) = delete;
            clip_kinds &operator=(const clip_kinds &) = delete;

        public:
            /// <summary>
            /// Begins a frame of rows: takes what the last job read.
            /// </summary>
            void begin();

            /// <summary>
            /// The kind of the clip 'id', whose record has these hashes. After a change it stays the last one until
            /// the new one is read.
            /// </summary>
            [[nodiscard]] clip_kind_shown kind_of(
              editor_context &context,
              const assets::asset_id &id,
              u64 settingsHash,
              u64 payloadHash
            );

            /// <summary>
            /// Ends the frame: starts a job for the clips asked for that are not known, while none runs.
            /// </summary>
            void end(editor_context &context);
    };
}
