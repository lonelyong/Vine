#pragma once

#include <vine/robotics/robot_core_global.hpp>

#include <vine/String.hpp>

#include "SceneObject.hpp"

VN_ROBOTICS_WORKCELL_NS_BEGIN

/**
 * @brief A reference frame of the workcell: a scene object that IS one coordinate frame and nothing else.
 *
 * @details
 * - WHAT IT CARRIES: an identity (its name) and a pose (its base frame, mounted on a parent frame or on the world
 *   frame). It has no body, no joints and no attributes of its own, so a cell can state a pose that matters - a
 *   pedestal, a tool position, a measuring point - without giving it geometry it does not have (`G1`, `G8`).
 * - IT IS A `SceneObject`, NOT A FOURTH CONCEPT: mounting, renaming, removing, the parent/child tree and the workcell's
 *   name and cycle rules are the frame tree's, which every scene object already obtains from the base (`G1`, `G5`).
 * - ONE KIND, ONE MEMBER `kind()`: the kind a writer states, a tree prints and a properties panel names comes from here,
 *   so a reader never has to cast to a body class to ask what it is looking at (`G12`).
 *
 * @note It does not derive anything itself: the whole type is its kind. A scene object that earns attributes is a new
 *       class beside this one, not a subclass of it (`G8`, `G12`).
 */
class VN_ROBOTICS_CORE_API Coordinate final : public SceneObject {
  public:
    /**
     * @brief Constructs a coordinate with the given name.
     *
     * @details
     * - The name is the ONLY identity a coordinate has: the scene-edit product layer refuses an empty name, and
     *   `WorkcellIO` refuses to export an unnamed object (the format references every object by name).
     *   `Workcell::addObject()` keeps the uniqueness rule for the names it is given.
     *
     * @param name The coordinate's name.
     */
    explicit Coordinate(const String& name);

    /**
     * @brief Destroys the coordinate.
     */
    ~Coordinate() override;

  public:
    /**
     * @brief Returns the object kind.
     *
     * @return SceneObjectKind::Coordinate.
     */
    SceneObjectKind kind() const override;
};

VN_ROBOTICS_WORKCELL_NS_END
