#include "renderer/ribbon_batch.h"
#include "renderer/render_order.h"

#include "renderer/passes/passes.h"

#include "conjure/renderer/camera.h"
#include "conjure/renderer/debug_draw.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <tuple>

using namespace conjure;
using namespace conjure::renderer;

namespace {
    struct ribbon_edge {
        std::array<u32, 2> indices = {};
        math::vec3 centre = math::vec3(0.0f);
        f32 extent = 0.0f;
        math::vec3 split = math::vec3(0.0f);
        u32 capBegin = 0;
        u32 capEnd = 0;
    };

    // On a short span even the far edge can cross the bend's bisector. Trim that
    // edge towards its own centre, keeping vertices shared with the next span.
    void ribbon_clip(std::vector<sprite_vertex> &vertices, const ribbon_edge &edge, const ribbon_edge &bend, f32 sign) {
        if (bend.split == math::vec3(0.0f)) {
            return;
        }
        const auto axis = sign * bend.split;
        const f32 distance = std::max(0.0f, glm::dot(edge.centre - bend.centre, axis));
        const auto trim = [&](u32 index) {
            auto &position = vertices[index].position;
            const auto offset = position - edge.centre;
            const f32 toward = -glm::dot(offset, axis);
            if (toward > distance) {
                position = edge.centre + offset * (distance / toward);
            }
        };
        trim(edge.indices[0]);
        trim(edge.indices[1]);
        for (u32 index = edge.capBegin; index < edge.capEnd; ++index) {
            trim(index);
        }
    }

    // Coincident points and spans viewed exactly end-on still need a finite cross-section.
    [[nodiscard]] math::vec3 ribbon_direction(math::vec3 vector, math::vec3 fallback) {
        const f32 length = glm::length(vector);
        return length > 0.0f && std::isfinite(length) ? vector / length : fallback;
    }

    void ribbon_cap(
      std::vector<sprite_vertex> &vertices,
      std::vector<u32> &indices,
      const ribbon_edge &edge,
      math::vec3 side,
      math::vec3 outward
    ) {
        if (edge.extent <= 0.0f) {
            return;
        }
        constexpr u32 STEPS = 12;
        sprite_vertex vertex = vertices[edge.indices[0]];
        vertex.position = edge.centre;
        vertex.uv.y = 0.5f;
        const u32 centre = static_cast<u32>(vertices.size());
        vertices.push_back(vertex);
        u32 previous = edge.indices[0];
        for (u32 i = 1; i < STEPS; ++i) {
            const f32 angle = math::PI * static_cast<f32>(i) / static_cast<f32>(STEPS);
            vertex.position = edge.centre + edge.extent * (std::cos(angle) * side + std::sin(angle) * outward);
            vertex.uv.y = 0.5f * (1.0f - std::cos(angle));
            const u32 next = static_cast<u32>(vertices.size());
            vertices.push_back(vertex);
            indices.insert(indices.end(), {centre, previous, next});
            previous = next;
        }
        indices.insert(indices.end(), {centre, previous, edge.indices[1]});
    }
}

ribbon_batch::ribbon_batch() {}
ribbon_batch::~ribbon_batch() {}

void ribbon_batch::build(const render_scene &scene, const frame_view_state &view) {
    const auto facing = math::vec3(glm::transpose(view.view->viewFromWorld)[2]);
    std::optional<math::vec3> eye = std::nullopt;
    if (view.view->cameraData.projection == projection_type::PERSPECTIVE) {
        eye = view.view->cameraPosition;
    }
    const auto &far = view.farLimit;
    const bool sameFar = mFar.has_value() == far.has_value() &&
      (!far || (far->cameraPosition == mFar->cameraPosition && far->distance == mFar->distance));
    if (sameFar && facing == mFacing && mEye == eye && mFrustum == view.frustum &&
        mStrips == scene.ribbons && mPoints == scene.ribbonPoints) {
        return;
    }
    mFrustum = view.frustum;
    mFar = far;
    mFacing = facing;
    mEye = eye;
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
    const auto plane = strip.flat ? math::vec3(0.0f, 0.0f, 1.0f) : mFacing;
    const auto visible = [&](math::vec3 a, math::vec3 b, f32 pad) {
        math::aabb bounds = {};
        bounds.expand(glm::min(a, b) - math::vec3(pad));
        bounds.expand(glm::max(a, b) + math::vec3(pad));
        return box_intersects(bounds, mFrustum, false, mFar);
    };

    const u32 start = static_cast<u32>(mIndices.size());
    const usize vertexStart = mVertices.size();
    const auto connect = [&](const ribbon_edge &a, const ribbon_edge &b) {
        ribbon_clip(mVertices, a, b, -1.0f);
        ribbon_clip(mVertices, b, a, 1.0f);
        if (visible(a.centre, b.centre, std::max(a.extent, b.extent))) {
            const auto &x = a.indices;
            const auto &y = b.indices;
            mIndices.insert(mIndices.end(), {x[0], x[1], y[0], y[0], x[1], y[1]});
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
        // In perspective even a span parallel to the camera axis can cover many pixels.
        // Each endpoint faces its own ray. Parallel projection and XY keep their fixed plane.
        const auto normal = !strip.flat && mEye ? ribbon_direction(*mEye - position, plane) : plane;
        const auto arrival = first ? after - position : position - before;
        auto incoming = ribbon_direction(glm::cross(normal, arrival), math::vec3(0.0f));
        if (incoming == math::vec3(0.0f)) {
            const auto reference = std::abs(normal.x) < 0.9f ? math::vec3(1, 0, 0) : math::vec3(0, 1, 0);
            incoming = glm::normalize(glm::cross(normal, reference));
        }
        const auto outgoing = first || last ? incoming :
          ribbon_direction(glm::cross(normal, after - position), incoming);
        const f32 t = point.progress;
        const f32 radius = 0.5f * glm::mix(strip.startWidth, strip.endWidth, t);
        const auto colour = pack_debug_colour(glm::mix(strip.startColour, strip.endColour, t));
        const auto vertex = [&](math::vec3 offset, u32 side) {
            const u32 index = static_cast<u32>(mVertices.size());
            mVertices.push_back({position + offset, math::vec2(t, static_cast<f32>(side)), colour});
            return index;
        };

        // The inside intersection lies radius / cos(half turn) from the corner.
        // Reserve at most half of each projected span so its two joins cannot pass each other.
        const auto sum = incoming + outgoing;
        const auto delta = incoming - outgoing;
        const f32 cosine = 0.5f * glm::length(sum);
        const f32 sine = 0.5f * glm::length(delta);
        const f32 halfSpan = 0.5f * std::min(std::abs(glm::dot(arrival, glm::cross(incoming, normal))),
          std::abs(glm::dot(after - position, glm::cross(outgoing, normal))));
        ribbon_edge entry = {};
        entry.centre = position;
        ribbon_edge exitEdge = {};
        const bool shortSpan = radius * sine > halfSpan * cosine;
        if (sine > 0.0f && (cosine < 0.5f || shortSpan)) {
            // Both strips and the outer wedge share one inside vertex. Overlapping
            // full-width quads here would blend a translucent stroke twice.
            const bool left = glm::dot(glm::cross(incoming, outgoing), normal) > 0.0f;
            const u32 inside = left ? 0u : 1u;
            const u32 outside = 1u - inside;
            const f32 sign = left ? 1.0f : -1.0f;
            f32 reach = 0.0f;
            if (radius > 0.0f) {
                reach = shortSpan || cosine == 0.0f ? halfSpan / sine : radius / cosine;
            }
            entry.extent = std::max(radius, reach);
            entry.split = sign * delta;
            const auto inner = ribbon_direction(glm::cross(normal, delta), math::vec3(0.0f));
            entry.indices[inside] = vertex(inner * reach, inside);
            entry.indices[outside] = vertex(incoming * (-sign * radius), outside);
            exitEdge = entry;
            exitEdge.indices[outside] = vertex(outgoing * (-sign * radius), outside);
            if (visible(position, position, entry.extent)) {
                mIndices.insert(mIndices.end(), {
                  entry.indices[outside], exitEdge.indices[outside], entry.indices[inside]});
            }
        } else {
            const auto offset = sum * (radius / (1.0f + glm::dot(incoming, outgoing)));
            entry.extent = glm::length(offset);
            entry.indices = {vertex(offset, 0), vertex(-offset, 1)};
            if (((first && strip.roundStart) || (last && strip.roundEnd)) && visible(position, position, radius)) {
                const auto along = glm::cross(incoming, normal);
                entry.capBegin = static_cast<u32>(mVertices.size());
                ribbon_cap(mVertices, mIndices, entry, incoming, first ? -along : along);
                entry.capEnd = static_cast<u32>(mVertices.size());
            }
            exitEdge = entry;
        }
        if (i == 0) {
            closing = entry;
        } else {
            connect(previous, entry);
        }
        previous = exitEdge;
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
            if (!ribbon_before_sprite(next->layer, next->order, item.layer, item.order)) {
                continue;
            }
            if (index != first) {
                add({run.space, run.texture, first, index - first});
                first = index;
            }
            do {
                emit();
            } while (next != mRuns.end() &&
              ribbon_before_sprite(next->layer, next->order, item.layer, item.order));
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
