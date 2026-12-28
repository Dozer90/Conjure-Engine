#include "editor/ui/project_icon.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/ui/editor_icon.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/log.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/core/image.h"
    #include "conjure/core/result.h"
    #include "conjure/renderer/imgui_renderer.h"
    #include "conjure/renderer/renderer.h"
    #include "conjure/renderer/texture_asset.h"
#endif

#include <optional>
#include <vector>

namespace conjure::editor::ui {

    project_icon_look project_icon::show(editor_context &context, std::string_view path, u32 side) {
        project_icon_look look = {};
        // Without a chosen picture the last one read is let go by the frame's limits, as a tile's is.
        mPictures.begin(context, side);
        if (path.empty()) {
            look.texture = show_own(context);
        } else if (const assets::asset_database *database = context.asset_database(); database != nullptr) {
            const std::optional<assets::asset_id> id = database->find_by_path(path);
            const std::optional<assets::asset_record> record = id.has_value() ? database->find(*id) : std::nullopt;
            look.missing = !record.has_value() || record->status == assets::asset_record_status::MISSING_SOURCE;
            if (!look.missing) {
                look.texture = mPictures.show(context, *id, record->payloadHash);
            }
        }
        mPictures.end(context);
        return look;
    }

    u64 project_icon::show_own(editor_context &context) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        // An id no asset has: "Conjure's icon" as two numbers.
        constexpr assets::asset_id OWN_ID(0x636f6e6a75726569ull, 0x636f6e2d6f776e31ull);
        renderer::renderer *instance = context.renderer();
        renderer::imgui_renderer *backend = instance != nullptr ? instance->imgui() : nullptr;
        if (backend == nullptr) {
            return 0;
        }
        if (backend != mBackend || (mOwnTexture != 0 && instance->find_texture(OWN_ID) != mOwn)) {
            // Another renderer (an engine restart): what the last one held went with it.
            mBackend = backend;
            mOwn = {};
            mOwnTexture = 0;
            mOwnFailed = false;
        }
        if (mOwnTexture == 0 && !mOwnFailed) {
            mOwnFailed = true;
            const core::result<std::vector<core::image>> images = editor_icon_images();
            if (!images.has_value() || images.value().empty()) {
                CONJURE_LOG_WARN(LOG_EDITOR, "Conjure's own icon can't be shown.");
                return 0;
            }
            // The largest, with mips for the small sizes.
            const core::result<renderer::texture_asset> picture =
              renderer::texture_asset::from_image(images.value().back(), renderer::texture_colour_space::SRGB);
            if (!picture.has_value()) {
                CONJURE_LOG_WARN(LOG_EDITOR, "Conjure's own icon can't be shown. {}", picture.get_error().message());
                return 0;
            }
            mOwn = instance->upload_texture(OWN_ID, picture.value());
            if (mOwn.is_valid()) {
                mOwnTexture = backend->register_texture(mOwn);
                mOwnFailed = false;
            }
        }
        return mOwnTexture != 0 && instance->is_texture_ready(mOwn) ? mOwnTexture : 0;
#else
        (void) context;
        return 0;
#endif
    }
}
