#include <gtest/gtest.h>

#include <cmath>
#include <limits>

#include <vine/math/Math.hpp>
#include <vine/math/Vector2.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/math/Vector4.hpp>
#include <vine/math/VectorN.hpp>

using namespace vn::math;

TEST(Vector, cross)
{
    // Vec3f v1(1, 9, 10);
    // Vec3f v2(-1, 1, 0);
    // Vec3f v3(-1, -1, 0);
    // Vec3i ref1(0, 0, 1);
    // Vec3i ref2(0, 0, -1);

    // Vector2<bool> vb1;

    Vec4i v1(1, 2, 3, 4);
    Vec4i v2(10, 11, 12, 13);

    auto v3 = v1 + v2;
    auto v4 = v1 - v2;
    auto v6 = v1 * 10;

    Vec4b b1(true, false, true, false);
    Vec4b b2(false, false, true, true);

    auto b3 = b2 / true;
    auto b4 = b1 * true;
    auto b5 = b1 + b2;
    auto b6 = b1 - b2;
}

TEST(Vector4, angleTo)
{
    constexpr double PI  = 3.14159265358979323846;
    constexpr double EPS = 1e-6;

    // 测试正交向量（90度）
    {
        Vec4d  v1(1.0, 0.0, 0.0, 0.0);
        Vec4d  v2(0.0, 1.0, 0.0, 0.0);
        double angle = v1.angleTo(v2);
        EXPECT_NEAR(angle, PI / 2.0, EPS);
    }

    // 测试同向向量（0度）
    {
        Vec4d  v1(1.0, 2.0, 3.0, 4.0);
        Vec4d  v2(2.0, 4.0, 6.0, 8.0);
        double angle = v1.angleTo(v2);
        EXPECT_NEAR(angle, 0.0, EPS);
    }

    // 测试反向向量（180度）
    {
        Vec4d  v1(1.0, 2.0, 3.0, 4.0);
        Vec4d  v2(-1.0, -2.0, -3.0, -4.0);
        double angle = v1.angleTo(v2);
        EXPECT_NEAR(angle, PI, EPS);
    }

    // 测试任意角度
    {
        Vec4d  v1(1.0, 0.0, 0.0, 0.0);
        Vec4d  v2(1.0, 1.0, 0.0, 0.0);
        double angle = v1.angleTo(v2);
        EXPECT_NEAR(angle, PI / 4.0, EPS); // 45度
    }

    // 测试回归案例：之前错误实现的反例
    {
        Vec4d v1(1.0, 0.0, 0.0, 0.0);
        Vec4d v2(1.0, 1.0, 0.0, 1.0);
        // 正确角度：acos(1/sqrt(3)) ≈ 0.9553
        double expected = std::acos(1.0 / std::sqrt(3.0));
        double angle    = v1.angleTo(v2);
        EXPECT_NEAR(angle, expected, EPS);
    }

    // 测试零向量（边界情况，返回 atan2(0, 0) = 0）
    {
        Vec4d  v1(0.0, 0.0, 0.0, 0.0);
        Vec4d  v2(1.0, 2.0, 3.0, 4.0);
        double angle = v1.angleTo(v2);
        // 零向量夹角定义为 0
        EXPECT_NEAR(angle, 0.0, EPS);
    }

    // 测试整数类型
    {
        Vec4i  v1(1, 0, 0, 0);
        Vec4i  v2(0, 1, 0, 0);
        double angle = v1.angleTo(v2);
        EXPECT_NEAR(angle, PI / 2.0, EPS);
    }
}

TEST(Vector, NormalizeHandlesExtremeMagnitudes)
{
    Vec3d huge(1.0e308, 1.0e308, 0.0);
    huge.normalize();
    EXPECT_TRUE(huge.isFinite());
    EXPECT_NEAR(huge.x, 1.0 / std::sqrt(2.0), 1e-12);
    EXPECT_NEAR(huge.y, 1.0 / std::sqrt(2.0), 1e-12);
    EXPECT_NEAR(huge.length(), 1.0, 1e-12);

    Vec3d tiny(1.0e-300, 1.0e-300, 0.0);
    const double original_length = tiny.normalize();
    EXPECT_NEAR(original_length / (std::sqrt(2.0) * 1.0e-300), 1.0, 1e-12);
    EXPECT_NEAR(tiny.x, 1.0 / std::sqrt(2.0), 1e-12);
    EXPECT_NEAR(tiny.y, 1.0 / std::sqrt(2.0), 1e-12);
    EXPECT_NEAR(tiny.length(), 1.0, 1e-12);

    VectorN<double, 3> tiny_n(1.0e-300, 0.0, 0.0);
    const double tiny_n_length = tiny_n.normalize();
    EXPECT_NEAR(tiny_n_length / 1.0e-300, 1.0, 1e-12);
    EXPECT_NEAR(tiny_n.data[0], 1.0, 1e-12);
}

TEST(Vector, AngleToIsScaleIndependentAndAccurateNearParallel)
{
    constexpr double PI_LOCAL = 3.14159265358979323846;

    const Vec2d small_angle_2(1.0e300, 0.0);
    const Vec2d small_angle_2b(1.0e300 * std::cos(1e-9), 1.0e300 * std::sin(1e-9));
    EXPECT_NEAR(small_angle_2.angleTo(small_angle_2b), 1e-9, 1e-16);

    const Vec3d huge_a(1.0e300, 0.0, 0.0);
    const Vec3d huge_b(0.0, 1.0e300, 0.0);
    EXPECT_NEAR(huge_a.angleTo(huge_b), PI_LOCAL / 2.0, 1e-12);

    const Vec3d tiny_a(1.0e-300, 0.0, 0.0);
    const Vec3d tiny_b(0.0, 1.0e-300, 0.0);
    EXPECT_NEAR(tiny_a.angleTo(tiny_b), PI_LOCAL / 2.0, 1e-12);

    const Vec4d near_parallel_4(1.0, 0.0, 0.0, 0.0);
    const Vec4d near_parallel_4b(std::cos(1e-9), std::sin(1e-9), 0.0, 0.0);
    EXPECT_NEAR(near_parallel_4.angleTo(near_parallel_4b), 1e-9, 1e-16);
}

TEST(Vector, NonFiniteNormalizationProducesNaNComponents)
{
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();

    Vec2d v2(inf, 1.0);
    EXPECT_TRUE(std::isnan(v2.normalize()));
    EXPECT_TRUE(std::isnan(v2.x));
    EXPECT_TRUE(std::isnan(v2.y));

    Vec3d v3(1.0, nan, 2.0);
    EXPECT_TRUE(std::isnan(v3.normalize()));
    EXPECT_TRUE(std::isnan(v3.x));
    EXPECT_TRUE(std::isnan(v3.y));
    EXPECT_TRUE(std::isnan(v3.z));

    Vec4d v4(1.0, 2.0, 3.0, -inf);
    EXPECT_TRUE(std::isnan(v4.normalize()));
    EXPECT_TRUE(std::isnan(v4.x));
    EXPECT_TRUE(std::isnan(v4.y));
    EXPECT_TRUE(std::isnan(v4.z));
    EXPECT_TRUE(std::isnan(v4.w));

    VectorN<double, 3> vn(1.0, inf, 2.0);
    EXPECT_TRUE(std::isnan(vn.normalize()));
    EXPECT_TRUE(std::isnan(vn.data[0]));
    EXPECT_TRUE(std::isnan(vn.data[1]));
    EXPECT_TRUE(std::isnan(vn.data[2]));
}
