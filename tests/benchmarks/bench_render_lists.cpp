// CPU work the renderer repeats for every frame. Build each list once before measurement so that even a
// run with --warmup 0 checks the retained storage. Input construction and result checks stay outside the loop.

#include "conjure/bench/benchmark.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/renderer/sprite_batch.h"
#include "renderer/draw_list_builder.h"

#include <vector>

using namespace conjure;
using namespace conjure::bench;

namespace {
    constexpr u32 ITEM_COUNT = 10'000;
    constexpr u32 TEXTURE_COUNT = 10;
    constexpr u32 LAYER_COUNT = 5;
    constexpr u32 ORDER_COUNT = 20;
    constexpr f32 FAR_PLANE = 1000.0f;
}

CONJURE_BENCHMARK(renderer.sprite_batch_10k) {
    // Every layer and order contains all ten textures in GPU slot order. Vary the low half of each
    // fixed UUID so the same fold as extraction exercises all four bytes of the texture key.
    std::vector<renderer::sprite> sprites(ITEM_COUNT);
    for (u32 index = 0; index < ITEM_COUNT; ++index) {
        renderer::sprite &sprite = sprites[index];
        sprite.texture.index = index / (ITEM_COUNT / TEXTURE_COUNT);
        sprite.texture.generation = 1;
        const u64 hash = core::uuid(0, sprite.texture.index + 1).hash();
        sprite.textureKey = static_cast<u32>(hash ^ (hash >> 32)) & 0x7FFF'FFFFu;
        sprite.layer = static_cast<i16>(index % LAYER_COUNT);
        sprite.order = static_cast<i16>((index / LAYER_COUNT) % ORDER_COUNT);
    }
    renderer::sprite_batcher batcher = {};
    auto build = [&]() {
        batcher.build(sprites);
    };
    build();
    context.set_items(ITEM_COUNT);
    context.measure(build);
    if (batcher.sprite_count() != ITEM_COUNT || batcher.dropped_count() != 0 ||
        batcher.runs().size() != TEXTURE_COUNT * LAYER_COUNT * ORDER_COUNT) {
        context.fail("the sprite batch did not emit every sprite in the expected texture runs");
    } else if (batcher.runs().front().texture.index != 3) {
        // Slot 3 has the lowest folded key (0x05f416b1). Missing keys leave slot 0 first with the same run count.
        context.fail("the sprite batch did not order the textures by their UUID keys");
    }
}

CONJURE_BENCHMARK(renderer.draw_list_10k) {
    // Repeated opaque and masked parts can instance together. Every fifth item is a separate blended draw.
    std::vector<renderer::draw_item> items(ITEM_COUNT);
    for (u32 index = 0; index < ITEM_COUNT; ++index) {
        renderer::draw_item &item = items[index];
        item.instanceIndex = index;
        item.materialIndex = index % 40;
        item.meshIndex = (index / 4) % 32;
        item.submesh = index % 4;
        if (item.materialIndex % 5 == 0) {
            item.variant = renderer::draw_variant::BLENDED;
        } else if (item.materialIndex % 5 == 1) {
            item.variant = renderer::draw_variant::MASKED;
        }
    }
    renderer::draw_list_builder builder = {};
    auto build = [&]() {
        builder.clear();
        for (const renderer::draw_item &item : items) {
            const f32 depth = static_cast<f32>(item.instanceIndex % 1000);
            builder.add(item, depth, FAR_PLANE);
        }
        builder.build();
    };
    build();
    context.set_items(ITEM_COUNT);
    context.measure(build);
    u32 instances = 0;
    for (const renderer::draw_batch &batch : builder.batches()) {
        instances += batch.instanceCount;
    }
    if (builder.items().size() != ITEM_COUNT || instances != ITEM_COUNT || builder.batches().size() >= ITEM_COUNT) {
        context.fail("the draw list lost items or produced no instanced batches");
    }
}
