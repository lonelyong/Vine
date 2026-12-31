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
    Ground,    ///< The base ground slab; the walkable plane is stated separately by Level::floorHeight().
    Perimeter, ///< A boundary wall keeping the player inside the playable area.
    Building,  ///< A large solid volume forming the scene skyline.
    Column,    ///< A round structural column.
    Crate,     ///< A small solid box.
    Path,      ///< A thin visual-only paved strip on the ground.
    Plaza,     ///< A thin visual-only paved square.
    Tree,      ///< A round solid trunk with a decorative canopy above it.
    Lamp,      ///< A round solid lamp plinth and post with a decorative glowing globe.
    Bench,     ///< A low solid bench.
    Monument,  ///< A round solid landmark with a decorative glowing orb above it.
    Wall,      ///< A solid masonry wall, built with openings and glazed window panes.
    Partition, ///< A solid interior partition wall.
    Floor,     ///< A solid horizontal slab that forms an upper storey or a raised floor.
    Stair,     ///< A solid step of a staircase.
    Roof,      ///< A solid roof slab.
    Window,    ///< A thin visual-only glazed pane placed inside a wall opening.
    Railing,   ///< A thin solid barrier guarding a ledge or balcony.
};

/**
 * @brief Reports whether a block kind blocks movement.
 *
 * @details
 * - Flat decoration (Ground, Path, Plaza) and glazing (Window) are visual only and never enter the collision set;
 *   every other kind is a solid obstacle over its own vertical range.
 *
 * @param kind Block kind to classify.
 * @return true when the player collides with blocks of this kind.
 */
GAMEDEMO_KIT_API bool isSolidKind(BlockKind kind) noexcept;

/**
 * @brief Reports whether a solid block uses a round horizontal footprint instead of a rectangular one.
 *
 * @details
 * - Round kinds (Column, Tree, Lamp, Monument) collide as an upright circular prism with radius
 *   `min(half_extent.x, half_extent.y)` about the block centre, which is the footprint their scene geometry draws.
 *
 * @param kind Block kind to classify.
 * @return true when the collision footprint is a circle in the XY plane.
 */
GAMEDEMO_KIT_API bool isRoundKind(BlockKind kind) noexcept;

/**
 * @brief One axis-aligned box of the generated level.
 *
 * @details
 * - The same record drives the visual node and the collider, so the scene the player sees and the scene the player
 *   walks against cannot disagree (`G1`, `G13`).
 * - `center` and `half_extent` are world-space values in the Z-up world.
 * - `variant` is a scene-builder style hint (a material or colour index); gameplay ignores it.
 */
struct GAMEDEMO_KIT_API Block
{
    std::string  name;                         ///< Stable name used by diagnostics and tests.
    BlockKind    kind{ BlockKind::Crate };     ///< Role of the block; see isSolidKind().
    std::uint8_t variant{ 0 };                 ///< Scene-builder style index; gameplay ignores it.
    Vec3d        center{};                     ///< World-space centre of the box.
    Vec3d        half_extent{};                ///< Half size along X / Y / Z; every component is positive.
};

/**
 * @brief The player's collision body: an upright cylinder with a maximum step it can climb.
 */
struct CharacterShape
{
    double radius{ 0.35 };      ///< Horizontal footprint radius in world units; must be positive.
    double height{ 1.8 };       ///< Total body height from feet to head in world units; must be positive.
    double step_height{ 0.45 }; ///< Highest rise a grounded walk climbs without jumping; must be non-negative.
};

/**
 * @brief The resolved placement one Level::moveCharacter() call produced.
 */
struct CharacterMove
{
    Vec3d position{};          ///< Resolved feet position; Z is never below floorHeight().
    bool  grounded{ false };   ///< True when the body stands on a floor, a block top or a step.
    bool  hit_ceiling{ false }; ///< True when an upward move was stopped by a solid underside.
};

namespace detail
{
/// One solid collision volume derived from a block: an AABB or an upright circular prism over a Z range.
struct Collider
{
    double min_x{};
    double max_x{};
    double min_y{};
    double max_y{};
    double min_z{};
    double max_z{};
    bool   round{ false };
    double radius{ 0.0 };
};
} // namespace detail

/**
 * @brief The playable level: its blocks, floor height and spawn pose, plus multi-level body collision queries.
 *
 * @details
 * - The level owns the single description of the environment. The graphics layer builds its scene from blocks();
 *   the player controller resolves movement against the same blocks through moveCharacter().
 * - Collision is an upright cylinder against the solid blocks' AABBs or circular footprints, plus an implicit
 *   walkable floor plane at floorHeight(). A grounded body may ignore obstacles no higher than step_height and
 *   climbs onto them; ceilings, upper floors, stairs and jumping are therefore all supported without a physics
 *   engine.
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
     * @param floor_height World-space Z of the walkable floor plane (default 0).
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
     * @brief Returns the world-space Z of the walkable floor plane.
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
     * @brief Moves the player's cylindrical body by @p displacement and resolves it against the level.
     *
     * @details
     * - Horizontal movement is split into substeps no longer than half @p shape.radius, and vertical movement into
     *   substeps no longer than 0.15 world units, so a fast frame cannot tunnel through a wall, a floor slab or a
     *   ceiling.
     * - A grounded body ignores obstacles whose top is no higher than `feet.z + step_height`, climbs onto the
     *   highest such support under its footprint when there is headroom, and steps down ledges within
     *   step_height. Walking off a higher ledge clears @p grounded so the caller's gravity takes over.
     * - While rising, the lowest solid underside crossed by the head stops the move and sets hit_ceiling; while
     *   falling, the highest support top crossed by the feet lands the body and sets grounded.
     * - The input is split into horizontal and vertical parts only by the caller's displacement; the result Z is
     *   never below floorHeight(). Preconditions: every CharacterShape field is finite and valid (radius > 0,
     *   height > 0, step_height >= 0), displacement components are finite.
     *
     * @param feet         Current feet position.
     * @param displacement Requested world-space displacement; Z is the vertical part.
     * @param shape        Collision body shape and step height.
     * @param grounded     Whether the body started the call standing on a support.
     * @return The resolved feet position and the resulting grounded / ceiling-contact state.
     */
    CharacterMove moveCharacter(const Vec3d& feet, const Vec3d& displacement, const CharacterShape& shape, bool grounded) const;

  private:
    std::vector<Block>            blocks_;
    std::vector<detail::Collider> colliders_;
    Vec3d                 spawn_feet_{};
    double                spawn_yaw_{ 0.0 };
    double                floor_height_{ 0.0 };
};

/**
 * @brief Builds the demo's open plaza level with a walkable two-storey pavilion and staircase.
 *
 * @details
 * - The level is deterministic and self-contained: a 160 m square bounded by perimeter walls, crossed by a
 *   north-south and an east-west avenue into a central plaza with a fountain monument. Four town districts hold
 *   varied buildings; trees, lamps, benches, columns and crates enrich the scene.
 * - A two-storey pavilion stands on the north side of the plaza. Its ground floor has a central entrance, glazed
 *   windows, a furnished side room and an open staircase along the east wall climbing to an upper gallery with a
 *   balcony overlooking the plaza. A south spawn faces the monument along the avenue with a clear path ahead.
 *
 * @return The ready-to-use demo level.
 */
GAMEDEMO_KIT_API Level makeDemoLevel();

} // namespace gamedemo::kit
