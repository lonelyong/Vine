#pragma once

#include <vine/robotics/robot_core_global.hpp>

#include <vine/INameable.hpp>
#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/raw_ptr.hpp>
#include <vine/robotics/kinematics/Frame.hpp>

#include "FramedObject.hpp"
#include "IRigidBody.hpp"

VN_ROBOTICS_WORKCELL_NS_BEGIN

class Device;

/**
 * @brief A kinematic link of a Device.
 *
 * A link is a rigid body that participates in the device's kinematics: it
 * implements `IRigidBody` and owns the visuals and collisions it carries. It is
 * owned by a Device through a smart pointer and is deliberately NOT a
 * SceneObject: the workcell manages device-level objects only, so per-link
 * objects never appear in the scene.
 *
 * A link owns no coordinate system of its own. Its base frame is the frame it
 * hangs from in the kinematic chain: the device base frame for the base link,
 * and the joint frame for every other link. All body geometry (visuals,
 * collisions, auxiliary frames) is expressed relative to that frame.
 */
class VN_ROBOTICS_CORE_API Link : public FramedObject, public IRigidBody {
    VN_OBJECT_META_DECL;

  public:
    /**
     * @brief Constructs a link with the given name.
     *
     * @param name The link name.
     */
    explicit Link(const String& name);

    /**
     * @brief Destroys the link.
     */
    ~Link() override;

  public:
    /**
     * @brief Returns the link's visual shapes.
     *
     * @return The visuals.
     */
    std::vector<Visual>& visuals() override
    {
        return visuals_;
    }

    /**
     * @brief Returns the link's visual shapes.
     *
     * @return The visuals.
     */
    const std::vector<Visual>& visuals() const override
    {
        return visuals_;
    }

    /**
     * @brief Replaces the link's visual shapes.
     *
     * @param visuals The new visuals.
     */
    void setVisuals(const std::vector<Visual>& visuals) override
    {
        visuals_ = visuals;
    }

    /**
     * @brief Returns the link's collision shapes.
     *
     * @return The collisions.
     */
    std::vector<Collision>& collisions() override
    {
        return collisions_;
    }

    /**
     * @brief Returns the link's collision shapes.
     *
     * @return The collisions.
     */
    const std::vector<Collision>& collisions() const override
    {
        return collisions_;
    }

    /**
     * @brief Replaces the link's collision shapes.
     *
     * @param collisions The new collisions.
     */
    void setCollisions(const std::vector<Collision>& collisions) override
    {
        collisions_ = collisions;
    }

    /**
     * @brief Returns the device that owns this link.
     *
     * @return The device, or null when not attached to one.
     */
    raw_ptr<Device> device() const
    {
        return device_;
    }

    /**
     * @brief Sets the device that owns this link.
     *
     * @param dev The owning device, or null to detach.
     */
    void setDevice(raw_ptr<Device> dev)
    {
        device_ = dev;
    }

    /**
     * @brief Checks whether this link carries no geometry.
     *
     * A virtual link has neither visuals nor collision shapes; it only
     * participates in the kinematic chain.
     *
     * @return true when the link has no geometry.
     */
    bool isVirtual() const
    {
        return visuals_.empty() && collisions_.empty();
    }

    /**
     * @brief Copies the definition state (name + rigid body) from another link.
     *
     * Used by DeviceData deep-cloning. The parent frame and the owning device
     * are intentionally left null; the caller rebinds them.
     *
     * @param other The source link.
     */
    void copyFrom(const Link& other);

  private:
    std::vector<Visual>    visuals_;
    std::vector<Collision> collisions_;
    raw_ptr<Device>        device_{ nullptr };
};

VN_ROBOTICS_WORKCELL_NS_END
