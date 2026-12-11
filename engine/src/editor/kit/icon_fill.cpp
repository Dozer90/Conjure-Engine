#include "editor/kit/icon_fill.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

// The plan of a filled element's holes (icon_fill.h). Geometry is worked in double from the float points, so the
// orientation of three points is exact for any points an icon can hold and the crossing and containment tests agree
// with each other.

namespace conjure::editor::kit {

    namespace {

        /*-------------------------------------------------------------------*/
        // Constants

        // Two points of a ring closer than this in pixels are one point.
        constexpr f64 ICON_FILL_SAME_POINT = 1.0e-6;

        // A vertex whose turn has a sine below this lies on the line through its neighbours.
        constexpr f64 COLLINEAR_SINE = 1.0e-6;

        // A ring enclosing less than this many square pixels (twice its area) has no area.
        constexpr f64 MIN_RING_AREA = 1.0e-6;

        // A ring's test point lies this far in pixels inside the middle of its longest edge (at most a quarter of that
        // edge): inside the ring and, since rings do not cross, inside exactly the rings that hold the ring.
        constexpr f64 TEST_POINT_INSET = 1.0e-3;

        // No ring, node or point.
        constexpr u32 ICON_FILL_NONE = std::numeric_limits<u32>::max();

        /*-------------------------------------------------------------------*/
        // Types

        struct point {
            f64 x = 0.0;
            f64 y = 0.0;

            [[nodiscard]] bool operator==(const point &) const = default;
        };

        /// <summary>
        /// A cleaned copy of a subpath.
        /// </summary>
        struct ring {
            std::vector<point> points = {};
            usize subpath = 0;
            f64 area = 0.0;                 // twice the signed area: positive when it runs clockwise on screen
            point min = {};
            point max = {};
        };

        /// <summary>
        /// An edge of a ring with its bounds, for the crossing check.
        /// </summary>
        struct ring_edge {
            point from = {};
            point to = {};
            point min = {};
            point max = {};
        };

        /// <summary>
        /// A vertex of the polygon being cut: the point it stands on and its neighbours. A bridge gives two vertices
        /// the same point.
        /// </summary>
        struct polygon_node {
            u32 pointIndex = 0;
            u32 previous = 0;
            u32 next = 0;
            bool removed = false;
            bool blocking = false;          // reflex or straight: an ear may not hold it
            bool listed = false;            // in the list of blocking vertices
        };

        enum class step : u8 {
            DONE = 0,
            FAILED,                         // past the budget or no ear: the element is refused
        };

        /*-------------------------------------------------------------------*/
        // Geometry

        /// <summary>
        /// Twice the signed area of the triangle a, b, c: positive when it runs clockwise on screen (y down).
        /// </summary>
        [[nodiscard]] f64 orient(const point &a, const point &b, const point &c) noexcept {
            return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        }

        /// <summary>
        /// True when b turns by nothing between a and c (or repeats one of them), so it can go.
        /// </summary>
        [[nodiscard]] bool straight(const point &a, const point &b, const point &c) noexcept {
            const f64 inX = b.x - a.x;
            const f64 inY = b.y - a.y;
            const f64 outX = c.x - b.x;
            const f64 outY = c.y - b.y;
            const f64 inLength = std::hypot(inX, inY);
            const f64 outLength = std::hypot(outX, outY);
            if (inLength <= ICON_FILL_SAME_POINT || outLength <= ICON_FILL_SAME_POINT) {
                return true;
            }
            return std::abs(inX * outY - inY * outX) <= COLLINEAR_SINE * inLength * outLength;
        }

        /// <summary>
        /// True when the segments a-b and c-d cross at a point inside both: touching at a vertex, or along a shared
        /// line, is no crossing.
        /// </summary>
        [[nodiscard]] bool cross_properly(const point &a, const point &b, const point &c, const point &d) noexcept {
            const f64 first = orient(a, b, c);
            const f64 second = orient(a, b, d);
            const f64 third = orient(c, d, a);
            const f64 fourth = orient(c, d, b);
            const bool apart = (first > 0.0 && second < 0.0) || (first < 0.0 && second > 0.0);
            return apart && ((third > 0.0 && fourth < 0.0) || (third < 0.0 && fourth > 0.0));
        }

        /// <summary>
        /// True when p lies inside the triangle a, b, c or on its sides, whichever way it runs.
        /// </summary>
        [[nodiscard]] bool in_triangle(const point &a, const point &b, const point &c, const point &p) noexcept {
            const f64 first = orient(a, b, p);
            const f64 second = orient(b, c, p);
            const f64 third = orient(c, a, p);
            const bool anyNegative = first < 0.0 || second < 0.0 || third < 0.0;
            const bool anyPositive = first > 0.0 || second > 0.0 || third > 0.0;
            return !(anyNegative && anyPositive);
        }

        /// <summary>
        /// Twice the signed area of a ring (positive clockwise on screen).
        /// </summary>
        [[nodiscard]] f64 area_of(const std::vector<point> &points) noexcept {
            f64 sum = 0.0;
            const point origin = points.front();
            for (usize index = 1; index + 1 < points.size(); ++index) {
                sum += orient(origin, points[index], points[index + 1]);
            }
            return sum;
        }

        /*-------------------------------------------------------------------*/
        // Step 1: rings

        /// <summary>
        /// A subpath without repeated points or points on the line through their neighbours, wrapping around; empty
        /// when fewer than three points or no area are left.
        /// </summary>
        [[nodiscard]] ring clean_ring(const std::vector<math::vec2> &source, usize subpath) {
            ring result = {};
            result.subpath = subpath;
            std::vector<point> &points = result.points;
            points.reserve(source.size());
            for (const math::vec2 &vertex : source) {
                points.push_back({static_cast<f64>(vertex.x), static_cast<f64>(vertex.y)});
                while (points.size() >= 3 &&
                       straight(points[points.size() - 3], points[points.size() - 2], points.back())) {
                    points.erase(points.end() - 2);
                }
            }
            // Around the seam, where the last point meets the first.
            usize first = 0;
            bool changed = true;
            while (changed && points.size() - first >= 3) {
                changed = false;
                const usize count = points.size();
                if (straight(points[count - 2], points[count - 1], points[first])) {
                    points.pop_back();
                    changed = true;
                } else if (straight(points[count - 1], points[first], points[first + 1])) {
                    ++first;
                    changed = true;
                }
            }
            points.erase(points.begin(), points.begin() + static_cast<std::ptrdiff_t>(first));
            if (points.size() < 3) {
                points.clear();
                return result;
            }
            result.area = area_of(points);
            if (!(std::abs(result.area) > MIN_RING_AREA)) {
                points.clear();
                return result;
            }
            result.min = points.front();
            result.max = points.front();
            for (const point &vertex : points) {
                result.min = {std::min(result.min.x, vertex.x), std::min(result.min.y, vertex.y)};
                result.max = {std::max(result.max.x, vertex.x), std::max(result.max.y, vertex.y)};
            }
            return result;
        }

        /*-------------------------------------------------------------------*/
        // Step 2: the crossing check

        enum class crossing : u8 {
            CLEAR = 0,              // no two edges cross (not ICON_FILL_NONE, which names the file's "no index")
            FOUND,
            OVER_BUDGET
        };

        /// <summary>
        /// Whether any two edges of the rings cross (a ring's own edges included): the edges sorted by their least x,
        /// each tested against those whose x ranges meet it, one unit of work a pair.
        /// </summary>
        [[nodiscard]] crossing find_crossing(const std::vector<ring> &rings, fill_budget &budget) {
            std::vector<ring_edge> edges = {};
            for (const ring &current : rings) {
                for (usize index = 0; index < current.points.size(); ++index) {
                    const point &from = current.points[index];
                    const point &to = current.points[(index + 1) % current.points.size()];
                    edges.push_back({
                      from,
                      to,
                      {std::min(from.x, to.x), std::min(from.y, to.y)},
                      {std::max(from.x, to.x), std::max(from.y, to.y)}
                    });
                }
            }
            std::sort(edges.begin(), edges.end(), [](const ring_edge &left, const ring_edge &right) {
                return left.min.x < right.min.x;
            });
            for (usize first = 0; first < edges.size(); ++first) {
                const ring_edge &one = edges[first];
                for (usize second = first + 1; second < edges.size() && edges[second].min.x <= one.max.x; ++second) {
                    if (!budget.spend()) {
                        return crossing::OVER_BUDGET;
                    }
                    const ring_edge &other = edges[second];
                    if (other.min.y > one.max.y || other.max.y < one.min.y) {
                        continue;
                    }
                    if (cross_properly(one.from, one.to, other.from, other.to)) {
                        return crossing::FOUND;
                    }
                }
            }
            return crossing::CLEAR;
        }

        /*-------------------------------------------------------------------*/
        // Step 3: classification

        /// <summary>
        /// A point just inside a ring: inset from the middle of its longest edge along the inward normal.
        /// </summary>
        [[nodiscard]] point test_point(const ring &current) noexcept {
            usize longest = 0;
            f64 longestLength = -1.0;
            for (usize index = 0; index < current.points.size(); ++index) {
                const point &from = current.points[index];
                const point &to = current.points[(index + 1) % current.points.size()];
                const f64 length = std::hypot(to.x - from.x, to.y - from.y);
                if (length > longestLength) {
                    longest = index;
                    longestLength = length;
                }
            }
            const point &from = current.points[longest];
            const point &to = current.points[(longest + 1) % current.points.size()];
            // A ring of positive area has its inside to the left of (dx, dy) in its orientation: (-dy, dx).
            const f64 side = current.area > 0.0 ? 1.0 : -1.0;
            const f64 inset = std::min(TEST_POINT_INSET, 0.25 * longestLength) / longestLength * side;
            return {
              (from.x + to.x) * 0.5 - (to.y - from.y) * inset,
              (from.y + to.y) * 0.5 + (to.x - from.x) * inset
            };
        }

        /// <summary>
        /// The winding number of a ring around a point (zero outside it).
        /// </summary>
        [[nodiscard]] i32 winding_around(const ring &current, const point &p) noexcept {
            i32 winding = 0;
            for (usize index = 0; index < current.points.size(); ++index) {
                const point &from = current.points[index];
                const point &to = current.points[(index + 1) % current.points.size()];
                if (from.y <= p.y) {
                    if (to.y > p.y && orient(from, to, p) > 0.0) {
                        ++winding;
                    }
                } else if (to.y <= p.y && orient(from, to, p) < 0.0) {
                    --winding;
                }
            }
            return winding;
        }

        [[nodiscard]] bool filled(i32 winding, icon_fill_rule rule) noexcept {
            return rule == icon_fill_rule::EVENODD ? winding % 2 != 0 : winding != 0;
        }

        /*-------------------------------------------------------------------*/
        // Step 6: bridging and ear clipping

        /// <summary>
        /// The polygon of one outer and its holes as it is bridged and cut.
        /// </summary>
        class group_cutter {
            private:
                std::vector<point> mPoints = {};
                std::vector<polygon_node> mNodes = {};
                std::vector<u32> mBlocking = {};
                fill_budget &mBudget;

            public:
                explicit group_cutter(fill_budget &budget) :
                    mBudget(budget) {}

            public:
                /// <summary>
                /// Adds a ring's points to the group and links them as a loop; returns its first vertex.
                /// </summary>
                u32 add_ring(const ring &source, bool clockwise, fill_group &group) {
                    const u32 firstPoint = static_cast<u32>(mPoints.size());
                    const u32 firstNode = static_cast<u32>(mNodes.size());
                    const usize count = source.points.size();
                    const bool reverse = (source.area > 0.0) != clockwise;
                    for (usize index = 0; index < count; ++index) {
                        const point &vertex = source.points[reverse ? count - 1 - index : index];
                        mPoints.push_back(vertex);
                        group.points.push_back(math::vec2(static_cast<f32>(vertex.x), static_cast<f32>(vertex.y)));
                        polygon_node node = {};
                        node.pointIndex = firstPoint + static_cast<u32>(index);
                        node.previous = firstNode + static_cast<u32>((index + count - 1) % count);
                        node.next = firstNode + static_cast<u32>((index + 1) % count);
                        mNodes.push_back(node);
                    }
                    group.ringEnds.push_back(static_cast<u32>(mPoints.size()));
                    return firstNode;
                }

                /// <summary>
                /// Joins a hole (its vertex 'hole' of largest x) to the polygon through 'start' by a bridge to a
                /// vertex it sees.
                /// </summary>
                [[nodiscard]] step bridge(u32 hole, u32 start) {
                    const u32 target = find_bridge(hole, start);
                    if (target == ICON_FILL_NONE) {
                        return step::FAILED;
                    }
                    // target -> hole -> around the hole -> a copy of hole -> a copy of target -> on as before.
                    const u32 targetCopy = static_cast<u32>(mNodes.size());
                    const u32 holeCopy = targetCopy + 1;
                    const u32 afterTarget = mNodes[target].next;
                    const u32 beforeHole = mNodes[hole].previous;
                    mNodes.push_back({mNodes[target].pointIndex, holeCopy, afterTarget, false, false, false});
                    mNodes.push_back({mNodes[hole].pointIndex, beforeHole, targetCopy, false, false, false});
                    mNodes[target].next = hole;
                    mNodes[hole].previous = target;
                    mNodes[afterTarget].previous = targetCopy;
                    mNodes[beforeHole].next = holeCopy;
                    return step::DONE;
                }

                /// <summary>
                /// Cuts the polygon through 'start' into triangles by ear clipping, each ear tested against the
                /// blocking vertices only; a vertex that turns by nothing is dropped without a triangle.
                /// </summary>
                [[nodiscard]] step cut(u32 start, std::vector<u32> &triangles) {
                    usize remaining = 0;
                    u32 node = start;
                    do {
                        update(node);
                        ++remaining;
                        node = mNodes[node].next;
                    } while (node != start);

                    u32 ear = start;
                    u32 stop = ear;
                    while (remaining > 2) {
                        const u32 previous = mNodes[ear].previous;
                        const u32 next = mNodes[ear].next;
                        const f64 turn = orient(at(previous), at(ear), at(next));
                        bool clip = turn == 0.0;
                        if (turn > 0.0) {
                            bool isEar = false;
                            if (test_ear(previous, ear, next, isEar) == step::FAILED) {
                                return step::FAILED;
                            }
                            if (isEar) {
                                triangles.push_back(mNodes[previous].pointIndex);
                                triangles.push_back(mNodes[ear].pointIndex);
                                triangles.push_back(mNodes[next].pointIndex);
                                clip = true;
                            }
                        }
                        if (clip) {
                            mNodes[ear].removed = true;
                            mNodes[previous].next = next;
                            mNodes[next].previous = previous;
                            --remaining;
                            update(previous);
                            update(next);
                            ear = next;
                            stop = next;
                            continue;
                        }
                        ear = next;
                        if (ear == stop) {
                            return step::FAILED;
                        }
                    }
                    return step::DONE;
                }

                /// <summary>
                /// The vertex of largest x of the loop through 'first' (the first of them along it).
                /// </summary>
                [[nodiscard]] u32 rightmost(u32 first) const noexcept {
                    u32 found = first;
                    for (u32 node = mNodes[first].next; node != first; node = mNodes[node].next) {
                        if (at(node).x > at(found).x) {
                            found = node;
                        }
                    }
                    return found;
                }

            private:
                [[nodiscard]] const point &at(u32 node) const noexcept {
                    return mPoints[mNodes[node].pointIndex];
                }

                /// <summary>
                /// Recomputes whether a vertex blocks ears and lists it when it does.
                /// </summary>
                void update(u32 node) {
                    polygon_node &current = mNodes[node];
                    current.blocking = orient(at(current.previous), at(node), at(current.next)) <= 0.0;
                    if (current.blocking && !current.listed) {
                        current.listed = true;
                        mBlocking.push_back(node);
                    }
                }

                /// <summary>
                /// Whether a vertex sees 'target' inside its own corner of the polygon.
                /// </summary>
                [[nodiscard]] bool locally_inside(u32 node, const point &target) const noexcept {
                    const point &previous = at(mNodes[node].previous);
                    const point &current = at(node);
                    const point &next = at(mNodes[node].next);
                    const bool afterIncoming = orient(previous, current, target) >= 0.0;
                    const bool beforeOutgoing = orient(current, next, target) >= 0.0;
                    if (orient(previous, current, next) >= 0.0) {
                        return afterIncoming && beforeOutgoing;
                    }
                    return afterIncoming || beforeOutgoing;
                }

                /// <summary>
                /// The vertex a hole's rightmost vertex is bridged to (earcut's rule, looking right): where a ray to
                /// the right first meets the polygon, the end of that edge further right, unless a vertex inside the
                /// triangle of the hole's vertex, the meeting point and that end sees the hole's vertex at a smaller
                /// angle to the ray. ICON_FILL_NONE past the budget or when the ray meets nothing.
                /// </summary>
                [[nodiscard]] u32 find_bridge(u32 hole, u32 start) {
                    const point origin = at(hole);
                    f64 nearestX = std::numeric_limits<f64>::infinity();
                    u32 candidate = ICON_FILL_NONE;
                    u32 node = start;
                    do {
                        if (!mBudget.spend()) {
                            return ICON_FILL_NONE;
                        }
                        const u32 next = mNodes[node].next;
                        const point &from = at(node);
                        const point &to = at(next);
                        if (from == origin) {
                            return node;
                        }
                        // The polygon runs clockwise on screen, so an edge seen from inside on the right runs down.
                        if (to.y > from.y && from.y <= origin.y && origin.y <= to.y) {
                            const f64 x = from.x + (origin.y - from.y) * (to.x - from.x) / (to.y - from.y);
                            if (x >= origin.x && x < nearestX) {
                                nearestX = x;
                                candidate = from.x > to.x ? node : next;
                                if (x == origin.x) {
                                    return candidate;
                                }
                            }
                        }
                        node = next;
                    } while (node != start);
                    if (candidate == ICON_FILL_NONE) {
                        return ICON_FILL_NONE;
                    }

                    const point end = at(candidate);
                    const point meeting = {nearestX, origin.y};
                    f64 smallestTangent = std::numeric_limits<f64>::infinity();
                    u32 chosen = candidate;
                    node = start;
                    do {
                        if (!mBudget.spend()) {
                            return ICON_FILL_NONE;
                        }
                        const point &vertex = at(node);
                        if (vertex.x > origin.x && vertex.x <= end.x && in_triangle(origin, meeting, end, vertex) &&
                            locally_inside(node, origin)) {
                            const f64 tangent = std::abs(vertex.y - origin.y) / (vertex.x - origin.x);
                            if (tangent < smallestTangent || (tangent == smallestTangent && vertex.x < at(chosen).x)) {
                                chosen = node;
                                smallestTangent = tangent;
                            }
                        }
                        node = mNodes[node].next;
                    } while (node != start);
                    return chosen;
                }

                /// <summary>
                /// Whether the convex corner previous, ear, next holds no blocking vertex (one standing on one of its
                /// points does not count). FAILED past the budget.
                /// </summary>
                [[nodiscard]] step test_ear(u32 previous, u32 ear, u32 next, bool &isEar) {
                    const point &a = at(previous);
                    const point &b = at(ear);
                    const point &c = at(next);
                    isEar = false;
                    usize index = 0;
                    while (index < mBlocking.size()) {
                        if (!mBudget.spend()) {
                            return step::FAILED;
                        }
                        const u32 node = mBlocking[index];
                        polygon_node &candidate = mNodes[node];
                        if (candidate.removed || !candidate.blocking) {
                            candidate.listed = false;
                            mBlocking[index] = mBlocking.back();
                            mBlocking.pop_back();
                            continue;
                        }
                        ++index;
                        if (node == previous || node == ear || node == next) {
                            continue;
                        }
                        const point &p = at(node);
                        if (p == a || p == b || p == c) {
                            continue;
                        }
                        if (in_triangle(a, b, c, p)) {
                            return step::DONE;
                        }
                    }
                    isEar = true;
                    return step::DONE;
                }
        };

        /// <summary>
        /// Bridges an outer's holes (by their largest x, the furthest right first) and cuts the result into
        /// triangles.
        /// </summary>
        [[nodiscard]] step plan_group(
          const std::vector<ring> &rings,
          usize outer,
          std::vector<usize> holes,
          fill_budget &budget,
          fill_group &group
        ) {
            group.outerSubpath = rings[outer].subpath;
            group_cutter cutter(budget);
            const u32 start = cutter.add_ring(rings[outer], true, group);
            std::sort(holes.begin(), holes.end(), [&rings](usize left, usize right) {
                const f64 leftX = rings[left].max.x;
                const f64 rightX = rings[right].max.x;
                return leftX > rightX || (leftX == rightX && left < right);
            });
            for (const usize hole : holes) {
                const u32 first = cutter.add_ring(rings[hole], false, group);
                if (cutter.bridge(cutter.rightmost(first), start) == step::FAILED) {
                    return step::FAILED;
                }
            }
            return cutter.cut(start, group.triangles);
        }
    }

    fill_plan plan_fill(std::span<const std::vector<math::vec2>> subpaths, icon_fill_rule rule, fill_budget &budget) {
        fill_plan plan = {};
        const usize candidates = static_cast<usize>(std::count_if(
          subpaths.begin(),
          subpaths.end(),
          [](const std::vector<math::vec2> &subpath) {
              return subpath.size() >= 3;
          }
        ));
        if (candidates < 2) {
            return plan;
        }

        // Step 1: the rings.
        std::vector<ring> rings = {};
        for (usize index = 0; index < subpaths.size(); ++index) {
            if (subpaths[index].size() < 3) {
                continue;
            }
            ring cleaned = clean_ring(subpaths[index], index);
            if (!cleaned.points.empty()) {
                rings.push_back(std::move(cleaned));
            }
        }
        if (rings.size() < 2) {
            return plan;
        }

        // Step 2: rings that cross are drawn as before, the union of their subpaths.
        const crossing crossed = find_crossing(rings, budget);
        if (crossed == crossing::OVER_BUDGET) {
            plan.outcome = fill_outcome::REFUSED;
            return plan;
        }
        if (crossed == crossing::FOUND) {
            return plan;
        }

        // Step 3: each ring's parent is the smallest ring before it (larger, or as large and earlier) that holds its
        // test point; parents come first in that order, so the windings follow down it.
        const usize count = rings.size();
        std::vector<u32> order(count);
        std::iota(order.begin(), order.end(), 0u);
        std::sort(order.begin(), order.end(), [&rings](u32 left, u32 right) {
            const f64 leftArea = std::abs(rings[left].area);
            const f64 rightArea = std::abs(rings[right].area);
            return leftArea > rightArea || (leftArea == rightArea && left < right);
        });
        std::vector<u32> parent(count, ICON_FILL_NONE);
        for (usize position = 1; position < count; ++position) {
            const u32 child = order[position];
            const point inside = test_point(rings[child]);
            for (usize before = position; before-- > 0;) {
                const ring &candidate = rings[order[before]];
                if (!budget.spend()) {
                    plan.outcome = fill_outcome::REFUSED;
                    return plan;
                }
                if (inside.x < candidate.min.x || inside.x > candidate.max.x || inside.y < candidate.min.y ||
                    inside.y > candidate.max.y) {
                    continue;
                }
                if (!budget.spend(candidate.points.size())) {
                    plan.outcome = fill_outcome::REFUSED;
                    return plan;
                }
                if (winding_around(candidate, inside) != 0) {
                    parent[child] = order[before];
                    break;
                }
            }
        }
        std::vector<i32> windingInside(count, 0);
        std::vector<bool> boundary(count, false);
        std::vector<u32> boundaryAncestor(count, ICON_FILL_NONE);
        for (const u32 index : order) {
            const u32 up = parent[index];
            const i32 outside = up == ICON_FILL_NONE ? 0 : windingInside[up];
            windingInside[index] = outside + (rings[index].area > 0.0 ? 1 : -1);
            boundary[index] = filled(windingInside[index], rule) != filled(outside, rule);
            if (up != ICON_FILL_NONE) {
                boundaryAncestor[index] = boundary[up] ? up : boundaryAncestor[up];
            }
        }

        // Step 4: outers and their holes.
        std::vector<std::vector<usize>> holes(count);
        bool holed = false;
        for (usize index = 0; index < count; ++index) {
            if (!boundary[index] || filled(windingInside[index], rule)) {
                continue;
            }
            const u32 outer = boundaryAncestor[index];
            if (outer == ICON_FILL_NONE || !filled(windingInside[outer], rule)) {
                continue;
            }
            holes[outer].push_back(index);
            holed = true;
        }

        // Step 5: without a hole the element is drawn as before.
        if (!holed) {
            return plan;
        }

        // Step 6: the outers in the order of their subpaths, hole-free ones from their own subpaths.
        plan.outcome = fill_outcome::GROUPS;
        for (usize index = 0; index < count; ++index) {
            if (!boundary[index] || !filled(windingInside[index], rule)) {
                continue;
            }
            if (holes[index].empty()) {
                plan.ownSubpaths.push_back(rings[index].subpath);
                continue;
            }
            fill_group group = {};
            if (plan_group(rings, index, holes[index], budget, group) == step::FAILED) {
                plan.outcome = fill_outcome::REFUSED;
                plan.ownSubpaths.clear();
                plan.groups.clear();
                return plan;
            }
            plan.groups.push_back(std::move(group));
        }
        return plan;
    }
}
