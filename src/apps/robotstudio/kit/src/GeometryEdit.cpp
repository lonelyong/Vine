#include <robotstudio/kit/GeometryEdit.hpp>

#include <algorithm>
#include <filesystem>
#include <utility>
#include <vector>

#include <vine/intrusive_ptr.hpp>
#include <vine/io/IoError.hpp>
#include <vine/meshio/MeshLoader.hpp>
#include <vine/models/Box.hpp>
#include <vine/models/Cone.hpp>
#include <vine/models/Cylinder.hpp>
#include <vine/models/Ellipsoid.hpp>
#include <vine/models/Mesh.hpp>
#include <vine/models/Sphere.hpp>
#include <vine/robotics/workcell/Collision.hpp>
#include <vine/robotics/workcell/Visual.hpp>

#include "GeometryBuild.hpp"

namespace robotstudio::kit
{

namespace
{

/**
 * @brief The loader's own set, spelled the way a picker filter wants it (no leading dot).
 *
 * @return The extensions; the storage lives for the program's lifetime.
 */
std::vector<vn::String> meshExtensions()
{
    std::vector<vn::String> extensions;
    for (const vn::String& extension : vn::meshio::MeshLoader::supportedExtensions()) {
        extensions.push_back(!extension.empty() && extension.data()[0] == u'.' ? extension.substr(1) : extension);
    }
    return extensions;
}

/**
 * @brief Builds one box from its full dimensions.
 *
 * @param source  The source; `size_mm` is read.
 * @param portion Unused: a primitive reads no file.
 * @return The box, or the refusal.
 */
ShapeBuildResult buildBox(const GeometrySource& source, vn::progress::ProgressRange portion)
{
    (void)portion;
    if (!detail::dimensionsPositive(source.size_mm, kDimensionX | kDimensionY | kDimensionZ)) {
        return { {}, vn::String(u8"a box needs positive width, height and depth") };
    }
    return { vn::make_intrusive<vn::models::Box>(static_cast<float>(source.size_mm.x),
                                                 static_cast<float>(source.size_mm.y),
                                                 static_cast<float>(source.size_mm.z)),
             {} };
}

/**
 * @brief Builds one cylinder from its radius and height.
 *
 * @param source  The source; `size_mm.x` is the radius and `size_mm.y` the height.
 * @param portion Unused: a primitive reads no file.
 * @return The cylinder, or the refusal.
 */
ShapeBuildResult buildCylinder(const GeometrySource& source, vn::progress::ProgressRange portion)
{
    (void)portion;
    if (!detail::dimensionsPositive(source.size_mm, kDimensionX | kDimensionY)) {
        return { {}, vn::String(u8"a cylinder needs a positive radius and height") };
    }
    return { vn::make_intrusive<vn::models::Cylinder>(static_cast<float>(source.size_mm.x),
                                                      static_cast<float>(source.size_mm.y)),
             {} };
}

/**
 * @brief Builds one sphere from its radius.
 *
 * @param source  The source; `size_mm.x` is the radius.
 * @param portion Unused: a primitive reads no file.
 * @return The sphere, or the refusal.
 */
ShapeBuildResult buildSphere(const GeometrySource& source, vn::progress::ProgressRange portion)
{
    (void)portion;
    if (!detail::dimensionsPositive(source.size_mm, kDimensionX)) {
        return { {}, vn::String(u8"a sphere needs a positive radius") };
    }
    return { vn::make_intrusive<vn::models::Sphere>(static_cast<float>(source.size_mm.x)), {} };
}

/**
 * @brief Builds one cone from its base radius and height.
 *
 * @param source  The source; `size_mm.x` is the base radius and `size_mm.y` the height.
 * @param portion Unused: a primitive reads no file.
 * @return The cone, or the refusal.
 */
ShapeBuildResult buildCone(const GeometrySource& source, vn::progress::ProgressRange portion)
{
    (void)portion;
    if (!detail::dimensionsPositive(source.size_mm, kDimensionX | kDimensionY)) {
        return { {}, vn::String(u8"a cone needs a positive radius and height") };
    }
    return { vn::make_intrusive<vn::models::Cone>(static_cast<float>(source.size_mm.x),
                                                  static_cast<float>(source.size_mm.y)),
             {} };
}

/**
 * @brief Builds one ellipsoid from its three semi-axes.
 *
 * @param source  The source; `size_mm` is the semi-axes along X, Y and Z.
 * @param portion Unused: a primitive reads no file.
 * @return The ellipsoid, or the refusal.
 */
ShapeBuildResult buildEllipsoid(const GeometrySource& source, vn::progress::ProgressRange portion)
{
    (void)portion;
    if (!detail::dimensionsPositive(source.size_mm, kDimensionX | kDimensionY | kDimensionZ)) {
        return { {}, vn::String(u8"an ellipsoid needs positive radii") };
    }
    return { vn::make_intrusive<vn::models::Ellipsoid>(static_cast<float>(source.size_mm.x),
                                                       static_cast<float>(source.size_mm.y),
                                                       static_cast<float>(source.size_mm.z)),
             {} };
}

/**
 * @brief Builds one mesh from the file the source names.
 *
 * @param source  The source; `file` is read.
 * @param portion The progress range the read reports into.
 * @return The mesh, or the refusal.
 */
ShapeBuildResult buildMesh(const GeometrySource& source, vn::progress::ProgressRange portion)
{
    if (source.file.empty()) {
        return { {}, vn::String(u8"a mesh geometry needs a file") };
    }
    return readShapeFile(source.file, std::move(portion));
}

/**
 * @brief The stored dimensions of a box, or nothing when the shape is not a box.
 *
 * @param shape The stored shape.
 * @return The full dimensions, or nothing.
 */
std::optional<vn::math::Vec3d> sizeOfBox(const vn::models::Shape& shape)
{
    const auto* const box = dynamic_cast<const vn::models::Box*>(&shape);
    if (box == nullptr) {
        return std::nullopt;
    }
    return vn::math::Vec3d(box->width(), box->height(), box->depth());
}

/**
 * @brief The stored dimensions of a cylinder, or nothing when the shape is not a cylinder.
 *
 * @param shape The stored shape.
 * @return Radius, height, 0; or nothing.
 */
std::optional<vn::math::Vec3d> sizeOfCylinder(const vn::models::Shape& shape)
{
    const auto* const cylinder = dynamic_cast<const vn::models::Cylinder*>(&shape);
    if (cylinder == nullptr) {
        return std::nullopt;
    }
    return vn::math::Vec3d(cylinder->radius(), cylinder->height(), 0.0);
}

/**
 * @brief The stored dimensions of a sphere, or nothing when the shape is not a sphere.
 *
 * @param shape The stored shape.
 * @return Radius, 0, 0; or nothing.
 */
std::optional<vn::math::Vec3d> sizeOfSphere(const vn::models::Shape& shape)
{
    const auto* const sphere = dynamic_cast<const vn::models::Sphere*>(&shape);
    if (sphere == nullptr) {
        return std::nullopt;
    }
    return vn::math::Vec3d(sphere->radius(), 0.0, 0.0);
}

/**
 * @brief The stored dimensions of a cone, or nothing when the shape is not a cone.
 *
 * @param shape The stored shape.
 * @return Base radius, height, 0; or nothing.
 */
std::optional<vn::math::Vec3d> sizeOfCone(const vn::models::Shape& shape)
{
    const auto* const cone = dynamic_cast<const vn::models::Cone*>(&shape);
    if (cone == nullptr) {
        return std::nullopt;
    }
    return vn::math::Vec3d(cone->radius(), cone->height(), 0.0);
}

/**
 * @brief The stored dimensions of an ellipsoid, or nothing when the shape is not an ellipsoid.
 *
 * @param shape The stored shape.
 * @return The three semi-axes; or nothing.
 */
std::optional<vn::math::Vec3d> sizeOfEllipsoid(const vn::models::Shape& shape)
{
    const auto* const ellipsoid = dynamic_cast<const vn::models::Ellipsoid*>(&shape);
    if (ellipsoid == nullptr) {
        return std::nullopt;
    }
    return vn::math::Vec3d(ellipsoid->radiusX(), ellipsoid->radiusY(), ellipsoid->radiusZ());
}

/**
 * @brief The one grammar table: every kind this build can create, in surface order.
 *
 * @return The rows; the storage lives for the program's lifetime.
 */
const std::vector<GeometryTypeInfo>& table()
{
    static const std::vector<vn::String> mesh_extensions = meshExtensions();
    static const std::vector<GeometryTypeInfo> rows{
        { vn::models::Box::desc(), vn::String(u8"box"), {}, kDimensionX | kDimensionY | kDimensionZ, buildBox, sizeOfBox },
        { vn::models::Cylinder::desc(), vn::String(u8"cylinder"), {}, kDimensionX | kDimensionY, buildCylinder,
          sizeOfCylinder },
        { vn::models::Sphere::desc(), vn::String(u8"sphere"), {}, kDimensionX, buildSphere, sizeOfSphere },
        { vn::models::Cone::desc(), vn::String(u8"cone"), {}, kDimensionX | kDimensionY, buildCone, sizeOfCone },
        { vn::models::Ellipsoid::desc(), vn::String(u8"ellipsoid"), {}, kDimensionX | kDimensionY | kDimensionZ,
          buildEllipsoid, sizeOfEllipsoid },
        { vn::models::Mesh::desc(), vn::String(u8"mesh"), std::span<const vn::String>(mesh_extensions), 0, buildMesh,
          nullptr },
    };
    return rows;
}

} // namespace

std::span<const GeometryTypeInfo> geometryTypes() noexcept
{
    return table();
}

const GeometryTypeInfo* geometryTypeOf(const vn::Type* type) noexcept
{
    if (type == nullptr) {
        return nullptr;
    }
    for (const GeometryTypeInfo& row : table()) {
        if (row.type == type) {
            return &row;
        }
    }
    return nullptr;
}

const GeometryTypeInfo* geometryTypeOfShape(const vn::models::Shape& shape) noexcept
{
    const vn::Type* const type = shape.getType();
    for (const GeometryTypeInfo& row : table()) {
        if (type != nullptr && type->isSubclassOf(row.type)) {
            return &row;
        }
    }
    return nullptr;
}

const GeometryTypeInfo* geometryTypeFromToken(const vn::String& token) noexcept
{
    for (const GeometryTypeInfo& row : table()) {
        if (row.token == token) {
            return &row;
        }
    }
    return nullptr;
}

ShapeBuildResult buildShape(const GeometrySource& source, vn::progress::ProgressRange portion)
{
    const GeometryTypeInfo* const row = geometryTypeOf(source.type);
    if (row == nullptr || row->create == nullptr) {
        return { {}, vn::String(u8"this build cannot create the stated geometry type") };
    }
    return row->create(source, std::move(portion));
}

ShapeBuildResult readShapeFile(const vn::String& file, vn::progress::ProgressRange portion)
{
    if (file.empty()) {
        return { {}, vn::String(u8"a mesh geometry needs a file") };
    }

    vn::meshio::MeshLoader loader;
    auto                   loaded = loader.loadMerged(std::filesystem::path(file.as_std_u8str()), std::move(portion));
    if (!loaded) {
        return { {}, vn::String(u8"could not read the mesh (") +
                   vn::String::fromUtf8(vn::io::ioErrorName(loaded.error())) + vn::String(u8")") };
    }
    return { loaded.take(), {} };
}

std::optional<vn::math::Vec3d> geometrySize(const vn::models::Shape& shape)
{
    const GeometryTypeInfo* const row = geometryTypeOfShape(shape);
    if (row == nullptr || row->size_of == nullptr) {
        return std::nullopt;
    }
    return row->size_of(shape);
}

GeometryPlacement geometryPlacement(const vn::math::Isometry3d& tf)
{
    GeometryPlacement placement;
    placement.offset_mm    = { tf.translation.x, tf.translation.y, tf.translation.z };
    placement.rotation_deg = detail::rotationOfPose(tf);
    return placement;
}

vn::String addCollisionBody(vn::robotics::workcell::IRigidBody& body,
                            const vn::intrusive_ptr<vn::models::Shape>& shape, const GeometryPlacement& placement)
{
    if (shape == nullptr) {
        return vn::String(u8"a geometry needs a shape");
    }
    if (!detail::isFinite(placement.offset_mm) || !detail::isFinite(placement.rotation_deg)) {
        return vn::String(u8"the placement is not a finite value");
    }

    vn::robotics::workcell::Collision collision;
    collision.setShape(shape);
    collision.setTf(detail::poseTransform(placement));
    body.collisions().push_back(std::move(collision));
    return {};
}

vn::String addVisualBody(vn::robotics::workcell::IRigidBody& body,
                         const vn::intrusive_ptr<vn::models::Shape>& shape, const GeometryPlacement& placement)
{
    if (shape == nullptr) {
        return vn::String(u8"a geometry needs a shape");
    }
    if (!detail::isFinite(placement.offset_mm) || !detail::isFinite(placement.rotation_deg)) {
        return vn::String(u8"the placement is not a finite value");
    }

    vn::robotics::workcell::Visual visual;
    visual.setShape(shape);
    visual.setTf(detail::poseTransform(placement));
    body.visuals().push_back(std::move(visual));
    return {};
}

vn::String removeCollisionBody(vn::robotics::workcell::IRigidBody& body, std::size_t collision_index)
{
    std::vector<vn::robotics::workcell::Collision>& collisions = body.collisions();
    if (collision_index >= collisions.size()) {
        return vn::String(u8"the body has no collision at index ") +
               vn::String::number(static_cast<long long>(collision_index));
    }

    collisions.erase(collisions.begin() + static_cast<std::ptrdiff_t>(collision_index));
    return {};
}

vn::String removeVisualBody(vn::robotics::workcell::IRigidBody& body, std::size_t visual_index)
{
    std::vector<vn::robotics::workcell::Visual>& visuals = body.visuals();
    if (visual_index >= visuals.size()) {
        return vn::String(u8"the body has no visual at index ") +
               vn::String::number(static_cast<long long>(visual_index));
    }

    visuals.erase(visuals.begin() + static_cast<std::ptrdiff_t>(visual_index));
    return {};
}

vn::String setCollisionBody(vn::robotics::workcell::IRigidBody& body, std::size_t collision_index,
                            const vn::intrusive_ptr<vn::models::Shape>& shape, const GeometryPlacement& placement)
{
    std::vector<vn::robotics::workcell::Collision>& collisions = body.collisions();
    if (collision_index >= collisions.size()) {
        return vn::String(u8"the body has no collision at index ") +
               vn::String::number(static_cast<long long>(collision_index));
    }
    if (shape == nullptr) {
        return vn::String(u8"a geometry needs a shape");
    }
    if (!detail::isFinite(placement.offset_mm) || !detail::isFinite(placement.rotation_deg)) {
        return vn::String(u8"the placement is not a finite value");
    }

    vn::robotics::workcell::Collision& collision = collisions[collision_index];
    collision.setShape(shape);
    collision.setTf(detail::poseTransform(placement));
    return {};
}

vn::String setVisualBody(vn::robotics::workcell::IRigidBody& body, std::size_t visual_index,
                         const vn::intrusive_ptr<vn::models::Shape>& shape, const GeometryPlacement& placement)
{
    std::vector<vn::robotics::workcell::Visual>& visuals = body.visuals();
    if (visual_index >= visuals.size()) {
        return vn::String(u8"the body has no visual at index ") +
               vn::String::number(static_cast<long long>(visual_index));
    }
    if (shape == nullptr) {
        return vn::String(u8"a geometry needs a shape");
    }
    if (!detail::isFinite(placement.offset_mm) || !detail::isFinite(placement.rotation_deg)) {
        return vn::String(u8"the placement is not a finite value");
    }

    // The material binding is a different fact with its own edit (`assign_visual_material`): only the geometry moves
    // (`G1`, `G6`).
    vn::robotics::workcell::Visual& visual = visuals[visual_index];
    visual.setShape(shape);
    visual.setTf(detail::poseTransform(placement));
    return {};
}

} // namespace robotstudio::kit
