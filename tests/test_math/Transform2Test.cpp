#include <gtest/gtest.h>

#include <cmath>

#include <vine/math/Matrix3x3.hpp>
#include <vine/math/Transform2.hpp>

using namespace vn::math;

TEST(Transform2, RotateFromToNormalizesNonUnitDirections)
{
    const Mat3d rotation = rotate(Vec2d(2.0, 0.0), Vec2d(0.0, 3.0));

    const Vec2d image = rotation * Vec2d(1.0, 0.0);
    EXPECT_NEAR(image.x, 0.0, 1e-12);
    EXPECT_NEAR(image.y, 1.0, 1e-12);
    EXPECT_TRUE(rotation.isRigid(1e-12));
}

TEST(Transform2, RotateFromToSurvivesExtremeMagnitudes)
{
    const Mat3d huge = rotate(Vec2d(1.0e300, 0.0), Vec2d(0.0, 1.0e300));
    const Mat3d tiny = rotate(Vec2d(1.0e-300, 0.0), Vec2d(0.0, 1.0e-300));

    for (const Mat3d& rotation : { huge, tiny }) {
        EXPECT_TRUE(rotation.isFinite());
        EXPECT_TRUE(rotation.isRigid(1e-12));
        EXPECT_NEAR(rotation(0, 0), 0.0, 1e-12);
        EXPECT_NEAR(rotation(1, 0), 1.0, 1e-12);
    }
}

TEST(Transform2, DegenerateRotateFromToIsIdentity)
{
    EXPECT_TRUE(rotate(Vec2d(0.0, 0.0), Vec2d(1.0, 0.0)).isIdentity());
    EXPECT_TRUE(rotate(Vec2d(1.0, 0.0), Vec2d(0.0, 0.0)).isIdentity());
}

TEST(Transform2, DecomposeRoundTripsSmallScaleAndReflection)
{
    const Mat3d trs = translate(Vec2d(3.0, -2.0)) * rotate(0.4) * scale(1.0e-6, 2.0e-6);

    Vec2d t;
    double    angle = 0.0;
    Vec2d s;
    ASSERT_TRUE(decompose(trs, t, angle, s));
    EXPECT_NEAR(t.x, 3.0, 1e-12);
    EXPECT_NEAR(t.y, -2.0, 1e-12);
    EXPECT_NEAR(angle, 0.4, 1e-12);
    EXPECT_NEAR(s.x, 1.0e-6, 1e-18);
    EXPECT_NEAR(s.y, 2.0e-6, 1e-18);

    const Mat3d reflected = translate(Vec2d(1.0, 2.0)) * rotate(0.3) * scale(-2.0, 3.0);
    ASSERT_TRUE(decompose(reflected, t, angle, s));
    EXPECT_NEAR(angle, 0.3, 1e-12);
    EXPECT_NEAR(s.x, -2.0, 1e-12);
    EXPECT_NEAR(s.y, 3.0, 1e-12);

    const Mat3d rebuilt = translate(t) * rotate(angle) * scale(s);
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) {
            EXPECT_NEAR(rebuilt(row, column), reflected(row, column), 1e-12);
        }
    }
}

TEST(Transform2, DecomposeFailureLeavesOutputsUnchanged)
{
    Vec2d t(7.0, 8.0);
    double    angle = 9.0;
    Vec2d s(10.0, 11.0);

    const Mat3d shear(1.0, 2.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0);
    EXPECT_FALSE(decompose(shear, t, angle, s));
    EXPECT_DOUBLE_EQ(t.x, 7.0);
    EXPECT_DOUBLE_EQ(t.y, 8.0);
    EXPECT_DOUBLE_EQ(angle, 9.0);
    EXPECT_DOUBLE_EQ(s.x, 10.0);
    EXPECT_DOUBLE_EQ(s.y, 11.0);

    Mat3d non_affine;
    non_affine(2, 0) = 0.5;
    EXPECT_FALSE(decompose(non_affine, t, angle, s));
    EXPECT_DOUBLE_EQ(t.x, 7.0);
    EXPECT_DOUBLE_EQ(t.y, 8.0);
    EXPECT_DOUBLE_EQ(angle, 9.0);
    EXPECT_DOUBLE_EQ(s.x, 10.0);
    EXPECT_DOUBLE_EQ(s.y, 11.0);
}

TEST(Transform2, PointTransformDividesByHomogeneousW)
{
    Mat3d projective;
    projective(2, 2) = 2.0;
    const Point2d image = projective * Point2d(2.0, -4.0);
    EXPECT_NEAR(image.x, 1.0, 1e-12);
    EXPECT_NEAR(image.y, -2.0, 1e-12);

    Mat3d near_identity;
    near_identity(2, 2) = 1.0 + 1e-13;
    const Point2d near_image = near_identity * Point2d(1.0, 2.0);
    EXPECT_NEAR(near_image.x, 1.0 / (1.0 + 1e-13), 1e-15);
    EXPECT_NEAR(near_image.y, 2.0 / (1.0 + 1e-13), 1e-15);

    Mat3d singular;
    singular(2, 0) = 1.0;
    singular(2, 2) = 0.0;
    const Point2d degenerate = singular * Point2d(0.0, 0.0);
    EXPECT_FALSE(degenerate.isFinite());
    EXPECT_TRUE(std::isnan(degenerate.x));
}
