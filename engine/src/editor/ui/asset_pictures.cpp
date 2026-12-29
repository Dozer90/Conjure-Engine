#include "editor/ui/asset_pictures.h"
#include "editor/ui/cooked_files.h"

#include "conjure/editor/editor_context.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/assets/asset_database.h"
    #include "conjure/core/clock.h"
    #include "conjure/core/error.h"
    #include "conjure/core/jobs/job_system.h"
    #include "conjure/core/jobs/main_thread.h"
    #include "conjure/renderer/environment_asset.h"
    #include "conjure/renderer/imgui_renderer.h"
    #include "conjure/renderer/renderer.h"
    #include "conjure/renderer/renderer_error.h"
    #include "conjure/renderer/texture_asset.h"
#endif

#include <algorithm>
#include <cstddef>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace conjure::editor::ui {

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    namespace {
        // A read that failed for a reason that may pass (the file was just being written) is tried again after this.
        constexpr f64 PICTURE_RETRY_SECONDS = 1.0;

        // The picker shows one grid and the fields around it, not a whole folder.
        constexpr usize PICKER_PICTURES = 64;

        /// <summary>
        /// The most a picture read for 'side' can take: a square of up to twice the side, and a third more for its
        /// mips.
        /// </summary>
        [[nodiscard]] constexpr u64 most_bytes(u32 side) noexcept {
            const u64 texels = static_cast<u64>(side) * 2 * side * 2;
            return texels * 4 + texels * 4 / 3 + 4;
        }

        /// <summary>
        /// Reads a texture's picture out of its cooked file (open_cooked_file). UNSUPPORTED as well for one with
        /// nothing to see in it, which would show as an empty tile (is_transparent).
        /// </summary>
        [[nodiscard]] core::result<renderer::texture_asset> read_picture(
          const cooked_place &place,
          const assets::asset_id &id,
          u64 payloadHash,
          u32 side
        ) {
            // Even LOW jobs can run inline if the queue is full, or when draining it on the main thread.
            if (core::jobs::is_main_thread()) {
                return core::make_error(core::error_code::INVALID_STATE, "a picture needs a worker");
            }
            cooked_file cooked = {};
            CONJURE_TRY_ASSIGN(cooked, open_cooked_file(place, id, payloadHash));
            if (cooked.type == assets::asset_type_traits<renderer::environment_asset>::id()) {
                return renderer::environment_asset::read_preview(*cooked.file, cooked.payloadOffset, side);
            }
            renderer::texture_asset picture = {};
            CONJURE_TRY_ASSIGN(
              picture,
              renderer::texture_asset::read_preview(*cooked.file, cooked.payloadOffset, side)
            );
            if (is_transparent(picture)) {
                return core::make_error(core::error_code::UNSUPPORTED, "a transparent texture");
            }
            return picture;
        }
    }

    bool is_transparent(const renderer::texture_asset &picture) noexcept {
        const std::span<const renderer::texture_mip> levels = picture.mips();
        const std::vector<std::byte> &texels = levels.front().pixels;
        for (usize alpha = 3; alpha < texels.size(); alpha += 4) {
            if (texels[alpha] != std::byte{0}) {
                return false;
            }
        }
        return true;
    }

    struct asset_pictures::reads {
        struct finished {
            assets::asset_id id = {};
            u64 payloadHash = 0;
            u32 side = 0;
            std::optional<renderer::texture_asset> texture = std::nullopt;
            bool retry = false;                         // it failed for a reason that may pass
        };

        std::mutex mutex = {};
        std::vector<finished> done = {};                // guarded by mutex
    };
#else
    struct asset_pictures::reads {};
#endif

    assets::asset_id asset_pictures::picture_id(
      const assets::asset_id &id,
      picture_user user
    ) noexcept {
        constexpr u64 TILE_HIGH = 0x7069637475726521ull;
        constexpr u64 PROPERTIES_HIGH = 0x70726f7065727479ull;
        constexpr u64 PICKER_HIGH = 0x6669656c64706963ull;
        constexpr u64 PROJECT_ICON_HIGH = 0x70726f6a69636f6eull;
        constexpr u64 LOW = 0x9e3779b97f4a7c15ull;
        const u64 salt = user == picture_user::PICKER ? PICKER_HIGH :
          user == picture_user::PROPERTIES ? PROPERTIES_HIGH :
          user == picture_user::PROJECT_ICON ? PROJECT_ICON_HIGH : TILE_HIGH;
        return assets::asset_id(id.high() ^ salt, id.low() ^ LOW);
    }

    asset_pictures::asset_pictures(picture_user user) :
        mReads(std::make_shared<reads>()),
        mUser(user) {}

    // The textures stay with the renderer, which may be gone by now: a panel goes with its layer.
    asset_pictures::~asset_pictures() = default;

    usize asset_pictures::uploaded() const noexcept {
        return static_cast<usize>(std::count_if(mPictures.begin(), mPictures.end(), [](const auto &entry) {
            return entry.second.imguiTexture != 0;
        }));
    }

    void asset_pictures::begin(editor_context &context, u32 side) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        ++mFrame;
        mWanted.clear();
        renderer::renderer *instance = context.renderer();
        const void *backend = instance != nullptr ? instance->imgui() : nullptr;
        if (backend != mBackend) {
            // Another renderer (an engine restart): what the last one held went with it.
            mPictures.clear();
            mBytes = 0;
            mReads = std::make_shared<reads>();
            mReading = 0;
            mBackend = backend;
        }
        const u32 wantedSide = std::clamp(side, 1u, MAX_SIDE);
        if (wantedSide != mSide) {
            clear(context);
            mSide = wantedSide;
        }
        take_finished(context);
#else
        (void) context;
        (void) side;
#endif
    }

    u64 asset_pictures::show(editor_context &context, const assets::asset_id &id, u64 payloadHash) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (mBackend == nullptr || payloadHash == 0) {
            return 0;
        }
        picture &entry = mPictures[id];
        if (entry.imguiTexture != 0 &&
          context.renderer()->find_texture(picture_id(id, mUser)) != entry.texture) {
            // A new renderer at the old one's address: it never had this picture.
            mBytes -= entry.bytes;
            entry = picture{};
        }
        entry.lastShown = mFrame;
        if (entry.payloadHash != payloadHash && !entry.pending) {
            // New, or imported again since: the old picture shows until the new one is there.
            entry.payloadHash = payloadHash;
            entry.wanted = true;
            entry.retryAt = 0.0;
        } else if (entry.retryAt > 0.0 && core::default_clock().now_seconds() >= entry.retryAt) {
            entry.wanted = true;
            entry.retryAt = 0.0;
        }
        if (entry.wanted && !entry.pending) {
            mWanted.push_back(id);
        }
        if (entry.imguiTexture == 0) {
            return 0;
        }
        return context.renderer()->is_texture_ready(entry.texture) ? entry.imguiTexture : 0;
#else
        (void) context;
        (void) id;
        (void) payloadHash;
        return 0;
#endif
    }

    void asset_pictures::end(editor_context &context) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        core::jobs::job_system *jobs = context.engine_context().jobs;
        const assets::asset_database *database = context.asset_database();
        if (mWanted.empty() || jobs == nullptr || database == nullptr || database->cache() == nullptr) {
            return;
        }
        const std::optional<cooked_place> place = cooked_place_of(*database->cache());
        if (!place.has_value()) {
            return;
        }
        for (const assets::asset_id &id : mWanted) {
            if (mReading >= MAX_READS || !make_room(context, most_bytes(mSide) * (mReading + 1))) {
                return;
            }
            picture &entry = mPictures[id];
            if (entry.pending) {
                continue;   // A thumbnail and an open grid can ask for the same id in one frame.
            }
            entry.pending = true;
            entry.wanted = false;
            ++mReading;
            // LOW, as the panel's other job: a main-thread wait never runs it inside a frame.
            (void) jobs->schedule([shared = mReads, place = *place, id, hash = entry.payloadHash, side = mSide]() {
                core::result<renderer::texture_asset> read = read_picture(place, id, hash, side);
                reads::finished done = {.id = id, .payloadHash = hash, .side = side};
                if (read.has_value()) {
                    done.texture = std::move(read).value();
                } else {
                    const core::error &failure = read.get_error();
                    done.retry = !failure.is(core::error_code::UNSUPPORTED) &&
                      !failure.is(renderer::renderer_error::INVALID_ASSET);
                }
                const std::scoped_lock lock(shared->mutex);
                shared->done.push_back(std::move(done));
            }, core::jobs::job_priority::LOW);
        }
#else
        (void) context;
#endif
    }

    void asset_pictures::clear(editor_context &context) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        for (auto &[id, entry] : mPictures) {
            let_go(context, entry);
        }
        mPictures.clear();
        mWanted.clear();
        mBytes = 0;
#else
        (void) context;
#endif
    }

    void asset_pictures::take_finished(editor_context &context) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        std::vector<reads::finished> done = {};
        {
            const std::scoped_lock lock(mReads->mutex);
            done.swap(mReads->done);
        }
        mReading -= static_cast<u32>(done.size());
        for (reads::finished &read : done) {
            const auto found = mPictures.find(read.id);
            if (found == mPictures.end() || !found->second.pending || found->second.payloadHash != read.payloadHash) {
                continue;
            }
            picture &entry = found->second;
            entry.pending = false;
            if (read.side != mSide) {
                entry.wanted = true;
                continue;
            }
            if (!read.texture.has_value()) {
                if (read.retry) {
                    entry.retryAt = core::default_clock().now_seconds() + PICTURE_RETRY_SECONDS;
                } else {
                    // The asset as it is now has no picture: the icon, not the picture of what it was.
                    let_go(context, entry);
                }
                continue;
            }
            renderer::renderer *instance = context.renderer();
            if (instance == nullptr || instance->imgui() == nullptr) {
                continue;
            }
            u64 bytes = 0;
            for (const renderer::texture_mip &level : read.texture->mips()) {
                bytes += level.pixels.size();
            }
            // Under the id it has already when it was imported again: the renderer replaces the picture.
            entry.texture = instance->upload_texture(picture_id(read.id, mUser), *read.texture);
            if (!entry.texture.is_valid()) {
                continue;
            }
            if (entry.imguiTexture == 0) {
                entry.imguiTexture = instance->imgui()->register_texture(entry.texture);
            }
            mBytes = mBytes - entry.bytes + bytes;
            entry.bytes = bytes;
        }
#else
        (void) context;
#endif
    }

    void asset_pictures::let_go(editor_context &context, picture &entry) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        renderer::renderer *instance = context.renderer();
        if (entry.imguiTexture == 0 || instance == nullptr || instance->imgui() != mBackend || mBackend == nullptr) {
            return;
        }
        instance->imgui()->unregister_texture(entry.imguiTexture);
        instance->release_texture(entry.texture);
        mBytes -= entry.bytes;
        entry.imguiTexture = 0;
        entry.bytes = 0;
#else
        (void) context;
        (void) entry;
#endif
    }

    bool asset_pictures::make_room(editor_context &context, u64 bytes) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        const usize most = mUser == picture_user::PICKER ? PICKER_PICTURES : MAX_PICTURES;
        while (mBytes + bytes > MAX_BYTES || uploaded() + mReading >= most) {
            auto oldest = mPictures.end();
            for (auto entry = mPictures.begin(); entry != mPictures.end(); ++entry) {
                const picture &candidate = entry->second;
                if (candidate.imguiTexture == 0 || candidate.pending || candidate.lastShown == mFrame) {
                    continue;
                }
                if (oldest == mPictures.end() || candidate.lastShown < oldest->second.lastShown) {
                    oldest = entry;
                }
            }
            if (oldest == mPictures.end()) {
                return false;
            }
            let_go(context, oldest->second);
            mPictures.erase(oldest);
        }
        return true;
#else
        (void) context;
        (void) bytes;
        return false;
#endif
    }
}
