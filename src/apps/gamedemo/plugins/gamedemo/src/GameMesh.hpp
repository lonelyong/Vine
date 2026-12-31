#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/math/Vector2.hpp>
#include <vine/math/Vector3.hpp>

namespace vn::graphics
{
class Geometry;
class Material;
} // namespace vn::graphics

namespace gamedemo
{

using Vec2f = vn::math::Vec2f;
using Vec3f = vn::math::Vec3f;
using Vec3d = vn::math::Vec3d;
using Mat4d = vn::math::Mat4d;

/**
 * @brief One textured triangle mesh under construction on the CPU.
 *
 * @details
 * - Positions and normals are world-space (or unit-shape local space for an instanced prototype); every vertex carries
 *   a two-component texture coordinate. Triangles are wound counter-clockwise seen from outside.
 */
struct MeshData
{
    std::vector<Vec3f>         positions;
    std::vector<Vec3f>         normals;
    std::vector<Vec2f>         texcoords;
    std::vector<std::uint32_t> indices;

    /// True when no vertex or triangle has been appended.
    [[nodiscard]] bool empty() const noexcept
    {
        return positions.empty() || indices.empty();
    }

    /// Number of triangles in the mesh.
    [[nodiscard]] std::size_t triangleCount() const noexcept
    {
        return indices.size() / 3u;
    }
};

/// Texture density for the box faces: UV repeats per world metre.
struct BoxUv
{
    double u_per_meter{ 1.0 };
    double v_per_meter{ 1.0 };
};

/**
 * @brief Appends an axis-aligned box to a mesh.
 *
 * @details
 * - Side faces map U horizontally and V from the top edge down, so facade and brick textures appear upright.
 * - Top and bottom faces map U/V along X/Y in world units.
 *
 * @param mesh Mesh to append to.
 * @param min  Minimum corner of the box.
 * @param max  Maximum corner of the box.
 * @param uv   UV repeats per world metre.
 */
void addBox(MeshData& mesh, const Vec3d& min, const Vec3d& max, const BoxUv& uv);

/**
 * @brief Appends an upright cylinder with caps to a mesh.
 *
 * @param mesh      Mesh to append to.
 * @param base      Centre of the bottom cap (world space).
 * @param radius    Cylinder radius (> 0).
 * @param height    Cylinder height (> 0).
 * @param u_tiles   Texture repeats around the circumference.
 * @param v_tiles   Texture repeats along the height.
 * @param segments  Azimuth segments (>= 3).
 */
void addCylinder(MeshData& mesh, const Vec3d& base, double radius, double height, double u_tiles, double v_tiles, int segments = 24);

/**
 * @brief Appends an axis-aligned ellipsoid (a sphere when all radii are equal).
 *
 * @param mesh      Mesh to append to.
 * @param center    Centre in world space.
 * @param radii     Semi-axes along X / Y / Z.
 * @param u_tiles   Texture repeats around the vertical axis.
 * @param v_tiles   Texture repeats from pole to pole.
 * @param segments  Azimuth segments (>= 3).
 * @param rings     Latitude rings (>= 2).
 */
void addSphere(MeshData& mesh, const Vec3d& center, const Vec3d& radii, double u_tiles, double v_tiles, int segments = 32, int rings = 16);

/**
 * @brief Appends a torus lying in the XY plane.
 *
 * @param mesh            Mesh to append to.
 * @param center          Centre in world space.
 * @param major_radius    Distance from the centre to the tube centre (> 0).
 * @param minor_radius    Tube radius (> 0).
 * @param major_segments  Segments around the major circle.
 * @param minor_segments  Segments around the tube.
 */
void addTorus(MeshData& mesh, const Vec3d& center, double major_radius, double minor_radius, int major_segments = 48, int minor_segments = 10);

/**
 * @brief Appends @p source transformed by a rigid transform with uniform scale.
 *
 * @param target    Mesh to append to.
 * @param source    Mesh whose vertices are copied.
 * @param transform Position/rotation/uniform-scale transform.
 */
void appendMesh(MeshData& target, const MeshData& source, const Mat4d& transform);

/**
 * @brief Packs one column-major 4x4 matrix into the 16 floats an instance stream stores.
 *
 * @param matrix Matrix to pack.
 * @param out    Float vector receiving 16 scalars.
 */
void appendInstanceMatrix(const Mat4d& matrix, std::vector<float>& out);

/**
 * @brief Creates a renderable Geometry from mesh data.
 *
 * @param mesh     Mesh data; empty yields null.
 * @param material Material bound as the geometry default, or empty for none.
 * @param name     Optional geometry name for diagnostics.
 * @return The geometry, or null when @p mesh is empty.
 */
[[nodiscard]] vn::sptr<vn::graphics::Geometry> makeGeometry(const MeshData& mesh, const vn::sptr<vn::graphics::Material>& material = {},
                                                            std::string_view name = {});

/**
 * @brief Creates a draw of one mesh replicated by an instance matrix stream.
 *
 * @param mesh             Unit prototype mesh.
 * @param material         Material bound as the geometry default.
 * @param instance_matrices 16 floats per instance, column-major; its size must be a multiple of 16.
 * @param name             Optional geometry name for diagnostics.
 * @return The instanced geometry.
 */
[[nodiscard]] vn::sptr<vn::graphics::Geometry> makeInstancedGeometry(const MeshData& mesh, const vn::sptr<vn::graphics::Material>& material,
                                                                     std::vector<float> instance_matrices, std::string_view name = {});

} // namespace gamedemo
