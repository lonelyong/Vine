#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/models/Mesh.hpp>
#include <vine/models/MixedMesh.hpp>
#include <vine/models/QuadMesh.hpp>
#include <vine/models/TriangleMesh.hpp>

/// Shared face-topology helpers for the kit's structural mesh operations (triangles/quads/mixed, indexed or not).
namespace meshstudio::kit::detail
{

/// Sentinel for an index that names no vertex.
constexpr std::uint32_t kNoIndex = 0xFFFFFFFFu;

enum class FaceLayout : std::uint8_t
{
    Triangles,
    Quads,
    Mixed,
};

/// @return The face layout of @p mesh, or nullopt for a shape without polygon faces.
inline std::optional<FaceLayout> faceLayoutOf(const vn::models::Mesh& mesh)
{
    if (dynamic_cast<const vn::models::TriangleMesh*>(&mesh) != nullptr) {
        return FaceLayout::Triangles;
    }
    if (dynamic_cast<const vn::models::QuadMesh*>(&mesh) != nullptr) {
        return FaceLayout::Quads;
    }
    if (dynamic_cast<const vn::models::MixedMesh*>(&mesh) != nullptr) {
        return FaceLayout::Mixed;
    }
    return std::nullopt;
}

struct FaceTopology {
    std::vector<std::uint32_t> corners;
    std::vector<std::uint32_t> offsets; ///< Mixed layout only: one boundary per face plus the terminal count.
};

/// @return Face count for a complete topology (0 when a fixed layout's corner count does not divide evenly).
inline std::size_t faceCountOf(const FaceLayout layout, const FaceTopology& topology) noexcept
{
    switch (layout) {
        case FaceLayout::Triangles:
            return topology.corners.size() % 3u == 0u ? topology.corners.size() / 3u : 0u;
        case FaceLayout::Quads:
            return topology.corners.size() % 4u == 0u ? topology.corners.size() / 4u : 0u;
        case FaceLayout::Mixed:
            return topology.offsets.size() >= 2u ? topology.offsets.size() - 1u : 0u;
    }
    return 0u;
}

/// @return Number of corners of one face.
inline std::vector<std::uint32_t> faceSizes(const FaceLayout layout, const FaceTopology& topology)
{
    const std::size_t          count = faceCountOf(layout, topology);
    std::vector<std::uint32_t> sizes;
    sizes.reserve(count);
    if (layout == FaceLayout::Mixed) {
        for (std::size_t face = 0; face < count; ++face) {
            sizes.push_back(topology.offsets[face + 1u] - topology.offsets[face]);
        }
    }
    else {
        sizes.assign(count, layout == FaceLayout::Triangles ? 3u : 4u);
    }
    return sizes;
}

/// Reads the corner stream (using indices when present, sequential vertices otherwise); refuses dangling indices.
inline bool extractFaces(const vn::models::Mesh& mesh, const FaceLayout layout, FaceTopology& out)
{
    out = {};
    const std::size_t vertices = mesh.vertexCount();
    if (vertices == 0u) {
        return false;
    }
    if (mesh.hasIndices()) {
        const auto indices = mesh.indices();
        out.corners.assign(indices.begin(), indices.end());
    }
    else {
        out.corners.reserve(vertices);
        for (std::size_t vertex = 0; vertex < vertices; ++vertex) {
            out.corners.push_back(static_cast<std::uint32_t>(vertex));
        }
    }
    if (out.corners.empty()) {
        return false;
    }
    for (const std::uint32_t corner : out.corners) {
        if (corner >= vertices) {
            out = {};
            return false;
        }
    }
    if (layout == FaceLayout::Mixed) {
        const auto* mixed = dynamic_cast<const vn::models::MixedMesh*>(&mesh);
        if (mixed == nullptr) {
            out = {};
            return false;
        }
        const auto offsets = mixed->faceOffsets();
        if (offsets.size() < 2u || offsets.front() != 0u || offsets.back() != out.corners.size()) {
            out = {};
            return false;
        }
        out.offsets.assign(offsets.begin(), offsets.end());
        for (std::size_t face = 0; face + 1u < out.offsets.size(); ++face) {
            if (out.offsets[face + 1u] < out.offsets[face] + 3u) {
                out = {};
                return false;
            }
        }
    }
    if (faceCountOf(layout, out) == 0u) {
        out = {};
        return false;
    }
    return true;
}

/// Builds an indexed mesh of @p layout from the supplied channels.
inline vn::sptr<vn::models::Mesh> buildIndexedMesh(const FaceLayout layout, vn::models::Vec3fArray positions,
                                                   vn::models::Vec3fArray normals, vn::models::Vec2fArray texcoords,
                                                   vn::models::Vec4fArray colors, vn::models::UInt32Array indices,
                                                   vn::models::UInt32Array offsets, const vn::String& name)
{
    const auto fill = [&](vn::models::Mesh& mesh) {
        mesh.setName(name);
        mesh.setPositions(std::move(positions));
        if (!normals.empty()) {
            mesh.setNormals(std::move(normals));
        }
        if (!texcoords.empty()) {
            mesh.setTexcoords(std::move(texcoords));
        }
        if (!colors.empty()) {
            mesh.setColors(std::move(colors));
        }
    };
    auto assign = [&](vn::models::Mesh& mesh) {
        fill(mesh);
        mesh.setIndices(std::move(indices));
    };
    switch (layout) {
        case FaceLayout::Triangles: {
            auto mesh = vn::make_shared<vn::models::TriangleMesh>();
            assign(*mesh);
            return mesh;
        }
        case FaceLayout::Quads: {
            auto mesh = vn::make_shared<vn::models::QuadMesh>();
            assign(*mesh);
            return mesh;
        }
        case FaceLayout::Mixed: {
            auto mesh = vn::make_shared<vn::models::MixedMesh>();
            assign(*mesh);
            mesh->setFaceOffsets(std::move(offsets));
            return mesh;
        }
    }
    return {};
}

/// @return Copy of @p mesh's valid normal channel negated, or empty when the channel is absent/invalid.
inline vn::models::Vec3fArray negatedNormals(const vn::models::Mesh& mesh)
{
    const auto positions = mesh.positions();
    const auto normals   = mesh.normals();
    if (normals.size() != positions.size()) {
        return {};
    }
    vn::models::Vec3fArray result;
    result.reserve(normals.size());
    for (const auto& normal : normals) {
        result.emplace_back(-normal.x, -normal.y, -normal.z);
    }
    return result;
}

} // namespace meshstudio::kit::detail
