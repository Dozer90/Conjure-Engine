#pragma once

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO

#include "editor/ui/panels/sound_preview.h"

#include "conjure/editor/kit/layout.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/types.h"

#include <memory>
#include <string_view>

namespace conjure::editor::ui {

    // One read per import. A covered tab can keep listening, but it still observes
    // a change of file or a close, even without drawing another frame.
    class sound_tab {
        private:
            struct answer;
            std::shared_ptr<answer> mRead = {};
            sound_player mPlayer = {};
            u64 mRevision = 0;
            u64 mAttempt = 0;
            u64 mHash = 0;
            std::string_view mReason = {};
            bool mReady = false;
            bool mPlayFailed = false;

        public:
            sound_tab() = default;
            ~sound_tab();
            sound_tab(const sound_tab &) = delete;
            sound_tab &operator=(const sound_tab &) = delete;

            void update(editor_context &context, assets::asset_id id);
            [[nodiscard]] kit::rect draw(
              editor_context &context, kit::rect body, const assets::asset_record &file, u64 attempt
            );

        private:
            void clear();
            void request(editor_context &context, assets::asset_id id);
            void toolbar(editor_context &context, kit::rect area);
            void waveform(kit::rect area);
    };
}

#endif
