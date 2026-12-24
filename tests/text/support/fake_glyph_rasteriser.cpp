#include "fake_glyph_rasteriser.h"

#include "conjure/core/error.h"
#include "conjure/core/hash.h"

#include <algorithm>
#include <cmath>
#include <utility>

// The fake rasteriser (fake_glyph_rasteriser.h). A face hashes its whole program when it is made and reads one byte of
// it per glyph it renders, so a face that outlives its program's bytes reads freed memory where the sanitizers see it.

namespace conjure::text::testing {

    namespace {

        // Marks a context busy while a call runs in it; a second thread entering meanwhile is counted.
        class fake_context_use {
            private:
                std::atomic<bool> *mBusy = nullptr;

            public:
                fake_context_use(std::atomic<bool> &busy, fake_rasteriser_counters &counters) noexcept :
                    mBusy(&busy) {
                    if (busy.exchange(true)) {
                        ++counters.concurrentUses;
                    }
                }

                ~fake_context_use() {
                    mBusy->store(false);
                }

                fake_context_use(const fake_context_use &) = delete;
                fake_context_use &operator=(const fake_context_use &) = delete;
                fake_context_use(fake_context_use &&) = delete;
                fake_context_use &operator=(fake_context_use &&) = delete;
        };

        [[nodiscard]] u32 fake_program_seed(std::span<const std::byte> program) noexcept {
            return static_cast<u32>(core::hash::fnv1a64(program) & 0xFFFFFFFFu);
        }

        [[nodiscard]] u32 fake_phase_of(const detail::glyph_raster_request &request) noexcept {
            return static_cast<u32>(std::lround(request.offsetX * 4.0f));
        }

        [[nodiscard]] std::vector<u8> fake_pixels(
          u32 seed,
          u8 programByte,
          const detail::glyph_raster_request &request
        ) {
            const detail::glyph_image_info image = fake_glyph_image(request);
            std::vector<u8> pixels(static_cast<usize>(image.width) * image.height, u8{0});
            const u32 phase = fake_phase_of(request);
            const u32 glyph = request.glyph;
            for (u32 y = 0; y < image.height; ++y) {
                for (u32 x = 0; x < image.width; ++x) {
                    const bool border = x == 0 || y == 0 || x + 1 == image.width || y + 1 == image.height;
                    const u32 inside = (seed + programByte + glyph * 7u + x * 3u + y * 5u + phase * 11u) & 0x7Fu;
                    const usize at = static_cast<usize>(y) * image.width + x;
                    pixels[at] = border ? u8{255} : static_cast<u8>(inside | 0x40u);
                }
            }
            return pixels;
        }

        [[nodiscard]] u8 fake_program_byte(std::span<const std::byte> program, u16 glyph) noexcept {
            if (program.empty()) {
                return 0;
            }
            return static_cast<u8>(program[(static_cast<usize>(glyph) * 31u) % program.size()]);
        }

        class fake_face final : public detail::glyph_face {
            private:
                std::shared_ptr<fake_rasteriser_counters> mCounters = {};
                std::atomic<bool> *mBusy = nullptr;
                std::span<const std::byte> mProgram = {};
                u32 mSeed = 0;

            public:
                fake_face(
                  std::shared_ptr<fake_rasteriser_counters> counters,
                  std::atomic<bool> &busy,
                  std::span<const std::byte> program
                ) :
                    mCounters(std::move(counters)),
                    mBusy(&busy),
                    mProgram(program),
                    mSeed(fake_program_seed(program)) {
                    ++mCounters->facesCreated;
                    ++mCounters->facesLive;
                }

                ~fake_face() override {
                    --mCounters->facesLive;
                }

            public:
                core::result<detail::glyph_image_info> measure(const detail::glyph_raster_request &request) override {
                    const fake_context_use use(*mBusy, *mCounters);
                    CONJURE_TRY(admit(request.glyph));
                    detail::glyph_image_info image = fake_glyph_image(request);
                    image.work = mCounters->workPerImage;
                    return image;
                }

                core::result<detail::glyph_image_info> measure_sdf(const detail::glyph_sdf_request &request) override {
                    const fake_context_use use(*mBusy, *mCounters);
                    CONJURE_TRY(admit(request.glyph));
                    detail::glyph_image_info image = fake_sdf_image(request);
                    image.work = mCounters->workPerImage;
                    return image;
                }

                core::result<void> render(const detail::glyph_raster_request &request, std::span<u8> pixels) override {
                    const fake_context_use use(*mBusy, *mCounters);
                    const u8 programByte = fake_program_byte(mProgram, request.glyph);
                    return deliver(request.glyph, fake_pixels(mSeed, programByte, request), pixels);
                }

                core::result<void> render_sdf(const detail::glyph_sdf_request &request, std::span<u8> pixels) override {
                    const fake_context_use use(*mBusy, *mCounters);
                    return deliver(request.glyph, fake_sdf_pixels(request), pixels);
                }

            private:
                // Refuses a glyph the fake refuses, or every glyph while the gate is shut.
                [[nodiscard]] core::result<void> admit(u16 glyph) const {
                    if (mCounters->measureGate && !mCounters->measureGate(*mCounters)) {
                        return core::error(core::error_code::INVALID_ARGUMENT, "the fake's measure gate timed out");
                    }
                    if (glyph == FAKE_REFUSED_GLYPH) {
                        return core::error(core::error_code::INVALID_ARGUMENT, "the fake refuses this glyph");
                    }
                    return {};
                }

                [[nodiscard]] core::result<void> deliver(
                  u16 glyph,
                  const std::vector<u8> &drawn,
                  std::span<u8> pixels
                ) const {
                    if (drawn.size() != pixels.size()) {
                        return core::error(core::error_code::INVALID_ARGUMENT, "the buffer does not match the image");
                    }
                    std::copy(drawn.begin(), drawn.end(), pixels.begin());
                    if (mCounters->renderObserver) {
                        mCounters->renderObserver(glyph, pixels);
                    }
                    ++mCounters->glyphsRendered;
                    return {};
                }
        };

        class fake_context final : public detail::glyph_rasteriser_context {
            private:
                std::shared_ptr<fake_rasteriser_counters> mCounters = {};
                std::atomic<bool> mBusy = false;

            public:
                explicit fake_context(std::shared_ptr<fake_rasteriser_counters> counters) :
                    mCounters(std::move(counters)) {
                    ++mCounters->contextsCreated;
                    ++mCounters->contextsLive;
                }

                ~fake_context() override {
                    --mCounters->contextsLive;
                }

            public:
                core::result<std::unique_ptr<detail::glyph_face>> create_face(
                  std::span<const std::byte> program
                ) override {
                    const fake_context_use use(mBusy, *mCounters);
                    if (program.empty()) {
                        return core::error(core::error_code::INVALID_ARGUMENT, "the fake needs a font program");
                    }
                    return std::unique_ptr<detail::glyph_face>(std::make_unique<fake_face>(mCounters, mBusy, program));
                }
        };
    }

    detail::glyph_image_info fake_glyph_image(const detail::glyph_raster_request &request) {
        if (request.glyph == FAKE_EMPTY_GLYPH) {
            return {};
        }
        detail::glyph_image_info image = {};
        const f32 widthPx = std::max(1.0f, std::floor(request.sizePx * 0.5f)) + static_cast<f32>(request.glyph % 3u);
        image.width = static_cast<u16>(widthPx);
        image.height = static_cast<u16>(std::max(1.0f, std::floor(request.sizePx * 0.75f)));
        image.bearingX = 1;
        image.bearingY = static_cast<i16>(image.height - 1);
        return image;
    }

    std::vector<u8> fake_glyph_pixels(std::span<const std::byte> program, const detail::glyph_raster_request &request) {
        return fake_pixels(fake_program_seed(program), fake_program_byte(program, request.glyph), request);
    }

    detail::glyph_image_info fake_sdf_image(const detail::glyph_sdf_request &request) {
        detail::glyph_raster_request box = {};
        box.glyph = request.glyph;
        box.sizePx = request.emPx;
        detail::glyph_image_info image = fake_glyph_image(box);
        if (image.width != 0) {
            image.width = static_cast<u16>(image.width + 2 * request.spreadPx);
            image.height = static_cast<u16>(image.height + 2 * request.spreadPx);
            image.bearingX = static_cast<i16>(image.bearingX - static_cast<i32>(request.spreadPx));
            image.bearingY = static_cast<i16>(image.bearingY + static_cast<i32>(request.spreadPx));
        }
        return image;
    }

    std::vector<u8> fake_sdf_pixels(const detail::glyph_sdf_request &request) {
        const detail::glyph_image_info image = fake_sdf_image(request);
        std::vector<u8> pixels(static_cast<usize>(image.width) * image.height, u8{0});
        const f32 spread = static_cast<f32>(request.spreadPx);
        for (u32 y = 0; y < image.height; ++y) {
            for (u32 x = 0; x < image.width; ++x) {
                // How far the pixel's centre lies past the nearer of the box's two edges, each way: negative inside.
                const f32 centreX = static_cast<f32>(x) + 0.5f;
                const f32 centreY = static_cast<f32>(y) + 0.5f;
                const f32 pastX = std::max(spread - centreX, centreX - (static_cast<f32>(image.width) - spread));
                const f32 pastY = std::max(spread - centreY, centreY - (static_cast<f32>(image.height) - spread));
                const f32 outside = std::hypot(std::max(pastX, 0.0f), std::max(pastY, 0.0f));
                const f32 inside = std::min(std::max(pastX, pastY), 0.0f);
                const f32 value = 128.0f - (outside + inside) * 128.0f / spread;
                pixels[static_cast<usize>(y) * image.width + x] =
                  static_cast<u8>(std::lround(std::clamp(value, 0.0f, 255.0f)));
            }
        }
        return pixels;
    }

    fake_glyph_rasteriser::fake_glyph_rasteriser() :
        fake_glyph_rasteriser(fake_measure_gate{}) {}

    fake_glyph_rasteriser::fake_glyph_rasteriser(
      fake_measure_gate gate,
      fake_render_observer observer,
      u64 workPerImage
    ) :
        mCounters(std::make_shared<fake_rasteriser_counters>()) {
        mCounters->measureGate = std::move(gate);
        mCounters->workPerImage = workPerImage;
        mCounters->renderObserver = std::move(observer);
    }

    fake_glyph_rasteriser::~fake_glyph_rasteriser() = default;

    const fake_rasteriser_counters &fake_glyph_rasteriser::counters() const noexcept {
        return *mCounters;
    }

    core::result<std::unique_ptr<detail::glyph_rasteriser_context>> fake_glyph_rasteriser::create_context() {
        return std::unique_ptr<detail::glyph_rasteriser_context>(std::make_unique<fake_context>(mCounters));
    }

    scoped_fake_rasteriser::scoped_fake_rasteriser() :
        scoped_fake_rasteriser(fake_measure_gate{}) {}

    scoped_fake_rasteriser::scoped_fake_rasteriser(fake_measure_gate gate, fake_render_observer observer) :
        mRasteriser(std::make_shared<fake_glyph_rasteriser>(std::move(gate), std::move(observer))) {
        detail::install_glyph_rasteriser(mRasteriser);
    }

    scoped_fake_rasteriser::~scoped_fake_rasteriser() {
        detail::install_glyph_rasteriser(nullptr);
    }

    const fake_rasteriser_counters &scoped_fake_rasteriser::counters() const noexcept {
        return mRasteriser->counters();
    }
}
