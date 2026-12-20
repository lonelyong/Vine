#pragma once

#include <vine/robotics/robot_core_global.hpp>

#include <vine/String.hpp>

#include "IRigidBody.hpp"
#include "SceneObject.hpp"

VN_ROBOTICS_WORKCELL_NS_BEGIN

/**
 * @brief A standalone rigid body placed in the workcell (table, part, fence,
 *        fixture, ...).
 *
 * A RigidObject is a scene-managed object that has no device semantics: no
 * joints, no degrees of freedom, no kinematics. It implements `IRigidBody` and
 * owns the geometry (visuals + collisions) it carries.
 */
class VN_ROBOTICS_CORE_API RigidObject : public SceneObject, public IRigidBody {
    VN_OBJECT_META_DECL;

  public:
    /**
     * @brief Constructs a rigid object with the given name.
     *
     * @param name The object name.
     */
    explicit RigidObject(const String& name);

    /**
     * @brief Destroys the rigid object.
     */
    ~RigidObject() override;

  public:
    /**
     * @brief Returns the object kind.
     *
     * @return SceneObjectKind::RigidObject.
     */
    SceneObjectKind kind() const override;

    /**
     * @brief Returns the object's visual shapes.
     *
     * @return The visuals.
     */
    std::vector<Visual>& visuals() override
    {
        return visuals_;
    }

    /**
     * @brief Returns the object's visual shapes.
     *
     * @return The visuals.
     */
    const std::vector<Visual>& visuals() const override
    {
        return visuals_;
    }

    /**
     * @brief Replaces the object's visual shapes.
     *
     * @param visuals The new visuals.
     */
    void setVisuals(const std::vector<Visual>& visuals) override
    {
        visuals_ = visuals;
    }

    /**
     * @brief Returns the object's collision shapes.
     *
     * @return The collisions.
     */
    std::vector<Collision>& collisions() override
    {
        return collisions_;
    }

    /**
     * @brief Returns the object's collision shapes.
     *
     * @return The collisions.
     */
    const std::vector<Collision>& collisions() const override
    {
        return collisions_;
    }

    /**
     * @brief Replaces the object's collision shapes.
     *
     * @param collisions The new collisions.
     */
    void setCollisions(const std::vector<Collision>& collisions) override
    {
        collisions_ = collisions;
    }

  private:
    std::vector<Visual>    visuals_;
    std::vector<Collision> collisions_;
};

VN_ROBOTICS_WORKCELL_NS_END
