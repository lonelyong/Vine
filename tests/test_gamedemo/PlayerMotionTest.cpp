#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <string>

#include <gamedemo/kit/Level.hpp>
#include <gamedemo/kit/Player.hpp>

namespace gk = gamedemo::kit;

namespace
{

constexpr double kPi = 3.14159265358979323846;
constexpr double kFrame = 1.0 / 60.0;

/**
 * @brief Creates an empty level with the floor at Z = 0 and the given spawn yaw.
 *
 * @param yaw Spawn yaw in radians.
 * @return The level value.
 */
gk::Level emptyLevel(double yaw = 0.0)
{
    return gk::Level({}, gk::Vec3d{ 0.0, 0.0, 0.0 }, yaw, 0.0);
}

/**
 * @brief Builds a solid block from coordinate ranges.
 *
 * @param name    Block name.
 * @param kind    Block kind.
 * @param x0      Minimum X.
 * @param x1      Maximum X.
 * @param y0      Minimum Y.
 * @param y1      Maximum Y.
 * @param z0      Minimum Z.
 * @param z1      Maximum Z.
 * @return The block.
 */
gk::Block box(const char* name, gk::BlockKind kind, double x0, double x1, double y0, double y1, double z0, double z1)
{
    return gk::Block{ .name = name,
                      .kind = kind,
                      .variant = 0,
                      .center = gk::Vec3d{ 0.5 * (x0 + x1), 0.5 * (y0 + y1), 0.5 * (z0 + z1) },
                      .half_extent = gk::Vec3d{ 0.5 * (x1 - x0), 0.5 * (y1 - y0), 0.5 * (z1 - z0) } };
}

/**
 * @brief Advances a player for a number of fixed 60 Hz frames.
 *
 * @param player Player to advance.
 * @param frames Number of frames.
 */
void runFrames(gk::Player& player, int frames)
{
    for (int frame = 0; frame < frames; ++frame) {
        player.advance(kFrame);
    }
}

/**
 * @brief Walks a body along one horizontal segment until it reaches the target coordinate or stops moving.
 *
 * @param level      Level to walk on.
 * @param feet       Feet position, updated in place.
 * @param grounded   Grounded state, updated in place.
 * @param target_x   Target X.
 * @param target_y   Target Y.
 * @param max_steps  Iteration cap.
 * @return true when the position reached the target within a small tolerance.
 */
bool walkTo(const gk::Level& level, gk::Vec3d& feet, bool& grounded, double target_x, double target_y, int max_steps = 20000)
{
    const gk::CharacterShape shape{};
    constexpr double kIncrement = 0.05;
    for (int step = 0; step < max_steps; ++step) {
        const double dx = target_x - feet.x;
        const double dy = target_y - feet.y;
        const double distance = std::sqrt(dx * dx + dy * dy);
        if (distance <= kIncrement) {
            return true;
        }
        const double scale = kIncrement / distance;
        const gk::CharacterMove moved = level.moveCharacter(feet, gk::Vec3d{ dx * scale, dy * scale, 0.0 }, shape, grounded);
        const double progress = std::hypot(moved.position.x - feet.x, moved.position.y - feet.y);
        feet = moved.position;
        grounded = moved.grounded;
        if (progress < 1e-4) {
            return false;
        }
    }
    return false;
}

} // namespace

TEST(PlayerMotionTest, JumpRisesAndLandsBackOnTheFloor)
{
    const gk::Level level = emptyLevel();
    gk::Player     player(level);
    ASSERT_TRUE(player.isGrounded());

    player.requestJump();
    player.advance(kFrame);
    EXPECT_FALSE(player.isGrounded());
    EXPECT_GT(player.feet().z, 0.0);

    double peak = player.feet().z;
    for (int frame = 0; frame < 120; ++frame) {
        player.advance(kFrame);
        peak = std::max(peak, player.feet().z);
    }
    EXPECT_GT(peak, 0.7);
    EXPECT_LT(peak, 1.2);
    EXPECT_TRUE(player.isGrounded());
    EXPECT_NEAR(player.feet().z, 0.0, 1e-6);
    EXPECT_NEAR(player.eye().z, 1.7, 1e-6);
}

TEST(PlayerMotionTest, JumpRequestMidAirIsDroppedInsteadOfBuffered)
{
    const gk::Level level = emptyLevel();
    gk::Player     player(level);
    player.requestJump();
    player.advance(kFrame);
    ASSERT_FALSE(player.isGrounded());

    // Requesting another jump while airborne must not make the player jump again on landing.
    player.requestJump();
    for (int frame = 0; frame < 120; ++frame) {
        player.advance(kFrame);
    }
    EXPECT_TRUE(player.isGrounded());
    EXPECT_NEAR(player.feet().z, 0.0, 1e-6);
    const double settled_x = player.feet().x;
    runFrames(player, 10);
    EXPECT_NEAR(player.feet().z, 0.0, 1e-6);
    EXPECT_NEAR(player.feet().x, settled_x, 1e-9);
}

TEST(PlayerMotionTest, WalksUpALowStepWithoutJumping)
{
    const gk::Level level({ box("step", gk::BlockKind::Stair, 1.0, 8.0, -1.0, 1.0, 0.0, 0.25) }, gk::Vec3d{ 0.0, 0.0, 0.0 }, 0.0, 0.0);
    gk::Player     player(level);
    player.setMoveInput(1.0, 0.0);
    runFrames(player, 90);

    EXPECT_GT(player.feet().x, 1.2);
    EXPECT_NEAR(player.feet().z, 0.25, 1e-6);
    EXPECT_TRUE(player.isGrounded());
    EXPECT_NEAR(player.eye().z, 0.25 + 1.7, 1e-6);
}

TEST(PlayerMotionTest, StepTallerThanStepHeightBlocksWalking)
{
    const gk::Level level({ box("tall", gk::BlockKind::Crate, 1.0, 2.0, -1.0, 1.0, 0.0, 0.7) }, gk::Vec3d{ 0.0, 0.0, 0.0 }, 0.0, 0.0);
    gk::Player     player(level);
    player.setMoveInput(1.0, 0.0);
    runFrames(player, 120);

    EXPECT_LE(player.feet().x, 1.0 - 0.35 + 1e-4);
    EXPECT_NEAR(player.feet().z, 0.0, 1e-6);
}

TEST(PlayerMotionTest, ClimbsAStaircaseOntoAnUpperFloorAndFallsOffTheEdge)
{
    std::vector<gk::Block> blocks;
    // Four 0.2 m steps rising along +X, then a 0.8 m platform ending at X = 5.
    for (int step = 0; step < 4; ++step) {
        const double x0 = 1.0 + 0.5 * step;
        blocks.push_back(box("step", gk::BlockKind::Stair, x0, x0 + 0.5, -1.0, 1.0, 0.0, 0.2 * (step + 1)));
    }
    blocks.push_back(box("platform", gk::BlockKind::Floor, 3.0, 5.0, -1.0, 1.0, 0.6, 0.8));
    const gk::Level level(std::move(blocks), gk::Vec3d{ 0.0, 0.0, 0.0 }, 0.0, 0.0);
    gk::Player      player(level);
    player.setMoveInput(1.0, 0.0);

    bool reached_top = false;
    for (int frame = 0; frame < 240; ++frame) {
        player.advance(kFrame);
        if (player.feet().x > 3.6) {
            reached_top = true;
            break;
        }
    }
    ASSERT_TRUE(reached_top);
    EXPECT_NEAR(player.feet().z, 0.8, 1e-6);
    EXPECT_TRUE(player.isGrounded());

    bool landed_below = false;
    for (int frame = 0; frame < 240; ++frame) {
        player.advance(kFrame);
        if (player.feet().x > 5.4 && player.isGrounded()) {
            landed_below = true;
            break;
        }
    }
    ASSERT_TRUE(landed_below);
    EXPECT_NEAR(player.feet().z, 0.0, 1e-6);
}

TEST(PlayerMotionTest, JumpsOntoACrateAndWalksOffIt)
{
    const gk::Level level({ box("crate", gk::BlockKind::Crate, 1.0, 4.0, -1.0, 1.0, 0.0, 0.7) }, gk::Vec3d{ 0.0, 0.0, 0.0 }, 0.0, 0.0);
    gk::Player     player(level);
    player.setMoveInput(1.0, 0.0);
    player.requestJump();

    bool landed_on_top = false;
    for (int frame = 0; frame < 240; ++frame) {
        player.advance(kFrame);
        if (player.isGrounded() && std::abs(player.feet().z - 0.7) < 1e-4) {
            landed_on_top = true;
            break;
        }
    }
    ASSERT_TRUE(landed_on_top);
    EXPECT_GT(player.feet().x, 1.0);
    EXPECT_LT(player.feet().x, 4.0);

    bool landed_on_floor = false;
    for (int frame = 0; frame < 300; ++frame) {
        player.advance(kFrame);
        if (player.feet().x > 4.0 && player.isGrounded() && player.feet().z < 1e-4) {
            landed_on_floor = true;
            break;
        }
    }
    ASSERT_TRUE(landed_on_floor);
    EXPECT_NEAR(player.feet().z, 0.0, 1e-6);
}

TEST(PlayerMotionTest, CeilingStopsAnUpwardJump)
{
    // Ceiling underside at Z = 2.3 leaves only 0.5 m of headroom above a 1.8 m body.
    const gk::Level level({ box("ceiling", gk::BlockKind::Floor, -2.0, 2.0, -2.0, 2.0, 2.3, 2.5) }, gk::Vec3d{ 0.0, 0.0, 0.0 }, 0.0, 0.0);
    gk::Player     player(level);
    player.requestJump();

    double peak = 0.0;
    for (int frame = 0; frame < 120; ++frame) {
        player.advance(kFrame);
        peak = std::max(peak, player.feet().z);
    }
    EXPECT_LE(peak, 2.3 - 1.8 + 1e-4);
    EXPECT_GT(peak, 0.35);
    EXPECT_TRUE(player.isGrounded());
    EXPECT_NEAR(player.feet().z, 0.0, 1e-6);
}

TEST(PlayerMotionTest, RoundColumnColliderDoesNotBlockLikeABoxCorner)
{
    // A round column of radius 0.3 at the origin: a point at (0.5, 0.5) is 0.707 m from the axis, outside the
    // 0.65 m contact radius, while a 0.6 m square AABB would push it out at its corner.
    const gk::Level level({ box("column", gk::BlockKind::Column, -0.3, 0.3, -0.3, 0.3, 0.0, 2.0) }, gk::Vec3d{ 0.55, 0.55, 0.0 }, 0.0, 0.0);
    const gk::CharacterMove moved = level.moveCharacter(gk::Vec3d{ 0.55, 0.55, 0.0 }, gk::Vec3d{ 0.05, 0.0, 0.0 }, gk::CharacterShape{}, true);
    EXPECT_NEAR(moved.position.x, 0.6, 1e-9);
    EXPECT_NEAR(moved.position.y, 0.55, 1e-9);
    EXPECT_TRUE(moved.grounded);
    EXPECT_FALSE(moved.hit_ceiling);
}

TEST(PlayerMotionTest, DemoPavilionIsReachableThroughTheDoorAndUpTheStairs)
{
    const gk::Level level = gk::makeDemoLevel();
    gk::Vec3d       feet = level.spawnFeet();
    bool            grounded = true;

    // Straight up the south avenue to the plaza edge, around the monument, through the pavilion door.
    ASSERT_TRUE(walkTo(level, feet, grounded, 0.0, -8.0));
    EXPECT_NEAR(feet.z, 0.0, 1e-6);

    ASSERT_TRUE(walkTo(level, feet, grounded, 5.0, -8.0));
    ASSERT_TRUE(walkTo(level, feet, grounded, 5.0, 8.0));
    ASSERT_TRUE(walkTo(level, feet, grounded, 0.0, 8.0));
    ASSERT_TRUE(walkTo(level, feet, grounded, 0.0, 26.0));
    EXPECT_NEAR(feet.z, 0.04, 1e-6);
    EXPECT_TRUE(grounded);

    // Across the ground floor to the foot of the staircase, then north up the 18 steps onto the upper slab.
    ASSERT_TRUE(walkTo(level, feet, grounded, 10.6, 26.0));
    ASSERT_TRUE(walkTo(level, feet, grounded, 10.6, 37.0));
    EXPECT_NEAR(feet.z, 3.2, 1e-6);
    EXPECT_TRUE(grounded);

    // Across the upper gallery and out through the south balcony doorway onto the balcony.
    ASSERT_TRUE(walkTo(level, feet, grounded, 0.0, 37.0));
    ASSERT_TRUE(walkTo(level, feet, grounded, 0.0, 19.0));
    EXPECT_NEAR(feet.z, 3.2, 1e-6);
    EXPECT_TRUE(grounded);

    // The balcony railing at Y = 17 stops the body before it can walk off the edge.
    walkTo(level, feet, grounded, 0.0, 15.0);
    EXPECT_GT(feet.y, 17.0);
    EXPECT_NEAR(feet.z, 3.2, 1e-6);
}

TEST(PlayerMotionTest, ArchitecturalKindsClassifyCollisionAndFootprint)
{
    using gk::BlockKind;
    EXPECT_FALSE(gk::isSolidKind(BlockKind::Ground));
    EXPECT_FALSE(gk::isSolidKind(BlockKind::Path));
    EXPECT_FALSE(gk::isSolidKind(BlockKind::Plaza));
    EXPECT_FALSE(gk::isSolidKind(BlockKind::Window));
    EXPECT_TRUE(gk::isSolidKind(BlockKind::Wall));
    EXPECT_TRUE(gk::isSolidKind(BlockKind::Partition));
    EXPECT_TRUE(gk::isSolidKind(BlockKind::Floor));
    EXPECT_TRUE(gk::isSolidKind(BlockKind::Stair));
    EXPECT_TRUE(gk::isSolidKind(BlockKind::Roof));
    EXPECT_TRUE(gk::isSolidKind(BlockKind::Railing));

    EXPECT_TRUE(gk::isRoundKind(BlockKind::Column));
    EXPECT_TRUE(gk::isRoundKind(BlockKind::Tree));
    EXPECT_TRUE(gk::isRoundKind(BlockKind::Lamp));
    EXPECT_TRUE(gk::isRoundKind(BlockKind::Monument));
    EXPECT_FALSE(gk::isRoundKind(BlockKind::Wall));
    EXPECT_FALSE(gk::isRoundKind(BlockKind::Crate));
}

TEST(PlayerMotionTest, DemoMonumentBlocksTheDirectLineAcrossThePlaza)
{
    const gk::Level level = gk::makeDemoLevel();
    gk::Vec3d       feet{ 0.0, -8.0, 0.0 };
    bool            grounded = true;
    EXPECT_FALSE(walkTo(level, feet, grounded, 0.0, 8.0));
    EXPECT_LT(feet.y, -3.0);
    EXPECT_NEAR(feet.z, 0.0, 1e-6);
}
