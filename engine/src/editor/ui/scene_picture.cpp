#include "editor/ui/scene_picture.h"

#include "editor/core/scene_view.h"
#include "editor/ui/ui_common.h"

#include "conjure/editor/kit/input.h"
#include "conjure/editor/log_category.h"

#include "conjure/core/log.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/imgui_renderer.h"
    #include "conjure/renderer/render_scene.h"
    #include "conjure/renderer/renderer.h"
    #include "conjure/rhi/texture_format.h"
#endif

#include <algorithm>
#include <cmath>
#include <format>

namespace conjure::editor::ui {

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    namespace {
        [[nodiscard]] rhi::texture_format scene_picture_colour_format(picture_format format) noexcept {
            switch (format) {
                case picture_format::RGBA8_SRGB:
                    return rhi::texture_format::RGBA8_SRGB;
                case picture_format::RGBA8_UNORM:
                    return rhi::texture_format::RGBA8_UNORM;
            }
            return rhi::texture_format::RGBA8_SRGB;
        }
    }
#endif

    scene_picture::scene_picture(std::string_view name, picture_format format) :
        mView(std::make_unique<scene_view>()),
        mName(name),
        mFormat(format) {}

    scene_picture::~scene_picture() {
        // The texture id first: it names the target's colour texture, which goes with the scene view.
        unregister_texture();
    }

    void scene_picture::set_rectangle(const math::vec2 &origin, const math::vec2 &size, math::uvec2 targetPixels) {
        mOrigin = origin;
        mSize = math::vec2(std::max(size.x, 1.0f), std::max(size.y, 1.0f));
        mPixels = targetPixels.x > 0 && targetPixels.y > 0 ? targetPixels : pixels_of(mSize);
        mHasRectangle = true;
    }

    math::uvec2 scene_picture::pixels_of(const math::vec2 &size) {
        // The target is as large as the rectangle is on screen: ImGui lays out in logical units, the framebuffer
        // scale turns them into pixels.
        const math::vec2 scale = kit::framebuffer_scale();
        return math::uvec2(
          static_cast<u32>(std::max(std::lround(size.x * scale.x), 1L)),
          static_cast<u32>(std::max(std::lround(size.y * scale.y), 1L))
        );
    }

    bool scene_picture::render(renderer::renderer *instance, const renderer::render_view &view) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (!prepare(instance, has_flag(view.flags, renderer::view_flags::KEEP_COVERAGE_ALPHA))) {
            return false;
        }
        mView->submit(view);
        ++mViewsSubmitted;
        return true;
#else
        (void) instance;
        (void) view;
        return false;
#endif
    }

    bool scene_picture::prepare(renderer::renderer *instance, bool premultiplied) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (instance == nullptr || !mHasRectangle) {
            return false;
        }
        // The target follows the last rectangle every frame, also while a splitter is dragged. A resize waits for
        // the GPU, but only in a frame whose size changed (ensure keeps a target of the right size).
        const core::result<void> sized = mView->ensure(*instance, mPixels, scene_picture_colour_format(mFormat));
        if (!sized.has_value()) {
            if (!mFailureLogged) {
                mFailureLogged = true;
                CONJURE_LOG_WARN(
                  LOG_EDITOR, "{}",
                  support::failure_text(
                    std::format("Couldn't show the {} picture at {} × {}.", mName, mPixels.x, mPixels.y),
                    sized.get_error().message()
                  )
                );
            }
            return false;
        }
        mFailureLogged = false;
        // The colour texture's id survives a resize, so one registration lasts until the target is made again or
        // the ImGui renderer or the way the view stores alpha changes.
        renderer::imgui_renderer *backend = instance->imgui();
        const u64 colour = mView->colour_texture().to_u64();
        const bool changed = mTextureOwner != backend || mRegisteredColour != colour || mPremultiplied != premultiplied;
        if (backend != nullptr && (mTexture == 0 || changed)) {
            if (mTexture != 0 && mTextureOwner == backend) {
                backend->unregister_texture(mTexture);
            }
            mTexture = backend->register_texture(mView->colour_texture(), premultiplied);
            mPremultiplied = premultiplied;
            mTextureOwner = backend;
            mRegisteredColour = colour;
        }
        return true;
#else
        (void) instance;
        (void) premultiplied;
        return false;
#endif
    }

    u64 scene_picture::shown_texture() const noexcept {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (!mHasRectangle || mTexture == 0 || !mView->is_valid()) {
            return 0;
        }
        // Registered with another renderer's ImGui renderer (the engine restarted, or the target moved to a renderer
        // without one): that id names nothing in the ImGui renderer that draws this frame.
        renderer::renderer *owner = mView->owner();
        if (owner == nullptr || owner->imgui() != mTextureOwner) {
            return 0;
        }
        // A target made again has a new colour texture, which render() registers before it is shown.
        if (mRegisteredColour != mView->colour_texture().to_u64()) {
            return 0;
        }
        return mTexture;
#else
        return 0;
#endif
    }

    bool scene_picture::has_target() const noexcept {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        return mView->is_valid();
#else
        return false;
#endif
    }

    math::uvec2 scene_picture::target_size() const noexcept {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        return mView->size();
#else
        return math::uvec2(0, 0);
#endif
    }

    u64 scene_picture::target_id() const noexcept {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        return mView->is_valid() ? mView->target().to_u64() : 0;
#else
        return 0;
#endif
    }

    void scene_picture::unregister_texture() noexcept {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        renderer::renderer *owner = mView->owner();
        if (mTexture != 0 && owner != nullptr && owner->imgui() == mTextureOwner) {
            owner->imgui()->unregister_texture(mTexture);
        }
#endif
        mTexture = 0;
        mTextureOwner = nullptr;
        mRegisteredColour = 0;
    }
}
