#include "conjure/physics/collision_mesh_asset.h"

#include "physics/collision_mesh_internal.h"
#include "physics/jolt_conversions.h"
#include "physics/jolt_runtime.h"

#include "conjure/physics/physics_error.h"

#include "conjure/core/math/math_utils.h"

#include <Jolt/Core/Array.h>
#include <Jolt/Geometry/IndexedTriangle.h>
#include <Jolt/Math/Float3.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <utility>

namespace conjure::physics {

namespace {

    constexpr usize HEADER_BYTES = 16;

    [[nodiscard]] usize align_section(usize offset) noexcept {
        return math::align_up(offset, COLLISION_MESH_SECTION_ALIGNMENT);
    }

    void write_u32(std::vector<std::byte> &out, usize offset, u32 value) noexcept {
        for (usize index = 0; index < 4; ++index) {
            out[offset + index] = static_cast<std::byte>((value >> (8 * index)) & 0xFFu);
        }
    }

    void write_f32(std::vector<std::byte> &out, usize offset, f32 value) noexcept {
        write_u32(out, offset, std::bit_cast<u32>(value));
    }

    [[nodiscard]] u32 read_u32(std::span<const std::byte> bytes, usize offset) noexcept {
        u32 value = 0;
        for (usize index = 0; index < 4; ++index) {
            value |= static_cast<u32>(bytes[offset + index]) << (8 * index);
        }
        return value;
    }

    [[nodiscard]] f32 read_f32(std::span<const std::byte> bytes, usize offset) noexcept {
        return std::bit_cast<f32>(read_u32(bytes, offset));
    }

    [[nodiscard]] bool is_finite(const math::vec3 &value) noexcept {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    }

    /// <summary>
    /// True for a triangle with three distinct vertices and a non-zero area.
    /// </summary>
    [[nodiscard]] bool is_proper_triangle(std::span<const math::vec3> positions, u32 a, u32 b, u32 c) noexcept {
        if (a == b || b == c || a == c) {
            return false;
        }
        const math::vec3 edgeA = positions[b] - positions[a];
        const math::vec3 edgeB = positions[c] - positions[a];
        const math::vec3 cross = glm::cross(edgeA, edgeB);
        return glm::dot(cross, cross) > 0.0f;
    }

    [[nodiscard]] core::error jolt_failure(const char *what, const JPH::String &message) {
        return core::make_error(physics_error::SHAPE_CREATE_FAILED, "{}: {}", what, message.c_str());
    }

    void fill_mesh_settings(const collision_mesh_asset &mesh, f32 scale, JPH::MeshShapeSettings &settings) {
        auto &vertices = settings.mTriangleVertices;
        vertices.reserve(mesh.vertex_count());
        for (const auto &position : mesh.positions()) {
            const auto point = position * scale;
            vertices.emplace_back(point.x, point.y, point.z);
        }
        const auto indices = mesh.indices();
        auto &triangles = settings.mIndexedTriangles;
        triangles.reserve(mesh.triangle_count());
        for (usize at = 0; at + 2 < indices.size(); at += 3) {
            triangles.emplace_back(indices[at], indices[at + 1], indices[at + 2], 0u);
        }
        settings.Sanitize();
    }

    // Jolt tests area in mesh space, before any node scale. Retry only after an actual loss and keep the
    // original settings unless more faces survive. Power-of-two units keep the rescale exact in both directions.
    [[nodiscard]] f32 prepare_triangles(const collision_mesh_asset &mesh, JPH::MeshShapeSettings &settings) {
        fill_mesh_settings(mesh, 1.0f, settings);
        if (settings.mIndexedTriangles.size() == mesh.triangle_count()) {
            return 1.0f;
        }
        const auto positions = mesh.positions();
        const auto indices = mesh.indices();
        f32 smallest = 1.0f;
        for (usize at = 0; at + 2 < indices.size(); at += 3) {
            const auto &origin = positions[indices[at]];
            const auto cross = glm::cross(positions[indices[at + 1]] - origin, positions[indices[at + 2]] - origin);
            smallest = std::min(smallest, glm::dot(cross, cross));
        }
        // The squared cross product grows with the fourth power. Jolt rejects <= 1e-12 and scales
        // below 1e-6. Leave headroom for its area test and keep the reciprocal above the scale limit.
        if (smallest > 1.0e-12f) {
            return 1.0f;
        }
        f32 scale = 1.0f;
        while (smallest <= 1.0e-10f && scale < 524288.0f) {
            scale *= 2.0f;
            smallest *= 16.0f;
        }
        for (const auto &point : positions) {
            if (!is_finite(point * scale)) {
                return 1.0f;
            }
        }
        JPH::MeshShapeSettings enlarged = {};
        fill_mesh_settings(mesh, scale, enlarged);
        if (enlarged.mIndexedTriangles.size() <= settings.mIndexedTriangles.size()) {
            return 1.0f;
        }
        settings.mTriangleVertices = std::move(enlarged.mTriangleVertices);
        settings.mIndexedTriangles = std::move(enlarged.mIndexedTriangles);
        return 1.0f / scale;
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

collision_mesh_asset::collision_mesh_asset() {}

collision_mesh_asset::~collision_mesh_asset() {}


/*===========================================================================*/
/*===========================================================================*/
// Public methods

core::result<collision_mesh_asset> collision_mesh_asset::from_geometry(
  std::span<const math::vec3> positions,
  std::span<const u32> indices
) {
    if (indices.size() % 3 != 0) {
        return core::make_error(
          physics_error::GEOMETRY_INVALID,
          "index count {} is not a multiple of three",
          indices.size()
        );
    }
    if (positions.size() > 0xFFFFFFFFu) {
        return core::make_error(physics_error::GEOMETRY_INVALID, "too many vertices");
    }
    for (usize index = 0; index < positions.size(); ++index) {
        if (!is_finite(positions[index])) {
            return core::make_error(physics_error::GEOMETRY_INVALID, "position {} is not finite", index);
        }
    }
    const u32 vertexCount = static_cast<u32>(positions.size());
    for (usize index = 0; index < indices.size(); ++index) {
        if (indices[index] >= vertexCount) {
            return core::make_error(
              physics_error::GEOMETRY_INVALID,
              "index {} ({}) is out of range for {} vertices",
              index,
              indices[index],
              vertexCount
            );
        }
    }

    collision_mesh_asset mesh = {};
    mesh.mPositions.assign(positions.begin(), positions.end());
    mesh.mIndices.reserve(indices.size());
    for (usize triangle = 0; triangle + 2 < indices.size(); triangle += 3) {
        const u32 a = indices[triangle];
        const u32 b = indices[triangle + 1];
        const u32 c = indices[triangle + 2];
        if (!is_proper_triangle(positions, a, b, c)) {
            continue;
        }
        mesh.mIndices.push_back(a);
        mesh.mIndices.push_back(b);
        mesh.mIndices.push_back(c);
    }
    if (mesh.mIndices.empty()) {
        return core::make_error(physics_error::GEOMETRY_INVALID, "no non-degenerate triangle");
    }
    for (const math::vec3 &position : mesh.mPositions) {
        mesh.mBounds.expand(position);
    }
    return mesh;
}

core::result<collision_mesh_asset> collision_mesh_asset::from_payload(std::span<const std::byte> payload) {
    if (payload.size() < HEADER_BYTES) {
        return core::make_error(physics_error::GEOMETRY_INVALID, "payload shorter than its header");
    }
    const u32 vertexCount = read_u32(payload, 0);
    const u32 indexCount = read_u32(payload, 4);
    const usize positionsOffset = HEADER_BYTES;
    const usize positionsBytes = static_cast<usize>(vertexCount) * 12;
    const usize indicesOffset = align_section(positionsOffset + positionsBytes);
    const usize indicesBytes = static_cast<usize>(indexCount) * 4;
    if (indicesOffset > payload.size() || indicesBytes > payload.size() - indicesOffset) {
        return core::make_error(physics_error::GEOMETRY_INVALID, "payload declares more data than it holds");
    }

    std::vector<math::vec3> positions(vertexCount);
    for (usize index = 0; index < vertexCount; ++index) {
        const usize at = positionsOffset + index * 12;
        positions[index] = math::vec3(read_f32(payload, at), read_f32(payload, at + 4), read_f32(payload, at + 8));
    }
    std::vector<u32> indices(indexCount);
    for (usize index = 0; index < indexCount; ++index) {
        indices[index] = read_u32(payload, indicesOffset + index * 4);
    }
    return from_geometry(positions, indices);
}

std::vector<std::byte> collision_mesh_asset::to_payload() const {
    const usize positionsOffset = HEADER_BYTES;
    const usize positionsBytes = mPositions.size() * 12;
    const usize indicesOffset = align_section(positionsOffset + positionsBytes);
    const usize indicesBytes = mIndices.size() * 4;
    std::vector<std::byte> payload(align_section(indicesOffset + indicesBytes));

    write_u32(payload, 0, static_cast<u32>(mPositions.size()));
    write_u32(payload, 4, static_cast<u32>(mIndices.size()));
    for (usize index = 0; index < mPositions.size(); ++index) {
        const usize at = positionsOffset + index * 12;
        write_f32(payload, at, mPositions[index].x);
        write_f32(payload, at + 4, mPositions[index].y);
        write_f32(payload, at + 8, mPositions[index].z);
    }
    for (usize index = 0; index < mIndices.size(); ++index) {
        write_u32(payload, indicesOffset + index * 4, mIndices[index]);
    }
    return payload;
}

u32 collision_mesh_asset::retained_triangle_count() const {
    if (mIndices.empty()) {
        return 0;
    }
    const jolt_runtime::guard runtime = {};
    JPH::MeshShapeSettings settings = {};
    static_cast<void>(prepare_triangles(*this, settings));
    return static_cast<u32>(settings.mIndexedTriangles.size());
}

void collision_mesh_asset::set_shapes(std::shared_ptr<const detail::collision_mesh_shapes> shapes) noexcept {
    mShapes = std::move(shapes);
}


/*===========================================================================*/
/*===========================================================================*/
// Jolt shape construction (collision_mesh_internal.h)

core::result<JPH::RefConst<JPH::Shape>> detail::build_mesh_shape(const collision_mesh_asset &mesh) {
    JPH::MeshShapeSettings settings = {};
    const f32 inverse = prepare_triangles(mesh, settings);
    const JPH::Shape::ShapeResult created = settings.Create();
    if (created.HasError()) {
        return jolt_failure("mesh shape", created.GetError());
    }
    if (inverse != 1.0f) {
        JPH::ScaledShapeSettings restore(created.Get(), JPH::Vec3::sReplicate(inverse));
        restore.mUserData = MESH_UNIT_CONVERSION;
        const auto scaled = restore.Create();
        if (scaled.HasError()) {
            return jolt_failure("mesh units", scaled.GetError());
        }
        return JPH::RefConst<JPH::Shape>(scaled.Get());
    }
    return JPH::RefConst<JPH::Shape>(created.Get());
}

core::result<JPH::RefConst<JPH::Shape>> detail::build_convex_shape(const collision_mesh_asset &mesh, f32 convexRadius) {
    JPH::Array<JPH::Vec3> points = {};
    points.reserve(mesh.vertex_count());
    for (const math::vec3 &position : mesh.positions()) {
        points.push_back(jolt::to_jolt(position));
    }

    JPH::ConvexHullShapeSettings settings(points, convexRadius);
    const JPH::Shape::ShapeResult created = settings.Create();
    if (created.HasError()) {
        return jolt_failure("convex hull", created.GetError());
    }
    return JPH::RefConst<JPH::Shape>(created.Get());
}

/*===========================================================================*/
/*===========================================================================*/
// The outline of a convex hull

core::result<convex_hull_outline> outline_convex_hull(const collision_mesh_asset &mesh, f32 convexRadius) {
    // Jolt is set up for the call (a caller may hold no physics world or loader), and the shape goes before it does.
    const jolt_runtime::guard runtime = {};
    // The radius the shape builder passes (shape_builder.cpp append_convex), so the outline is the hull it collides
    // with.
    CONJURE_TRY_ASSIGN(
      const JPH::RefConst<JPH::Shape> shape,
      detail::build_convex_shape(mesh, std::max(convexRadius, 0.0f))
    );
    if (shape->GetSubType() != JPH::EShapeSubType::ConvexHull) {
        return core::make_error(physics_error::SHAPE_CREATE_FAILED, "convex hull: Jolt built no convex hull shape");
    }
    const JPH::ConvexHullShape &hull = static_cast<const JPH::ConvexHullShape &>(*shape);

    // Jolt keeps the hull's points about its centre of mass; the mesh's space is that centre away.
    const JPH::Vec3 centre = hull.GetCenterOfMass();
    convex_hull_outline outline = {};
    outline.corners.reserve(hull.GetNumPoints());
    for (JPH::uint point = 0; point < hull.GetNumPoints(); ++point) {
        outline.corners.push_back(jolt::from_jolt(hull.GetPoint(point) + centre));
    }

    // Each face's edges, from corner to corner around it; an edge two faces share is kept once.
    std::vector<JPH::uint> face = {};
    for (JPH::uint faceIndex = 0; faceIndex < hull.GetNumFaces(); ++faceIndex) {
        face.resize(hull.GetNumVerticesInFace(faceIndex));
        const JPH::uint written = hull.GetFaceVertices(
          faceIndex,
          static_cast<JPH::uint>(face.size()),
          face.data()
        );
        const usize count = std::min<usize>(written, face.size());
        for (usize vertex = 0; vertex < count; ++vertex) {
            const u32 from = static_cast<u32>(face[vertex]);
            const u32 to = static_cast<u32>(face[(vertex + 1) % count]);
            outline.edges.push_back({std::min(from, to), std::max(from, to)});
        }
    }
    std::sort(outline.edges.begin(), outline.edges.end());
    outline.edges.erase(std::unique(outline.edges.begin(), outline.edges.end()), outline.edges.end());
    return outline;
}
}
