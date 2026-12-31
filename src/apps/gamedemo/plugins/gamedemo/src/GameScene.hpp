#pragma once

#include <memory>

#include <vine/Ptr.hpp>

namespace vn::graphics
{
class CubeMap;
class Scene;
} // namespace vn::graphics

namespace gamedemo::kit
{
class Level;
} // namespace gamedemo::kit

namespace gamedemo
{

/**
 * @brief Build-time knobs of the demo scene.
 */
struct GameSceneOptions
{
    int stress_level{ 1 }; ///< Multiplier of decorative floating lanterns (1 = the default plaza field, 0 = none).
};


/**
 * @brief Builds and animates the demo's 3D world from the level's block list.
 *
 * @details
 * - The opaque scene is assembled into a handful of static material batches plus instanced draws (trees, lamps,
 *   stress lanterns), so hundreds of blocks cost only a few dozen draw calls.
 * - Transparent content (window glass, balustrade glass, additive lamp halos and drifting fireflies) lives in a
 *   second scene passed to the pipeline as its forward-only transparent content; both forward and deferred pictures
 *   composite it with depth occlusion.
 * - Lighting is a dusk rig: a warm shadow-casting sun, a cool sky fill, two plaza lamps, the monument glow and
 *   three warm interior lights, filling the shading ABI's eight typed light slots.
 * - GameScene::update() advances the rotating monument rings and the firefly positions; the caller publishes the
 *   scenes afterwards so the next frame draws the new state.
 */
class GameScene
{
  public:
    explicit GameScene(GameSceneOptions options = {});
    ~GameScene();

    GameScene(const GameScene&)            = delete;
    GameScene& operator=(const GameScene&) = delete;

  public:
    /**
     * @brief Builds the opaque and transparent scenes for @p level and adds the lighting rig to both.
     *
     * @details
     * - Both scenes receive a root group named for diagnostics and their content; the opaque scene gets every solid
     *   architectural and prop mesh plus the instanced props, the transparent scene gets glazing, halos and the
     *   animated firefly point cloud.
     * - Calls are content-thread acts and must run before the scenes are first published.
     *
     * @param level              Level whose blocks define the world.
     * @param opaque_scene       Scene receiving opaque geometry and lights.
     * @param transparent_scene  Scene receiving transparent geometry and its own light rig.
     */
    void build(const kit::Level& level, vn::graphics::Scene& opaque_scene, vn::graphics::Scene& transparent_scene);

    /**
     * @brief Advances the animated content by one frame interval.
     *
     * @param delta_seconds Elapsed wall-clock seconds since the previous update; non-positive values are ignored.
     */
    void update(double delta_seconds);

    /**
     * @brief Returns the procedural sky cube map used as the pipeline background.
     *
     * @return The sky map; valid after build().
     */
    const vn::sptr<vn::graphics::CubeMap>& sky() const noexcept;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace gamedemo
