#pragma once

#include <vine/robotics/robot_core_global.hpp>

#include <vine/INameable.hpp>
#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/Ptr.hpp>
#include <vine/robotics/kinematics/Frame.hpp>

VN_ROBOTICS_WORKCELL_NS_BEGIN

/**
 * @brief A named member of a coordinate-frame tree: an identity plus the frame it hangs from.
 *
 * @details
 * - THE ONE IDENTITY TWO KINDS OF MEMBER SHARE: a device `Link` and a scene `SceneObject` are both "something with a
 *   name whose pose is read relative to a base frame" - a link hangs from the joint that carries it inside a device
 *   definition, a scene object hangs from its mount frame inside a workcell. Before this type, each spelled the name,
 *   the `INameable` implementation and the base-frame accessor itself (`G1`).
 * - THE FRAME IS BORROWED, NEVER OWNED HERE: a scene object owns its base frame (`SceneObject` keeps the
 *   `unique_ptr` and hands this base the pointer), while a link's base frame is the joint frame its `Device` owns. The
 *   base therefore holds a non-owning pointer and states no lifetime of its own; that difference is exactly why the
 *   two kinds are not one type (`G14`, `2.35`).
 * - It is the single class parent of both: the name implementation and the borrowed base frame live once for a
 *   device link and a scene object alike (`G1`), and the metatype chain stays one `vn::Object` per object (a second
 *   `Object` base under `RigidObject` would be a diamond with two `getType()` - see `D19`).
 */
class VN_ROBOTICS_CORE_API FramedObject : public vn::Object, public vn::INameable {
    VN_OBJECT_META_DECL;

  public:
    /**
     * @brief Returns the member's name.
     *
     * @return The name; empty until one is set.
     */
    const String& name() const noexcept override
    {
        return name_;
    }

    /**
     * @brief Sets the member's name.
     *
     * @details
     * - Uniqueness is the OWNER's rule, not this type's: a `Workcell` refuses a duplicate object name and a device
     *   definition refuses a duplicate link name, each with its own sentence (`G1`).
     *
     * @param name The new name.
     */
    void setName(const String& name) override
    {
        name_ = name;
    }

    /**
     * @brief Returns the base frame this member hangs from.
     *
     * @return The base frame, or null before the owner attaches it.
     */
    rptr<kinematics::Frame> baseFrame()
    {
        return base_frame_;
    }

    /**
     * @brief Returns the base frame this member hangs from.
     *
     * @return The base frame, or null before the owner attaches it.
     */
    rptr<const kinematics::Frame> baseFrame() const
    {
        return base_frame_;
    }

    /**
     * @brief Records the frame the member hangs from.
     *
     * @details
     * - A COMMAND OF THE OWNER, NOT OF THE MEMBER: `Device::init()` points a link at the joint frame it built, and a
     *   `SceneObject` points itself at the frame it owns. The caller that owns the frame tree is the one allowed to
     *   move a member inside it (`G4`).
     *
     * @param frame The base frame; null detaches the member.
     */
    void setBaseFrame(rptr<kinematics::Frame> frame)
    {
        base_frame_ = frame;
    }

  protected:
    FramedObject() = default;

    /**
     * @brief Constructs a member with its name.
     *
     * @param name The member's name.
     */
    explicit FramedObject(const String& name)
      : name_(name)
    {}

  private:
    String                     name_;
    rptr<kinematics::Frame> base_frame_{ nullptr };
};

VN_ROBOTICS_WORKCELL_NS_END
