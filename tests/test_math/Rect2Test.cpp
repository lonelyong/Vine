#include <gtest/gtest.h>

#include <cmath>
#include <limits>

#include <vine/math/Math.hpp>
#include <vine/math/Point2.hpp>
#include <vine/math/Rect2.hpp>

using namespace vn::math;

TEST(Rect2, minMax)
{
    // Construct with (xmin, ymin, xmax, ymax).
    Rect2d r(-3.0, 3.0, 2.0, 10.0);

    auto mn = r.min();
    auto mx = r.max();

    EXPECT_DOUBLE_EQ(mn.x, -3.0);
    EXPECT_DOUBLE_EQ(mn.y, 3.0);
    EXPECT_DOUBLE_EQ(mx.x, 2.0);
    EXPECT_DOUBLE_EQ(mx.y, 10.0);

    EXPECT_DOUBLE_EQ(r.width(), 5.0);
    EXPECT_DOUBLE_EQ(r.height(), 7.0);

    auto c = r.center();
    EXPECT_DOUBLE_EQ(c.x, -0.5);
    EXPECT_DOUBLE_EQ(c.y, 6.5);
}

TEST(Rect2, CenterAndZeroToleranceHandleExtremeCoordinates)
{
    constexpr int hi = std::numeric_limits<int>::max();

    const Rect2i near_max(hi - 10, hi - 4, hi - 6, hi - 2);
    const Point2i center = near_max.center();
    EXPECT_EQ(center.x, hi - 8);
    EXPECT_EQ(center.y, hi - 3);

    const Rect2d huge(1.0e308, 1.0e308, 1.0e308, 1.0e308);
    EXPECT_DOUBLE_EQ(huge.center().x, 1.0e308);
    EXPECT_DOUBLE_EQ(huge.center().y, 1.0e308);

    const Rect2i across(std::numeric_limits<int>::min(), 0, hi, 0);
    EXPECT_FALSE(across.isZero(1));

    const Rect2i narrow(hi - 2, hi - 3, hi - 1, hi - 2);
    EXPECT_TRUE(narrow.isZero(1));
}

TEST(Rect2, intersectWith)
{
    Rect2d a(0.0, 0.0, 10.0, 10.0);
    Rect2d b(5.0, -2.0, 15.0, 3.0);
    Rect2d i;
    bool   ok = a.intersectWith(b, i);

    EXPECT_TRUE(ok);
    auto mn = i.min();
    auto mx = i.max();
    EXPECT_DOUBLE_EQ(mn.x, 5.0);
    EXPECT_DOUBLE_EQ(mn.y, 0.0);
    EXPECT_DOUBLE_EQ(mx.x, 10.0);
    EXPECT_DOUBLE_EQ(mx.y, 3.0);

    // disjoint → returns false, out = gap rect (normalized)
    Rect2d c(20.0, 20.0, 22.0, 22.0);
    ok = a.intersectWith(c, i);
    EXPECT_FALSE(ok);
    EXPECT_FALSE(i.isNeg());
    EXPECT_DOUBLE_EQ(i.min().x, 10.0);
    EXPECT_DOUBLE_EQ(i.max().x, 20.0);
}
