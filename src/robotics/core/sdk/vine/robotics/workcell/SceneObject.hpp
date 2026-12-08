#pragma once

#include <vine/robotics/robot_core_global.hpp>

#include <memory>
#include <vector>

#include <vine/INameable.hpp>
#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/math/Isometry3.hpp>
#include <vine/raw_ptr.hpp>
#include <vine/robotics/kinematics/Frame.hpp>

#include "FramedObject.hpp"

VN_ROBOTICS_WORKCELL_NS_BEGIN

class Workcell;

/**
 * @brief Kind of a scene object.
 *
 * @details
 * - The kind is the ONE discriminator a reader branches on (a tree's kind column, a properties row, the writer that
 *   has to name the object's XML type); the concrete class is what a caller that needs its behaviour casts to.
 * - `Coordinate` is a scene object that carries no body and no attributes: it exists so a cell can state a pose that
 *   matters (a pedestal, a tool position, a measurement point) without inventing geometry for it, which is why it is
 *   not a `RigidObject` with an empty body (`G1`, `G8`).
 */
enum class SceneObjectKind
{
    Device,
    RigidObject,
    Coordinate,
};

/**
 * @brief Base class of user-managed objects in a Workcell.
 *
 * A SceneObject is something the user adds/removes/finds in the workcell
 * (a robot, a scanner, a part, a table, ...). The Workcell owns every
 * SceneObject (unique ownership); this base exposes identity (via INameable)
 * plus each object's own coordinate frames. Deriving from vn::Object makes
 * every scene object part of the Object type system (isKindOf / obj_cast).
 *
 * Parent/child relationships are NOT stored explicitly. They are derived from
 * the coordinate-frame tree: every object owns a base frame, and an object is
 * a child of another when its base frame hangs (directly or transitively)
 * from a frame owned by that other object. The queries live on the object
 * (parentObject(), childObjects(), isDescendantOf()) and Workcell::descendantsOf().
 */
class VN_ROBOTICS_CORE_API SceneObject : public FramedObject {
    VN_OBJECT_META_DECL;

  public:
    /**
     * @brief Destroys the scene object.
     */
    ~SceneObject() override = default;

    /**
     * @brief Returns the object kind.
     *
     * @return The kind.
     */
    virtual SceneObjectKind kind() const = 0;

    /**
     * @brief Returns every frame of this object: base + joints + ends.
     *
     * The pointers are non-owning; the frames are owned by this object and
     * remain valid while the object lives.
     *
     * @return The frames.
     */
    const std::vector<raw_ptr<kinematics::Frame>>& frames() const
    {
        return frames_;
    }

    /**
     * @brief Returns the workcell that owns this object.
     *
     * @return The owning workcell, or null when the object is not in one.
     */
    raw_ptr<Workcell> workcell() const
    {
        return workcell_;
    }

    /**
     * @brief Returns the object this object is directly mounted on.
     *
     * Resolved through the coordinate-frame tree: the parent object is the
     * one that owns this object's base-frame parent. Returns null when the
     * object is a top-level object (mounted on the workcell world frame) or
     * is not part of a workcell.
     *
     * @return The parent object, or null.
     */
    raw_ptr<SceneObject> parentObject() const;

    /**
     * @brief Returns the objects directly mounted on this object.
     *
     * @return The child objects.
     */
    std::vector<raw_ptr<SceneObject>> childObjects() const;

    /**
     * @brief Checks whether this object is a direct child of the given object.
     *
     * @param parent The candidate parent object.
     * @return true when the given object is the direct parent.
     */
    bool isChildOf(raw_ptr<const SceneObject> parent) const;

    /**
     * @brief Checks whether this object is a descendant of the given object.
     *
     * A descendant is any object whose base frame hangs transitively from the
     * given object's base frame in the coordinate-frame tree. An object is
     * not considered its own descendant.
     *
     * @param ancestor The candidate ancestor object.
     * @return true when the given object is an ancestor.
     */
    bool isDescendantOf(raw_ptr<const SceneObject> ancestor) const;

    /**
     * @brief Sets the fixed transform of the base frame.
     *
     * @param tf The new pose relative to the parent frame.
     */
    void setBaseTransform(const math::Isometry3d& tf)
    {
        owned_base_frame_->setFixedTransform(tf);
    }

  protected:
    /**
     * @brief Creates the base frame and registers it in the frame registry.
     */
    SceneObject()
      : owned_base_frame_(std::make_unique<kinematics::Frame>())
    {
        setBaseFrame(owned_base_frame_.get());
        frames_.push_back(owned_base_frame_.get());
    }

    /**
     * @brief Constructs a scene object with the given name.
     *
     * @param name The object name.
     */
    explicit SceneObject(const String& name)
      : FramedObject(name)
      , owned_base_frame_(std::make_unique<kinematics::Frame>())
    {
        setBaseFrame(owned_base_frame_.get());
        frames_.push_back(owned_base_frame_.get());
    }

  protected:
    /// The base frame this object OWNS; the inherited `baseFrame()` borrows it.
    std::unique_ptr<kinematics::Frame>      owned_base_frame_;
    std::vector<raw_ptr<kinematics::Frame>> frames_;
    raw_ptr<Workcell>                       workcell_{ nullptr };

    friend class Workcell;
};

VN_ROBOTICS_WORKCELL_NS_END
