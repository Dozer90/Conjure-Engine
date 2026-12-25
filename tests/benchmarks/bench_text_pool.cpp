// The DYNAMIC glyph pool with the real rasteriser (docs/design/19_ui_system.md 12.1.8, 12.1.9): the conjure_freetype
// component of this build draws the glyphs of a synthetic font of 3,000 inked boxes, since the tree holds no CJK font.
// A box costs FreeType less than a CJK outline, so these figures measure the pool, the jobs and the packing more than
// the outlines. The work of every measured frame is counted afterwards: a frame that found its glyphs cached fails.

#include "conjure/testing/doctest.h"
#include "conjure/testing/truetype_builder.h"

#include "conjure/bench/benchmark.h"
#include "conjure/core/dynamic_library.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/text/glyph_pool.h"
#include "conjure/text/opentype_font.h"
#include "conjure/text/register.h"
#include "conjure/text/text_layout.h"
#include "text/font_family_data.h"

#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::bench;

namespace {

    constexpr u32 TEXT_POOL_GLYPHS = 3'000;
    constexpr u32 TEXT_POOL_WORKERS = 8;

    /// <summary>
    /// The component installed as the process's rasteriser and a DYNAMIC family of TEXT_POOL_GLYPHS boxes. Declared
    /// before any pool, so the pool lets go of the rasteriser before its library unloads.
    /// </summary>
    class text_pool_fixture {
        private:
            // The font builder checks its options with REQUIRE, and this program runs no test case: without a context
            // to report to, doctest reads through a null pointer even when the check holds.
            doctest::Context mAsserts{};
            core::dynamic_library mLibrary = {};
            bool mInstalled = false;

        public:
            text::font_family family = {};
            u16 firstGlyph = 0;
            std::string failure = {};       // why initialise() failed

        public:
            text_pool_fixture() {
                mAsserts.setAsDefaultForAssertsOutOfTestCases();
            }

            ~text_pool_fixture() {
                if (mInstalled) {
                    text::uninstall_glyph_rasteriser();
                }
            }

            text_pool_fixture(const text_pool_fixture &) = delete;
            text_pool_fixture &operator=(const text_pool_fixture &) = delete;

        public:
            [[nodiscard]] bool initialise() {
                core::result<core::dynamic_library> library =
                  core::dynamic_library::load(CONJURE_BENCH_FREETYPE_COMPONENT);
                if (!library.has_value()) {
                    failure = "conjure_freetype did not load: " + library.get_error().to_string();
                    return false;
                }
                mLibrary = std::move(library).value();
                const core::result<void> installed = text::install_freetype_component(mLibrary);
                if (!installed.has_value()) {
                    failure = "conjure_freetype was refused: " + installed.get_error().to_string();
                    return false;
                }
                mInstalled = true;

                testing::ligature_font_options options = {};
                options.extraGlyphs = static_cast<u16>(TEXT_POOL_GLYPHS);
                options.extraGlyphsInked = true;
                firstGlyph = testing::glyph_id(testing::ligature_glyph::COUNT);
                std::vector<std::byte> program = testing::make_ligature_font(options);
                const core::result<text::opentype_font> font = text::opentype_font::parse(program);
                if (!font.has_value()) {
                    failure = "the synthetic font was refused: " + font.get_error().to_string();
                    return false;
                }
                const auto data = std::make_shared<text::detail::font_family_data>();
                data->identity = text::detail::next_font_family_identity();
                data->head.familyName = "Synthetic CJK";
                text::detail::font_face_data &face = data->faces[0];
                face.unitsPerEm = font.value().metrics().unitsPerEm;
                face.advances.assign(font.value().glyph_count(), face.unitsPerEm);
                face.program = std::move(program);
                family = text::font_family(data);
                return true;
            }

            // The nth glyph of the text, which starts over after the last.
            [[nodiscard]] text::glyph_key key(u32 position, u16 sizePx, u8 phase = 0) const noexcept {
                text::glyph_key key = {};
                key.family = family.identity();
                key.sizeQuarterPx = static_cast<u16>(sizePx * 4);
                key.glyph = static_cast<u16>(firstGlyph + position % TEXT_POOL_GLYPHS);
                key.phase = phase;
                return key;
            }
    };
}

CONJURE_BENCHMARK(text.dynamic_rasterise_200_cold) {
    // Each frame draws the next 200 of 12,000 images: every glyph at 16 px in each of its subpixel phases. The two
    // pages hold fewer than half of them, so an image is gone long before its turn comes again.
    constexpr u32 GLYPHS_PER_FRAME = 200;
    constexpr u16 SIZE_PX = 16;
    context.set_default_job_thread_count(TEXT_POOL_WORKERS);
    text_pool_fixture fixture = {};
    if (!fixture.initialise()) {
        context.fail(fixture.failure);
        return;
    }
    text::glyph_pool_desc desc = {};
    desc.pages = 2;
    text::glyph_pool pool(desc);
    core::jobs::job_system &jobs = context.jobs();

    u32 position = 0;
    u64 frames = 0;
    auto frame = [&]() {
        pool.begin_frame();
        for (u32 glyph = 0; glyph < GLYPHS_PER_FRAME; ++glyph) {
            const u8 phase = static_cast<u8>(position / TEXT_POOL_GLYPHS % text::GLYPH_SUBPIXEL_PHASES);
            static_cast<void>(pool.lookup(fixture.family, fixture.key(position, SIZE_PX, phase)));
            ++position;
        }
        pool.rasterise(&jobs);
        ++frames;
    };
    // The contexts and faces of the workers, and both pages.
    for (u32 warm = 0; warm < TEXT_POOL_GLYPHS * text::GLYPH_SUBPIXEL_PHASES / GLYPHS_PER_FRAME; ++warm) {
        frame();
    }
    context.set_items(GLYPHS_PER_FRAME);
    context.measure(frame);
    if (pool.stats().glyphsRasterised != frames * GLYPHS_PER_FRAME) {
        context.fail("a frame did not rasterise each of its 200 glyphs");
    } else if (pool.stats().fullPoolTofu != 0 || pool.page_count() != desc.pages) {
        context.fail("the glyphs of a frame did not fit the pool");
    }
}

CONJURE_BENCHMARK(text.dynamic_pool_cjk_scroll) {
    // A page of text of 800 glyphs that scrolls by a line of 40 each frame, at a size where the pool's 16 pages hold
    // fewer than the 3,000 the text goes through: each frame finds 760 glyphs cached and rasterises 40, and every few
    // frames a page is evicted.
    constexpr u32 GLYPHS_SHOWN = 800;
    constexpr u32 GLYPHS_PER_LINE = 40;
    constexpr u16 SIZE_PX = 80;
    context.set_default_job_thread_count(TEXT_POOL_WORKERS);
    text_pool_fixture fixture = {};
    if (!fixture.initialise()) {
        context.fail(fixture.failure);
        return;
    }
    text::glyph_pool pool = {};
    core::jobs::job_system &jobs = context.jobs();

    u32 top = 0;
    u64 frames = 0;
    auto frame = [&]() {
        pool.begin_frame();
        for (u32 glyph = 0; glyph < GLYPHS_SHOWN; ++glyph) {
            static_cast<void>(pool.lookup(fixture.family, fixture.key(top + glyph, SIZE_PX)));
        }
        pool.rasterise(&jobs);
        top += GLYPHS_PER_LINE;
        ++frames;
    };
    for (u32 warm = 0; warm < TEXT_POOL_GLYPHS / GLYPHS_PER_LINE; ++warm) {
        frame();
    }
    context.set_items(GLYPHS_SHOWN);
    context.measure(frame);
    if (pool.stats().glyphsRasterised != GLYPHS_SHOWN + (frames - 1) * GLYPHS_PER_LINE) {
        context.fail("a frame did not rasterise exactly the line that scrolled in");
    } else if (pool.stats().pageEvictions == 0 || pool.page_count() != text::DEFAULT_GLYPH_POOL_PAGES) {
        context.fail("the text did not go through a full pool of 16 pages");
    }
}
