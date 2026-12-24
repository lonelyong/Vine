#include <gtest/gtest.h>

#include <cmath>
#include <limits>

#include <vine/math/Point2.hpp>
#include <vine/math/Point3.hpp>

using namespace vn::math;

TEST(Point, DistanceDoesNotOverflowTheScalarType)
{
    const Point2i far_a(-2000000000, 0);
    const Point2i far_b(2000000000, 0);
    EXPECT_DOUBLE_EQ(far_a.distanceTo(far_b), 4.0e9);
    EXPECT_DOUBLE_EQ(far_b.distanceTo(far_a), 4.0e9);

    const Point2d huge_a(1.0e300, 0.0);
    const Point2d huge_b(-1.0e300, 0.0);
    const double huge_distance = huge_a.distanceTo(huge_b);
    EXPECT_TRUE(std::isfinite(huge_distance));
    EXPECT_NEAR(huge_distance / 2.0e300, 1.0, 1e-12);

    const Point2d tiny_a(1.0e-300, 0.0);
    const Point2d tiny_b(-1.0e-300, 0.0);
    const double tiny_distance = tiny_a.distanceTo(tiny_b);
    EXPECT_GT(tiny_distance, 0.0);
    EXPECT_NEAR(tiny_distance / 2.0e-300, 1.0, 1e-12);
}

TEST(Point, ConversionIsConstexpr)
{
    constexpr Point2d point2(1.0, 2.0);
    constexpr Point3d point3(1.0, 2.0, 3.0);

    static_assert(point2.toVector().x == 1.0);
    static_assert(point3.toVector().z == 3.0);
}
