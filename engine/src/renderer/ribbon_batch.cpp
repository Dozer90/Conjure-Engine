#include "renderer/ribbon_batch.h"

#include "renderer/passes/passes.h"

#include "conjure/renderer/debug_draw.h"

#include <algorithm>
#include <cmath>
#include <tuple>

using namespace conjure;
using namespace conjure::renderer;

namespace {
    struct ribbon_edge {
        u32 first = 0;
        math::vec3 centre = math::vec3(0.0f);
        f32 radius = 0.0f;
    };

    // Coincident points and spans viewed exactly end-on still need a finite cross-section.
    [[nodiscard]] math::vec3 ribbon_side(math::vec3 delta, math::vec3 normal, math::vec3 fallback) {
        const math::vec3 side = glm::cross(normal, delta);
        const f32 length = glm::length(side);
        return length > 1.0e-7f ? side / length : fallback;
    }

    void ribbon_cap(
      std::vector<sprite_vertex> &vertices,
      std::vector<u32> &indices,
      const ribbon_edge &edge,
      math::vec3 side,
      math::vec3 outward
    ) {
        if (edge.radius <= 0.0f) {
            return;
        }
        constexpr u32 STEPS = 12;
        sprite_vertex vertex = vertices[edge.first];
        vertex.position = edge.centre;
        vertex.uv.y = 0.5f;
        const u32 centre = static_cast<u32>(vertices.size());
        vertices.push_back(vertex);
        u32 previous = edge.first;
        for (u32 i = 1; i < STEPS; ++i) {
            const f32 angle = math::PI * static_cast<f32>(i) / static_cast<f32>(STEPS);
            vertex.position = edge.centre + edge.radius * (std::cos(angle) * side + std::sin(angle) * outward);
            vertex.uv.y = 0.5f * (1.0f - std::cos(angle));
            const u32 next = static_cast<u32>(vertices.size());
            vertices.push_back(vertex);
            indices.insert(indices.end(), {centre, previous, next});
            previous = next;
        }
        indices.insert(indices.end(), {centre, previous, edge.first + 1});
    }
}

ribbon_batch::ribbon_batch() {}
ribbon_batch::~ribbon_batch() {}

void ribbon_batch::build(const render_scene &scene, const frame_view_state &view) {
    const auto facing = math::vec3(glm::transpose(view.view->viewFromWorld)[2]);
    const auto &far = view.farLimit;
    const bool sameFar = mFar.has_value() == far.has_value() &&
      (!far || (far->cameraPosition == mFar->cameraPosition && far->distance == mFar->distance));
    if (sameFar && facing == mFacing && mFrustum == view.frustum && mStrips == scene.ribbons &&
        mPoints == scene.ribbonPoints) {
        return;
    }
    mFrustum = view.frustum;
    mFar = far;
    mFacing = facing;
    mStrips = scene.ribbons;
    mPoints = scene.ribbonPoints;
    mVertices.clear();
    mIndices.clear();
    mRuns.clear();
    for (const auto &strip : mStrips) {
        if (strip.first <= mPoints.size() && strip.count <= mPoints.size() - strip.first &&
            strip.count >= (strip.closed ? 3u : 2u) && (strip.startWidth > 0.0f || strip.endWidth > 0.0f)) {
            append(strip);
        }
    }
    // Stable ties without stable_sort's temporary allocation.
    std::ranges::sort(mRuns, [](const strip_run &a, const strip_run &b) {
        return std::tie(a.layer, a.order, a.draw.firstIndex) < std::tie(b.layer, b.order, b.draw.firstIndex);
    });
}

void ribbon_batch::append(const ribbon &strip) {
    const auto points = std::span<const ribbon_point>(mPoints).subspan(strip.first, strip.count);
    const auto normal = strip.flat ? math::vec3(0.0f, 0.0f, 1.0f) : mFacing;
    const math::vec3 reference = std::abs(normal.x) < 0.9f ? math::vec3(1, 0, 0) : math::vec3(0, 1, 0);
    const auto fallback = glm::normalize(glm::cross(normal, reference));
    const auto visible = [&](math::vec3 a, math::vec3 b, f32 pad) {
        math::aabb bounds = {};
        bounds.expand(glm::min(a, b) - math::vec3(pad));
        bounds.expand(glm::max(a, b) + math::vec3(pad));
        return box_intersects(bounds, mFrustum, false, mFar);
    };

    const u32 start = static_cast<u32>(mIndices.size());
    const usize vertexStart = mVertices.size();
    const auto connect = [&](const ribbon_edge &a, const ribbon_edge &b) {
        // A clipped corner extends at most twice the half width. Test the entire span,
        // including its joins and caps, even when neither endpoint is in the view.
        if (visible(a.centre, b.centre, 2.0f * std::max(a.radius, b.radius))) {
            mIndices.insert(mIndices.end(), {a.first, a.first + 1, b.first, b.first, a.first + 1, b.first + 1});
        }
    };

    ribbon_edge previous = {};
    ribbon_edge closing = {};
    for (u32 i = 0; i < strip.count; ++i) {
        const auto &point = points[i];
        const auto position = point.position;
        const bool first = !strip.closed && i == 0;
        const bool last = !strip.closed && i + 1 == strip.count;
        const auto before = points[i == 0 ? strip.count - 1 : i - 1].position;
        const auto after = points[(i + 1) % strip.count].position;
        const auto incoming = ribbon_side(first ? after - position : position - before, normal, fallback);
        const auto outgoing = last ? incoming : ribbon_side(after - position, normal, incoming);
        const f32 t = point.progress;
        const f32 radius = 0.5f * glm::mix(strip.startWidth, strip.endWidth, t);
        const auto colour = pack_debug_colour(glm::mix(strip.startColour, strip.endColour, t));
        const auto edge = [&](math::vec3 side) {
            const u32 index = static_cast<u32>(mVertices.size());
            mVertices.push_back({position + side * radius, math::vec2(t, 0.0f), colour});
            mVertices.push_back({position - side * radius, math::vec2(t, 1.0f), colour});
            return ribbon_edge{index, position, radius};
        };

        // Share the exact same edge at ordinary joints. Below 60 degrees the miter
        // would grow beyond twice the radius. Fill the outside of that turn with a bevel.
        const f32 divisor = 1.0f + glm::dot(incoming, outgoing);
        const bool bevel = divisor < 0.5f;
        const auto entry = edge(bevel ? incoming : (incoming + outgoing) / divisor);
        if (i == 0) {
            closing = entry;
        } else {
            connect(previous, entry);
        }
        previous = entry;
        if (bevel) {
            previous = edge(outgoing);
            if (visible(position, position, radius)) {
                const u32 outside = glm::dot(glm::cross(incoming, outgoing), normal) > 0.0f ? 1u : 0u;
                const u32 centre = static_cast<u32>(mVertices.size());
                mVertices.push_back({position, math::vec2(t, 0.5f), colour});
                mIndices.insert(mIndices.end(), {entry.first + outside, previous.first + outside, centre});
            }
        }
        if (((first && strip.roundStart) || (last && strip.roundEnd)) && visible(position, position, radius)) {
            const auto along = glm::cross(incoming, normal);
            ribbon_cap(mVertices, mIndices, entry, incoming, first ? -along : along);
        }
    }
    if (strip.closed) {
        connect(previous, closing);
    }
    if (mIndices.size() == start) {
        mVertices.resize(vertexStart);
        return;
    }
    sprite_run run = {};
    run.texture = strip.texture;
    run.firstIndex = start;
    run.indexCount = static_cast<u32>(mIndices.size()) - start;
    mRuns.push_back({run, strip.layer, strip.order});
}

void ribbon_batch::merge(
  frame_view_state &view,
  const render_scene &scene,
  const sprite_batcher &sprites,
  std::span<const u32> indices,
  u32 vertexBase,
  u32 indexBase
) {
    mVertexBase = vertexBase;
    mIndexBase = indexBase;
    mMerged.clear();
    const auto add = [&](sprite_run run) {
        if (!mMerged.empty()) {
            auto &tail = mMerged.back();
            if (contains(tail) == contains(run) && tail.texture == run.texture &&
                tail.firstIndex + tail.indexCount == run.firstIndex) {
                tail.indexCount += run.indexCount;
                return;
            }
        }
        mMerged.push_back(run);
    };
    auto next = mRuns.begin();
    const auto emit = [&]() {
        sprite_run run = next->draw;
        run.firstIndex += indexBase;
        add(run);
        ++next;
    };

    // The filtered index stream still points into the frame's original quads. Do not
    // rewrite their indices: the selection mask and other cameras share them.
    const auto runs = view.ownWorldRuns ? std::span<const sprite_run>(view.worldRuns) : sprites.runs();
    for (const auto &run : runs) {
        if (run.space != sprite_space::WORLD) {
            break;
        }
        u32 first = run.firstIndex;
        const u32 end = first + run.indexCount;
        for (u32 index = first; index < end && next != mRuns.end(); index += 6) {
            const auto &item = scene.sprites[sprites.source_indices()[indices[index] / 4]];
            if (std::tie(next->layer, next->order) >= std::tie(item.layer, item.order)) {
                continue;
            }
            if (index != first) {
                add({run.space, run.texture, first, index - first});
                first = index;
            }
            do {
                emit();
            } while (next != mRuns.end() && std::tie(next->layer, next->order) < std::tie(item.layer, item.order));
        }
        if (end != first) {
            add({run.space, run.texture, first, end - first});
        }
    }
    while (next != mRuns.end()) {
        emit();
    }
    view.worldRuns.swap(mMerged);
    view.ownWorldRuns = true;
    view.worldSprites = true;
}
