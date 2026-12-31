#pragma once

#include "kit_global.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <vine/math/Vector3.hpp>

namespace gamedemo::kit
{

using Vec3d = vn::math::Vec3d;

/**
 * @brief The visual and gameplay role of one level block.
 */
enum class BlockKind : std::uint8_t
{
    Ground,    ///< The floor slab; the floor height is stated separately by Level::floorHeight().
    Perimeter, ///< A boundary wall keeping the player inside the playable area.
    Building,  ///< A large solid volume forming the scene skyline.
    Column,    ///< A tall narrow solid column.
    Crate,     ///< A small solid box.
    Path,      ///< A thin visual-only paved strip on the ground.
    Plaza,     ///< A thin visual-only paved square.
    Tree,      ///< A solid trunk with a decorative canopy above it.
    Lamp,      ///< A solid lamp post with a decorative glowing globe.
    Bench,     ///< A low solid bench.
    Monument,  ///< A solid central landmark with a decorative orb.
};

/**
 * @brief Reports whether a block kind blocks horizontal movement.
 *
 * @details
 * - Flat decoration (Ground, Path and Plaza) is visual only and never enters the collision set; every other kind is
 *   a solid obstacle from the floor up.
 *
 * @param kind Block kind to classify.
 * @return true when the player footprint collides with blocks of this kind.
 */
GAMEDEMO_KIT_API bool isSolidKind(BlockKind kind) noexcept;

/**
 * @brief One axis-aligned box of the generated level.
 *
 * @details
 * - The same record drives the visual node and the horizontal collider, so the scene the player sees and the
 *   scene the player walks against cannot disagree (`G1`, `G13`).
 * - `center` and `half_extent` are world-space values in the Z-up world.
 */
struct GAMEDEMO_KIT_API Block
{
    std::string name;                   ///< Stable node name shown in scene diagnostics.
    BlockKind   kind{ BlockKind::Crate }; ///< Role of the block; Ground is excluded from collision.
    Vec3d       center{};               ///< World-space centre of the box.
    Vec3d       half_extent{};          ///< Half size along X / Y / Z; every component is positive.
};

/**
 * @brief The playable level: its blocks, floor height and spawn pose, plus floor-only collision queries.
 *
 * @details
 * - The level owns the single description of the environment. The graphics layer builds its scene from blocks();
 *   the player controller resolves movement against the same blocks through moveOnFloor().
 * - Collision is intentionally a simple flat-floor model: the player walks on the horizontal plane at
 *   floorHeight(), and every block for which isSolidKind() is true is a solid wall from that floor up. There is no
 *   gravity, step-up or ceiling collision in this demo.
 * - The object is a value with immutable geometry after construction: it is safe to share by const reference with
 *   the player controller.
 */
class GAMEDEMO_KIT_API Level
{
  public:
    /**
     * @brief Constructs a level from its block list, spawn pose and floor height.
     *
     * @param blocks       All blocks of the level, including the Ground visual slab if one is wanted.
     * @param spawn_feet  Initial feet position of the player; its Z is ignored and floor_height is used.
     * @param spawn_yaw   Initial view yaw in radians (0 looks along +X, pi/2 looks along +Y).
     * @param floor_height World-space Z of the walkable floor (default 0).
     */
    Level(std::vector<Block> blocks, Vec3d spawn_feet, double spawn_yaw, double floor_height = 0.0);

  public:
    /**
     * @brief Returns every block of the level, in construction order.
     *
     * @return The blocks, borrowed; the vector lives as long as the level.
     */
    const std::vector<Block>& blocks() const noexcept;

    /**
     * @brief Returns the world-space Z of the walkable floor.
     *
     * @return The floor height.
     */
    double floorHeight() const noexcept;

    /**
     * @brief Returns the initial feet position of the player.
     *
     * @return Spawn feet position with Z equal to floorHeight().
     */
    Vec3d spawnFeet() const noexcept;

    /**
     * @brief Returns the initial view yaw in radians.
     *
     * @return Spawn yaw; 0 looks along +X and pi/2 looks along +Y.
     */
    double spawnYaw() const noexcept;

    /**
     * @brief Moves a circular player footprint across the floor and resolves it against every solid block.
     *
     * @details
     * - Movement is horizontal only: the Z component of @p displacement is ignored and the result's Z is always
     *   floorHeight(). The input is split into substeps no longer than half @p radius, so a fast frame cannot
     *   tunnel through a thin wall.
     * - Each substep pushes the footprint circle out of overlapping solid boxes (every kind for which
     *   isSolidKind() is true) and repeats the pass a few times so corners between two boxes resolve cleanly. The
     *   push direction is the shortest exit, which produces natural sliding along walls.
     * - Preconditions: @p radius is finite and positive; the starting position is not deeply inside a solid block.
     *
     * @param feet         Current feet position; only X and Y are read.
     * @param displacement Requested horizontal displacement in world units.
     * @param radius       Radius of the circular player footprint in world units.
     * @return The resolved feet position on the floor.
     */
    Vec3d moveOnFloor(const Vec3d& feet, const Vec3d& displacement, double radius) const;

  private:
    std::vector<Block>       blocks_;
    std::vector<std::size_t> solid_indices_;
    Vec3d                    spawn_feet_{};
    double                   spawn_yaw_{ 0.0 };
    double                   floor_height_{ 0.0 };
};

/**
 * @brief Builds the demo's open plaza level.
 *
 * @details
 * - The level is deterministic and self-contained: a 160 m square bounded by perimeter walls, crossed by a
 *   north-south and an east-west avenue into a central plaza with a monument. Four town districts hold varied
 *   buildings; trees, lamps, benches, columns and crates enrich the scene. The south spawn faces into the plaza
 *   along the avenue with a clear path ahead.
 *
 * @return The ready-to-use demo level.
 */
GAMEDEMO_KIT_API Level makeDemoLevel();

} // namespace gamedemo::kit
