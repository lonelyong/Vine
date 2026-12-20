#pragma once

#include <vine/robotics/robot_core_global.hpp>

#include <vector>

#include "Collision.hpp"
#include "Visual.hpp"

VN_ROBOTICS_WORKCELL_NS_BEGIN

/**
 * @brief A rigid body: the visual and collision geometry one owner carries.
 *
 * @details
 * - WHAT IT UNIFIES: a device `Link` and a scene `RigidObject` are different things - one is a member of a device
 *   DEFINITION hanging in a kinematic chain, the other a scene INSTANCE mounted in the workcell tree - but both ARE
 *   rigid bodies: each owns the same pair of geometry lists. A place whose subject is the body (a collision edit,
 *   a body-facts read, a scene walk) states this interface and accepts either owner (`G1`, `G13`, `2.33`).
 * - WHAT IT DOES NOT UNIFY: identity, the parent relation and the edit transaction. A link edits through its
 *   device's definition and a rigid object through its scene's content, so a caller that needs those keeps the
 *   concrete type (`G14`).
 * - WHY AN INTERFACE WITH THE STATE IN THE OWNERS: `SceneObject` already derives `vn::Object`, so a class parent
 *   over both owners would put a second `Object` base under `Link`/`RigidObject` - a diamond with two `getType()`,
 *   the one metatype `obj_cast` relies on - and virtual inheritance would move layout and ABI (`D19`, `G10`).
 *   Each owner therefore stores its own two lists and implements the accessors; the interface carries no state.
 * - It carries the module's export macro and one metatype descriptor (`VN_DECLARE_INTERFACE` here, defined once by
 *   `VN_DEFINE_INTERFACE` in `IRigidBody.cpp`): both owners list it in their `VN_OBJECT_META_IMPL`, so
 *   `isKindOf<IRigidBody>()` / `obj_cast<IRigidBody>()` answer for a link and a rigid object alike.
 *
 * @note
 * - The base-frame accessor a posed-body consumer needs joins with the first consumer that poses a body (`RS5`'s
 *   collision query); today every caller holds the concrete owner and reads `FramedObject::baseFrame()` itself.
 */
class VN_ROBOTICS_CORE_API IRigidBody {
    VN_DECLARE_INTERFACE(IRigidBody)

  public:
    /**
     * @brief Destroys the interface handle.
     */
    virtual ~IRigidBody() = default;

    /**
     * @brief Returns the visual shapes.
     *
     * @return The visuals; borrowed, owned by the implementing body.
     */
    virtual std::vector<Visual>& visuals() = 0;

    /**
     * @brief Returns the visual shapes.
     *
     * @return The visuals; borrowed, owned by the implementing body.
     */
    virtual const std::vector<Visual>& visuals() const = 0;

    /**
     * @brief Replaces the visual shapes.
     *
     * @param visuals The new visuals.
     */
    virtual void setVisuals(const std::vector<Visual>& visuals) = 0;

    /**
     * @brief Returns the collision shapes.
     *
     * @return The collisions; borrowed, owned by the implementing body.
     */
    virtual std::vector<Collision>& collisions() = 0;

    /**
     * @brief Returns the collision shapes.
     *
     * @return The collisions; borrowed, owned by the implementing body.
     */
    virtual const std::vector<Collision>& collisions() const = 0;

    /**
     * @brief Replaces the collision shapes.
     *
     * @param collisions The new collisions.
     */
    virtual void setCollisions(const std::vector<Collision>& collisions) = 0;
};

VN_ROBOTICS_WORKCELL_NS_END
