#pragma once

#include <vine/Ptr.hpp>

namespace vn::graphics
{
class Group;
class Scene;
} // namespace vn::graphics

namespace gamedemo::kit
{
class Level;
} // namespace gamedemo::kit

namespace gamedemo
{

/**
 * @brief Builds the scene graph for a level: one placed box geometry per level block.
 *
 * @param level Level whose blocks become scene nodes; borrowed.
 * @return The root group owning every block node.
 */
vn::sptr<vn::graphics::Group> buildSceneRoot(const kit::Level& level);

/**
 * @brief Adds the demo's fixed lighting rig (ambient fill, shadow-casting sun and cool fill) to a scene.
 *
 * @param scene Scene receiving the lights; borrowed.
 */
void addSceneLighting(vn::graphics::Scene& scene);

} // namespace gamedemo
