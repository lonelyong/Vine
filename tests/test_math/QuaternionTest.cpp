#include <gtest/gtest.h>

#include <cmath>
#include <limits>

#include <vine/math/Math.hpp>
#include <vine/math/Quaternion.hpp>

using namespace vn::math;

TEST(Quaternion, multiplication)
{
    constexpr double EPS = 1e-9;

    // Test basic unit quaternions: i, j, k
    // i = (1, 0, 0, 0), j = (0, 1, 0, 0), k = (0, 0, 1, 0), 1 = (0, 0, 0, 1)

    // Test i * j = k
    {
        Quatd i(1.0, 0.0, 0.0, 0.0); // i
        Quatd j(0.0, 1.0, 0.0, 0.0); // j
        Quatd result = i * j;

        EXPECT_NEAR(result.x, 0.0, EPS);
        EXPECT_NEAR(result.y, 0.0, EPS);
        EXPECT_NEAR(result.z, 1.0, EPS); // k
        EXPECT_NEAR(result.w, 0.0, EPS);
    }

    // Test j * k = i
    {
        Quatd j(0.0, 1.0, 0.0, 0.0); // j
        Quatd k(0.0, 0.0, 1.0, 0.0); // k
        Quatd result = j * k;

        EXPECT_NEAR(result.x, 1.0, EPS); // i
        EXPECT_NEAR(result.y, 0.0, EPS);
        EXPECT_NEAR(result.z, 0.0, EPS);
        EXPECT_NEAR(result.w, 0.0, EPS);
    }

    // Test k * i = j
    {
        Quatd k(0.0, 0.0, 1.0, 0.0); // k
        Quatd i(1.0, 0.0, 0.0, 0.0); // i
        Quatd result = k * i;

        EXPECT_NEAR(result.x, 0.0, EPS);
        EXPECT_NEAR(result.y, 1.0, EPS); // j
        EXPECT_NEAR(result.z, 0.0, EPS);
        EXPECT_NEAR(result.w, 0.0, EPS);
    }

    // Test i * i = -1
    {
        Quatd i(1.0, 0.0, 0.0, 0.0); // i
        Quatd result = i * i;

        EXPECT_NEAR(result.x, 0.0, EPS);
        EXPECT_NEAR(result.y, 0.0, EPS);
        EXPECT_NEAR(result.z, 0.0, EPS);
        EXPECT_NEAR(result.w, -1.0, EPS); // -1
    }

    // Test j * i = -k (anti-commutative)
    {
        Quatd j(0.0, 1.0, 0.0, 0.0); // j
        Quatd i(1.0, 0.0, 0.0, 0.0); // i
        Quatd result = j * i;

        EXPECT_NEAR(result.x, 0.0, EPS);
        EXPECT_NEAR(result.y, 0.0, EPS);
        EXPECT_NEAR(result.z, -1.0, EPS); // -k
        EXPECT_NEAR(result.w, 0.0, EPS);
    }

    // Test identity: q * (0,0,0,1) = q
    {
        Quatd q(1.0, 2.0, 3.0, 4.0);
        Quatd identity(0.0, 0.0, 0.0, 1.0);
        Quatd result = q * identity;

        EXPECT_NEAR(result.x, q.x, EPS);
        EXPECT_NEAR(result.y, q.y, EPS);
        EXPECT_NEAR(result.z, q.z, EPS);
        EXPECT_NEAR(result.w, q.w, EPS);
    }

    // Test operator*=
    {
        Quatd i(1.0, 0.0, 0.0, 0.0); // i
        Quatd j(0.0, 1.0, 0.0, 0.0); // j
        i *= j;

        EXPECT_NEAR(i.x, 0.0, EPS);
        EXPECT_NEAR(i.y, 0.0, EPS);
        EXPECT_NEAR(i.z, 1.0, EPS); // k
        EXPECT_NEAR(i.w, 0.0, EPS);
    }
}

TEST(Quaternion, makeRotate_from_to)
{
    constexpr double EPS = 1e-6;
    constexpr double PI  = 3.14159265358979323846;

    // Test 90 deg rotation from X to Y
    {
        Vec3d from(1.0, 0.0, 0.0);
        Vec3d to(0.0, 1.0, 0.0);
        Quatd q;
        q.makeRotate(from, to);

        // Quaternion should represent 90 deg rotation around Z axis
        // q = (0, 0, sin(45 deg), cos(45 deg))
        EXPECT_NEAR(q.x, 0.0, EPS);
        EXPECT_NEAR(q.y, 0.0, EPS);
        EXPECT_NEAR(q.z, std::sin(PI / 4.0), EPS);
        EXPECT_NEAR(q.w, std::cos(PI / 4.0), EPS);

        // Verify quaternion is normalized
        double len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
        EXPECT_NEAR(len, 1.0, EPS);
    }

    // Test same direction (identity)
    {
        Vec3d from(1.0, 2.0, 3.0);
        Vec3d to(2.0, 4.0, 6.0); // Parallel, same direction
        Quatd q;
        q.makeRotate(from, to);

        // Should produce identity quaternion
        EXPECT_NEAR(q.x, 0.0, EPS);
        EXPECT_NEAR(q.y, 0.0, EPS);
        EXPECT_NEAR(q.z, 0.0, EPS);
        EXPECT_NEAR(q.w, 1.0, EPS);
    }

    // Test opposite direction (180 deg rotation)
    {
        Vec3d from(1.0, 0.0, 0.0);
        Vec3d to(-1.0, 0.0, 0.0);
        Quatd q;
        q.makeRotate(from, to);

        // Should produce 180 deg rotation (w = 0)
        EXPECT_NEAR(q.w, 0.0, EPS);

        // Rotation axis should be perpendicular to from
        double dot = q.x * from.x + q.y * from.y + q.z * from.z;
        EXPECT_NEAR(dot, 0.0, EPS);

        // Quaternion should be normalized
        double len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
        EXPECT_NEAR(len, 1.0, EPS);
    }

    // Test arbitrary rotation
    {
        Vec3d from(1.0, 0.0, 0.0);
        Vec3d to(1.0, 1.0, 0.0); // 45 deg from X towards Y
        Quatd q;
        q.makeRotate(from, to);

        // Verify quaternion is normalized
        double len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
        EXPECT_NEAR(len, 1.0, EPS);

        // Rotation axis should be Z (perpendicular to XY plane)
        EXPECT_NEAR(q.x, 0.0, EPS);
        EXPECT_NEAR(q.y, 0.0, EPS);
        // Angle is 45 deg, so half-angle is 22.5 deg
        EXPECT_NEAR(q.z, std::sin(PI / 8.0), EPS);
        EXPECT_NEAR(q.w, std::cos(PI / 8.0), EPS);
    }

    // Test with non-unit vectors
    {
        Vec3d from(3.0, 0.0, 0.0);
        Vec3d to(0.0, 5.0, 0.0);
        Quatd q;
        q.makeRotate(from, to);

        // Should still produce correct rotation (90 deg around Z)
        EXPECT_NEAR(q.x, 0.0, EPS);
        EXPECT_NEAR(q.y, 0.0, EPS);
        EXPECT_NEAR(q.z, std::sin(PI / 4.0), EPS);
        EXPECT_NEAR(q.w, std::cos(PI / 4.0), EPS);
    }

    // Test zero vector (edge case)
    {
        Vec3d from(0.0, 0.0, 0.0);
        Vec3d to(1.0, 0.0, 0.0);
        Quatd q;
        q.makeRotate(from, to);

        // Should produce identity quaternion
        EXPECT_NEAR(q.x, 0.0, EPS);
        EXPECT_NEAR(q.y, 0.0, EPS);
        EXPECT_NEAR(q.z, 0.0, EPS);
        EXPECT_NEAR(q.w, 1.0, EPS);
    }
}

TEST(Quaternion, slerp)
{
    constexpr double EPS = 1e-6;
    constexpr double PI  = 3.14159265358979323846;

    // Test boundary: t = 0 should return 'from'
    {
        // Use normalized quaternions
        Quatd from(0.0, 0.0, 0.0, 1.0);                             // Identity
        Quatd to(0.0, 0.0, std::sin(PI / 4.0), std::cos(PI / 4.0)); // 90 deg rotation around Z
        Quatd result = Quatd::slerp(from, to, 0.0);

        EXPECT_NEAR(result.x, from.x, EPS);
        EXPECT_NEAR(result.y, from.y, EPS);
        EXPECT_NEAR(result.z, from.z, EPS);
        EXPECT_NEAR(result.w, from.w, EPS);
    }

    // Test boundary: t = 1 should return 'to'
    {
        Quatd from(0.0, 0.0, 0.0, 1.0);                             // Identity
        Quatd to(0.0, 0.0, std::sin(PI / 4.0), std::cos(PI / 4.0)); // 90 deg rotation around Z
        Quatd result = Quatd::slerp(from, to, 1.0);

        EXPECT_NEAR(result.x, to.x, EPS);
        EXPECT_NEAR(result.y, to.y, EPS);
        EXPECT_NEAR(result.z, to.z, EPS);
        EXPECT_NEAR(result.w, to.w, EPS);
    }

    // Test midpoint interpolation between orthogonal unit quaternions
    {
        // 90 deg rotation around Z-axis
        Quatd from(0.0, 0.0, std::sin(PI / 4.0), std::cos(PI / 4.0));
        // 180 deg rotation around Z-axis
        Quatd to(0.0, 0.0, std::sin(PI / 2.0), std::cos(PI / 2.0));

        Quatd result = Quatd::slerp(from, to, 0.5);

        // Result should be 135 deg rotation around Z-axis
        // q = (0, 0, sin(67.5 deg), cos(67.5 deg))
        EXPECT_NEAR(result.x, 0.0, EPS);
        EXPECT_NEAR(result.y, 0.0, EPS);
        EXPECT_NEAR(result.z, std::sin(3.0 * PI / 8.0), EPS);
        EXPECT_NEAR(result.w, std::cos(3.0 * PI / 8.0), EPS);

        // Verify result is normalized
        double len = std::sqrt(result.x * result.x + result.y * result.y + result.z * result.z + result.w * result.w);
        EXPECT_NEAR(len, 1.0, EPS);
    }

    // Test shortest path selection (negative dot product)
    {
        // Two quaternions representing similar rotations but on opposite hemispheres
        Quatd from(0.0, 0.0, 0.1, 0.995); // Small rotation
        Quatd to(0.0, 0.0, -0.1, -0.995); // Same rotation but negated (equivalent)

        Quatd result = Quatd::slerp(from, to, 0.5);

        // Result should be close to identity or one of the inputs
        // since they represent nearly the same rotation
        double len = std::sqrt(result.x * result.x + result.y * result.y + result.z * result.z + result.w * result.w);
        EXPECT_NEAR(len, 1.0, EPS);
    }

    // Test linear interpolation fallback (very close quaternions)
    {
        Quatd from(0.0, 0.0, 0.0, 1.0);       // Identity
        Quatd to(0.0, 0.0, 0.001, 0.9999995); // Nearly identity

        Quatd result = Quatd::slerp(from, to, 0.5);

        // Result should be normalized
        double len = std::sqrt(result.x * result.x + result.y * result.y + result.z * result.z + result.w * result.w);
        EXPECT_NEAR(len, 1.0, EPS);

        // Should be between from and to
        EXPECT_GT(result.z, from.z);
        EXPECT_LT(result.z, to.z);
    }

    // Test interpolation produces unit quaternions
    {
        Quatd from(0.0, 0.0, std::sin(PI / 6.0), std::cos(PI / 6.0));
        Quatd to(0.0, 0.0, std::sin(PI / 3.0), std::cos(PI / 3.0));

        for (double t = 0.0; t <= 1.0; t += 0.1) {
            Quatd  result = Quatd::slerp(from, to, t);
            double len    = std::sqrt(result.x * result.x + result.y * result.y + result.z * result.z + result.w * result.w);
            EXPECT_NEAR(len, 1.0, EPS);
        }
    }

    // Test identity interpolation
    {
        Quatd identity(0.0, 0.0, 0.0, 1.0);
        Quatd rotation(0.0, 0.0, std::sin(PI / 4.0), std::cos(PI / 4.0));

        Quatd result = Quatd::slerp(identity, rotation, 0.5);

        // Should be halfway rotation
        EXPECT_NEAR(result.x, 0.0, EPS);
        EXPECT_NEAR(result.y, 0.0, EPS);
        EXPECT_NEAR(result.z, std::sin(PI / 8.0), EPS);
        EXPECT_NEAR(result.w, std::cos(PI / 8.0), EPS);
    }
}

TEST(Quaternion, MakeRotateHandlesArbitraryAntiParallelDirections)
{
    const Vec3d from(2.0, 11.0, 11.0);
    const Vec3d to(-2.0, -11.0, -11.0);

    const Quatd q(from, to);
    const Vec3d unit_from = from.normalized();
    const Vec3d image     = q * unit_from;

    EXPECT_NEAR(q.length(), 1.0, 1e-12);
    EXPECT_NEAR(image.x, -unit_from.x, 1e-12);
    EXPECT_NEAR(image.y, -unit_from.y, 1e-12);
    EXPECT_NEAR(image.z, -unit_from.z, 1e-12);
    EXPECT_NEAR(q.x * unit_from.x + q.y * unit_from.y + q.z * unit_from.z, 0.0, 1e-12);
}

TEST(Quaternion, GetRotateTreatsNegativeZeroScalarAsIdentityAngle)
{
    const Quatd q(0.0, 0.0, 0.0, -0.0);
    double      angle = 123.0;
    Vec3d       axis;
    q.getRotate(angle, axis);

    EXPECT_DOUBLE_EQ(angle, 0.0);
    EXPECT_DOUBLE_EQ(axis.x, 1.0);
    EXPECT_DOUBLE_EQ(axis.y, 0.0);
    EXPECT_DOUBLE_EQ(axis.z, 0.0);
}

TEST(Quaternion, IsUnitUsesModuleToleranceSemantics)
{
    EXPECT_TRUE(Quatd{}.isUnit(-1e-6));
    EXPECT_FALSE(Quatd(0.0, 0.0, 0.0, 2.0).isUnit(-1e-6));
    EXPECT_TRUE(Quatd{}.isUnit(std::numeric_limits<double>::quiet_NaN()));
}

TEST(Quaternion, MakeRotatePreservesSmallRotationsAndScalesDirections)
{
    constexpr double PI_LOCAL = 3.14159265358979323846;
    constexpr double small_angle = 5.0e-5;

    const Quatd small(Vec3d(1.0, 0.0, 0.0), Vec3d(std::cos(small_angle), std::sin(small_angle), 0.0));
    EXPECT_NEAR(small.z, std::sin(small_angle * 0.5), 2e-15);
    EXPECT_NEAR(small.w, std::cos(small_angle * 0.5), 2e-15);

    const Quatd huge(Vec3d(1.0e300, 0.0, 0.0), Vec3d(0.0, 1.0e300, 0.0));
    const Quatd tiny(Vec3d(1.0e-300, 0.0, 0.0), Vec3d(0.0, 1.0e-300, 0.0));
    EXPECT_NEAR(huge.z, std::sin(PI_LOCAL / 4.0), 1e-12);
    EXPECT_NEAR(huge.w, std::cos(PI_LOCAL / 4.0), 1e-12);
    EXPECT_NEAR(tiny.z, std::sin(PI_LOCAL / 4.0), 1e-12);
    EXPECT_NEAR(tiny.w, std::cos(PI_LOCAL / 4.0), 1e-12);

    const Quatd zero_to(0.0, 0.0, 0.0, 1.0);
    Quatd       from_zero(Vec3d(0.0, 0.0, 0.0), Vec3d(1.0, 0.0, 0.0));
    Quatd       to_zero(Vec3d(1.0, 0.0, 0.0), Vec3d(0.0, 0.0, 0.0));
    EXPECT_TRUE(from_zero.isIdentity());
    EXPECT_TRUE(to_zero.isIdentity());
    EXPECT_TRUE(zero_to.isIdentity());
}

TEST(Quaternion, GetRotateIsCanonicalForBothHemispheres)
{
    constexpr double PI_LOCAL = 3.14159265358979323846;

    double    angle = 123.0;
    Vec3d     axis(9.0, 8.0, 7.0);
    const Quatd identity;
    identity.getRotate(angle, axis);
    EXPECT_NEAR(angle, 0.0, 1e-15);
    EXPECT_NEAR(axis.x, 1.0, 1e-15);
    EXPECT_NEAR(axis.y, 0.0, 1e-15);
    EXPECT_NEAR(axis.z, 0.0, 1e-15);

    const Quatd negated_identity(0.0, 0.0, 0.0, -1.0);
    negated_identity.getRotate(angle, axis);
    EXPECT_NEAR(angle, 0.0, 1e-15);
    EXPECT_NEAR(axis.x, 1.0, 1e-15);
    EXPECT_NEAR(axis.y, 0.0, 1e-15);
    EXPECT_NEAR(axis.z, 0.0, 1e-15);

    const Quatd three_quarter_turn(3.0 * PI_LOCAL / 2.0, Vec3d(0.0, 0.0, 1.0));
    three_quarter_turn.getRotate(angle, axis);
    EXPECT_NEAR(angle, PI_LOCAL / 2.0, 1e-12);
    EXPECT_NEAR(axis.x, 0.0, 1e-12);
    EXPECT_NEAR(axis.y, 0.0, 1e-12);
    EXPECT_NEAR(axis.z, -1.0, 1e-12);
    EXPECT_LE(angle, PI_LOCAL + 1e-12);
}

TEST(Quaternion, NormalizeHandlesExtremeMagnitudes)
{
    Quatd huge(1.0e300, 0.0, 0.0, 0.0);
    huge.normalize();
    EXPECT_NEAR(huge.x, 1.0, 1e-12);
    EXPECT_NEAR(huge.y, 0.0, 1e-12);
    EXPECT_NEAR(huge.length(), 1.0, 1e-12);

    Quatd tiny(0.0, 0.0, 1.0e-300, 0.0);
    const Quatd normalized_tiny = tiny.normalized();
    EXPECT_NEAR(normalized_tiny.z, 1.0, 1e-12);
    EXPECT_NEAR(normalized_tiny.length(), 1.0, 1e-12);

    const Quatd zero(0.0, 0.0, 0.0, 0.0);
    EXPECT_TRUE(zero.normalized().isIdentity());

    const Quatd tiny_inverse = Quatd(1.0e-300, 0.0, 0.0, 0.0).inverted();
    EXPECT_TRUE(std::isfinite(tiny_inverse.x));
    EXPECT_NEAR(tiny_inverse.x / -1.0e300, 1.0, 1e-12);
    EXPECT_NEAR(tiny_inverse.w, 0.0, 1e-12);
}

TEST(Quaternion, GetRotateCanonicalizesHalfTurnsAcrossBothHemispheres)
{
    constexpr double PI_LOCAL = 3.14159265358979323846;

    const Quatd z_half_positive(0.0, 0.0, 1.0, 0.0);
    const Quatd z_half_negative(0.0, 0.0, -1.0, 0.0);

    double angle_a = 0.0;
    double angle_b = 0.0;
    Vec3d  axis_a;
    Vec3d  axis_b;
    z_half_positive.getRotate(angle_a, axis_a);
    z_half_negative.getRotate(angle_b, axis_b);

    EXPECT_NEAR(angle_a, PI_LOCAL, 1e-15);
    EXPECT_NEAR(angle_b, PI_LOCAL, 1e-15);
    EXPECT_NEAR(axis_a.x, 0.0, 1e-15);
    EXPECT_NEAR(axis_a.y, 0.0, 1e-15);
    EXPECT_NEAR(axis_a.z, 1.0, 1e-15);
    EXPECT_NEAR(axis_b.x, axis_a.x, 1e-15);
    EXPECT_NEAR(axis_b.y, axis_a.y, 1e-15);
    EXPECT_NEAR(axis_b.z, axis_a.z, 1e-15);

    const Quatd x_half_negative(-1.0, 0.0, 0.0, 0.0);
    x_half_negative.getRotate(angle_b, axis_b);
    EXPECT_NEAR(angle_b, PI_LOCAL, 1e-15);
    EXPECT_NEAR(axis_b.x, 1.0, 1e-15);
    EXPECT_NEAR(axis_b.y, 0.0, 1e-15);
    EXPECT_NEAR(axis_b.z, 0.0, 1e-15);
}

TEST(Quaternion, NonFiniteNormalizeAndInvertProduceNaN)
{
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();

    const Quatd non_finite(inf, 0.0, 0.0, 1.0);
    const Quatd normalized = non_finite.normalized();
    EXPECT_TRUE(std::isnan(normalized.x));
    EXPECT_TRUE(std::isnan(normalized.y));
    EXPECT_TRUE(std::isnan(normalized.z));
    EXPECT_TRUE(std::isnan(normalized.w));

    Quatd to_normalize(inf, 0.0, 0.0, 1.0);
    to_normalize.normalize();
    EXPECT_TRUE(std::isnan(to_normalize.x));
    EXPECT_TRUE(std::isnan(to_normalize.y));
    EXPECT_TRUE(std::isnan(to_normalize.z));
    EXPECT_TRUE(std::isnan(to_normalize.w));

    const Quatd inverted = Quatd(0.0, 1.0, 0.0, nan).inverted();
    EXPECT_TRUE(std::isnan(inverted.x));
    EXPECT_TRUE(std::isnan(inverted.y));
    EXPECT_TRUE(std::isnan(inverted.z));
    EXPECT_TRUE(std::isnan(inverted.w));

    Quatd to_invert(0.0, 0.0, inf, 0.0);
    to_invert.invert();
    EXPECT_TRUE(std::isnan(to_invert.x));
    EXPECT_TRUE(std::isnan(to_invert.y));
    EXPECT_TRUE(std::isnan(to_invert.z));
    EXPECT_TRUE(std::isnan(to_invert.w));
}
