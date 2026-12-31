#include "GameMesh.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include <vine/Buffer.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/Primitive.hpp>

namespace gamedemo
{

namespace
{

/// Two pi constant used by the curved-shape generators.
constexpr double kTwoPi = 6.28318530717958647692;

/**
 * @brief Appends one textured, flat-normal quad.
 *
 * @param mesh    Mesh to append to.
 * @param p       Four corner positions in counter-clockwise outside order.
 * @param normal  Outward unit normal of the quad.
 * @param uv      Four texture coordinates matching the corners.
 */
void addQuad(MeshData& mesh, const Vec3d p[4], const Vec3f& normal, const Vec2f uv[4])
{
    const auto base = static_cast<std::uint32_t>(mesh.positions.size());
    for (int corner = 0; corner < 4; ++corner) {
        mesh.positions.emplace_back(static_cast<float>(p[corner].x), static_cast<float>(p[corner].y), static_cast<float>(p[corner].z));
        mesh.normals.push_back(normal);
        mesh.texcoords.push_back(uv[corner]);
    }
    mesh.indices.push_back(base);
    mesh.indices.push_back(base + 1u);
    mesh.indices.push_back(base + 2u);
    mesh.indices.push_back(base);
    mesh.indices.push_back(base + 2u);
    mesh.indices.push_back(base + 3u);
}

} // namespace

void addBox(MeshData& mesh, const Vec3d& min, const Vec3d& max, const BoxUv& uv)
{
    const double dx = max.x - min.x;
    const double dy = max.y - min.y;
    const double dz = max.z - min.z;
    const double ux = dx * uv.u_per_meter;
    const double uy = dy * uv.u_per_meter;
    const double vy = dy * uv.v_per_meter;
    const double vz = dz * uv.v_per_meter;

    // +X
    {
        const Vec3d p[4] = { { max.x, min.y, min.z }, { max.x, max.y, min.z }, { max.x, max.y, max.z }, { max.x, min.y, max.z } };
        const Vec2f t[4] = { { 0.0f, static_cast<float>(vz) }, { static_cast<float>(uy), static_cast<float>(vz) }, { static_cast<float>(uy), 0.0f }, { 0.0f, 0.0f } };
        addQuad(mesh, p, Vec3f{ 1.0f, 0.0f, 0.0f }, t);
    }
    // -X
    {
        const Vec3d p[4] = { { min.x, max.y, min.z }, { min.x, min.y, min.z }, { min.x, min.y, max.z }, { min.x, max.y, max.z } };
        const Vec2f t[4] = { { 0.0f, static_cast<float>(vz) }, { static_cast<float>(uy), static_cast<float>(vz) }, { static_cast<float>(uy), 0.0f }, { 0.0f, 0.0f } };
        addQuad(mesh, p, Vec3f{ -1.0f, 0.0f, 0.0f }, t);
    }
    // +Y
    {
        const Vec3d p[4] = { { max.x, max.y, min.z }, { min.x, max.y, min.z }, { min.x, max.y, max.z }, { max.x, max.y, max.z } };
        const Vec2f t[4] = { { 0.0f, static_cast<float>(vz) }, { static_cast<float>(ux), static_cast<float>(vz) }, { static_cast<float>(ux), 0.0f }, { 0.0f, 0.0f } };
        addQuad(mesh, p, Vec3f{ 0.0f, 1.0f, 0.0f }, t);
    }
    // -Y
    {
        const Vec3d p[4] = { { min.x, min.y, min.z }, { max.x, min.y, min.z }, { max.x, min.y, max.z }, { min.x, min.y, max.z } };
        const Vec2f t[4] = { { 0.0f, static_cast<float>(vz) }, { static_cast<float>(ux), static_cast<float>(vz) }, { static_cast<float>(ux), 0.0f }, { 0.0f, 0.0f } };
        addQuad(mesh, p, Vec3f{ 0.0f, -1.0f, 0.0f }, t);
    }
    // +Z
    {
        const Vec3d p[4] = { { min.x, min.y, max.z }, { max.x, min.y, max.z }, { max.x, max.y, max.z }, { min.x, max.y, max.z } };
        const Vec2f t[4] = { { 0.0f, 0.0f }, { static_cast<float>(ux), 0.0f }, { static_cast<float>(ux), static_cast<float>(vy) }, { 0.0f, static_cast<float>(vy) } };
        addQuad(mesh, p, Vec3f{ 0.0f, 0.0f, 1.0f }, t);
    }
    // -Z
    {
        const Vec3d p[4] = { { min.x, max.y, min.z }, { max.x, max.y, min.z }, { max.x, min.y, min.z }, { min.x, min.y, min.z } };
        const Vec2f t[4] = { { 0.0f, 0.0f }, { static_cast<float>(ux), 0.0f }, { static_cast<float>(ux), static_cast<float>(vy) }, { 0.0f, static_cast<float>(vy) } };
        addQuad(mesh, p, Vec3f{ 0.0f, 0.0f, -1.0f }, t);
    }
}

void addCylinder(MeshData& mesh, const Vec3d& base, double radius, double height, double u_tiles, double v_tiles, int segments)
{
    const int segs = std::max(segments, 3);
    const double z0 = base.z;
    const double z1 = base.z + height;

    // Side band: bottom/top vertices carry radial normals; the seam is duplicated with its own UVs.
    const auto side_base = static_cast<std::uint32_t>(mesh.positions.size());
    for (int i = 0; i <= segs; ++i) {
        const double angle = kTwoPi * static_cast<double>(i) / static_cast<double>(segs);
        const double cx = std::cos(angle);
        const double sy = std::sin(angle);
        const float u = static_cast<float>(u_tiles * static_cast<double>(i) / static_cast<double>(segs));
        mesh.positions.emplace_back(static_cast<float>(base.x + radius * cx), static_cast<float>(base.y + radius * sy), static_cast<float>(z0));
        mesh.normals.emplace_back(static_cast<float>(cx), static_cast<float>(sy), 0.0f);
        mesh.texcoords.emplace_back(u, static_cast<float>(v_tiles));
        mesh.positions.emplace_back(static_cast<float>(base.x + radius * cx), static_cast<float>(base.y + radius * sy), static_cast<float>(z1));
        mesh.normals.emplace_back(static_cast<float>(cx), static_cast<float>(sy), 0.0f);
        mesh.texcoords.emplace_back(u, 0.0f);
    }
    for (int i = 0; i < segs; ++i) {
        const std::uint32_t low = side_base + static_cast<std::uint32_t>(i) * 2u;
        const std::uint32_t high = low + 1u;
        const std::uint32_t next_low = low + 2u;
        const std::uint32_t next_high = next_low + 1u;
        mesh.indices.insert(mesh.indices.end(), { low, next_low, next_high, low, next_high, high });
    }

    // Top cap: fan around +Z, planar UVs.
    {
        const std::uint32_t centre = static_cast<std::uint32_t>(mesh.positions.size());
        mesh.positions.emplace_back(static_cast<float>(base.x), static_cast<float>(base.y), static_cast<float>(z1));
        mesh.normals.emplace_back(0.0f, 0.0f, 1.0f);
        mesh.texcoords.emplace_back(0.5f, 0.5f);
        const std::uint32_t rim = static_cast<std::uint32_t>(mesh.positions.size());
        for (int i = 0; i <= segs; ++i) {
            const double angle = kTwoPi * static_cast<double>(i) / static_cast<double>(segs);
            const double cx = std::cos(angle);
            const double sy = std::sin(angle);
            mesh.positions.emplace_back(static_cast<float>(base.x + radius * cx), static_cast<float>(base.y + radius * sy), static_cast<float>(z1));
            mesh.normals.emplace_back(0.0f, 0.0f, 1.0f);
            mesh.texcoords.emplace_back(static_cast<float>(0.5 + 0.5 * cx), static_cast<float>(0.5 + 0.5 * sy));
        }
        for (int i = 0; i < segs; ++i) {
            const std::uint32_t a = rim + static_cast<std::uint32_t>(i);
            mesh.indices.insert(mesh.indices.end(), { centre, a, a + 1u });
        }
    }

    // Bottom cap: reversed fan around -Z.
    {
        const std::uint32_t centre = static_cast<std::uint32_t>(mesh.positions.size());
        mesh.positions.emplace_back(static_cast<float>(base.x), static_cast<float>(base.y), static_cast<float>(z0));
        mesh.normals.emplace_back(0.0f, 0.0f, -1.0f);
        mesh.texcoords.emplace_back(0.5f, 0.5f);
        const std::uint32_t rim = static_cast<std::uint32_t>(mesh.positions.size());
        for (int i = 0; i <= segs; ++i) {
            const double angle = kTwoPi * static_cast<double>(i) / static_cast<double>(segs);
            const double cx = std::cos(angle);
            const double sy = std::sin(angle);
            mesh.positions.emplace_back(static_cast<float>(base.x + radius * cx), static_cast<float>(base.y + radius * sy), static_cast<float>(z0));
            mesh.normals.emplace_back(0.0f, 0.0f, -1.0f);
            mesh.texcoords.emplace_back(static_cast<float>(0.5 + 0.5 * cx), static_cast<float>(0.5 + 0.5 * sy));
        }
        for (int i = 0; i < segs; ++i) {
            const std::uint32_t a = rim + static_cast<std::uint32_t>(i);
            mesh.indices.insert(mesh.indices.end(), { centre, a + 1u, a });
        }
    }
}

void addSphere(MeshData& mesh, const Vec3d& center, const Vec3d& radii, double u_tiles, double v_tiles, int segments, int rings)
{
    const int segs = std::max(segments, 3);
    const int rows = std::max(rings, 2);
    const double rx = std::max(radii.x, 1e-6);
    const double ry = std::max(radii.y, 1e-6);
    const double rz = std::max(radii.z, 1e-6);
    const auto  base = static_cast<std::uint32_t>(mesh.positions.size());

    for (int row = 0; row <= rows; ++row) {
        const double theta = 3.14159265358979323846 * static_cast<double>(row) / static_cast<double>(rows);
        const double sin_t = std::sin(theta);
        const double cos_t = std::cos(theta);
        for (int col = 0; col <= segs; ++col) {
            const double phi = kTwoPi * static_cast<double>(col) / static_cast<double>(segs);
            const double cos_p = std::cos(phi);
            const double sin_p = std::sin(phi);
            const double x = sin_t * cos_p;
            const double y = sin_t * sin_p;
            const double z = cos_t;
            mesh.positions.emplace_back(static_cast<float>(center.x + rx * x), static_cast<float>(center.y + ry * y), static_cast<float>(center.z + rz * z));
            const double nx = x / rx;
            const double ny = y / ry;
            const double nz = z / rz;
            const double len = std::sqrt(nx * nx + ny * ny + nz * nz);
            mesh.normals.emplace_back(static_cast<float>(nx / len), static_cast<float>(ny / len), static_cast<float>(nz / len));
            mesh.texcoords.emplace_back(static_cast<float>(u_tiles * static_cast<double>(col) / static_cast<double>(segs)),
                                        static_cast<float>(v_tiles * static_cast<double>(row) / static_cast<double>(rows)));
        }
    }

    const int columns = segs + 1;
    for (int row = 0; row < rows; ++row) {
        for (int col = 0; col < segs; ++col) {
            const std::uint32_t a = base + static_cast<std::uint32_t>(row * columns + col);
            const std::uint32_t b = a + 1u;
            const std::uint32_t c = a + static_cast<std::uint32_t>(columns);
            const std::uint32_t d = c + 1u;
            if (row > 0) {
                mesh.indices.insert(mesh.indices.end(), { a, c, b });
            }
            if (row + 1 < rows) {
                mesh.indices.insert(mesh.indices.end(), { b, c, d });
            }
        }
    }
}

void addTorus(MeshData& mesh, const Vec3d& center, double major_radius, double minor_radius, int major_segments, int minor_segments)
{
    const int major = std::max(major_segments, 3);
    const int minor = std::max(minor_segments, 3);
    const auto base = static_cast<std::uint32_t>(mesh.positions.size());
    for (int i = 0; i <= major; ++i) {
        const double u = kTwoPi * static_cast<double>(i) / static_cast<double>(major);
        const double cos_u = std::cos(u);
        const double sin_u = std::sin(u);
        for (int j = 0; j <= minor; ++j) {
            const double v = kTwoPi * static_cast<double>(j) / static_cast<double>(minor);
            const double cos_v = std::cos(v);
            const double sin_v = std::sin(v);
            const double r = major_radius + minor_radius * cos_v;
            mesh.positions.emplace_back(static_cast<float>(center.x + r * cos_u), static_cast<float>(center.y + r * sin_u),
                                        static_cast<float>(center.z + minor_radius * sin_v));
            mesh.normals.emplace_back(static_cast<float>(cos_v * cos_u), static_cast<float>(cos_v * sin_u), static_cast<float>(sin_v));
            mesh.texcoords.emplace_back(static_cast<float>(i) / static_cast<float>(major), static_cast<float>(j) / static_cast<float>(minor));
        }
    }
    const int columns = minor + 1;
    for (int i = 0; i < major; ++i) {
        for (int j = 0; j < minor; ++j) {
            const std::uint32_t a = base + static_cast<std::uint32_t>(i * columns + j);
            const std::uint32_t b = a + static_cast<std::uint32_t>(columns);
            const std::uint32_t c = a + 1u;
            const std::uint32_t d = b + 1u;
            mesh.indices.insert(mesh.indices.end(), { a, b, c, b, d, c });
        }
    }
}

void appendMesh(MeshData& target, const MeshData& source, const Mat4d& transform)
{
    const auto base = static_cast<std::uint32_t>(target.positions.size());
    for (const Vec3f& position : source.positions) {
        const double x = transform(0, 0) * position.x + transform(0, 1) * position.y + transform(0, 2) * position.z + transform(0, 3);
        const double y = transform(1, 0) * position.x + transform(1, 1) * position.y + transform(1, 2) * position.z + transform(1, 3);
        const double z = transform(2, 0) * position.x + transform(2, 1) * position.y + transform(2, 2) * position.z + transform(2, 3);
        target.positions.emplace_back(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z));
    }
    for (const Vec3f& normal : source.normals) {
        const double x = transform(0, 0) * normal.x + transform(0, 1) * normal.y + transform(0, 2) * normal.z;
        const double y = transform(1, 0) * normal.x + transform(1, 1) * normal.y + transform(1, 2) * normal.z;
        const double z = transform(2, 0) * normal.x + transform(2, 1) * normal.y + transform(2, 2) * normal.z;
        const double len = std::sqrt(x * x + y * y + z * z);
        const double inv = len > 0.0 ? 1.0 / len : 1.0;
        target.normals.emplace_back(static_cast<float>(x * inv), static_cast<float>(y * inv), static_cast<float>(z * inv));
    }
    target.texcoords.insert(target.texcoords.end(), source.texcoords.begin(), source.texcoords.end());
    target.indices.reserve(target.indices.size() + source.indices.size());
    for (const std::uint32_t index : source.indices) {
        target.indices.push_back(base + index);
    }
}

void appendInstanceMatrix(const Mat4d& matrix, std::vector<float>& out)
{
    for (int index = 0; index < 16; ++index) {
        out.push_back(static_cast<float>(matrix.data[index]));
    }
}

vn::sptr<vn::graphics::Geometry> makeGeometry(const MeshData& mesh, const vn::sptr<vn::graphics::Material>& material, std::string_view name)
{
    if (mesh.empty()) {
        return {};
    }
    auto geometry = vn::make_shared<vn::graphics::Geometry>();
    if (!name.empty()) {
        geometry->setName(vn::String::fromUtf8(name));
    }
    geometry->setPositions(vn::graphics::packAttribute(mesh.positions));
    if (mesh.normals.size() == mesh.positions.size()) {
        geometry->setNormals(vn::graphics::packAttribute(mesh.normals));
    }
    if (mesh.texcoords.size() == mesh.positions.size()) {
        geometry->setTexcoords2(vn::graphics::packAttribute(mesh.texcoords));
    }
    vn::graphics::Primitive primitive;
    primitive.topology = vn::graphics::Topology::Triangles;
    primitive.indices = vn::graphics::Primitive::IndexSpan::whole(vn::graphics::packIndices(mesh.indices));
    geometry->setPrimitive(0u, std::move(primitive));
    if (material != nullptr) {
        geometry->setMaterial(material);
    }
    return geometry;
}

vn::sptr<vn::graphics::Geometry> makeInstancedGeometry(const MeshData& mesh, const vn::sptr<vn::graphics::Material>& material,
                                                       std::vector<float> instance_matrices, std::string_view name)
{
    if (mesh.empty() || instance_matrices.empty() || instance_matrices.size() % 16u != 0u) {
        return {};
    }
    auto geometry = vn::make_shared<vn::graphics::Geometry>();
    if (!name.empty()) {
        geometry->setName(vn::String::fromUtf8(name));
    }
    geometry->setPositions(vn::graphics::packAttribute(mesh.positions));
    if (mesh.normals.size() == mesh.positions.size()) {
        geometry->setNormals(vn::graphics::packAttribute(mesh.normals));
    }
    if (mesh.texcoords.size() == mesh.positions.size()) {
        geometry->setTexcoords2(vn::graphics::packAttribute(mesh.texcoords));
    }
    auto instance_buffer = vn::make_shared<vn::Buffer<float>>(std::move(instance_matrices));
    vn::graphics::Primitive primitive;
    primitive.topology = vn::graphics::Topology::Triangles;
    primitive.indices = vn::graphics::Primitive::IndexSpan::whole(vn::graphics::packIndices(mesh.indices));
    primitive.setInstanceTransforms(vn::BufferSlice<float>::whole(instance_buffer));
    geometry->setPrimitive(0u, std::move(primitive));
    if (material != nullptr) {
        geometry->setMaterial(material);
    }
    return geometry;
}

} // namespace gamedemo
