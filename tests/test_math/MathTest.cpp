#include <gtest/gtest.h>

#include <cmath>
#include <limits>

#include <vine/math/Isometry2.hpp>
#include <vine/math/Isometry3.hpp>
#include <vine/math/Math.hpp>
#include <vine/math/Matrix3x3.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/math/Point2.hpp>
#include <vine/math/Point3.hpp>
#include <vine/math/Quaternion.hpp>
#include <vine/math/Rect2.hpp>
#include <vine/math/Vector2.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/math/Vector4.hpp>
#include <vine/math/VectorN.hpp>

using namespace vn::math;

TEST(MathTest, NormalizeAngleIsBoundedAndFiniteForHugeAndBoundaryInputs)
{
    const double huge = 1e300;
    const double n    = normalizeAngle(huge);
    EXPECT_TRUE(std::isfinite(n));
    EXPECT_GE(n, -PI);
    EXPECT_LE(n, PI);

    for (double value : { 0.0, PI, -PI, 3.0 * PI, -3.0 * PI, 100.0 * PI, -100.0 * PI }) {
        const double reduced = normalizeAngle(value);
        EXPECT_TRUE(std::isfinite(reduced)) << value;
        EXPECT_GE(reduced, -PI) << value;
        EXPECT_LE(reduced, PI) << value;
        // sin/cos are 2π-periodic: the reduced angle must describe the same direction within rounding.
        EXPECT_NEAR(std::cos(reduced), std::cos(value), 1e-9) << value;
        EXPECT_NEAR(std::sin(reduced), std::sin(value), 1e-9) << value;
    }
}

TEST(MathTest, NormalizeAnglePositiveIsBoundedAndFiniteForHugeAndBoundaryInputs)
{
    const double huge = 1e300;
    const double n    = normalizeAnglePositive(huge);
    EXPECT_TRUE(std::isfinite(n));
    EXPECT_GE(n, 0.0);
    EXPECT_LT(n, PI_TWO);

    for (double value : { 0.0, -1e-15, PI_TWO, -PI_TWO, 100.0 * PI, -100.0 * PI }) {
        const double reduced = normalizeAnglePositive(value);
        EXPECT_TRUE(std::isfinite(reduced)) << value;
        EXPECT_GE(reduced, 0.0) << value;
        EXPECT_LT(reduced, PI_TWO) << value;
        EXPECT_NEAR(std::cos(reduced), std::cos(value), 1e-9) << value;
        EXPECT_NEAR(std::sin(reduced), std::sin(value), 1e-9) << value;
    }
}

TEST(MathTest, NormalizeAngleRejectsNonFiniteInput)
{
    EXPECT_TRUE(std::isnan(normalizeAngle(std::numeric_limits<double>::quiet_NaN())));
    EXPECT_TRUE(std::isnan(normalizeAngle(std::numeric_limits<double>::infinity())));
    EXPECT_TRUE(std::isnan(normalizeAngle(-std::numeric_limits<double>::infinity())));
    EXPECT_TRUE(std::isnan(normalizeAnglePositive(std::numeric_limits<double>::quiet_NaN())));
    EXPECT_TRUE(std::isnan(normalizeAnglePositive(std::numeric_limits<double>::infinity())));
}

TEST(MathTest, NormalizeAngleNegativeHugeAndExactHalfTurns)
{
    const double neg_huge = -1e300;
    const double n1       = normalizeAngle(neg_huge);
    EXPECT_TRUE(std::isfinite(n1));
    EXPECT_GE(n1, -PI);
    EXPECT_LE(n1, PI);

    const double n2 = normalizeAnglePositive(neg_huge);
    EXPECT_TRUE(std::isfinite(n2));
    EXPECT_GE(n2, 0.0);
    EXPECT_LT(n2, PI_TWO);

    // Periodic identity for a value very close to an exact half-turn boundary.
    const double boundary = PI + 1e-13;
    const double wrapped  = normalizeAngle(boundary);
    EXPECT_GE(wrapped, -PI);
    EXPECT_LE(wrapped, PI);
    EXPECT_NEAR(std::sin(wrapped), std::sin(boundary), 1e-12);
    EXPECT_NEAR(std::cos(wrapped), std::cos(boundary), 1e-12);
}


TEST(MathTest, ScalarIsFinite)
{
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();

    EXPECT_TRUE(isFinite(0.0));
    EXPECT_TRUE(isFinite(-1.0));
    EXPECT_TRUE(isFinite(std::numeric_limits<double>::max()));
    EXPECT_FALSE(isFinite(nan));
    EXPECT_FALSE(isFinite(inf));
    EXPECT_FALSE(isFinite(-inf));
    EXPECT_TRUE(isFinite(42));
    EXPECT_TRUE(isFinite(std::numeric_limits<int>::max()));
    EXPECT_TRUE(isFinite(std::numeric_limits<float>::max()));
    EXPECT_FALSE(isFinite(std::numeric_limits<float>::quiet_NaN()));

    constexpr Point3d p(1.0, 2.0, 3.0);
    constexpr Isometry3d iso;
    static_assert(isFinite(1.0));
    static_assert(p.isFinite());
    static_assert(iso.isFinite());
}

TEST(MathTest, GeometryTypesHaveFinitePredicate)
{
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();

    EXPECT_TRUE(Point2d(1.0, 2.0).isFinite());
    EXPECT_FALSE(Point2d(1.0, nan).isFinite());
    EXPECT_TRUE(Point3d(1.0, 2.0, 3.0).isFinite());
    EXPECT_FALSE(Point3d(inf, 2.0, 3.0).isFinite());

    EXPECT_TRUE(Vec2d(1.0, 2.0).isFinite());
    EXPECT_FALSE(Vec2d(1.0, inf).isFinite());
    EXPECT_TRUE(Vec3d(1.0, 2.0, 3.0).isFinite());
    EXPECT_FALSE(Vec3d(1.0, nan, 3.0).isFinite());
    EXPECT_TRUE(Vec4d(1.0, 2.0, 3.0, 4.0).isFinite());
    EXPECT_FALSE(Vec4d(1.0, 2.0, -inf, 4.0).isFinite());
    EXPECT_TRUE((VectorN<double, 3>(1.0, 2.0, 3.0).isFinite()));
    EXPECT_FALSE((VectorN<double, 3>(1.0, nan, 3.0).isFinite()));

    EXPECT_TRUE(Quatd(0.0, 0.0, 0.0, 2.0).isFinite()); // numeric predicate: does not require unit length
    EXPECT_FALSE(Quatd(0.0, 0.0, nan, 1.0).isFinite());

    EXPECT_TRUE(Quatd{}.isUnit());
    EXPECT_TRUE(Quatd(1.0, 0.0, 0.0, 0.0).isUnit());
    EXPECT_TRUE(Quatd(0.0, 0.0, 0.0, 1.0000001).isUnit(1e-6));
    EXPECT_FALSE(Quatd(0.0, 0.0, 0.0, 2.0).isUnit());
    EXPECT_FALSE(Quatd(0.0, 0.0, 0.0, 1.00001).isUnit(1e-6));
    EXPECT_FALSE(Quatd(0.0, 0.0, nan, 1.0).isUnit());

    EXPECT_TRUE(Mat3d().isFinite());
    Mat3d bad3;
    bad3.data[4] = inf;
    EXPECT_FALSE(bad3.isFinite());
    EXPECT_TRUE(Mat4d().isFinite());
    Mat4d bad4;
    bad4.data[15] = nan;
    EXPECT_FALSE(bad4.isFinite());

    EXPECT_TRUE(Rect2d(-1.0, -2.0, 3.0, 4.0).isFinite());
    EXPECT_FALSE(Rect2d(-1.0, -2.0, inf, 4.0).isFinite());

    EXPECT_TRUE(Isometry2d().isFinite());
    EXPECT_FALSE(Isometry2d(Point2d(nan, 0.0), 0.0).isFinite());
    EXPECT_TRUE(Isometry3d().isFinite());
    Isometry3d bad_iso;
    bad_iso.translation.z = inf;
    EXPECT_FALSE(bad_iso.isFinite());
    Isometry3d bad_quat;
    bad_quat.rotation.x = nan;
    EXPECT_FALSE(bad_quat.isFinite());

    // A finite non-unit quaternion is still numerically finite; validity of an isometry is a separate check.
    EXPECT_TRUE(Isometry3d(Point3d(0, 0, 0), Quatd(0, 0, 0, 2)).isFinite());
}

TEST(MathTest, EqualUsesInclusiveToleranceAndExactZeroTolerance)
{
    EXPECT_TRUE(isEqual(1.0, 1.0, 0.0));
    EXPECT_TRUE(isEqual(1.0, 1.5, 0.5));
    EXPECT_FALSE(isEqual(1.0, 1.6, 0.5));
    EXPECT_TRUE(isEqual(1.0, 1.25, -0.25));
    EXPECT_TRUE(isEqual(7, 7, 0));
    EXPECT_TRUE(isEqual(2, 5, 3));
    EXPECT_FALSE(isEqual(2, 6, 3));

    EXPECT_TRUE(isZero(0.0, 0.0));
    EXPECT_TRUE(isZero(-0.0, 0.0));
    EXPECT_TRUE(isZero(0.25, 0.25));
    EXPECT_FALSE(isZero(0.2501, 0.25));
}

TEST(MathTest, PredicatesHandleIntegerExtremesWithoutOverflow)
{
    constexpr int lo = std::numeric_limits<int>::min();
    constexpr int hi = std::numeric_limits<int>::max();

    EXPECT_TRUE(isEqual(lo, lo, 0));
    EXPECT_FALSE(isEqual(lo, hi, hi));
    EXPECT_TRUE(isEqual(lo, lo + 1, 1));
    EXPECT_TRUE(isEqual(-1, 0, 1));
    EXPECT_TRUE(isZero(lo, lo));
    EXPECT_FALSE(isZero(lo, 0));
}

TEST(MathTest, PredicatesKeepExplicitNonFinitePolicy)
{
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();

    EXPECT_FALSE(isEqual(inf, inf, inf));
    EXPECT_FALSE(isEqual(nan, nan, inf));
    EXPECT_TRUE(isEqual(1.0, 1.0e300, inf));
    EXPECT_TRUE(isEqual(3.0, 3.0, nan));
    EXPECT_FALSE(isEqual(3.0, 4.0, nan));
    EXPECT_FALSE(isZero(inf, inf));
    EXPECT_FALSE(isZero(nan, nan));
    EXPECT_TRUE(isZero(0.0, nan));
}

TEST(MathTest, NormalizeAngleRejectsNonFiniteInputDuringConstantEvaluation)
{
    constexpr double from_inf = normalizeAngle(std::numeric_limits<double>::infinity());
    constexpr double positive_from_inf = normalizeAnglePositive(std::numeric_limits<double>::infinity());
    static_assert(from_inf != from_inf);
    static_assert(positive_from_inf != positive_from_inf);
    EXPECT_NE(from_inf, from_inf);
}

TEST(MathTest, NormalizeAnglePreservesHugeAngleDirections)
{
    const double q = 1e16;
    const double principal = normalizeAngle(q);
    EXPECT_TRUE(std::isfinite(principal));
    EXPECT_GE(principal, -PI);
    EXPECT_LE(principal, PI);
    EXPECT_NEAR(std::cos(principal), std::cos(q), 1e-9);
    EXPECT_NEAR(std::sin(principal), std::sin(q), 1e-9);

    const double positive = normalizeAnglePositive(-q);
    EXPECT_TRUE(std::isfinite(positive));
    EXPECT_GE(positive, 0.0);
    EXPECT_LT(positive, PI_TWO);
    EXPECT_NEAR(std::cos(positive), std::cos(-q), 1e-9);
    EXPECT_NEAR(std::sin(positive), std::sin(-q), 1e-9);
}

TEST(MathTest, VectorLengthAndNormalizationAreScaleSafe)
{
    const Vec3d huge(1e200, 0.0, 0.0);
    EXPECT_TRUE(std::isfinite(huge.length()));
    EXPECT_NEAR(huge.length() / 1e200, 1.0, 1e-12);
    const Vec3d huge_n = huge.normalized();
    EXPECT_NEAR(huge_n.x, 1.0, 1e-12);
    EXPECT_NEAR(huge_n.y, 0.0, 1e-12);

    const Vec3d tiny(1e-200, 0.0, 0.0);
    EXPECT_TRUE(tiny.length() > 0.0);
    EXPECT_NEAR(tiny.length() / 1e-200, 1.0, 1e-12);
    const Vec3d tiny_n = tiny.normalized();
    EXPECT_NEAR(tiny_n.x, 1.0, 1e-12);
    EXPECT_NEAR(tiny_n.y, 0.0, 1e-12);
}

TEST(MathTest, SafeLengthIsOrderIndependentForNonFiniteInputs)
{
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();

    EXPECT_TRUE(std::isnan(safeLength(nan, inf)));
    EXPECT_TRUE(std::isnan(safeLength(inf, nan)));
    EXPECT_TRUE(std::isnan(safeLength(1.0, nan, inf)));
    EXPECT_TRUE(std::isnan(safeLength(nan, 1.0)));
    EXPECT_TRUE(std::isnan(safeLength(1.0, nan)));

    EXPECT_TRUE(std::isinf(safeLength(inf, 1.0)));
    EXPECT_TRUE(std::isinf(safeLength(1.0, inf)));
    EXPECT_EQ(safeLength(0.0, 0.0), 0.0);
}

TEST(MathTest, NormalizeAngleKeepsFloatPrecisionAcrossModerateAngles)
{
    for (const float value : { 100.0f, -100.0f, 1000.0f, 12345.0f }) {
        const float reduced = normalizeAngle(value);
        ASSERT_TRUE(std::isfinite(reduced));
        EXPECT_LE(std::abs(reduced), static_cast<float>(PI));
        EXPECT_NEAR(std::sin(static_cast<double>(reduced)), std::sin(static_cast<double>(value)), 1e-6) << value;
        EXPECT_NEAR(std::cos(static_cast<double>(reduced)), std::cos(static_cast<double>(value)), 1e-6) << value;

        const float positive = normalizeAnglePositive(value);
        ASSERT_TRUE(std::isfinite(positive));
        EXPECT_GE(positive, 0.0f);
        EXPECT_LT(positive, static_cast<float>(PI_TWO));
        EXPECT_NEAR(std::sin(static_cast<double>(positive)), std::sin(static_cast<double>(value)), 1e-6) << value;
        EXPECT_NEAR(std::cos(static_cast<double>(positive)), std::cos(static_cast<double>(value)), 1e-6) << value;
    }

    const double negative_turn = normalizeAnglePositive(-2.0 * PI_TWO);
    EXPECT_EQ(negative_turn, 0.0);
    EXPECT_FALSE(std::signbit(negative_turn));
    EXPECT_FALSE(std::signbit(normalizeAnglePositive(-0.0)));
}
