#include <gamedemo/kit/Level.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include <vine/math/Math.hpp>

namespace gamedemo::kit
{

namespace
{

/// Contact tolerance for touching a surface without penetrating it.
constexpr double kContact = 1e-6;

/// Smallest distance the circle resolver treats as a direction; below it the box-centre fallback pushes out.
constexpr double kContactEpsilon = 1e-9;

/// Vertical substep length: smaller than the thinnest slab so a fast fall or jump cannot pass through it.
constexpr double kMaxVerticalSubstep = 0.15;

/// Wall pane thickness of a glazed window block.
constexpr double kWindowThickness = 0.06;

/**
 * @brief Returns whether @p circle overlaps a collider's horizontal footprint.
 *
 * @param collider Solid collider to test; rectangular or round.
 * @param x        Circle centre X.
 * @param y        Circle centre Y.
 * @param radius   Circle radius.
 * @return true when the two footprints intersect.
 */
bool overlapsXY(const detail::Collider& collider, double x, double y, double radius)
{
    if (collider.round) {
        const double cx = 0.5 * (collider.min_x + collider.max_x);
        const double cy = 0.5 * (collider.min_y + collider.max_y);
        const double dx = x - cx;
        const double dy = y - cy;
        const double sum = radius + collider.radius;
        return dx * dx + dy * dy < sum * sum;
    }
    const double closest_x = std::clamp(x, collider.min_x, collider.max_x);
    const double closest_y = std::clamp(y, collider.min_y, collider.max_y);
    const double dx = x - closest_x;
    const double dy = y - closest_y;
    return dx * dx + dy * dy < radius * radius;
}

/**
 * @brief Resolves one circle-versus-collider overlap in place on the horizontal plane.
 *
 * @param position Circle centre; X and Y are adjusted.
 * @param collider Solid collider to push out of.
 * @param radius   Circle radius (positive).
 */
void resolveCircleAgainstCollider(Vec3d& position, const detail::Collider& collider, double radius)
{
    if (collider.round) {
        const double cx = 0.5 * (collider.min_x + collider.max_x);
        const double cy = 0.5 * (collider.min_y + collider.max_y);
        const double dx = position.x - cx;
        const double dy = position.y - cy;
        const double sum = radius + collider.radius;
        const double distance2 = dx * dx + dy * dy;
        if (distance2 >= sum * sum) {
            return;
        }
        if (distance2 > kContactEpsilon * kContactEpsilon) {
            const double distance = std::sqrt(distance2);
            const double push = sum - distance;
            position.x += (dx / distance) * push;
            position.y += (dy / distance) * push;
            return;
        }
        position.x += sum;
        return;
    }

    const double closest_x = std::clamp(position.x, collider.min_x, collider.max_x);
    const double closest_y = std::clamp(position.y, collider.min_y, collider.max_y);
    const double dx = position.x - closest_x;
    const double dy = position.y - closest_y;
    const double distance2 = dx * dx + dy * dy;
    if (distance2 >= radius * radius) {
        return;
    }

    if (distance2 > kContactEpsilon * kContactEpsilon) {
        const double distance = std::sqrt(distance2);
        const double push = radius - distance;
        position.x += (dx / distance) * push;
        position.y += (dy / distance) * push;
        return;
    }

    // The centre lies on or inside the box: leave through the nearest face.
    const double exit_left = position.x - collider.min_x;
    const double exit_right = collider.max_x - position.x;
    const double exit_bottom = position.y - collider.min_y;
    const double exit_top = collider.max_y - position.y;
    const double nearest = std::min({ exit_left, exit_right, exit_bottom, exit_top });
    if (nearest == exit_left) {
        position.x = collider.min_x - radius;
    }
    else if (nearest == exit_right) {
        position.x = collider.max_x + radius;
    }
    else if (nearest == exit_bottom) {
        position.y = collider.min_y - radius;
    }
    else {
        position.y = collider.max_y + radius;
    }
}

/**
 * @brief Pushes a circle out of every horizontally blocking collider.
 *
 * @param position    Circle centre; X and Y are adjusted.
 * @param colliders   Solid colliders of the level.
 * @param feet_z      Current feet height.
 * @param height      Body height.
 * @param radius      Circle radius.
 * @param step_allow  Obstacles whose top lies at or below feet_z + step_allow are ignored (climbable steps).
 */
void resolveHorizontal(Vec3d& position, const std::vector<detail::Collider>& colliders, double feet_z, double height, double radius,
                       double step_allow)
{
    constexpr int kRelaxationPasses = 4;
    for (int pass = 0; pass < kRelaxationPasses; ++pass) {
        for (const detail::Collider& collider : colliders) {
            if (collider.max_z <= feet_z + step_allow + kContact || collider.min_z >= feet_z + height - kContact) {
                continue;
            }
            resolveCircleAgainstCollider(position, collider, radius);
        }
    }
}

/**
 * @brief Returns whether the body at @p z overlaps any solid collider.
 *
 * @param colliders Solid colliders of the level.
 * @param x         Feet X.
 * @param y         Feet Y.
 * @param z         Candidate feet height.
 * @param shape     Body shape.
 * @return true when the body volume at that position is free of solids.
 */
bool canOccupy(const std::vector<detail::Collider>& colliders, double x, double y, double z, const CharacterShape& shape)
{
    const double bottom = z + kContact;
    const double top = z + shape.height - kContact;
    for (const detail::Collider& collider : colliders) {
        if (collider.max_z <= bottom || collider.min_z >= top) {
            continue;
        }
        if (overlapsXY(collider, x, y, shape.radius)) {
            return false;
        }
    }
    return true;
}

/**
 * @brief Finds the highest walkable top at or below @p max_top under the player's footprint.
 *
 * @param colliders  Solid colliders of the level.
 * @param floor_z    Walkable floor plane height; the plane always provides support.
 * @param x          Circle centre X.
 * @param y          Circle centre Y.
 * @param radius     Circle radius.
 * @param max_top    Highest top height to consider.
 * @return The support height; never below @p floor_z when the floor plane is within @p max_top.
 */
double supportTop(const std::vector<detail::Collider>& colliders, double floor_z, double x, double y, double radius, double max_top)
{
    double best = floor_z <= max_top + kContact ? floor_z : -std::numeric_limits<double>::infinity();
    for (const detail::Collider& collider : colliders) {
        if (collider.max_z > max_top + kContact) {
            continue;
        }
        if (overlapsXY(collider, x, y, radius)) {
            best = std::max(best, collider.max_z);
        }
    }
    return best;
}

/**
 * @brief Builds one block value from its named fields.
 *
 * @param name   Block name.
 * @param kind   Block kind.
 * @param variant Scene-builder style index.
 * @param center World-space centre.
 * @param half   Half extents along X / Y / Z.
 * @return The block value.
 */
Block makeBlock(std::string name, BlockKind kind, std::uint8_t variant, const Vec3d& center, const Vec3d& half)
{
    Block block;
    block.name = std::move(name);
    block.kind = kind;
    block.variant = variant;
    block.center = center;
    block.half_extent = half;
    return block;
}

/**
 * @brief Appends one block defined by its coordinate ranges.
 *
 * @param blocks  Block list to append to.
 * @param name    Block name.
 * @param kind    Block kind.
 * @param variant Scene-builder style index.
 * @param x0      Minimum X.
 * @param x1      Maximum X (> x0).
 * @param y0      Minimum Y.
 * @param y1      Maximum Y (> y0).
 * @param z0      Minimum Z.
 * @param z1      Maximum Z (> z0).
 */
void addBox(std::vector<Block>& blocks, std::string name, BlockKind kind, std::uint8_t variant, double x0, double x1, double y0, double y1,
            double z0, double z1)
{
    blocks.push_back(makeBlock(std::move(name), kind, variant, Vec3d{ 0.5 * (x0 + x1), 0.5 * (y0 + y1), 0.5 * (z0 + z1) },
                               Vec3d{ 0.5 * (x1 - x0), 0.5 * (y1 - y0), 0.5 * (z1 - z0) }));
}

/**
 * @brief One rectangular opening cut into a straight wall: a door, a window or a pass-through.
 */
struct WallOpening
{
    double start{ 0.0 };  ///< Lower coordinate along the wall run (X for an X-run wall, Y for a Y-run wall).
    double end{ 0.0 };    ///< Upper coordinate along the wall run.
    double bottom{ 0.0 }; ///< Opening's lower Z.
    double top{ 0.0 };    ///< Opening's upper Z.
    bool   glazed{ false }; ///< True inserts a glazed Window block into the opening.
};

/**
 * @brief Axis a straight wall runs along.
 */
enum class WallAxis
{
    X,
    Y,
};

/**
 * @brief Adds a straight wall of boxes with rectangular openings and optional glazed panes.
 *
 * @details
 * - The wall plane is split along every opening boundary on the run axis; each strip is then split vertically around the
 *   openings covering it, so stacked openings (a ground-floor and an upper-floor window in the same column) resolve
 *   into solid spandrel strips without a hole.
 *
 * @param blocks    Block list to append to.
 * @param prefix    Name prefix for generated wall and window blocks.
 * @param kind      Block kind for the solid wall pieces.
 * @param variant   Scene-builder style index for the solid pieces.
 * @param run_axis  Axis the wall runs along.
 * @param center    Coordinate of the wall centreline on the perpendicular horizontal axis.
 * @param thickness Wall thickness (> 0).
 * @param run_start Start coordinate along the run axis.
 * @param run_end   End coordinate along the run axis.
 * @param z0        Wall bottom Z.
 * @param z1        Wall top Z.
 * @param openings  Openings cut into the wall (may be empty).
 */
void addWall(std::vector<Block>& blocks, const std::string& prefix, BlockKind kind, std::uint8_t variant, WallAxis run_axis, double center,
             double thickness, double run_start, double run_end, double z0, double z1, const std::vector<WallOpening>& openings)
{
    std::vector<double> cuts;
    cuts.push_back(run_start);
    cuts.push_back(run_end);
    for (const WallOpening& opening : openings) {
        cuts.push_back(std::clamp(opening.start, run_start, run_end));
        cuts.push_back(std::clamp(opening.end, run_start, run_end));
    }
    std::sort(cuts.begin(), cuts.end());
    cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());

    const auto emit = [&](const std::string& name, double a0, double a1, double b0, double b1) {
        if (a1 - a0 <= kContact || b1 - b0 <= kContact) {
            return;
        }
        if (run_axis == WallAxis::X) {
            addBox(blocks, name, kind, variant, a0, a1, center - 0.5 * thickness, center + 0.5 * thickness, b0, b1);
        }
        else {
            addBox(blocks, name, kind, variant, center - 0.5 * thickness, center + 0.5 * thickness, a0, a1, b0, b1);
        }
    };

    int segment = 0;
    for (std::size_t cut = 0; cut + 1 < cuts.size(); ++cut) {
        const double u0 = cuts[cut];
        const double u1 = cuts[cut + 1];
        if (u1 - u0 <= kContact) {
            continue;
        }
        std::vector<const WallOpening*> covering;
        for (const WallOpening& opening : openings) {
            if (opening.start <= u0 + kContact && opening.end >= u1 - kContact && opening.top > opening.bottom) {
                covering.push_back(&opening);
            }
        }
        std::sort(covering.begin(), covering.end(), [](const WallOpening* lhs, const WallOpening* rhs) { return lhs->bottom < rhs->bottom; });

        double cursor = z0;
        for (const WallOpening* opening : covering) {
            const double open_bottom = std::clamp(opening->bottom, z0, z1);
            const double open_top = std::clamp(opening->top, z0, z1);
            if (open_bottom > cursor + kContact) {
                emit(prefix + "_seg_" + std::to_string(segment++), u0, u1, cursor, open_bottom);
            }
            cursor = std::max(cursor, open_top);
        }
        if (z1 > cursor + kContact) {
            emit(prefix + "_seg_" + std::to_string(segment++), u0, u1, cursor, z1);
        }
    }

    int glazing = 0;
    for (const WallOpening& opening : openings) {
        if (!opening.glazed || opening.top <= opening.bottom) {
            continue;
        }
        const std::string name = prefix + "_window_" + std::to_string(glazing++);
        const double half_t = 0.5 * kWindowThickness;
        if (run_axis == WallAxis::X) {
            addBox(blocks, name, BlockKind::Window, 0, opening.start, opening.end, center - half_t, center + half_t, opening.bottom, opening.top);
        }
        else {
            addBox(blocks, name, BlockKind::Window, 0, center - half_t, center + half_t, opening.start, opening.end, opening.bottom, opening.top);
        }
    }
}

/**
 * @brief Adds a solid straight run of steps rising along +Y.
 *
 * @param blocks      Block list to append to.
 * @param prefix      Name prefix for the step blocks.
 * @param variant     Scene-builder style index.
 * @param x0          Step run minimum X.
 * @param x1          Step run maximum X.
 * @param y_start     Y coordinate where the first riser stands.
 * @param run         Depth of one tread.
 * @param rise        Height of one step; the top step reaches z_top = z0 + step_count * rise.
 * @param z0          Base Z of the stair.
 * @param step_count  Number of steps.
 */
void addStair(std::vector<Block>& blocks, const std::string& prefix, std::uint8_t variant, double x0, double x1, double y_start, double run, double rise,
              double z0, int step_count)
{
    for (int step = 0; step < step_count; ++step) {
        const double y0 = y_start + static_cast<double>(step) * run;
        const double y1 = y0 + run;
        const double top = z0 + static_cast<double>(step + 1) * rise;
        addBox(blocks, prefix + "_step_" + std::to_string(step), BlockKind::Stair, variant, x0, x1, y0, y1, z0, top);
    }
}

/**
 * @brief Appends one building standing on the floor.
 *
 * @param blocks  Block list to append to.
 * @param name    Building name.
 * @param variant Scene-builder facade style index.
 * @param x       Centre X.
 * @param y       Centre Y.
 * @param half_x  Half width along X.
 * @param half_y  Half depth along Y.
 * @param height  Full height above the floor.
 */
void addBuilding(std::vector<Block>& blocks, std::string name, std::uint8_t variant, double x, double y, double half_x, double half_y, double height)
{
    blocks.push_back(makeBlock(std::move(name), BlockKind::Building, variant, Vec3d{ x, y, 0.5 * height }, Vec3d{ half_x, half_y, 0.5 * height }));
}

/**
 * @brief Appends one tree block with a narrow round trunk footprint.
 *
 * @param blocks  Block list to append to.
 * @param name    Tree name.
 * @param variant Scene-builder foliage style index.
 * @param x       Centre X.
 * @param y       Centre Y.
 */
void addTree(std::vector<Block>& blocks, std::string name, std::uint8_t variant, double x, double y)
{
    blocks.push_back(makeBlock(std::move(name), BlockKind::Tree, variant, Vec3d{ x, y, 1.5 }, Vec3d{ 0.4, 0.4, 1.5 }));
}

/**
 * @brief Appends one lamp post block with a round plinth footprint.
 *
 * @param blocks  Block list to append to.
 * @param name    Lamp name.
 * @param variant Scene-builder lamp style index.
 * @param x       Centre X.
 * @param y       Centre Y.
 */
void addLamp(std::vector<Block>& blocks, std::string name, std::uint8_t variant, double x, double y)
{
    blocks.push_back(makeBlock(std::move(name), BlockKind::Lamp, variant, Vec3d{ x, y, 2.2 }, Vec3d{ 0.18, 0.18, 2.2 }));
}

/**
 * @brief Appends one bench block standing on a floor.
 *
 * @param blocks  Block list to append to.
 * @param name    Bench name.
 * @param variant Scene-builder bench style index.
 * @param x       Centre X.
 * @param y       Centre Y.
 * @param z_base  Floor height the bench stands on.
 * @param half_x  Half length along X.
 * @param half_y  Half depth along Y.
 */
void addBench(std::vector<Block>& blocks, std::string name, std::uint8_t variant, double x, double y, double z_base, double half_x, double half_y)
{
    constexpr double kBenchHeight = 0.45;
    blocks.push_back(makeBlock(std::move(name), BlockKind::Bench, variant, Vec3d{ x, y, z_base + 0.5 * kBenchHeight },
                               Vec3d{ half_x, half_y, 0.5 * kBenchHeight }));
}

/**
 * @brief Appends one crate standing on a floor.
 *
 * @param blocks  Block list to append to.
 * @param name    Crate name.
 * @param variant Scene-builder crate style index.
 * @param x       Centre X.
 * @param y       Centre Y.
 * @param z_base  Floor height the crate stands on.
 * @param half_x  Half width along X.
 * @param half_y  Half depth along Y.
 * @param height  Full crate height.
 */
void addCrate(std::vector<Block>& blocks, std::string name, std::uint8_t variant, double x, double y, double z_base, double half_x, double half_y,
              double height)
{
    blocks.push_back(makeBlock(std::move(name), BlockKind::Crate, variant, Vec3d{ x, y, z_base + 0.5 * height },
                               Vec3d{ half_x, half_y, 0.5 * height }));
}

/**
 * @brief Appends the two-storey pavilion with its staircase, balcony and furniture.
 *
 * @param blocks Block list to append to.
 */
void addPavilion(std::vector<Block>& blocks)
{
    // Door and window openings of the exterior walls, stacked by storey.
    addWall(blocks, "pavilion_south", BlockKind::Wall, 0, WallAxis::X, 22.0, 0.5, -12.25, 12.25, 0.0, 6.4,
            {
                { -2.5, 2.5, 0.0, 2.8, false },
                { -9.5, -4.0, 1.0, 2.6, true },
                { 4.0, 9.5, 1.0, 2.6, true },
                { -2.5, 2.5, 3.2, 5.9, false },
                { -9.5, -4.0, 4.2, 5.8, true },
                { 4.0, 9.5, 4.2, 5.8, true },
            });
    addWall(blocks, "pavilion_north", BlockKind::Wall, 0, WallAxis::X, 42.0, 0.5, -12.25, 12.25, 0.0, 6.4,
            {
                { -8.5, -4.0, 1.0, 2.6, true },
                { 4.0, 8.5, 1.0, 2.6, true },
                { -8.5, -4.0, 4.2, 5.8, true },
                { 4.0, 8.5, 4.2, 5.8, true },
            });
    addWall(blocks, "pavilion_west", BlockKind::Wall, 0, WallAxis::Y, -12.0, 0.5, 21.75, 42.25, 0.0, 6.4,
            {
                { 26.5, 31.0, 1.0, 2.6, true },
                { 36.0, 40.5, 1.0, 2.6, true },
                { 26.5, 31.0, 4.2, 5.8, true },
                { 36.0, 40.5, 4.2, 5.8, true },
            });
    addWall(blocks, "pavilion_east", BlockKind::Wall, 0, WallAxis::Y, 12.0, 0.5, 21.75, 42.25, 0.0, 6.4,
            {
                { 38.0, 41.0, 1.0, 2.6, true },
                { 29.0, 33.5, 4.2, 5.8, true },
                { 37.5, 40.5, 4.2, 5.8, true },
            });

    // Ground-floor stone floor finish, upper-storey timber slab laid around the stairwell hole, and roof slab.
    addBox(blocks, "pavilion_floor_ground", BlockKind::Floor, 0, -11.75, 11.75, 22.25, 41.75, 0.0, 0.04);
    addBox(blocks, "pavilion_slab_west", BlockKind::Floor, 1, -11.75, 9.8, 22.25, 41.75, 3.0, 3.2);
    addBox(blocks, "pavilion_slab_east_south", BlockKind::Floor, 1, 9.8, 11.75, 22.25, 27.8, 3.0, 3.2);
    addBox(blocks, "pavilion_slab_east_north", BlockKind::Floor, 1, 9.8, 11.75, 35.56, 41.75, 3.0, 3.2);
    addBox(blocks, "pavilion_roof", BlockKind::Roof, 0, -12.6, 12.6, 21.4, 42.6, 6.4, 6.6);

    // Staircase along the east wall: 18 solid steps rise 3.2 m over 7.76 m and meet the upper slab top exactly.
    constexpr int    kStepCount = 18;
    constexpr double kStairStart = 27.8;
    constexpr double kStairEnd = 35.56;
    constexpr double kStairTop = 3.2;
    addStair(blocks, "pavilion_stair", 1, 9.8, 11.75, kStairStart, (kStairEnd - kStairStart) / kStepCount, kStairTop / kStepCount, 0.0, kStepCount);

    // South balcony cantilevered over the entrance, its two columns and its glass balustrade.
    addBox(blocks, "pavilion_balcony", BlockKind::Floor, 1, -6.0, 6.0, 17.0, 21.75, 3.0, 3.2);
    blocks.push_back(makeBlock("pavilion_balcony_column_w", BlockKind::Column, 0, Vec3d{ -5.2, 17.6, 1.5 }, Vec3d{ 0.28, 0.28, 1.5 }));
    blocks.push_back(makeBlock("pavilion_balcony_column_e", BlockKind::Column, 0, Vec3d{ 5.2, 17.6, 1.5 }, Vec3d{ 0.28, 0.28, 1.5 }));
    addBox(blocks, "pavilion_railing_south", BlockKind::Railing, 0, -6.0, 6.0, 16.94, 17.06, 3.2, 4.25);
    addBox(blocks, "pavilion_railing_west", BlockKind::Railing, 0, -6.06, -5.94, 17.0, 21.75, 3.2, 4.25);
    addBox(blocks, "pavilion_railing_east", BlockKind::Railing, 0, 5.94, 6.06, 17.0, 21.75, 3.2, 4.25);

    // West side room formed by an interior partition with a doorway.
    addWall(blocks, "pavilion_partition", BlockKind::Partition, 0, WallAxis::Y, -7.0, 0.2, 22.25, 29.5, 0.0, 3.0,
            {
                { 24.5, 27.0, 0.0, 2.4, false },
            });

    // Interior columns supporting the upper slab.
    blocks.push_back(makeBlock("pavilion_column_1", BlockKind::Column, 1, Vec3d{ -4.8, 33.0, 1.52 }, Vec3d{ 0.3, 0.3, 1.48 }));
    blocks.push_back(makeBlock("pavilion_column_2", BlockKind::Column, 1, Vec3d{ -4.8, 38.5, 1.52 }, Vec3d{ 0.3, 0.3, 1.48 }));

    // Furniture: benches and crates on both storeys and in the side room.
    addBench(blocks, "pavilion_bench_ground_w", 1, -4.5, 23.3, 0.04, 1.1, 0.35);
    addBench(blocks, "pavilion_bench_ground_e", 1, 4.5, 23.3, 0.04, 1.1, 0.35);
    addBench(blocks, "pavilion_bench_room", 1, -9.5, 28.3, 0.04, 1.1, 0.35);
    addBench(blocks, "pavilion_bench_upper_sw", 1, -9.0, 25.5, 3.2, 1.1, 0.35);
    addBench(blocks, "pavilion_bench_upper_nw", 1, -9.0, 38.6, 3.2, 1.1, 0.35);
    addCrate(blocks, "pavilion_crate_room", 0, -8.1, 23.4, 0.04, 0.55, 0.55, 0.7);
    addCrate(blocks, "pavilion_crate_ground_nw", 1, -10.2, 40.5, 0.04, 0.6, 0.6, 0.7);
    addCrate(blocks, "pavilion_crate_ground_ne", 0, 7.4, 40.5, 0.04, 0.6, 0.6, 0.7);
    addCrate(blocks, "pavilion_crate_upper_n", 1, -10.0, 40.6, 3.2, 0.55, 0.55, 0.7);
    addCrate(blocks, "pavilion_crate_upper_s", 0, 6.4, 24.6, 3.2, 0.55, 0.55, 0.7);
}

} // namespace

bool isSolidKind(BlockKind kind) noexcept
{
    switch (kind) {
    case BlockKind::Ground:
    case BlockKind::Path:
    case BlockKind::Plaza:
    case BlockKind::Window: return false;
    case BlockKind::Perimeter:
    case BlockKind::Building:
    case BlockKind::Column:
    case BlockKind::Crate:
    case BlockKind::Tree:
    case BlockKind::Lamp:
    case BlockKind::Bench:
    case BlockKind::Monument:
    case BlockKind::Wall:
    case BlockKind::Partition:
    case BlockKind::Floor:
    case BlockKind::Stair:
    case BlockKind::Roof:
    case BlockKind::Railing: return true;
    }
    return true;
}

bool isRoundKind(BlockKind kind) noexcept
{
    switch (kind) {
    case BlockKind::Column:
    case BlockKind::Tree:
    case BlockKind::Lamp:
    case BlockKind::Monument: return true;
    default: return false;
    }
}

Level::Level(std::vector<Block> blocks, Vec3d spawn_feet, double spawn_yaw, double floor_height)
  : blocks_(std::move(blocks))
  , spawn_feet_{ spawn_feet.x, spawn_feet.y, floor_height }
  , spawn_yaw_{ spawn_yaw }
  , floor_height_{ floor_height }
{
    for (const Block& block : blocks_) {
        if (!isSolidKind(block.kind)) {
            continue;
        }
        detail::Collider collider;
        collider.min_x = block.center.x - block.half_extent.x;
        collider.max_x = block.center.x + block.half_extent.x;
        collider.min_y = block.center.y - block.half_extent.y;
        collider.max_y = block.center.y + block.half_extent.y;
        collider.min_z = block.center.z - block.half_extent.z;
        collider.max_z = block.center.z + block.half_extent.z;
        collider.round = isRoundKind(block.kind);
        collider.radius = collider.round ? std::min(block.half_extent.x, block.half_extent.y) : 0.0;
        colliders_.push_back(collider);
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

CharacterMove Level::moveCharacter(const Vec3d& feet, const Vec3d& displacement, const CharacterShape& shape, bool grounded) const
{
    CharacterMove result;
    result.position = Vec3d{ feet.x, feet.y, std::max(feet.z, floor_height_) };
    result.grounded = grounded;
    result.hit_ceiling = false;

    if (!std::isfinite(displacement.x) || !std::isfinite(displacement.y) || !std::isfinite(displacement.z)) {
        return result;
    }

    const double horizontal = std::sqrt(displacement.x * displacement.x + displacement.y * displacement.y);
    if (horizontal <= kContact && std::abs(displacement.z) <= kContact) {
        return result;
    }

    const double max_horizontal_substep = std::max(shape.radius * 0.5, 0.05);
    const double horizontal_count = std::ceil(horizontal / max_horizontal_substep);
    const double vertical_count = std::ceil(std::abs(displacement.z) / kMaxVerticalSubstep);
    const int    step_count = std::max({ 1, static_cast<int>(horizontal_count), static_cast<int>(vertical_count) });
    const Vec3d  step{ displacement.x / static_cast<double>(step_count), displacement.y / static_cast<double>(step_count),
                       displacement.z / static_cast<double>(step_count) };

    Vec3d position = result.position;
    bool  on_ground = grounded;
    bool  vertical_blocked = false;

    for (int index = 0; index < step_count; ++index) {
        if (step.x != 0.0 || step.y != 0.0) {
            const Vec3d before = position;
            position.x += step.x;
            position.y += step.y;
            const double step_allow = on_ground ? shape.step_height : 0.0;
            resolveHorizontal(position, colliders_, position.z, shape.height, shape.radius, step_allow);

            if (on_ground) {
                const double support = supportTop(colliders_, floor_height_, position.x, position.y, shape.radius, position.z + shape.step_height + kContact);
                if (support > position.z + kContact) {
                    if (canOccupy(colliders_, position.x, position.y, support, shape)) {
                        position.z = support;
                    }
                    else {
                        // The step is blocked by a low ceiling: treat low obstacles as walls instead of climbing.
                        position.x = before.x + step.x;
                        position.y = before.y + step.y;
                        position.z = before.z;
                        resolveHorizontal(position, colliders_, position.z, shape.height, shape.radius, 0.0);
                    }
                }
                else if (position.z - support <= shape.step_height + kContact) {
                    position.z = support;
                }
                else {
                    // Left a ledge higher than the step height: the caller's gravity takes over.
                    on_ground = false;
                }
            }
        }

        if (!vertical_blocked && step.z > 0.0) {
            const double old_z = position.z;
            double       new_z = old_z + step.z;
            double       ceiling = std::numeric_limits<double>::infinity();
            for (const detail::Collider& collider : colliders_) {
                if (collider.min_z < old_z + shape.height - kContact || collider.min_z >= new_z + shape.height - kContact) {
                    continue;
                }
                if (overlapsXY(collider, position.x, position.y, shape.radius)) {
                    ceiling = std::min(ceiling, collider.min_z);
                }
            }
            if (std::isfinite(ceiling)) {
                new_z = std::max(old_z, ceiling - shape.height);
                result.hit_ceiling = true;
                vertical_blocked = true;
            }
            position.z = new_z;
            on_ground = false;
        }
        else if (!vertical_blocked && step.z < 0.0) {
            const double new_z = position.z + step.z;
            const double support = supportTop(colliders_, floor_height_, position.x, position.y, shape.radius, position.z + kContact);
            if (support >= new_z - kContact) {
                position.z = support;
                on_ground = true;
                vertical_blocked = true;
            }
            else {
                position.z = new_z;
                on_ground = false;
            }
        }
    }

    result.position = position;
    result.grounded = on_ground;
    return result;
}

Level makeDemoLevel()
{
    std::vector<Block> blocks;

    // Ground slab: 160 x 160 metres, top face at Z = 0. The walkable floor plane of the level is Z = 0.
    addBox(blocks, "ground", BlockKind::Ground, 0, -80.0, 80.0, -80.0, 80.0, -0.5, 0.0);

    // Perimeter walls around the 150 x 150 metre playable area (inner faces at +/-75).
    addBox(blocks, "wall_north", BlockKind::Perimeter, 0, -76.0, 76.0, 75.0, 76.0, 0.0, 5.0);
    addBox(blocks, "wall_south", BlockKind::Perimeter, 0, -76.0, 76.0, -76.0, -75.0, 0.0, 5.0);
    addBox(blocks, "wall_east", BlockKind::Perimeter, 0, 75.0, 76.0, -75.0, 75.0, 0.0, 5.0);
    addBox(blocks, "wall_west", BlockKind::Perimeter, 0, -76.0, -75.0, -75.0, 75.0, 0.0, 5.0);

    // Paved avenues and the central plaza: thin visual-only slabs above the ground, never colliders.
    addBox(blocks, "path_ns", BlockKind::Path, 0, -4.0, 4.0, -75.0, 75.0, 0.0, 0.02);
    addBox(blocks, "path_ew", BlockKind::Path, 0, -75.0, 75.0, -4.0, 4.0, 0.0, 0.015);
    addBox(blocks, "plaza", BlockKind::Plaza, 0, -20.0, 20.0, -20.0, 20.0, 0.0, 0.04);

    // North-west district.
    addBuilding(blocks, "building_nw_1", 0, -21.0, 30.0, 5.5, 5.0, 10.0);
    addBuilding(blocks, "building_nw_2", 1, -36.0, 30.0, 6.5, 5.5, 15.0);
    addBuilding(blocks, "building_nw_3", 2, -55.0, 16.0, 5.0, 7.0, 9.0);
    addBuilding(blocks, "building_nw_4", 3, -22.0, 48.0, 7.0, 4.5, 12.0);
    addBuilding(blocks, "building_nw_5", 0, -56.0, 46.0, 6.0, 6.5, 18.0);
    addBuilding(blocks, "building_nw_6", 1, -40.0, 65.0, 6.0, 4.0, 8.0);

    // North-east district.
    addBuilding(blocks, "building_ne_1", 2, 21.0, 30.0, 5.5, 5.5, 11.0);
    addBuilding(blocks, "building_ne_2", 3, 37.0, 31.0, 6.5, 5.0, 9.0);
    addBuilding(blocks, "building_ne_3", 0, 55.0, 17.0, 5.0, 7.5, 13.0);
    addBuilding(blocks, "building_ne_4", 1, 22.0, 49.0, 7.5, 4.0, 10.0);
    addBuilding(blocks, "building_ne_5", 2, 57.0, 47.0, 6.0, 6.0, 16.0);
    addBuilding(blocks, "building_ne_6", 3, 41.0, 65.0, 6.0, 4.0, 7.0);

    // South-west district.
    addBuilding(blocks, "building_sw_1", 0, -18.0, -23.0, 6.0, 5.5, 9.0);
    addBuilding(blocks, "building_sw_2", 1, -36.0, -37.0, 6.5, 5.0, 12.0);
    addBuilding(blocks, "building_sw_3", 2, -55.0, -18.0, 5.0, 7.0, 8.0);
    addBuilding(blocks, "building_sw_4", 3, -23.0, -54.0, 7.0, 5.0, 13.0);
    addBuilding(blocks, "building_sw_5", 0, -56.0, -54.0, 6.0, 5.5, 10.0);
    addBuilding(blocks, "building_sw_6", 1, -40.0, -67.0, 5.5, 3.5, 8.0);

    // South-east district.
    addBuilding(blocks, "building_se_1", 2, 18.0, -24.0, 6.0, 5.0, 10.0);
    addBuilding(blocks, "building_se_2", 3, 37.0, -37.0, 6.5, 5.5, 8.0);
    addBuilding(blocks, "building_se_3", 0, 55.0, -19.0, 5.0, 7.5, 14.0);
    addBuilding(blocks, "building_se_4", 1, 24.0, -55.0, 7.0, 4.5, 9.0);
    addBuilding(blocks, "building_se_5", 2, 57.0, -55.0, 6.0, 5.0, 11.0);
    addBuilding(blocks, "building_se_6", 3, 41.0, -67.0, 5.5, 3.5, 7.0);

    // The two-storey pavilion on the north side of the plaza.
    addPavilion(blocks);

    // Central fountain monument and the columns flanking the avenues.
    blocks.push_back(makeBlock("monument", BlockKind::Monument, 0, Vec3d{ 0.0, 0.0, 1.2 }, Vec3d{ 3.0, 3.0, 1.2 }));
    const double avenue_columns[][2] = {
        { -6.5, -58.0 }, { 6.5, -58.0 }, { -6.5, -34.0 }, { 6.5, -34.0 },
        { -34.0, -6.5 }, { -34.0, 6.5 }, { 34.0, -6.5 }, { 34.0, 6.5 },
    };
    int column_ordinal = 0;
    for (const auto& position : avenue_columns) {
        const std::string name = "column_" + std::to_string(++column_ordinal);
        blocks.push_back(makeBlock(name, BlockKind::Column, 0, Vec3d{ position[0], position[1], 2.5 }, Vec3d{ 0.45, 0.45, 2.5 }));
    }

    // Plaza trees, then trees filling the four open park pockets.
    const double plaza_trees[][2] = {
        { -11.0, 11.0 }, { 11.0, 11.0 }, { -11.0, -11.0 }, { 11.0, -11.0 },
        { -13.0, 7.0 },  { 13.0, 7.0 },  { -13.0, -7.0 },  { 13.0, -7.0 },
    };
    int tree_ordinal = 0;
    for (const auto& position : plaza_trees) {
        addTree(blocks, "tree_plaza_" + std::to_string(++tree_ordinal), static_cast<std::uint8_t>(tree_ordinal % 2), position[0], position[1]);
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
        addTree(blocks, "tree_park_" + std::to_string(++tree_ordinal), static_cast<std::uint8_t>(tree_ordinal % 2), position[0], position[1]);
    }

    // Lamps along the avenues and behind the pavilion.
    const double lamp_positions[][2] = {
        { -5.2, -18.0 }, { 5.2, -18.0 }, { -5.2, -42.0 }, { 5.2, -42.0 }, { -5.2, -64.0 }, { 5.2, -64.0 },
        { -5.2, 48.0 },  { 5.2, 48.0 },  { -5.2, 64.0 },  { 5.2, 64.0 },
        { -24.0, -5.2 }, { -24.0, 5.2 }, { 24.0, -5.2 },  { 24.0, 5.2 },  { -50.0, -5.2 }, { -50.0, 5.2 },
        { 50.0, -5.2 },  { 50.0, 5.2 },
    };
    int lamp_ordinal = 0;
    for (const auto& position : lamp_positions) {
        addLamp(blocks, "lamp_" + std::to_string(++lamp_ordinal), static_cast<std::uint8_t>(lamp_ordinal % 2), position[0], position[1]);
    }

    // Benches around the plaza.
    const double bench_positions[][2] = {
        { -7.0, 10.0 }, { 7.0, 10.0 },  { -10.0, 7.0 }, { 10.0, 7.0 },
        { -7.0, -10.0 }, { 7.0, -10.0 }, { -10.0, -7.0 }, { 10.0, -7.0 },
    };
    int bench_ordinal = 0;
    for (const auto& position : bench_positions) {
        addBench(blocks, "bench_" + std::to_string(++bench_ordinal), static_cast<std::uint8_t>(bench_ordinal % 2), position[0], position[1], 0.0, 1.1, 0.35);
    }

    // Crates scattered near the plaza and along the avenues; the two stacks are jumpable playground pieces.
    addCrate(blocks, "crate_stack_w_base", 0, -8.5, -13.0, 0.0, 0.8, 0.8, 0.8);
    addCrate(blocks, "crate_stack_w_top", 1, -8.5, -13.0, 0.8, 0.6, 0.6, 0.7);
    addCrate(blocks, "crate_stack_e_base", 1, 8.5, -13.0, 0.0, 0.8, 0.8, 0.8);
    addCrate(blocks, "crate_stack_e_top", 0, 8.5, -13.0, 0.8, 0.6, 0.6, 0.7);
    addCrate(blocks, "crate_a", 0, -14.0, 9.0, 0.0, 0.65, 0.65, 0.8);
    addCrate(blocks, "crate_b", 1, 14.0, 9.0, 0.0, 0.65, 0.65, 0.8);
    addCrate(blocks, "crate_c", 0, -14.0, -9.0, 0.0, 0.65, 0.65, 0.8);
    addCrate(blocks, "crate_d", 1, 14.0, -9.0, 0.0, 0.65, 0.65, 0.8);
    addCrate(blocks, "crate_e", 0, -24.0, 8.0, 0.0, 0.7, 0.7, 0.8);
    addCrate(blocks, "crate_f", 1, 24.0, 8.0, 0.0, 0.7, 0.7, 0.8);
    addCrate(blocks, "crate_g", 0, -40.0, -8.0, 0.0, 0.7, 0.7, 0.8);
    addCrate(blocks, "crate_h", 1, 40.0, -8.0, 0.0, 0.7, 0.7, 0.8);

    // Spawn on the south avenue facing +Y toward the plaza and pavilion, with a clear path ahead.
    const Vec3d spawn_feet{ 0.0, -34.0, 0.0 };
    const double spawn_yaw = vn::math::PI * 0.5;
    return Level(std::move(blocks), spawn_feet, spawn_yaw, 0.0);
}

} // namespace gamedemo::kit
