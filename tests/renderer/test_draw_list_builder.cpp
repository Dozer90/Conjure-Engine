#include "conjure/testing/doctest.h"

#include "conjure/testing/assert_capture.h"

#include "renderer/draw_list_builder.h"

#include "conjure/core/types.h"

#include <initializer_list>
#include <limits>
#include <span>
#include <vector>

// Draw lists (docs/design/02_renderer.md 2.8, 10 "test_draw_list_builder"): key layout, stable
// sort order, instanced batching of equal opaque runs, far-to-near blended order without batching.

using namespace conjure;
using namespace conjure::renderer;

namespace {

    [[nodiscard]] draw_item item(
      draw_variant variant,
      u32 material,
      u32 mesh,
      u32 submesh,
      u32 instance,
      bool doubleSided = false,
      u8 layer = 0
    ) {
        draw_item value = {};
        value.variant = variant;
        value.materialIndex = material;
        value.meshIndex = mesh;
        value.submesh = submesh;
        value.instanceIndex = instance;
        value.doubleSided = doubleSided;
        value.layer = layer;
        return value;
    }
}

TEST_SUITE("renderer/draw_list_builder") {

    TEST_CASE("draw_list_builder - only one-sided runs split by winding and blend order stays far first") {
        for (const draw_variant variant : {draw_variant::OPAQUE_SURFACE, draw_variant::MASKED, draw_variant::BLENDED}) {
            for (const bool doubleSided : {false, true}) {
                CAPTURE(static_cast<u32>(variant));
                CAPTURE(doubleSided);
                draw_list_builder builder = {};
                for (u32 index = 0; index < 4; ++index) {
                    draw_item part = item(variant, 1, 2, MAX_DRAW_KEY_SUBMESH - 1, index, doubleSided);
                    part.mirrored = index % 2 == 1;
                    builder.add(part, static_cast<f32>(index + 1), 5.0f);
                }
                builder.build();
                const auto batches = builder.batches();
                const auto items = builder.items();
                REQUIRE(items.size() == 4);
                for (const draw_item &part : items) {
                    CHECK(part.mirrored == (part.instanceIndex % 2 == 1));
                }
                if (variant == draw_variant::BLENDED) {
                    REQUIRE(batches.size() == 4);
                    for (u32 index = 0; index < 4; ++index) {
                        CHECK(items[index].instanceIndex == 3 - index);
                        CHECK(batches[index].mirrored == (!doubleSided && items[index].mirrored));
                    }
                } else if (doubleSided) {
                    REQUIRE(batches.size() == 1);
                    CHECK(batches[0].instanceCount == 4);
                    CHECK_FALSE(batches[0].mirrored);
                } else {
                    REQUIRE(batches.size() == 2);
                    CHECK_FALSE(batches[0].mirrored);
                    CHECK(batches[1].mirrored);
                    CHECK(batches[0].instanceCount == 2);
                    CHECK(batches[1].instanceCount == 2);
                    CHECK(items[0].instanceIndex == 0);
                    CHECK(items[1].instanceIndex == 2);
                    CHECK(items[2].instanceIndex == 1);
                    CHECK(items[3].instanceIndex == 3);
                }
            }
        }
    }

    TEST_CASE("opaque_key - orders by variant, material, mesh, submesh then depth bucket") {
        const u64 base = draw_list_builder::opaque_key(draw_variant::OPAQUE_SURFACE, 5, 5, 0, 0.0f);
        CHECK(
          draw_list_builder::opaque_key(
            draw_variant::MASKED,
            0,
            0,
            0,
            0.0f
          ) > draw_list_builder::opaque_key(draw_variant::OPAQUE_SURFACE, 0xFFFFF, 0xFFFFF, 15, 255.0f)
        );
        CHECK(
          draw_list_builder::opaque_key(
            draw_variant::OPAQUE_SURFACE,
            6,
            0,
            0,
            0.0f
          ) > draw_list_builder::opaque_key(draw_variant::OPAQUE_SURFACE, 5, 0xFFFFF, 15, 255.0f)
        );
        CHECK(
          draw_list_builder::opaque_key(
            draw_variant::OPAQUE_SURFACE,
            5,
            6,
            0,
            0.0f
          ) > draw_list_builder::opaque_key(draw_variant::OPAQUE_SURFACE, 5, 5, 15, 255.0f)
        );
        CHECK(
          draw_list_builder::opaque_key(
            draw_variant::OPAQUE_SURFACE,
            5,
            5,
            1,
            0.0f
          ) > draw_list_builder::opaque_key(draw_variant::OPAQUE_SURFACE, 5, 5, 0, 255.0f)
        );
        CHECK(draw_list_builder::opaque_key(draw_variant::OPAQUE_SURFACE, 5, 5, 0, 10.0f) > base);
        CHECK(
          draw_list_builder::opaque_key(
            draw_variant::OPAQUE_SURFACE,
            5,
            5,
            0,
            300.0f
          ) == draw_list_builder::opaque_key(draw_variant::OPAQUE_SURFACE, 5, 5, 0, 255.0f)
        );
        CHECK(draw_list_builder::opaque_key(draw_variant::OPAQUE_SURFACE, 5, 5, 0, -3.0f) == base);
        // The 22-bit fields wrap: index 2^22 collides with 0 (the renderer never issues that many).
        CHECK(
          draw_list_builder::opaque_key(
            draw_variant::OPAQUE_SURFACE,
            1u << 22,
            0,
            0,
            0.0f
          ) == draw_list_builder::opaque_key(draw_variant::OPAQUE_SURFACE, 0, 0, 0, 0.0f)
        );
    }

    TEST_CASE("blend_key - orders by layer, then far to near, then entity, above every opaque key") {
        const u64 opaqueMax = draw_list_builder::opaque_key(draw_variant::MASKED, 0xFFFFF, 0xFFFFF, 15, 255.0f);
        CHECK(draw_list_builder::blend_key(0, 0.0f, 0) > opaqueMax);
        CHECK(draw_list_builder::blend_key(1, 100.0f, 0) > draw_list_builder::blend_key(0, 0.0f, 0xFFFFFF));
        // Farther sorts lower (drawn first).
        CHECK(draw_list_builder::blend_key(0, 90.0f, 0) < draw_list_builder::blend_key(0, 10.0f, 0));
        CHECK(draw_list_builder::blend_key(0, 500.0f, 0) < draw_list_builder::blend_key(0, 100.0f, 0));
        CHECK(draw_list_builder::blend_key(0, 10.0f, 1) > draw_list_builder::blend_key(0, 10.0f, 0));
    }

    TEST_CASE("blend_key - tells neighbours a millimetre apart from each other and orders every depth") {
        // A millimetre at 100 m counts for more than any entity id.
        CHECK(draw_list_builder::blend_key(0, 100.001f, 0) < draw_list_builder::blend_key(0, 100.0f, 0xFFFFFF));
        CHECK(draw_list_builder::blend_key(0, 100.0f, 0) < draw_list_builder::blend_key(0, 99.999f, 0xFFFFFF));

        // Across each border between two exponents, from 2^-10 to 2^22 metres.
        f32 border = 1.0f / 1024.0f;
        for (i32 exponent = -9; exponent <= 21; ++exponent) {
            CAPTURE(exponent);
            border *= 2.0f;
            const u64 before = draw_list_builder::blend_key(0, border * 0.99999f, 0);
            const u64 at = draw_list_builder::blend_key(0, border, 0);
            const u64 after = draw_list_builder::blend_key(0, border * 1.00001f, 0);
            CHECK(after < at);
            CHECK(at < before);
        }

        // What is no distance ahead counts as the nearest, what is out of range as the nearest or the furthest.
        const u64 nearest = draw_list_builder::blend_key(0, 0.0f, 0);
        CHECK(draw_list_builder::blend_key(0, 0.002f, 0) < nearest);
        CHECK(draw_list_builder::blend_key(0, 0.0001f, 0) == nearest);
        CHECK(draw_list_builder::blend_key(0, -5.0f, 0) == nearest);
        CHECK(draw_list_builder::blend_key(0, std::numeric_limits<f32>::quiet_NaN(), 0) == nearest);
        const u64 furthest = draw_list_builder::blend_key(0, std::numeric_limits<f32>::infinity(), 0);
        CHECK(furthest < draw_list_builder::blend_key(0, 4000000.0f, 0));
        CHECK(draw_list_builder::blend_key(0, 1.0e30f, 0) == furthest);
        // No depth reaches into the layer's bits or the entity's.
        CHECK(furthest == draw_list_builder::blend_key(0, 0.0f, 0) - (u64{0xFFFFFF} << 24));
        CHECK(draw_list_builder::blend_key(0, 0.0f, 0xFFFFFF) < draw_list_builder::blend_key(1, 1.0e30f, 0));
    }

    TEST_CASE("draw_list_builder - blended items beyond the far limit still sort far to near") {
        // The entity ids run against the depths, so a tie in depth would draw the nearest first.
        draw_list_builder builder = {};
        builder.add(item(draw_variant::BLENDED, 1, 1, 0, 0), 51.0f, 50.0f, 1);
        builder.add(item(draw_variant::BLENDED, 1, 1, 0, 1), 53.0f, 50.0f, 2);
        builder.add(item(draw_variant::BLENDED, 1, 1, 0, 2), 1200.0f, 50.0f, 3);
        builder.build();
        const std::span<const draw_item> items = builder.items();
        REQUIRE(items.size() == 3);
        CHECK(items[0].instanceIndex == 2);
        CHECK(items[1].instanceIndex == 1);
        CHECK(items[2].instanceIndex == 0);
    }

    TEST_CASE("draw_list_builder - equal opaque runs collapse into instanced batches in sorted order") {
        draw_list_builder builder = {};
        builder.add(item(draw_variant::OPAQUE_SURFACE, 2, 1, 0, 0), 10.0f, 100.0f);
        builder.add(item(draw_variant::OPAQUE_SURFACE, 1, 1, 0, 1), 20.0f, 100.0f);
        builder.add(item(draw_variant::OPAQUE_SURFACE, 2, 1, 0, 2), 5.0f, 100.0f);
        builder.add(item(draw_variant::OPAQUE_SURFACE, 1, 1, 1, 3), 20.0f, 100.0f);
        builder.add(item(draw_variant::MASKED, 1, 1, 0, 4), 1.0f, 100.0f);
        builder.add(item(draw_variant::OPAQUE_SURFACE, 1, 1, 0, 5), 2.0f, 100.0f);
        CHECK(builder.item_count() == 6);
        builder.build();
        const std::span<const draw_item> items = builder.items();
        REQUIRE(items.size() == 6);
        // Opaque material 1 mesh 1 submesh 0 (two items, near first), submesh 1, material 2 (two, near first), masked.
        CHECK(items[0].instanceIndex == 5);
        CHECK(items[1].instanceIndex == 1);
        CHECK(items[2].instanceIndex == 3);
        CHECK(items[3].instanceIndex == 2);
        CHECK(items[4].instanceIndex == 0);
        CHECK(items[5].instanceIndex == 4);
        const std::span<const draw_batch> batches = builder.batches();
        REQUIRE(batches.size() == 4);
        CHECK(batches[0].variant == draw_variant::OPAQUE_SURFACE);
        CHECK(batches[0].materialIndex == 1);
        CHECK(batches[0].meshIndex == 1);
        CHECK(batches[0].submesh == 0);
        CHECK(batches[0].firstItem == 0);
        CHECK(batches[0].instanceCount == 2);
        CHECK(batches[1].submesh == 1);
        CHECK(batches[1].firstItem == 2);
        CHECK(batches[1].instanceCount == 1);
        CHECK(batches[2].materialIndex == 2);
        CHECK(batches[2].firstItem == 3);
        CHECK(batches[2].instanceCount == 2);
        CHECK(batches[3].variant == draw_variant::MASKED);
        CHECK(batches[3].firstItem == 5);
        CHECK(batches[3].instanceCount == 1);
        // The sort keys of the sorted list are non-decreasing.
        for (usize index = 1; index < items.size(); ++index) {
            CHECK(items[index - 1].sortKey <= items[index].sortKey);
        }
    }

    TEST_CASE("draw_list_builder - double-sided items never merge with single-sided ones") {
        draw_list_builder builder = {};
        builder.add(item(draw_variant::OPAQUE_SURFACE, 1, 1, 0, 0, false), 1.0f, 100.0f);
        builder.add(item(draw_variant::OPAQUE_SURFACE, 1, 1, 0, 1, true), 1.0f, 100.0f);
        builder.add(item(draw_variant::OPAQUE_SURFACE, 1, 1, 0, 2, false), 1.0f, 100.0f);
        builder.build();
        const std::span<const draw_batch> batches = builder.batches();
        REQUIRE(batches.size() >= 2);
        u32 instances = 0;
        for (const draw_batch &batch : batches) {
            instances += batch.instanceCount;
            CHECK(batch.variant == draw_variant::OPAQUE_SURFACE);
        }
        CHECK(instances == 3);
        bool sawDoubleSided = false;
        for (const draw_batch &batch : batches) {
            if (batch.doubleSided) {
                sawDoubleSided = true;
                CHECK(batch.instanceCount == 1);
            }
        }
        CHECK(sawDoubleSided);
    }

    TEST_CASE("draw_list_builder - blended items sort far to near by layer and get one batch each") {
        draw_list_builder builder = {};
        builder.add(item(draw_variant::BLENDED, 1, 1, 0, 0, false, 0), 10.0f, 100.0f);
        builder.add(item(draw_variant::BLENDED, 1, 1, 0, 1, false, 0), 50.0f, 100.0f);
        builder.add(item(draw_variant::BLENDED, 1, 1, 0, 2, false, 0), 30.0f, 100.0f);
        builder.add(item(draw_variant::BLENDED, 1, 1, 0, 3, false, 1), 90.0f, 100.0f);   // layer 1 draws after layer 0
        builder.add(item(draw_variant::OPAQUE_SURFACE, 1, 1, 0, 4), 70.0f, 100.0f);
        builder.build();
        const std::span<const draw_item> items = builder.items();
        REQUIRE(items.size() == 5);
        CHECK(items[0].instanceIndex == 4);   // opaque first
        CHECK(items[1].instanceIndex == 1);   // far
        CHECK(items[2].instanceIndex == 2);
        CHECK(items[3].instanceIndex == 0);   // near
        CHECK(items[4].instanceIndex == 3);   // layer 1
        const std::span<const draw_batch> batches = builder.batches();
        REQUIRE(batches.size() == 5);
        for (usize index = 1; index < batches.size(); ++index) {
            CHECK(batches[index].variant == draw_variant::BLENDED);
            CHECK(batches[index].instanceCount == 1);
            CHECK(batches[index].firstItem == index);
        }
        // Two blended items at the same depth and material still do not merge.
        draw_list_builder same = {};
        same.add(item(draw_variant::BLENDED, 1, 1, 0, 0), 10.0f, 100.0f);
        same.add(item(draw_variant::BLENDED, 1, 1, 0, 1), 10.0f, 100.0f);
        same.build();
        CHECK(same.batches().size() == 2);
    }

    TEST_CASE("regression - code sweep L-perf-2 one blended mesh keeps its part order when material slots swap") {
        draw_list_builder builder = {};
        for (const bool reloaded : {false, true}) {
            CAPTURE(reloaded);
            const u32 first = reloaded ? 2u : 1u;
            const u32 second = reloaded ? 1u : 2u;
            builder.clear();
            builder.add(item(draw_variant::BLENDED, first, 1, 0, 4), 10.0f, 100.0f, 23);
            builder.add(item(draw_variant::BLENDED, second, 1, 1, 4), 10.0f, 100.0f, 23);
            builder.add(item(draw_variant::BLENDED, first, 1, 2, 4), 10.0f, 100.0f, 23);
            builder.build();

            const std::span<const draw_item> items = builder.items();
            REQUIRE(items.size() == 3);
            CHECK(items[0].submesh == 0);
            CHECK(items[1].submesh == 1);
            CHECK(items[2].submesh == 2);
            const std::span<const draw_batch> batches = builder.batches();
            REQUIRE(batches.size() == 3);
            CHECK(batches[0].materialIndex == first);
            CHECK(batches[1].materialIndex == second);
            CHECK(batches[2].materialIndex == first);
        }
    }

    TEST_CASE("draw_list_builder - blended depth ties use entity ids and keep input order on a key collision") {
        draw_list_builder builder = {};
        builder.add(item(draw_variant::BLENDED, 1, 1, 0, 0), 10.0f, 100.0f, 5);
        builder.add(item(draw_variant::BLENDED, 3, 1, 0, 1), 10.0f, 100.0f, (1u << 24) + 2);
        builder.add(item(draw_variant::BLENDED, 2, 1, 0, 2), 10.0f, 100.0f, 2);
        builder.build();
        const std::span<const draw_item> items = builder.items();
        REQUIRE(items.size() == 3);
        CHECK(items[0].instanceIndex == 1);
        CHECK(items[1].instanceIndex == 2);
        CHECK(items[2].instanceIndex == 0);
        CHECK(items[0].sortKey == items[1].sortKey);
        CHECK(items[1].sortKey < items[2].sortKey);
        CHECK(builder.batches().size() == 3);
    }

    TEST_CASE("draw_list_builder - clear forgets the items and an empty build yields nothing") {
        draw_list_builder builder = {};
        builder.build();
        CHECK(builder.items().empty());
        CHECK(builder.batches().empty());
        builder.add(item(draw_variant::OPAQUE_SURFACE, 1, 1, 0, 0), 1.0f, 100.0f);
        builder.build();
        CHECK(builder.batches().size() == 1);
        builder.clear();
        CHECK(builder.item_count() == 0);
        CHECK(builder.items().empty());
        CHECK(builder.batches().empty());
        builder.add(item(draw_variant::MASKED, 3, 3, 2, 9), 1.0f, 100.0f);
        builder.build();
        REQUIRE(builder.batches().size() == 1);
        CHECK(builder.batches()[0].variant == draw_variant::MASKED);
        CHECK(builder.batches()[0].submesh == 2);
        CHECK(builder.items()[0].instanceIndex == 9);
    }

    TEST_CASE("regression - F051 large submesh indices batch in full order without disturbing blended ties") {
        draw_list_builder builder = {};
        for (const draw_variant variant : {draw_variant::OPAQUE_SURFACE, draw_variant::MASKED}) {
            CAPTURE(static_cast<u32>(variant));
            builder.clear();
            builder.add(item(draw_variant::BLENDED, 4, 1, 31, 2), 20.0f, 100.0f);
            for (const u32 part : {65535u, 16u, 0u, 31u, 15u}) {
                builder.add(item(variant, 3, 2, part, 0), 60.0f, 100.0f);
                builder.add(item(variant, 3, 2, part, 1), 10.0f, 100.0f);
            }
            builder.add(item(draw_variant::BLENDED, 4, 1, 0, 2), 20.0f, 100.0f);
            builder.build();

            const std::span<const draw_batch> batches = builder.batches();
            const std::span<const draw_item> sorted = builder.items();
            REQUIRE(batches.size() == 7);
            REQUIRE(sorted.size() == 12);
            usize index = 0;
            for (const u32 part : {0u, 15u, 16u, 31u, 65535u}) {
                CAPTURE(part);
                CHECK(batches[index].submesh == part);
                CHECK(batches[index].instanceCount == 2);
                CHECK(sorted[2 * index].instanceIndex == 1);
                CHECK(sorted[2 * index + 1].instanceIndex == 0);
                ++index;
            }
            CHECK(batches[5].submesh == 31);
            CHECK(batches[6].submesh == 0);
        }
    }

    TEST_CASE("draw_list_builder - indices beyond the key fields or the mesh part limit assert") {
        draw_list_builder builder = {};
        CONJURE_CHECK_ASSERTS(
          builder.add(item(draw_variant::OPAQUE_SURFACE, MAX_DRAW_KEY_INDEX + 1, 0, 0, 0), 1.0f, 100.0f)
        );
        CONJURE_CHECK_ASSERTS(
          builder.add(item(draw_variant::OPAQUE_SURFACE, 0, MAX_DRAW_KEY_INDEX + 1, 0, 0), 1.0f, 100.0f)
        );
        CONJURE_CHECK_ASSERTS(
          builder.add(item(draw_variant::MASKED, 0, 0, MAX_DRAW_KEY_SUBMESH, 0), 1.0f, 100.0f)
        );
        builder.clear();
        // The largest representable values are fine and keep their order.
        const u32 top = MAX_DRAW_KEY_INDEX;
        builder.add(item(draw_variant::OPAQUE_SURFACE, top, top, 15, 0), 1.0f, 100.0f);
        builder.add(item(draw_variant::OPAQUE_SURFACE, top - 1, top, 15, 1), 1.0f, 100.0f);
        builder.build();
        REQUIRE(builder.batches().size() == 2);
        CHECK(builder.batches()[0].materialIndex == MAX_DRAW_KEY_INDEX - 1);
        CHECK(builder.batches()[1].materialIndex == MAX_DRAW_KEY_INDEX);
    }

    TEST_CASE("draw_list_builder - a large list sorts stably by key with the depth bucket as the tie breaker") {
        draw_list_builder builder = {};
        const u32 count = 5000;
        for (u32 index = 0; index < count; ++index) {
            const u32 material = index % 7;
            const u32 mesh = index % 3;
            builder.add(
              item(draw_variant::OPAQUE_SURFACE, material, mesh, 0, index),
              static_cast<f32>(index % 100),
              100.0f
            );
        }
        builder.build();
        const std::span<const draw_item> items = builder.items();
        REQUIRE(items.size() == count);
        for (usize index = 1; index < items.size(); ++index) {
            CHECK(items[index - 1].sortKey <= items[index].sortKey);
            if (items[index - 1].sortKey == items[index].sortKey) {
                CHECK(items[index - 1].instanceIndex < items[index].instanceIndex);   // stable
            }
        }
        // 7 materials x 3 meshes = 21 batches at most, every item accounted for.
        CHECK(builder.batches().size() == 21);
        u32 total = 0;
        for (const draw_batch &batch : builder.batches()) {
            total += batch.instanceCount;
        }
        CHECK(total == count);
    }
}
