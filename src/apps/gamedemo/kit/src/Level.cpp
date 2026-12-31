#include <gamedemo/kit/Level.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

#include <vine/math/Math.hpp>

namespace gamedemo::kit
{

namespace
{

/// Smallest distance the circle resolver treats as a direction; below it the box-centre fallback pushes out.
constexpr double kContactEpsilon = 1e-9;

/**
 * @brief Resolves one circle-versus-AABB overlap in place on the horizontal plane.
 *
 * @details
 * - When the circle centre is outside the box, the closest point on the box gives the separation direction and
 *   the missing distance is the push. When the centre is inside the box (which the substep size prevents in
 *   normal play), the shortest axis exit is used so the player leaves the solid instead of sticking to it.
 *
 * @param position Circle centre; X and Y are read and adjusted.
 * @param block    Solid block to push out of.
 * @param radius   Circle radius (positive).
 */
void resolveCircleAgainstBlock(Vec3d& position, const Block& block, double radius)
{
    const double min_x = block.center.x - block.half_extent.x;
    const double max_x = block.center.x + block.half_extent.x;
    const double min_y = block.center.y - block.half_extent.y;
    const double max_y = block.center.y + block.half_extent.y;

    const double closest_x = std::clamp(position.x, min_x, max_x);
    const double closest_y = std::clamp(position.y, min_y, max_y);
    const double dx        = position.x - closest_x;
    const double dy        = position.y - closest_y;
    const double distance2 = dx * dx + dy * dy;
    if (distance2 >= radius * radius) {
        return;
    }

    if (distance2 > kContactEpsilon * kContactEpsilon) {
        const double distance = std::sqrt(distance2);
        const double push     = radius - distance;
        position.x += (dx / distance) * push;
        position.y += (dy / distance) * push;
        return;
    }

    // The centre lies on or inside the box: leave through the nearest face.
    const double exit_left   = position.x - min_x;
    const double exit_right  = max_x - position.x;
    const double exit_bottom = position.y - min_y;
    const double exit_top    = max_y - position.y;
    const double nearest     = std::min({ exit_left, exit_right, exit_bottom, exit_top });
    if (nearest == exit_left) {
        position.x = min_x - radius;
    }
    else if (nearest == exit_right) {
        position.x = max_x + radius;
    }
    else if (nearest == exit_bottom) {
        position.y = min_y - radius;
    }
    else {
        position.y = max_y + radius;
    }
}

/**
 * @brief Builds one block of the demo level.
 *
 * @param name Stable node name.
 * @param kind Visual and gameplay role.
 * @param center World-space centre.
 * @param half_extent Half extents along X / Y / Z.
 * @return The block value.
 */
Block makeBlock(const char* name, BlockKind kind, const Vec3d& center, const Vec3d& half_extent)
{
    return Block{ .name = name, .kind = kind, .center = center, .half_extent = half_extent };
}

/**
 * @brief Builds one building block standing on the floor.
 *
 * @param name Stable node name.
 * @param x    Centre X.
 * @param y    Centre Y.
 * @param half_x Half width along X.
 * @param half_y Half depth along Y.
 * @param height Full height above the floor.
 * @return The building block.
 */
Block makeBuilding(const char* name, double x, double y, double half_x, double half_y, double height)
{
    return makeBlock(name, BlockKind::Building, Vec3d{ x, y, height * 0.5 }, Vec3d{ half_x, half_y, height * 0.5 });
}

/**
 * @brief Builds one column standing on the floor.
 *
 * @param name   Stable node name.
 * @param x      Centre X.
 * @param y      Centre Y.
 * @param radius Half width and half depth of the square column.
 * @param height Full height above the floor.
 * @return The column block.
 */
Block makeColumn(const char* name, double x, double y, double radius, double height)
{
    return makeBlock(name, BlockKind::Column, Vec3d{ x, y, height * 0.5 }, Vec3d{ radius, radius, height * 0.5 });
}

/**
 * @brief Builds one crate standing on the floor.
 *
 * @param name   Stable node name.
 * @param x      Centre X.
 * @param y      Centre Y.
 * @param half_x Half width along X.
 * @param half_y Half depth along Y.
 * @param height Full height above the floor.
 * @return The crate block.
 */
Block makeCrate(const char* name, double x, double y, double half_x, double half_y, double height)
{
    return makeBlock(name, BlockKind::Crate, Vec3d{ x, y, height * 0.5 }, Vec3d{ half_x, half_y, height * 0.5 });
}

/**
 * @brief Builds one tree with a narrow solid trunk footprint.
 *
 * @param name Stable node name.
 * @param x    Centre X.
 * @param y    Centre Y.
 * @return The tree block.
 */
Block makeTree(const char* name, double x, double y)
{
    return makeBlock(name, BlockKind::Tree, Vec3d{ x, y, 1.5 }, Vec3d{ 0.4, 0.4, 1.5 });
}

/**
 * @brief Builds one lamp post.
 *
 * @param name Stable node name.
 * @param x    Centre X.
 * @param y    Centre Y.
 * @return The lamp block.
 */
Block makeLamp(const char* name, double x, double y)
{
    return makeBlock(name, BlockKind::Lamp, Vec3d{ x, y, 2.2 }, Vec3d{ 0.22, 0.22, 2.2 });
}

/**
 * @brief Builds one bench standing on the floor.
 *
 * @param name Stable node name.
 * @param x    Centre X.
 * @param y    Centre Y.
 * @return The bench block.
 */
Block makeBench(const char* name, double x, double y)
{
    return makeBlock(name, BlockKind::Bench, Vec3d{ x, y, 0.45 }, Vec3d{ 1.2, 0.4, 0.45 });
}

} // namespace

bool isSolidKind(BlockKind kind) noexcept
{
    switch (kind) {
    case BlockKind::Ground:
    case BlockKind::Path:
    case BlockKind::Plaza: return false;
    case BlockKind::Perimeter:
    case BlockKind::Building:
    case BlockKind::Column:
    case BlockKind::Crate:
    case BlockKind::Tree:
    case BlockKind::Lamp:
    case BlockKind::Bench:
    case BlockKind::Monument: return true;
    }
    return true;
}

Level::Level(std::vector<Block> blocks, Vec3d spawn_feet, double spawn_yaw, double floor_height)
  : blocks_(std::move(blocks))
  , spawn_feet_{ spawn_feet.x, spawn_feet.y, floor_height }
  , spawn_yaw_{ spawn_yaw }
  , floor_height_{ floor_height }
{
    for (std::size_t index = 0; index < blocks_.size(); ++index) {
        if (isSolidKind(blocks_[index].kind)) {
            solid_indices_.push_back(index);
        }
    }
}

const std::vector<Block>& Level::blocks() const noexcept
{
    return blocks_;
}

double Level::floorHeight() const noexcept
{
    return floor_height_;
}

Vec3d Level::spawnFeet() const noexcept
{
    return spawn_feet_;
}

double Level::spawnYaw() const noexcept
{
    return spawn_yaw_;
}

Vec3d Level::moveOnFloor(const Vec3d& feet, const Vec3d& displacement, double radius) const
{
    Vec3d position{ feet.x, feet.y, floor_height_ };
    const double distance = std::sqrt(displacement.x * displacement.x + displacement.y * displacement.y);
    if (!(distance > 0.0) || !std::isfinite(distance)) {
        return position;
    }

    // Substep so one frame can never skip across a thin wall; each substep resolves overlaps with a few relaxation
    // passes so two walls meeting at a corner settle instead of alternating pushes.
    const double max_step   = std::max(radius * 0.5, 1e-4);
    const int    step_count = std::max(1, static_cast<int>(std::ceil(distance / max_step)));
    const Vec3d  step{ displacement.x / static_cast<double>(step_count),
                       displacement.y / static_cast<double>(step_count),
                       0.0 };

    constexpr int kRelaxationPasses = 4;
    for (int step_index = 0; step_index < step_count; ++step_index) {
        position.x += step.x;
        position.y += step.y;
        for (int pass = 0; pass < kRelaxationPasses; ++pass) {
            for (const std::size_t index : solid_indices_) {
                resolveCircleAgainstBlock(position, blocks_[index], radius);
            }
        }
    }
    position.z = floor_height_;
    return position;
}

Level makeDemoLevel()
{
    std::vector<Block> blocks;

    // Ground slab: 160 x 160 metres, top face at Z = 0.
    blocks.push_back(makeBlock("ground", BlockKind::Ground, Vec3d{ 0.0, 0.0, -0.25 }, Vec3d{ 80.0, 80.0, 0.25 }));

    // Perimeter walls around the 150 x 150 metre playable area (inner faces at +/-75).
    blocks.push_back(makeBlock("wall_north", BlockKind::Perimeter, Vec3d{ 0.0, 75.5, 2.5 }, Vec3d{ 76.0, 0.5, 2.5 }));
    blocks.push_back(makeBlock("wall_south", BlockKind::Perimeter, Vec3d{ 0.0, -75.5, 2.5 }, Vec3d{ 76.0, 0.5, 2.5 }));
    blocks.push_back(makeBlock("wall_east", BlockKind::Perimeter, Vec3d{ 75.5, 0.0, 2.5 }, Vec3d{ 0.5, 76.0, 2.5 }));
    blocks.push_back(makeBlock("wall_west", BlockKind::Perimeter, Vec3d{ -75.5, 0.0, 2.5 }, Vec3d{ 0.5, 76.0, 2.5 }));

    // Paved avenues and the central plaza: thin visual-only slabs above the ground, never colliders.
    blocks.push_back(makeBlock("path_ns", BlockKind::Path, Vec3d{ 0.0, 0.0, 0.01 }, Vec3d{ 4.0, 74.0, 0.01 }));
    blocks.push_back(makeBlock("path_ew", BlockKind::Path, Vec3d{ 0.0, 0.0, 0.01 }, Vec3d{ 74.0, 4.0, 0.01 }));
    blocks.push_back(makeBlock("plaza", BlockKind::Plaza, Vec3d{ 0.0, 0.0, 0.02 }, Vec3d{ 16.0, 16.0, 0.02 }));

    // North-west district.
    blocks.push_back(makeBuilding("building_nw_1", -17.0, 22.0, 5.5, 5.0, 10.0));
    blocks.push_back(makeBuilding("building_nw_2", -36.0, 30.0, 6.5, 5.5, 15.0));
    blocks.push_back(makeBuilding("building_nw_3", -55.0, 16.0, 5.0, 7.0, 9.0));
    blocks.push_back(makeBuilding("building_nw_4", -22.0, 48.0, 7.0, 4.5, 12.0));
    blocks.push_back(makeBuilding("building_nw_5", -56.0, 46.0, 6.0, 6.5, 18.0));
    blocks.push_back(makeBuilding("building_nw_6", -40.0, 65.0, 6.0, 4.0, 8.0));

    // North-east district.
    blocks.push_back(makeBuilding("building_ne_1", 17.0, 23.0, 5.5, 5.5, 11.0));
    blocks.push_back(makeBuilding("building_ne_2", 37.0, 31.0, 6.5, 5.0, 9.0));
    blocks.push_back(makeBuilding("building_ne_3", 55.0, 17.0, 5.0, 7.5, 13.0));
    blocks.push_back(makeBuilding("building_ne_4", 22.0, 49.0, 7.5, 4.0, 10.0));
    blocks.push_back(makeBuilding("building_ne_5", 57.0, 47.0, 6.0, 6.0, 16.0));
    blocks.push_back(makeBuilding("building_ne_6", 41.0, 65.0, 6.0, 4.0, 7.0));

    // South-west district.
    blocks.push_back(makeBuilding("building_sw_1", -18.0, -23.0, 6.0, 5.5, 9.0));
    blocks.push_back(makeBuilding("building_sw_2", -36.0, -37.0, 6.5, 5.0, 12.0));
    blocks.push_back(makeBuilding("building_sw_3", -55.0, -18.0, 5.0, 7.0, 8.0));
    blocks.push_back(makeBuilding("building_sw_4", -23.0, -54.0, 7.0, 5.0, 13.0));
    blocks.push_back(makeBuilding("building_sw_5", -56.0, -54.0, 6.0, 5.5, 10.0));
    blocks.push_back(makeBuilding("building_sw_6", -40.0, -67.0, 5.5, 3.5, 8.0));

    // South-east district.
    blocks.push_back(makeBuilding("building_se_1", 18.0, -24.0, 6.0, 5.0, 10.0));
    blocks.push_back(makeBuilding("building_se_2", 37.0, -37.0, 6.5, 5.5, 8.0));
    blocks.push_back(makeBuilding("building_se_3", 55.0, -19.0, 5.0, 7.5, 14.0));
    blocks.push_back(makeBuilding("building_se_4", 24.0, -55.0, 7.0, 4.5, 9.0));
    blocks.push_back(makeBuilding("building_se_5", 57.0, -55.0, 6.0, 5.0, 11.0));
    blocks.push_back(makeBuilding("building_se_6", 41.0, -67.0, 5.5, 3.5, 7.0));

    // Central landmark and columns flanking the two avenues.
    blocks.push_back(makeBlock("monument", BlockKind::Monument, Vec3d{ 0.0, 0.0, 1.2 }, Vec3d{ 2.2, 2.2, 1.2 }));
    blocks.push_back(makeColumn("column_sw_avenue_1", -6.5, -55.0, 0.55, 5.0));
    blocks.push_back(makeColumn("column_se_avenue_1", 6.5, -55.0, 0.55, 5.0));
    blocks.push_back(makeColumn("column_sw_avenue_2", -6.5, -35.0, 0.55, 5.0));
    blocks.push_back(makeColumn("column_se_avenue_2", 6.5, -35.0, 0.55, 5.0));
    blocks.push_back(makeColumn("column_nw_avenue_1", -6.5, 35.0, 0.55, 5.0));
    blocks.push_back(makeColumn("column_ne_avenue_1", 6.5, 35.0, 0.55, 5.0));
    blocks.push_back(makeColumn("column_nw_avenue_2", -6.5, 55.0, 0.55, 5.0));
    blocks.push_back(makeColumn("column_ne_avenue_2", 6.5, 55.0, 0.55, 5.0));

    // Plaza trees, then trees filling the four open park pockets.
    const double plaza_trees[][2] = {
        { -11.0, 11.0 }, { 11.0, 11.0 }, { -11.0, -11.0 }, { 11.0, -11.0 },
        { -13.0, 7.0 },  { 13.0, 7.0 },  { -13.0, -7.0 },  { 13.0, -7.0 },
    };
    int tree_ordinal = 0;
    for (const auto& position : plaza_trees) {
        const std::string name = "tree_plaza_" + std::to_string(++tree_ordinal);
        blocks.push_back(makeTree(name.c_str(), position[0], position[1]));
    }
    const double park_trees[][2] = {
        { -30.0, -10.0 }, { -38.0, -10.0 }, { -46.0, -12.0 }, { -64.0, -10.0 },
        { -30.0, 10.0 },  { -44.0, 22.0 },  { -63.0, 28.0 },  { -30.0, 58.0 },
        { 30.0, -10.0 },  { 38.0, -10.0 },  { 46.0, -12.0 },  { 64.0, -10.0 },
        { 30.0, 10.0 },   { 44.0, 22.0 },   { 63.0, 28.0 },   { 30.0, 58.0 },
        { -32.0, -46.0 }, { -44.0, -60.0 }, { -64.0, -62.0 }, { -8.0, -62.0 },
        { 32.0, -46.0 },  { 44.0, -60.0 },  { 64.0, -62.0 },  { 8.0, -62.0 },
    };
    for (const auto& position : park_trees) {
        const std::string name = "tree_park_" + std::to_string(++tree_ordinal);
        blocks.push_back(makeTree(name.c_str(), position[0], position[1]));
    }

    // Lamps along both avenues.
    const double lamp_positions[][2] = {
        { -5.2, -50.0 }, { 5.2, -50.0 }, { -5.2, -20.0 }, { 5.2, -20.0 },
        { -5.2, 20.0 },  { 5.2, 20.0 },  { -5.2, 50.0 },  { 5.2, 50.0 },
        { -50.0, -5.2 }, { -50.0, 5.2 }, { -20.0, -5.2 }, { -20.0, 5.2 },
        { 20.0, -5.2 },  { 20.0, 5.2 },  { 50.0, -5.2 },  { 50.0, 5.2 },
    };
    int lamp_ordinal = 0;
    for (const auto& position : lamp_positions) {
        const std::string name = "lamp_" + std::to_string(++lamp_ordinal);
        blocks.push_back(makeLamp(name.c_str(), position[0], position[1]));
    }

    // Benches around the plaza.
    const double bench_positions[][2] = {
        { -7.0, 10.0 }, { 7.0, 10.0 },  { -10.0, 7.0 }, { 10.0, 7.0 },
        { -7.0, -10.0 }, { 7.0, -10.0 }, { -10.0, -7.0 }, { 10.0, -7.0 },
    };
    int bench_ordinal = 0;
    for (const auto& position : bench_positions) {
        const std::string name = "bench_" + std::to_string(++bench_ordinal);
        blocks.push_back(makeBench(name.c_str(), position[0], position[1]));
    }

    // Crates scattered near the plaza and along the avenue.
    blocks.push_back(makeCrate("crate_a", -6.5, 15.0, 0.7, 0.7, 1.2));
    blocks.push_back(makeCrate("crate_b", 6.5, 15.0, 0.7, 0.7, 1.2));
    blocks.push_back(makeCrate("crate_c", -7.0, -14.0, 0.8, 0.8, 1.0));
    blocks.push_back(makeCrate("crate_d", 7.0, -14.0, 0.8, 0.8, 1.0));
    blocks.push_back(makeCrate("crate_e", -15.0, 6.0, 0.75, 0.75, 1.5));
    blocks.push_back(makeCrate("crate_f", 15.0, 6.0, 0.75, 0.75, 1.5));
    blocks.push_back(makeCrate("crate_g", -15.0, -6.0, 0.6, 0.6, 1.0));
    blocks.push_back(makeCrate("crate_h", 15.0, -6.0, 0.6, 0.6, 1.0));
    blocks.push_back(makeCrate("crate_i", -8.0, 24.0, 0.7, 0.7, 1.2));
    blocks.push_back(makeCrate("crate_j", 8.0, 24.0, 0.7, 0.7, 1.2));
    blocks.push_back(makeCrate("crate_k", -9.0, -28.0, 0.7, 0.7, 1.0));
    blocks.push_back(makeCrate("crate_l", 9.0, -28.0, 0.7, 0.7, 1.0));

    // Spawn at the south end of the avenue, facing +Y toward the plaza.
    const Vec3d  spawn_feet{ 0.0, -69.0, 0.0 };
    const double spawn_yaw = vn::math::PI * 0.5;
    return Level(std::move(blocks), spawn_feet, spawn_yaw, 0.0);
}

} // namespace gamedemo::kit
