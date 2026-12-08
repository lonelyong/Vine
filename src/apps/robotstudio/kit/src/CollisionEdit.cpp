#include <robotstudio/kit/CollisionEdit.hpp>

#include <array>
#include <span>
#include <utility>

#include <vine/intrusive_ptr.hpp>
#include <vine/models/Box.hpp>
#include <vine/models/Cylinder.hpp>
#include <vine/models/Shape.hpp>
#include <vine/models/Sphere.hpp>

#include "CollisionBuild.hpp"

namespace robotstudio::kit
{

namespace
{

/// The primitives in the order a surface lists them: the vocabulary's order, stated once.
constexpr std::array<CollisionShape, 3> kCollisionShapes{ CollisionShape::Box, CollisionShape::Cylinder,
                                                          CollisionShape::Sphere };

} // namespace

std::span<const CollisionShape> collisionShapes() noexcept
{
    return kCollisionShapes;
}

vn::String collisionShapeName(CollisionShape shape)
{
    switch (shape) {
        case CollisionShape::Box:
            return vn::String(u8"box");
        case CollisionShape::Cylinder:
            return vn::String(u8"cylinder");
        case CollisionShape::Sphere:
            return vn::String(u8"sphere");
    }
    return {};
}

std::optional<CollisionShape> collisionShapeFromName(const vn::String& name)
{
    for (const CollisionShape shape : kCollisionShapes) {
        if (collisionShapeName(shape) == name) {
            return shape;
        }
    }
    return std::nullopt;
}

vn::String addCollisionBody(vn::robotics::workcell::IRigidBody& body, const CollisionSpec& spec)
{
    vn::robotics::workcell::Collision collision;
    if (vn::String reason = detail::makeCollision(spec, collision); !reason.empty()) {
        return reason;
    }

    body.collisions().push_back(std::move(collision));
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

std::optional<CollisionSpec> collisionSpec(const vn::robotics::workcell::Collision& collision)
{
    const vn::intrusive_ptr<vn::models::Shape>& shape = collision.shape();
    if (shape == nullptr) {
        return std::nullopt;
    }

    CollisionSpec spec;
    spec.offset   = { collision.tf().translation.x, collision.tf().translation.y, collision.tf().translation.z };
    spec.rotation = detail::rotationOfPose(collision.tf());

    switch (shape->shapeType()) {
        case vn::models::ShapeType::Box: {
            const auto* const box = dynamic_cast<const vn::models::Box*>(shape.get());
            if (box == nullptr) {
                return std::nullopt;
            }
            spec.shape = CollisionShape::Box;
            spec.size  = { box->width(), box->height(), box->depth() };
            return spec;
        }
        case vn::models::ShapeType::Cylinder: {
            const auto* const cylinder = dynamic_cast<const vn::models::Cylinder*>(shape.get());
            if (cylinder == nullptr) {
                return std::nullopt;
            }
            spec.shape = CollisionShape::Cylinder;
            spec.size  = { cylinder->radius(), cylinder->height(), 0.0 };
            return spec;
        }
        case vn::models::ShapeType::Sphere: {
            const auto* const sphere = dynamic_cast<const vn::models::Sphere*>(shape.get());
            if (sphere == nullptr) {
                return std::nullopt;
            }
            spec.shape = CollisionShape::Sphere;
            spec.size  = { sphere->radius(), 0.0, 0.0 };
            return spec;
        }
        default:
            return std::nullopt;
    }
}

} // namespace robotstudio::kit
