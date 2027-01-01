#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <vector>

#include "../../src/apps/gamedemo/plugins/gamedemo/src/SkyMap.hpp"

namespace
{

/**
 * @brief One cube-map face and the texture coordinates a world direction samples.
 */
struct FaceCoords
{
    int   face{};
    float s{};
    float t{};
};

/**
 * @brief Converts three components into a math vector.
 *
 * @param values X, Y and Z components.
 * @return The vector.
 */
vn::math::Vec3f vec3(const std::array<float, 3>& values) noexcept
{
    return vn::math::Vec3f{ values[0], values[1], values[2] };
}

/**
 * @brief Selects the cube face and s/t texel coordinates Vulkan samples for a world direction.
 *
 * @details
 * - The table is Vulkan's cube-map face selection table (the same sc/tc/ma table the sampler implements), kept
 *   independent of `skyDirection()` so a sign error in the sky generator is measured against the hardware rule
 *   instead of against itself.
 *
 * @param direction Non-zero world direction.
 * @return The face index in CubeMap::Face order and its s/t coordinates.
 */
FaceCoords cubeFaceFor(const vn::math::Vec3f& direction) noexcept
{
    const float ax = std::abs(direction.x);
    const float ay = std::abs(direction.y);
    const float az = std::abs(direction.z);
    int         face{};
    float       sc{};
    float       tc{};
    float       ma{};
    if (ax >= ay && ax >= az) {
        ma   = ax;
        tc   = -direction.y;
        if (direction.x >= 0.0f) {
            face = 0;
            sc   = -direction.z;
        }
        else {
            face = 1;
            sc   = direction.z;
        }
    }
    else if (ay >= az) {
        ma = ay;
        sc = direction.x;
        if (direction.y >= 0.0f) {
            face = 2;
            tc   = direction.z;
        }
        else {
            face = 3;
            tc   = -direction.z;
        }
    }
    else {
        ma = az;
        tc = -direction.y;
        if (direction.z >= 0.0f) {
            face = 4;
            sc   = direction.x;
        }
        else {
            face = 5;
            sc   = -direction.x;
        }
    }
    return FaceCoords{ face, 0.5f * (sc / ma + 1.0f), 0.5f * (tc / ma + 1.0f) };
}

TEST(SkyCubeMapTest, SkyDirectionRoundTripsThroughCubeSampling)
{
    std::vector<vn::math::Vec3f> directions{
        vn::math::Vec3f{ -0.55f, -0.38f, 0.42f }, // the scene's sun direction
        vn::math::Vec3f{ 1.0f, 0.0f, 0.0f },
        vn::math::Vec3f{ -1.0f, 0.0f, 0.0f },
        vn::math::Vec3f{ 0.0f, 1.0f, 0.0f },
        vn::math::Vec3f{ 0.0f, -1.0f, 0.0f },
        vn::math::Vec3f{ 0.0f, 0.0f, 1.0f },
        vn::math::Vec3f{ 0.0f, 0.0f, -1.0f },
    };
    for (int latitude = -80; latitude <= 80; latitude += 20) {
        const float lat = static_cast<float>(latitude) * 0.017453292f;
        for (int longitude = -165; longitude < 180; longitude += 15) {
            const float lon = static_cast<float>(longitude) * 0.017453292f;
            directions.emplace_back(std::cos(lat) * std::cos(lon), std::cos(lat) * std::sin(lon), std::sin(lat));
        }
    }

    for (const vn::math::Vec3f& direction : directions) {
        const vn::math::Vec3f unit   = direction.normalized();
        const FaceCoords      coords = cubeFaceFor(unit);
        const vn::math::Vec3f sampled = gamedemo::skyDirection(coords.face, coords.s, coords.t).normalized();
        EXPECT_NEAR(sampled.x, unit.x, 1.0e-4f) << "face " << coords.face;
        EXPECT_NEAR(sampled.y, unit.y, 1.0e-4f) << "face " << coords.face;
        EXPECT_NEAR(sampled.z, unit.z, 1.0e-4f) << "face " << coords.face;
    }
}

/**
 * @brief Returns the cube face on a signed world axis.
 *
 * @param axis 0 for X, 1 for Y, 2 for Z.
 * @param sign Sign of the direction along that axis.
 * @return Face index in CubeMap::Face order.
 */
int faceOnAxis(int axis, float sign) noexcept
{
    return axis * 2 + (sign >= 0.0f ? 0 : 1);
}

/**
 * @brief Projects a direction onto one cube face with the sampler's coordinate equations.
 *
 * @param face      Face the direction is projected onto (it must lie inside or on that face's boundary).
 * @param direction Non-zero world direction.
 * @return The face and the s/t coordinates of the projection.
 */
FaceCoords coordsOnFace(int face, const vn::math::Vec3f& direction) noexcept
{
    const float x = direction.x;
    const float y = direction.y;
    const float z = direction.z;
    switch (face) {
    case 0: return FaceCoords{ 0, 0.5f * (1.0f - z / x), 0.5f * (1.0f - y / x) };
    case 1: return FaceCoords{ 1, 0.5f * (1.0f - z / x), 0.5f * (1.0f + y / x) };
    case 2: return FaceCoords{ 2, 0.5f * (1.0f + x / y), 0.5f * (1.0f + z / y) };
    case 3: return FaceCoords{ 3, 0.5f * (1.0f - x / y), 0.5f * (1.0f + z / y) };
    case 4: return FaceCoords{ 4, 0.5f * (1.0f + x / z), 0.5f * (1.0f - y / z) };
    default: return FaceCoords{ 5, 0.5f * (1.0f + x / z), 0.5f * (1.0f + y / z) };
    }
}

TEST(SkyCubeMapTest, AdjacentSkyFacesAgreeAlongEverySharedEdge)
{
    constexpr std::array<std::array<int, 2>, 3> kAxisPairs{ { { 0, 1 }, { 1, 2 }, { 0, 2 } } };
    for (const auto& pair : kAxisPairs) {
        const int axis_a = pair[0];
        const int axis_b = pair[1];
        const int axis_c = 3 - axis_a - axis_b;
        for (const float sign_a : { -1.0f, 1.0f }) {
            for (const float sign_b : { -1.0f, 1.0f }) {
                for (int step = -9; step <= 9; ++step) {
                    std::array<float, 3> raw{ 0.0f, 0.0f, 0.0f };
                    raw[axis_a] = sign_a;
                    raw[axis_b] = sign_b;
                    raw[axis_c] = static_cast<float>(step) * 0.1f;
                    const vn::math::Vec3f edge = vec3(raw).normalized();

                    const FaceCoords face_a = coordsOnFace(faceOnAxis(axis_a, sign_a), edge);
                    const FaceCoords face_b = coordsOnFace(faceOnAxis(axis_b, sign_b), edge);
                    ASSERT_NE(face_a.face, face_b.face);

                    const vn::math::Vec3f dir_a = gamedemo::skyDirection(face_a.face, face_a.s, face_a.t).normalized();
                    const vn::math::Vec3f dir_b = gamedemo::skyDirection(face_b.face, face_b.s, face_b.t).normalized();
                    EXPECT_NEAR(dir_a.x, edge.x, 1.0e-4f) << "face " << face_a.face;
                    EXPECT_NEAR(dir_a.y, edge.y, 1.0e-4f) << "face " << face_a.face;
                    EXPECT_NEAR(dir_a.z, edge.z, 1.0e-4f) << "face " << face_a.face;
                    EXPECT_NEAR(dir_b.x, edge.x, 1.0e-4f) << "face " << face_b.face;
                    EXPECT_NEAR(dir_b.y, edge.y, 1.0e-4f) << "face " << face_b.face;
                    EXPECT_NEAR(dir_b.z, edge.z, 1.0e-4f) << "face " << face_b.face;
                }
            }
        }
    }
}

} // namespace
