#pragma once

#include "text/glyph_rasteriser.h"

#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <span>
#include <vector>

// A deterministic stand-in for the FreeType component behind the text module's rasteriser interface
// (text/glyph_rasteriser.h): every glyph is a box whose size follows the pixel size and whose inside pattern follows
// the glyph, the subpixel phase and the font program's bytes, so a face made from another program draws other pixels.
// It counts its contexts and faces and notices two threads using one context at once.
//
//   conjure::text::testing::scoped_fake_rasteriser fake = {};
//   ... glyph_pool lookups and rasterise() ...
//   CHECK(fake.counters().concurrentUses == 0);

namespace conjure::text::testing {

    /// <summary>
    /// Glyphs the fake treats specially: one with no ink, one it refuses.
    /// </summary>
    inline constexpr u16 FAKE_EMPTY_GLYPH = 1;
    inline constexpr u16 FAKE_REFUSED_GLYPH = 2;

    struct fake_rasteriser_counters;
    using fake_measure_gate = std::function<bool(const fake_rasteriser_counters &)>;
    using fake_render_observer = std::function<void(u16 glyph, std::span<const u8> pixels)>;

    /// <summary>
    /// What the fake has made and done, across every context.
    /// </summary>
    struct fake_rasteriser_counters {
        std::atomic<u32> contextsCreated = 0;
        std::atomic<u32> contextsLive = 0;
        std::atomic<u32> facesCreated = 0;
        std::atomic<u32> facesLive = 0;
        std::atomic<u32> glyphsRendered = 0;
        std::atomic<u32> concurrentUses = 0;    // a context entered while another thread was inside it
        // Set before the first request. Runs inside the context's busy guard. False refuses the glyph before
        // the pool touches scratch, so a timed-out rendezvous cannot send two threads into a shared buffer.
        fake_measure_gate measureGate = {};
        // Set before the first request too: the work every image is measured to take (glyph_image_info::work).
        u64 workPerImage = 0;
        // Observes the pool's destination before glyphsRendered publishes completion. The span is borrowed.
        fake_render_observer renderObserver = {};
    };

    /// <summary>
    /// The image the fake gives a glyph: about half the size wide (plus glyph % 3) and three quarters high.
    /// </summary>
    [[nodiscard]] detail::glyph_image_info fake_glyph_image(const detail::glyph_raster_request &request);

    /// <summary>
    /// The pixels the fake renders for a glyph of a font program, rows top first.
    /// </summary>
    [[nodiscard]] std::vector<u8> fake_glyph_pixels(
      std::span<const std::byte> program,
      const detail::glyph_raster_request &request
    );

    /// <summary>
    /// The image and the pixels the fake gives a glyph's distance field: that of its coverage box.
    /// </summary>
    [[nodiscard]] detail::glyph_image_info fake_sdf_image(const detail::glyph_sdf_request &request);
    [[nodiscard]] std::vector<u8> fake_sdf_pixels(const detail::glyph_sdf_request &request);

    class fake_glyph_rasteriser final : public detail::glyph_rasteriser {
        private:
            std::shared_ptr<fake_rasteriser_counters> mCounters = {};

        public:
            fake_glyph_rasteriser();
            explicit fake_glyph_rasteriser(
              fake_measure_gate gate,
              fake_render_observer observer = {},
              u64 workPerImage = 0
            );
            ~fake_glyph_rasteriser() override;

        public:
            [[nodiscard]] const fake_rasteriser_counters &counters() const noexcept;

            [[nodiscard]] core::result<std::unique_ptr<detail::glyph_rasteriser_context>> create_context() override;
    };

    /// <summary>
    /// Installs a fake rasteriser for its lifetime and uninstalls it at the end, so no case leaks it into the next.
    /// </summary>
    class scoped_fake_rasteriser {
        private:
            std::shared_ptr<fake_glyph_rasteriser> mRasteriser = {};

        public:
            scoped_fake_rasteriser();
            explicit scoped_fake_rasteriser(fake_measure_gate gate, fake_render_observer observer = {});
            ~scoped_fake_rasteriser();

            scoped_fake_rasteriser(const scoped_fake_rasteriser &) = delete;
            scoped_fake_rasteriser &operator=(const scoped_fake_rasteriser &) = delete;
            scoped_fake_rasteriser(scoped_fake_rasteriser &&) = delete;
            scoped_fake_rasteriser &operator=(scoped_fake_rasteriser &&) = delete;

        public:
            [[nodiscard]] const fake_rasteriser_counters &counters() const noexcept;
    };
}
