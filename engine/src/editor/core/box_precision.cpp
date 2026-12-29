#include "editor/core/box_precision.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_ref.h"
#include "conjure/core/log.h"
#include "conjure/core/uuid.h"
#include "conjure/editor/log_category.h"
#include "conjure/renderer/components.h"
#include "conjure/renderer/debug_draw.h"
#include "conjure/renderer/material_asset.h"
#include "conjure/renderer/mesh_asset.h"
#include "conjure/renderer/texture_asset.h"
#include "conjure/rhi/texture_format.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <mutex>
#include <set>

namespace conjure::editor {

    namespace {

        template<typename T>
        [[nodiscard]] const T *published(const assets::asset_ref<T> &ref, const assets::asset_manager *manager) {
            if (ref.is_bound() || ref.id().is_null() || manager == nullptr) {
                return ref.get();
            }
            // In particular, a material's textures can be named but not bound.
            return assets::asset_ref<T>(ref.id(), manager->find_slot(ref.id())).get();
        }

        // Only a future GPU-only publication lacks this data. Do not flood the log while dragging.
        void missing_payload(const core::uuid &id) {
            static std::set<core::uuid> reported = {};
            static std::mutex mutex = {};
            {
                const std::lock_guard lock(mutex);
                if (!reported.insert(id).second) {
                    return;
                }
            }
            CONJURE_LOG_WARN(LOG_EDITOR, "No CPU data for {}. Precise Intersect uses bounds or opaque texels.",
              id.to_string());
        }

        [[nodiscard]] const renderer::texture_asset *picture_data(
          const assets::asset_ref<renderer::texture_asset> &ref, const assets::asset_manager *manager
        ) {
            const auto *texture = published(ref, manager);
            if (texture != nullptr && texture->mips().empty()) {
                missing_payload(ref.id());
                return nullptr;
            }
            return texture;
        }

        struct face_point {
            math::vec4 clip = math::vec4(0.0f);
            math::vec2 uv = math::vec2(0.0f);
            f32 alpha = 1.0f;
        };

        struct face_surface {
            const renderer::texture_asset *texture = nullptr;
            renderer::alpha_mode mode = renderer::alpha_mode::SOLID;
            f32 cutoff = 0.0f;
            bool sprite = false;
        };

        // Clipping a convex polygon adds at most one corner per plane. Keep the attributes in clip
        // space until after clipping, including on a triangle that crosses the eye.
        struct polygon {
            std::array<face_point, 10> corners = {};
            usize count = 0;

            void cut(const math::vec4 &plane, f32 minimum = 0.0f) {
                if (count == 0) {
                    return;
                }
                usize inside = 0;
                for (usize i = 0; i < count; ++i) {
                    if (glm::dot(corners[i].clip, plane) >= minimum) {
                        ++inside;
                    }
                }
                if (inside == 0 || inside == count) {
                    count = inside;
                    return;
                }
                polygon result = {};
                const face_point *previous = &corners[count - 1];
                f32 before = glm::dot(previous->clip, plane) - minimum;
                for (usize i = 0; i < count; ++i) {
                    const face_point &point = corners[i];
                    const f32 now = glm::dot(point.clip, plane) - minimum;
                    if ((before > 0.0f && now < 0.0f) || (before < 0.0f && now > 0.0f)) {
                        const f32 t = before / (before - now);
                        result.corners[result.count++] = {
                          glm::mix(previous->clip, point.clip, t),
                          glm::mix(previous->uv, point.uv, t),
                          glm::mix(previous->alpha, point.alpha, t)
                        };
                    }
                    if (now >= 0.0f) {
                        result.corners[result.count++] = point;
                    }
                    previous = &point;
                    before = now;
                }
                *this = result;
            }
        };

        [[nodiscard]] math::vec2 projected(const face_point &point, const math::vec2 &size) {
            const auto ndc = math::vec2(point.clip) / point.clip.w;
            return math::vec2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f) * size;
        }

        [[nodiscard]] f32 cross_2d(const math::vec2 &a, const math::vec2 &b) {
            return a.x * b.y - a.y * b.x;
        }

        // Match the part of the picture used by the whole projected face, before the selection
        // cuts it down. A small box on a large picture should still read the detailed mip.
        [[nodiscard]] const renderer::texture_mip *nearest_mip(
          const renderer::texture_asset *texture, const polygon &face, const math::vec2 &size
        ) {
            if (texture == nullptr || texture->mips().empty()) {
                return nullptr;
            }
            const auto levels = texture->mips();
            if (levels.size() == 1) {
                return &levels.front();
            }
            auto uvMin = face.corners[0].uv;
            auto uvMax = uvMin;
            auto low = projected(face.corners[0], size);
            auto high = low;
            for (usize i = 1; i < face.count; ++i) {
                const auto &corner = face.corners[i];
                uvMin = glm::min(uvMin, corner.uv);
                uvMax = glm::max(uvMax, corner.uv);
                const auto pixel = projected(corner, size);
                low = glm::min(low, pixel);
                high = glm::max(high, pixel);
            }
            const auto extent = high - low;
            const f32 pixels = std::max(extent.x, extent.y);
            const auto span = uvMax - uvMin;
            usize level = 0;
            while (level + 1 < levels.size()) {
                const auto &mip = levels[level];
                const auto texels = span * math::vec2(mip.width, mip.height);
                if (!(std::max(texels.x, texels.y) > pixels * glm::sqrt(2.0f))) {
                    break;
                }
                ++level;
            }
            return &levels[level];
        }

        [[nodiscard]] u32 texel(f32 uv, u32 count, renderer::texture_wrap wrap) {
            f32 coordinate = uv;
            if (wrap == renderer::texture_wrap::REPEAT) {
                coordinate = uv - std::floor(uv);
            } else if (wrap == renderer::texture_wrap::MIRROR) {
                coordinate = 1.0f - std::abs(std::remainder(uv - 1.0f, 2.0f));
            }
            const auto offset = static_cast<u32>(std::clamp(coordinate, 0.0f, 1.0f) * static_cast<f32>(count));
            return std::min(offset, count - 1);
        }

        [[nodiscard]] f32 texel_alpha(
          const renderer::texture_asset &texture, const renderer::texture_mip &level, u32 x, u32 y
        ) {
            const usize index = static_cast<usize>(y) * level.width + x;
            if (texture.format() == rhi::texture_format::RGBA16_FLOAT) {
                u16 bits = 0;
                std::memcpy(&bits, level.pixels.data() + index * 8 + 6, sizeof(bits));
                return renderer::unpack_half(bits);
            }
            if (texture.format() == rhi::texture_format::RGBA8_SRGB ||
              texture.format() == rhi::texture_format::RGBA8_UNORM) {
                return std::to_integer<u8>(level.pixels[index * 4 + 3]) / 255.0f;
            }
            return 1.0f;   // R8 and RG8 have no alpha channel
        }

        // The unit-quad interval covered by one texel, including reversed or tiled UVs. In a
        // repeating frame only the first and last occurrence can affect its visible bounds.
        [[nodiscard]] math::vec2 coverage(
          f32 start, f32 end, u32 index, u32 count, renderer::texture_wrap wrap
        ) {
            const math::vec2 empty(1.0f, 0.0f);
            if (start == end) {
                return texel(start, count, wrap) == index ? math::vec2(0, 1) : empty;
            }
            const f32 low = std::min(start, end);
            const f32 high = std::max(start, end);
            const f32 left = static_cast<f32>(index) / static_cast<f32>(count);
            const f32 right = static_cast<f32>(index + 1) / static_cast<f32>(count);
            f32 first = high;
            f32 last = low;
            if (wrap == renderer::texture_wrap::CLAMP || (low >= 0.0f && high <= 1.0f)) {
                first = index == 0 ? low : std::max(left, low);
                last = index + 1 == count ? high : std::min(right, high);
            } else {
                const f32 period = wrap == renderer::texture_wrap::REPEAT ? 1.0f : 2.0f;
                const auto include = [&](f32 a, f32 b) {
                    const f32 begin = a + (std::floor((low - b) / period) + 1.0f) * period;
                    const f32 finish = b + (std::ceil((high - a) / period) - 1.0f) * period;
                    if (begin < finish) {
                        first = std::min(first, std::max(low, begin));
                        last = std::max(last, std::min(high, finish));
                    }
                };
                include(left, right);
                if (period == 2.0f) {
                    include(2.0f - right, 2.0f - left);
                }
            }
            const auto interval = (math::vec2(first, last) - start) / (end - start);
            return start < end ? interval : math::vec2(interval.y, interval.x);
        }

        [[nodiscard]] math::vec4 scan_frame(const renderer::texture_asset &texture, const math::vec4 &uv) {
            const auto &level = texture.mips().front();
            math::vec2 low(1.0f);
            math::vec2 high(0.0f);
            // Skip the rest of an atlas. For tiled coordinates each source column still occurs at most once.
            const bool tiled = uv.x == uv.z || uv.x < 0.0f || uv.z < 0.0f || uv.x > 1.0f || uv.z > 1.0f;
            const u32 start = tiled ? 0 : texel(std::min(uv.x, uv.z), level.width, renderer::texture_wrap::CLAMP);
            const u32 end = tiled ? level.width : texel(std::max(uv.x, uv.z), level.width,
              renderer::texture_wrap::CLAMP) + 1;
            for (u32 y = 0; y < level.height; ++y) {
                const auto rows = coverage(uv.y, uv.w, y, level.height, texture.wrap());
                if (rows.x >= rows.y) {
                    continue;
                }
                for (u32 x = start; x < end; ++x) {
                    if (texel_alpha(texture, level, x, y) < 0.5f / 255.0f) {
                        continue;
                    }
                    const auto columns = coverage(uv.x, uv.z, x, level.width, texture.wrap());
                    if (columns.x < columns.y) {
                        low = glm::min(low, math::vec2(columns.x, rows.x));
                        high = glm::max(high, math::vec2(columns.y, rows.y));
                        // Once the full width is known only the first covered texel in each row matters.
                        if (low.x == 0.0f && high.x == 1.0f) {
                            break;
                        }
                    }
                }
            }
            return math::vec4(low, high);
        }

        [[nodiscard]] math::vec4 frame_extent(
          const renderer::sprite_component &picture, const renderer::texture_asset &texture,
          const assets::asset_manager *manager, box_frame_cache *cache
        ) {
            const auto &uv = picture.uvRect;
            if (cache == nullptr) {
                return scan_frame(texture, uv);
            }
            const auto &ref = picture.texture;
            const u32 version = ref.is_bound() || manager == nullptr ? ref.version() :
              assets::asset_ref<renderer::texture_asset>(ref.id(), manager->find_slot(ref.id())).version();
            const box_frame_cache::key key(ref.id(), version, std::array{uv.x, uv.y, uv.z, uv.w});
            const std::lock_guard lock(cache->mutex);
            const auto [it, added] = cache->visible.try_emplace(key);
            if (added) {
                it->second = scan_frame(texture, uv);
            }
            return it->second;
        }

        // One screen pixel along either axis, expressed in texture coordinates at 'at'.
        // Perspective scales the two triangle edges by the ratio of the endpoint depths.
        struct pixel_span {
            math::vec2 x = math::vec2(0);
            math::vec2 y = math::vec2(0);
        };

        [[nodiscard]] pixel_span pixel_uv(
          const face_point &a, const face_point &b, const face_point &c, const face_point &at,
          const math::vec2 &ab, const math::vec2 &ac, f32 area
        ) {
            const auto first = (a.uv - at.uv) / a.clip.w;
            const auto along = ((b.uv - at.uv) / b.clip.w - first) * (at.clip.w / area);
            const auto down = ((c.uv - at.uv) / c.clip.w - first) * (at.clip.w / area);
            return {along * ac.y - down * ab.y, down * ab.x - along * ac.x};
        }

        struct box_samples {
            math::vec2 low = math::vec2(0.0f);
            math::vec2 high = math::vec2(0.0f);
            math::vec2 size = math::vec2(0.0f);

            explicit box_samples(const box_precision &query) :
                low(glm::min(query.area.from, query.area.to)),
                high(glm::max(query.area.from, query.area.to)),
                size(std::round(query.view.aspect * static_cast<f32>(query.viewportHeight)), query.viewportHeight) {}

            [[nodiscard]] std::array<math::vec4, 4> sides(bool widen) const {
                auto from = low;
                auto to = high;
                if (widen) {
                    // Opposing coincident planes can eat an exactly vertical or horizontal drag.
                    const auto middle = (low + high) * 0.5f;
                    const auto narrow = glm::lessThan((high - low) * size, math::vec2(1.0f));
                    from = glm::mix(low, middle - 0.5f / size, narrow);
                    to = glm::mix(high, middle + 0.5f / size, narrow);
                }
                return {{
                  {1, 0, 0, 1.0f - 2.0f * from.x}, {-1, 0, 0, 2.0f * to.x - 1.0f},
                  {0, 1, 0, 2.0f * to.y - 1.0f}, {0, -1, 0, 1.0f - 2.0f * from.y}
                }};
            }

            // Pull the planes back through the transform, once per mesh. Reject in source space
            // before fetching attributes, projecting vertices or constructing a clipped polygon.
            [[nodiscard]] std::array<math::vec4, 7> planes(const math::mat4 &transform) const {
                const auto local = glm::transpose(transform);
                const auto bounds = sides(true);
                return {{
                  local * bounds[0], local * bounds[1], local * bounds[2], local * bounds[3],
                  local * math::vec4(0, 0, 0, 1) - math::vec4(0, 0, 0, 1.0e-5f),
                  local * math::vec4(0, 0, 1, 0), local * math::vec4(0, 0, -1, 1)
                }};
            }

            [[nodiscard]] const renderer::texture_mip *level_for(
              const face_surface &surface, const polygon &face, f32 area
            ) const {
                if (surface.sprite || surface.texture == nullptr) {
                    return nearest_mip(surface.texture, face, size);
                }
                const auto levels = surface.texture->mips();
                if (surface.mode == renderer::alpha_mode::MASK || levels.size() == 1) {
                    return &levels.front();   // Averaged alpha can erase the whole cutout.
                }
                polygon clipped = face;
                for (const auto &plane : sides(false)) {
                    clipped.cut(plane, -1.0e-6f);  // Keep both cuts of a hairline despite roundoff.
                }
                if (clipped.count == 0) {
                    return &levels.front();
                }
                const auto *nearest = &clipped.corners[0];
                for (usize i = 1; i < clipped.count; ++i) {
                    if (clipped.corners[i].clip.w < nearest->clip.w) {
                        nearest = &clipped.corners[i];
                    }
                }
                const auto &p = face.corners;
                const auto start = projected(p[0], size);
                const auto uv = pixel_uv(p[0], p[1], p[2], *nearest, projected(p[1], size) - start,
                  projected(p[2], size) - start, area);
                usize level = 0;
                while (level + 1 < levels.size()) {
                    const math::vec2 extent(levels[level].width, levels[level].height);
                    if (std::max(glm::length(uv.x * extent), glm::length(uv.y * extent)) <= glm::sqrt(2.0f)) {
                        break;
                    }
                    ++level;
                }
                return &levels[level];
            }

            // At constant depth a whole step square must fit within one texel on both UV axes.
            // Keep at least one pixel and always visit the last centre.
            [[nodiscard]] static f32 stride(const math::vec2 &uv, const renderer::texture_mip &level) {
                const auto span = glm::abs(uv * math::vec2(level.width, level.height));
                const f32 texels = std::max(span.x, span.y);
                return texels > 0.0f ? std::max(1.0f, std::floor(1.0f / texels)) : 1.0f;
            }

            [[nodiscard]] static f32 advance(f32 value, f32 step, f32 last) {
                return value < last ? std::min(last, value + step) : last + 1.0f;
            }

            // Interpolate with reciprocal w. Take pixel centres, or the centre of a subpixel selection.
            [[nodiscard]] bool samples_face(
              const face_point &a, const face_point &b, const face_point &c,
              const face_surface &surface, const renderer::texture_mip *mip
            ) const {
                const auto first = projected(a, size);
                const auto second = projected(b, size);
                const auto third = projected(c, size);
                const auto ab = second - first;
                const auto ac = third - first;
                const f32 area = cross_2d(ab, ac);
                if (!std::isfinite(area) || area == 0.0f) {
                    return false;
                }
                const auto least = glm::max(low * size, glm::min(first, glm::min(second, third)));
                const auto most = glm::min(high * size, glm::max(first, glm::max(second, third)));
                const auto small = glm::lessThan((high - low) * size, math::vec2(1.0f));
                const auto centre = (low + high) * size * 0.5f;
                const auto start = glm::mix(glm::ceil(least - 0.5f) + 0.5f, centre, small);
                const auto end = glm::mix(glm::floor(most - 0.5f) + 0.5f, centre, small);
                const auto reciprocal = math::vec3(1.0f) / math::vec3(a.clip.w, b.clip.w, c.clip.w);
                math::vec2 step(1.0f);
                if (mip != nullptr && a.clip.w == b.clip.w && b.clip.w == c.clip.w &&
                  a.alpha == b.alpha && b.alpha == c.alpha) {
                    const auto uv = pixel_uv(a, b, c, a, ab, ac, area);
                    step = math::vec2(stride(glm::abs(uv.x) + glm::abs(uv.y), *mip));
                }
                for (f32 y = start.y; y <= end.y; y = advance(y, step.y, end.y)) {
                    f32 left = most.x;
                    f32 right = least.x;
                    const auto cross = [&](const math::vec2 &p, const math::vec2 &q) {
                        if (y < std::min(p.y, q.y) || y > std::max(p.y, q.y) || p.y == q.y) {
                            return;
                        }
                        const f32 x = p.x + (q.x - p.x) * ((y - p.y) / (q.y - p.y));
                        left = std::min(left, x);
                        right = std::max(right, x);
                    };
                    cross(first, second);
                    cross(second, third);
                    cross(third, first);
                    const f32 from = small.x ? centre.x : std::max(start.x, std::ceil(left - 0.5f) + 0.5f);
                    const f32 to = small.x ? centre.x : std::min(end.x, std::floor(right - 0.5f) + 0.5f);
                    for (f32 x = from; x <= to; x = advance(x, step.x, to)) {
                        const auto ap = math::vec2(x, y) - first;
                        const f32 v = cross_2d(ap, ac) / area;
                        const f32 w = cross_2d(ab, ap) / area;
                        if (v < 0.0f || w < 0.0f || v + w > 1.0f) {
                            continue;
                        }
                        const auto weights = math::vec3(1.0f - v - w, v, w) * reciprocal;
                        const f32 sum = weights.x + weights.y + weights.z;
                        f32 alpha = glm::dot(weights, math::vec3(a.alpha, b.alpha, c.alpha)) / sum;
                        if (mip != nullptr) {
                            const auto uv = (a.uv * weights.x + b.uv * weights.y + c.uv * weights.z) / sum;
                            if (!std::isfinite(uv.x) || !std::isfinite(uv.y)) {
                                continue;
                            }
                            const auto wrap = surface.texture->wrap();
                            alpha *= texel_alpha(*surface.texture, *mip,
                              texel(uv.x, mip->width, wrap), texel(uv.y, mip->height, wrap));
                        }
                        if (surface.mode == renderer::alpha_mode::MASK ? alpha >= surface.cutoff : alpha > 0.0f) {
                            return true;
                        }
                    }
                }
                return false;
            }

            // The four corners can be on different triangles, even on different parts of one mesh.
            void cover(const polygon &face, f32 winding, u32 &covered) const {
                const std::array<math::vec2, 4> corners = {low, {high.x, low.y}, high, {low.x, high.y}};
                u32 inside = 15;
                auto start = projected(face.corners[face.count - 1], math::vec2(1.0f));
                for (usize i = 0; i < face.count && inside != 0; ++i) {
                    const auto end = projected(face.corners[i], math::vec2(1.0f));
                    for (u32 j = 0; j < 4; ++j) {
                        // A shared edge is measured from opposite ends on the two faces.
                        const auto edge = end - start;
                        const auto offset = corners[j] - start;
                        const f32 a = edge.x * offset.y;
                        const f32 b = edge.y * offset.x;
                        const f32 tolerance = 1.0e-6f * (std::abs(a) + std::abs(b));
                        if (winding < 0.0f ? a - b > tolerance : b - a > tolerance) {
                            inside &= ~(1u << j);
                        }
                    }
                    start = end;
                }
                covered |= inside;
            }

            [[nodiscard]] f32 clip_depth(polygon &face) const {
                for (usize i = 0; i < face.count; ++i) {
                    const auto &clip = face.corners[i].clip;
                    if (!std::isfinite(clip.x) || !std::isfinite(clip.y) ||
                      !std::isfinite(clip.z) || !std::isfinite(clip.w)) {
                        return 0.0f;
                    }
                }
                face.cut({0, 0, 0, 1}, 1.0e-5f);
                face.cut({0, 0, 1, 0});
                face.cut({0, 0, -1, 1});
                if (face.count < 3) {
                    return 0.0f;
                }
                const auto first = projected(face.corners[0], size);
                const auto edge = projected(face.corners[1], size) - first;
                return cross_2d(edge, projected(face.corners[2], size) - first);
            }

            // Test geometry alone, even on transparent parts. A face containing a corner must span
            // a vertical and a horizontal side of the original box before it is clipped to depth.
            [[nodiscard]] bool covers_corners(
              const renderer::cpu_geometry_view &source, const math::mat4 &transform
            ) const {
                auto boundaries = sides(false);
                const auto local = glm::transpose(transform);
                for (auto &plane : boundaries) {
                    plane = local * plane;
                }
                u32 covered = 0;
                for (usize i = 0; i < source.indices.size(); i += 3) {
                    const math::vec4 a(source.positions[source.indices[i]], 1.0f);
                    const math::vec4 b(source.positions[source.indices[i + 1]], 1.0f);
                    const math::vec4 c(source.positions[source.indices[i + 2]], 1.0f);
                    const auto spans = [&](const math::vec4 &plane) {
                        const f32 x = glm::dot(plane, a);
                        const f32 y = glm::dot(plane, b);
                        const f32 z = glm::dot(plane, c);
                        return std::min({x, y, z}) <= 0.0f && std::max({x, y, z}) >= 0.0f;
                    };
                    if ((!spans(boundaries[0]) && !spans(boundaries[1])) ||
                      (!spans(boundaries[2]) && !spans(boundaries[3]))) {
                        continue;
                    }
                    polygon face = {};
                    face.count = 3;
                    face.corners[0].clip = transform * a;
                    face.corners[1].clip = transform * b;
                    face.corners[2].clip = transform * c;
                    const f32 winding = clip_depth(face);
                    if (std::isfinite(winding) && winding != 0.0f) {
                        cover(face, winding, covered);
                        if (covered == 15) {
                            return true;
                        }
                    }
                }
                return false;
            }

            [[nodiscard]] bool touches(
              const face_point &a, const face_point &b, const face_point &c, const face_surface &surface
            ) const {
                polygon face = {{a, b, c}, 3};
                const f32 area = clip_depth(face);
                if (!std::isfinite(area) || area == 0.0f) {
                    return false;
                }
                if (surface.mode == renderer::alpha_mode::SOLID) {
                    for (const auto &plane : sides(true)) {
                        face.cut(plane);
                    }
                    return face.count != 0;   // Includes a solid edge exactly touching the box.
                }
                // For alpha, restrict samples to the rectangle instead. Even a zero-width drag can
                // land on a texel, and interpolation still needs a triangle with nonzero area.
                const auto *level = level_for(surface, face, area);
                for (usize i = 2; i < face.count; ++i) {
                    if (samples_face(face.corners[0], face.corners[i - 1], face.corners[i], surface, level)) {
                        return true;
                    }
                }
                return false;
            }
        };
    }

    math::mat4 box_precision::screen_projection() const noexcept {
        const auto size = box_samples(*this).size;
        if (!(size.x >= 1.0f && size.y >= 1.0f) || !std::isfinite(size.x)) {
            return math::mat4(0.0f);
        }
        auto projection = math::mat4(1.0f);
        projection[0][0] = 2.0f / size.x;
        projection[1][1] = -2.0f / size.y;
        projection[2][2] = 0.0f;
        projection[3] = math::vec4(-1.0f, 1.0f, 0.5f, 1.0f);
        return projection;
    }

    bool box_precision::sprite(const renderer::sprite_component &picture, const math::mat4 &pose) const {
        const bool screen = picture.space == renderer::sprite_space::SCREEN;
        const auto transform = (screen ? screen_projection() : view.clipFromWorld) * pose;
        const auto half = picture.size * 0.5f;
        const auto bounds = sprite_box(picture.size);
        if (!screen && !view.range.reaches(sphere_of({.local = bounds, .worldFromLocal = pose, .sprite = true}))) {
            return false;
        }
        const auto relation = classify_box(bounds, transform, area);
        if (relation == box_relation::OUTSIDE || relation == box_relation::ENCLOSED) {
            return relation == box_relation::ENCLOSED;
        }
        const f32 alpha = static_cast<f32>(renderer::pack_debug_colour(picture.colour) >> 24) / 255.0f;
        if (alpha == 0.0f) {
            return false;
        }
        const face_surface surface = {
          picture_data(picture.texture, assets), renderer::alpha_mode::MASK, 0.5f / 255.0f, true
        };
        // Match the batcher's two triangles. In screen space Y runs down.
        const auto &uv = picture.uvRect;
        const f32 top = screen ? -half.y : half.y;
        if (relation == box_relation::SURROUNDS) {
            if (surface.texture == nullptr || !std::isfinite(uv.x) || !std::isfinite(uv.y) ||
              !std::isfinite(uv.z) || !std::isfinite(uv.w)) {
                return false;
            }
            const auto extent = frame_extent(picture, *surface.texture, assets, frames);
            if (extent.x >= extent.z || extent.y >= extent.w) {
                return false;
            }
            const math::vec2 scale(half.x, -top);
            const auto centre = (math::vec2(extent) + math::vec2(extent.z, extent.w) - 1.0f) * scale;
            const auto radius = (math::vec2(extent.z, extent.w) - math::vec2(extent)) * glm::abs(scale);
            const auto trimmed = math::aabb::from_center_extents(math::vec3(centre, 0), math::vec3(radius, 0));
            const auto visible = classify_box(trimmed, transform, area);
            if (visible == box_relation::OUTSIDE || visible == box_relation::SURROUNDS) {
                return false;
            }
        }
        const face_point a = {transform * math::vec4(-half.x, top, 0, 1), {uv.x, uv.y}, alpha};
        const face_point b = {transform * math::vec4(half.x, top, 0, 1), {uv.z, uv.y}, alpha};
        const face_point c = {transform * math::vec4(half.x, -top, 0, 1), {uv.z, uv.w}, alpha};
        const face_point d = {transform * math::vec4(-half.x, -top, 0, 1), {uv.x, uv.w}, alpha};
        const box_samples box(*this);
        return box.touches(a, b, c, surface) || box.touches(a, c, d, surface);
    }

    bool box_precision::mesh(const renderer::mesh_renderer_component &model, const math::mat4 &pose) const {
        const auto *geometry = published(model.mesh, assets);
        if (geometry == nullptr || model.layerMask == 0) {
            return false;
        }
        if (!view.range.reaches(sphere_of({.local = geometry->bounds(), .worldFromLocal = pose}))) {
            return false;
        }
        const auto transform = view.clipFromWorld * pose;
        const auto relation = classify_box(geometry->bounds(), transform, area);
        if (relation == box_relation::OUTSIDE || relation == box_relation::ENCLOSED) {
            return relation == box_relation::ENCLOSED;
        }
        const auto source = geometry->cpu_geometry();
        if (source.indices.empty() || source.positions.empty()) {
            missing_payload(model.mesh.id());
            return relation != box_relation::SURROUNDS;
        }
        const box_samples box(*this);
        if (relation == box_relation::SURROUNDS && box.covers_corners(source, transform)) {
            return false;
        }
        const auto planes = box.planes(transform);
        const auto outside = [&](u32 a, u32 b, u32 c) {
            const math::vec4 first(source.positions[a], 1.0f);
            const math::vec4 second(source.positions[b], 1.0f);
            const math::vec4 third(source.positions[c], 1.0f);
            for (const auto &plane : planes) {
                if (glm::dot(plane, first) < 0.0f && glm::dot(plane, second) < 0.0f &&
                  glm::dot(plane, third) < 0.0f) {
                    return true;
                }
            }
            return false;
        };
        const auto &attributes = geometry->streams().attributes;
        const auto parts = geometry->submeshes();
        for (const auto &part : parts) {
            // Background exclusion applies to the object, not each piece of it. A large submesh can
            // cover the box and still draw over the part of the object's projected outline we hit.
            if (parts.size() > 1 && classify_box(part.bounds, transform, area, true) == box_relation::OUTSIDE) {
                continue;
            }
            face_surface surface = {};
            f32 opacity = model.colour.a;
            bool second = false;
            if (const auto *material = published(model.materials[part.materialSlot], assets)) {
                const auto &desc = material->desc();
                surface.mode = desc.alphaMode;
                if (surface.mode != renderer::alpha_mode::SOLID) {
                    surface.cutoff = desc.alphaCutoff;
                    surface.texture = picture_data(desc.textures[0], assets);
                    opacity *= desc.baseColourFactor.a;
                    second = desc.textureUvSets[0] == 1;
                }
            }
            const bool invisible = opacity <= 0.0f && (surface.mode == renderer::alpha_mode::BLEND ||
              (surface.mode == renderer::alpha_mode::MASK && surface.cutoff > 0.0f));
            if (invisible) {
                continue;
            }
            const auto vertex = [&](u32 index) {
                face_point point = {};
                point.clip = transform * math::vec4(source.positions[index], 1.0f);
                if (surface.mode != renderer::alpha_mode::SOLID) {
                    const auto &attr = attributes[index];
                    point.alpha = opacity * (static_cast<f32>(attr.colour >> 24) / 255.0f);
                    point.uv = second ? math::vec2(renderer::unpack_half(attr.uv1[0]),
                      renderer::unpack_half(attr.uv1[1])) : attr.uv0;
                }
                return point;
            };
            const auto indices = source.indices.subspan(part.firstIndex, part.indexCount);
            for (usize i = 0; i < indices.size(); i += 3) {
                if (outside(indices[i], indices[i + 1], indices[i + 2])) {
                    continue;
                }
                if (box.touches(vertex(indices[i]), vertex(indices[i + 1]), vertex(indices[i + 2]), surface)) {
                    return true;
                }
            }
        }
        return false;
    }
}
#endif
