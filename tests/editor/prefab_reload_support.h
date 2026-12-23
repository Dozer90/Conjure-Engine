#pragma once

#include "editor_test_support.h"

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_ref.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"

#include <string>

namespace editor_test {

    /// <summary>
    /// A placed prefab with a non-trivial module component. Keep it resident through a failed reread and
    /// restore just the cooked blob, without issuing editor commands or changing the scene revision (#376).
    /// </summary>
    struct reload_prefab {
        std::string root = {};
        conjure::core::uuid id = {};

        explicit reload_prefab(headless_editor &editor);

        /// <summary>
        /// Release the prefab's string value and start a reread of the intact cooked blob.
        /// </summary>
        void begin_rebuild();

        /// <summary>
        /// Finish the reread and check the version and component values were replaced.
        /// </summary>
        void finish_rebuild();

        /// <summary>
        /// Remove the cooked blob and release the prefab's string value, starting the reread.
        /// </summary>
        void strip();

        /// <summary>
        /// Finish the failed read and verify the same incomplete copy is still published.
        /// </summary>
        void fail_read();

        /// <summary>
        /// Put back the original blob and publish a complete replacement.
        /// </summary>
        void repair();

        private:
            conjure::assets::asset_manager &mManager;
            const conjure::assets::asset_cache &mCache;
            conjure::assets::asset_handle mHandle = {};
            conjure::assets::cooked_blob mOriginal = {};
            conjure::u16 mLabel = 0;
            conjure::u32 mVersion = 0;
    };
}
