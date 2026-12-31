#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>

#include <gamedemo/kit/Level.hpp>
#include <gamedemo/kit/Player.hpp>

namespace gk = gamedemo::kit;

namespace
{

constexpr double kPi = 3.14159265358979323846;

/**
 * @brief Creates an empty level with the floor at Z = 0 and the given spawn yaw.
 *
 * @param yaw Spawn yaw in radians.
 * @return The level value.
 */
gk::Level emptyLevel(double yaw)
{
    return gk::Level({}, gk::Vec3d{ 0.0, 0.0, 0.0 }, yaw, 0.0);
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
        player.advance(1.0 / 60.0);
    }
}

/**
 * @brief Reports whether a circle at @p position overlaps a block on the horizontal plane.
 *
 * @param block Level block.
 * @param position Circle centre (X/Y).
 * @param radius Circle radius.
 * @return true when the circle overlaps the block's footprint.
 */
bool circleOverlaps(const gk::Block& block, const gk::Vec3d& position, double radius)
{
    const double min_x = block.center.x - block.half_extent.x;
    const double max_x = block.center.x + block.half_extent.x;
    const double min_y = block.center.y - block.half_extent.y;
    const double max_y = block.center.y + block.half_extent.y;
    const double dx    = position.x - std::clamp(position.x, min_x, max_x);
    const double dy    = position.y - std::clamp(position.y, min_y, max_y);
    return dx * dx + dy * dy < radius * radius;
}

} // namespace

TEST(PlayerTest, WalksForwardAlongYaw)
{
    const gk::Level level = emptyLevel(0.0);
    gk::Player     player(level);
    player.setMoveInput(1.0, 0.0);
    runFrames(player, 60);

    EXPECT_GT(player.feet().x, 2.0);
    EXPECT_NEAR(player.feet().y, 0.0, 1e-6);
    EXPECT_NEAR(player.feet().z, 0.0, 1e-9);
    EXPECT_NEAR(player.eye().z, 1.7, 1e-9);
}

TEST(PlayerTest, WalksAlongFacingDirectionAfterTurning)
{
    const gk::Level level = emptyLevel(kPi * 0.5);
    gk::Player     player(level);
    player.setMoveInput(1.0, 0.0);
    runFrames(player, 60);

    EXPECT_NEAR(player.feet().x, 0.0, 1e-6);
    EXPECT_GT(player.feet().y, 2.0);
}

TEST(PlayerTest, StrafesRightOfFacingDirection)
{
    const gk::Level level = emptyLevel(kPi * 0.5);
    gk::Player     player(level);
    player.setMoveInput(0.0, 1.0);
    runFrames(player, 60);

    EXPECT_GT(player.feet().x, 2.0);
    EXPECT_NEAR(player.feet().y, 0.0, 1e-6);
}

TEST(PlayerTest, ReleasesVelocityWhenInputClears)
{
    const gk::Level level = emptyLevel(0.0);
    gk::Player     player(level);
    player.setMoveInput(1.0, 0.0);
    runFrames(player, 30);
    const gk::Vec3d moving = player.feet();

    player.clearInput();
    runFrames(player, 60);
    const gk::Vec3d stopped = player.feet();
    runFrames(player, 30);
    const gk::Vec3d settled = player.feet();

    EXPECT_GT(moving.x, 0.5);
    EXPECT_GT(stopped.x, moving.x);
    EXPECT_NEAR(settled.x, stopped.x, 1e-6);
}

TEST(PlayerTest, StopsAtWallAndSlidesAlongIt)
{
    const gk::Block wall{ .name = "wall",
                          .kind = gk::BlockKind::Building,
                          .center = gk::Vec3d{ 2.0, 0.0, 1.0 },
                          .half_extent = gk::Vec3d{ 0.5, 10.0, 1.0 } };
    const gk::Level level({ wall }, gk::Vec3d{ 0.0, 0.0, 0.0 }, 0.0, 0.0);
    gk::Player     player(level);
    player.setMoveInput(1.0, 1.0); // forward (+X) and right (-Y): diagonally into the wall.
    runFrames(player, 60);

    EXPECT_LE(player.feet().x, 2.0 - 0.5 - 0.35 + 1e-4);
    EXPECT_LT(player.feet().y, -1.0);
    EXPECT_NEAR(player.feet().z, 0.0, 1e-9);
}

TEST(PlayerTest, PitchIsClamped)
{
    const gk::Level level = emptyLevel(0.0);
    gk::Player     player(level);
    const double   max_pitch = 85.0 * kPi / 180.0;

    player.look(0.0, 10.0);
    EXPECT_NEAR(player.pitch(), max_pitch, 1e-9);
    player.look(0.0, -20.0);
    EXPECT_NEAR(player.pitch(), -max_pitch, 1e-9);
}

TEST(PlayerTest, NonPositiveTimeStepChangesNothing)
{
    const gk::Level level = emptyLevel(0.0);
    gk::Player     player(level);
    player.setMoveInput(1.0, 0.0);
    const gk::Vec3d before = player.feet();

    player.advance(0.0);
    player.advance(-1.0);
    EXPECT_EQ(player.feet().x, before.x);
    EXPECT_EQ(player.feet().y, before.y);
}

TEST(LevelTest, DemoLevelSpawnIsClearAndWalledIn)
{
    const gk::Level level = gk::makeDemoLevel();
    EXPECT_GT(level.blocks().size(), 10u);
    EXPECT_DOUBLE_EQ(level.floorHeight(), 0.0);

    const gk::Vec3d spawn = level.spawnFeet();
    for (const gk::Block& block : level.blocks()) {
        if (!gk::isSolidKind(block.kind)) {
            continue;
        }
        EXPECT_FALSE(circleOverlaps(block, spawn, 0.35)) << block.name;
    }

    gk::Player player(level);
    player.setMoveInput(-1.0, 0.0); // walk backwards into the south wall and keep pushing.
    for (int frame = 0; frame < 600; ++frame) {
        player.advance(1.0 / 30.0);
    }
    EXPECT_GT(player.feet().y, -75.0);
    EXPECT_NEAR(player.feet().z, 0.0, 1e-9);
}

TEST(LevelTest, VisualPathsAndPlazaDoNotBlockWalking)
{
    const gk::Level level = gk::makeDemoLevel();
    gk::Player     player(level);
    const gk::Vec3d spawn = player.feet();
    player.setMoveInput(1.0, 0.0); // spawn stands on the south avenue path, facing the plaza.
    runFrames(player, 30);

    EXPECT_GT(player.feet().y, spawn.y + 1.0);
}
