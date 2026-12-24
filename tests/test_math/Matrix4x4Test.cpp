#include <gtest/gtest.h>

#include <cmath>
#include <limits>

#include <vine/math/Matrix4x4.hpp>
#include <vine/math/Transform3.hpp>

using namespace vn::math;

TEST(Matrix4x4, setToIdentity)
{
    Mat4d m;
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++) {
            if (i == j) {
                ASSERT_TRUE(m(i, j) == 1.0);
            }
            else {
                ASSERT_TRUE(m(i, j) == 0.0);
            }
        }
    }
}

TEST(Matrix4x4, transpose)
{
    Mat4d m;
    m(1, 3) = 6;
    m.transpose();
    ASSERT_TRUE(m(3, 1) == 6);
}

TEST(Matrix4x4, isIdentity)
{
    Mat4d m;
    ASSERT_TRUE(m.isIdentity());
}

TEST(Matrix4x4, equalityIsExactAndIsEqualIsTolerant)
{
    // The pair the module states: operator== answers the VALUE question ("is this the same matrix", which is what a
    // change test asks), isEqual(other, eps) answers the GEOMETRIC one ("the same transform within rounding").
    const Mat4d identity   = Mat4d{};
    const Mat4d translated = translate(1.0, 2.0, 3.0);

    EXPECT_TRUE(identity == Mat4d{});
    EXPECT_FALSE(identity != Mat4d{});
    EXPECT_TRUE(translated == translate(1.0, 2.0, 3.0));
    EXPECT_TRUE(translated != identity);

    Mat4d near = identity;
    near(0, 3) = 1.0e-15;
    EXPECT_FALSE(identity == near) << "operator== is exact, so a tiny edit is a change";
    EXPECT_TRUE(identity.isEqual(near)) << "isEqual is the tolerance form and still accepts the rounding";
}

TEST(Matrix4x4, multiplyAssign)
{
    Mat4d a = translate(1.0, 2.0, 3.0);

    Mat4d b = scale(2.0, 3.0, 4.0);

    Mat4d expect = a * b;
    a *= b;

    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            EXPECT_DOUBLE_EQ(a(r, c), expect(r, c));
        }
    }
}

TEST(Matrix4x4, makeRotationZeroAngleMakesIdentity)
{
    Mat4d m;
    m = translate(9.0, 8.0, 7.0);
    m = rotate(Vec3d(1.0, 0.0, 0.0), 0.0);
    EXPECT_TRUE(m.isIdentity());
}

TEST(Matrix4x4, transformVectorAndPoint)
{
    Mat4d m = translate(10.0, 20.0, 30.0);

    Vec3d   v(1.0, 2.0, 3.0);
    Point3d p(1.0, 2.0, 3.0);

    // Vector should ignore translation.
    Vec3d v2 = m * v;
    EXPECT_DOUBLE_EQ(v2.x, 1.0);
    EXPECT_DOUBLE_EQ(v2.y, 2.0);
    EXPECT_DOUBLE_EQ(v2.z, 3.0);

    // Point should include translation.
    Point3d p2 = m * p;
    EXPECT_DOUBLE_EQ(p2.x, 11.0);
    EXPECT_DOUBLE_EQ(p2.y, 22.0);
    EXPECT_DOUBLE_EQ(p2.z, 33.0);
}

TEST(Matrix4x4, invertAffineRoundTrip)
{
    constexpr double pi = 3.14159265358979323846;

    Mat4d t = translate(5.0, -2.0, 1.5);

    Mat4d r = rotate(Vec3d(0.0, 0.0, 1.0), pi * 0.25);

    Mat4d s = scale(2.0, 3.0, 4.0);

    Mat4d m   = t * r * s;
    Mat4d inv = m.inverted();
    Mat4d id  = m * inv;

    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            if (i == j) {
                EXPECT_NEAR(id(i, j), 1.0, 1e-9);
            }
            else {
                EXPECT_NEAR(id(i, j), 0.0, 1e-9);
            }
        }
    }
}

TEST(Matrix4x4, quaternionRotationMatchesAxisAngle)
{
    constexpr double half_pi = 1.5707963267948966;
    Quatd            q(half_pi, Vec3d(0.0, 0.0, 1.0));

    Mat4d mq = rotate(q);

    Mat4d ma = rotate(Vec3d(0.0, 0.0, 1.0), half_pi);

    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            EXPECT_NEAR(mq(i, j), ma(i, j), 1e-12);
        }
    }
}

TEST(Matrix4x4, isRigidRejectsScaleAndReflection)
{
    Mat4d rigid = rotate(Vec3d(0.0, 1.0, 0.0), 0.3);
    rigid(0, 3) = 1.0;
    rigid(1, 3) = 2.0;
    rigid(2, 3) = 3.0;
    EXPECT_TRUE(rigid.isRigid());

    Mat4d scaled = scale(2.0, 1.0, 1.0);
    EXPECT_FALSE(scaled.isRigid());

    Mat4d reflected = scale(-1.0, 1.0, 1.0);
    EXPECT_FALSE(reflected.isRigid());
}

TEST(Matrix4x4, perspectiveMapsPointWithHomogeneousDivide)
{
    constexpr double pi = 3.14159265358979323846;
    Mat4d            p  = perspective<double>(pi / 2.0, 1.0, 1.0, 100.0);

    Point3d view_pt(0.0, 0.0, -2.0);
    Point3d clip_ndc = p * view_pt;

    // Center line should stay centered after perspective divide.
    EXPECT_NEAR(clip_ndc.x, 0.0, 1e-12);
    EXPECT_NEAR(clip_ndc.y, 0.0, 1e-12);

    // z in OpenGL NDC should be in [-1, 1] for point inside frustum.
    EXPECT_GE(clip_ndc.z, -1.0);
    EXPECT_LE(clip_ndc.z, 1.0);
}

TEST(Matrix4x4, invertHandlesSmallButInvertibleScale)
{
    Mat4d tiny = scale(1.0e-3);
    Mat4d inv  = tiny;
    ASSERT_TRUE(inv.invert());

    const Mat4d id = tiny * inv;
    for (int row = 0; row < 4; ++row) {
        for (int column = 0; column < 4; ++column) {
            EXPECT_NEAR(id(row, column), (row == column) ? 1.0 : 0.0, 1e-12);
        }
    }
}

TEST(Matrix4x4, invertRejectsNonFiniteAndLeavesTheMatrixUnchanged)
{
    const double nan = std::numeric_limits<double>::quiet_NaN();

    Mat4d bad;
    bad(0, 0) = nan;
    EXPECT_FALSE(bad.invert());
    EXPECT_TRUE(std::isnan(bad(0, 0)));
    EXPECT_DOUBLE_EQ(bad(1, 1), 1.0);
    EXPECT_DOUBLE_EQ(bad(3, 3), 1.0);

    Mat4d singular;
    singular(2, 2) = 0.0;
    Mat4d copy = singular;
    EXPECT_FALSE(copy.invert());
    EXPECT_TRUE(copy == singular);
}

TEST(Matrix4x4, preMultiAndPostMultiAreAliasSafe)
{
    const Mat4d m = translate(1.0, 2.0, 3.0) * rotate(Vec3d(0.0, 0.0, 1.0), 0.3) * scale(2.0, 3.0, 4.0);
    const Mat4d expected = m * m;

    Mat4d pre = m;
    pre.preMulti(pre);
    Mat4d post = m;
    post.postMulti(post);
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            EXPECT_NEAR(pre(i, j), expected(i, j), 1e-12);
            EXPECT_NEAR(post(i, j), expected(i, j), 1e-12);
        }
    }
}

TEST(Matrix4x4, invertHandlesLargeAffineTranslation)
{
    const Mat4d m   = translate(1.0e100, -1.0e100, 2.0e100);
    Mat4d       inv = m;
    ASSERT_TRUE(inv.invert());
    EXPECT_DOUBLE_EQ(inv(0, 0), 1.0);
    EXPECT_DOUBLE_EQ(inv(1, 1), 1.0);
    EXPECT_DOUBLE_EQ(inv(2, 2), 1.0);
    EXPECT_DOUBLE_EQ(inv(0, 3), -1.0e100);
    EXPECT_DOUBLE_EQ(inv(1, 3), 1.0e100);
    EXPECT_DOUBLE_EQ(inv(2, 3), -2.0e100);

    const Mat4d id = m * inv;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            EXPECT_NEAR(id(i, j), (i == j) ? 1.0 : 0.0, 1e-12);

    Matrix4x4<double, RowMajor> row_major = translate<double, RowMajor>(1.0e100, -1.0e100, 2.0e100);
    ASSERT_TRUE(row_major.invert());
    EXPECT_DOUBLE_EQ(row_major(0, 3), -1.0e100);
}

TEST(Matrix4x4, invertNonAffineUsesGeneralPath)
{
    const Mat4d projection = perspective<double>(0.9, 1.5, 0.1, 100.0);
    Mat4d       inv        = projection;
    ASSERT_TRUE(inv.invert());

    const Mat4d id = projection * inv;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            EXPECT_NEAR(id(i, j), (i == j) ? 1.0 : 0.0, 1e-9);
}

TEST(Matrix4x4, PointTransformDividesByExactHomogeneousW)
{
    Mat4d near_identity;
    near_identity(3, 3) = 1.0 + 1e-13;
    const Point3d image = near_identity * Point3d(1.0, 2.0, 3.0);
    EXPECT_NEAR(image.x, 1.0 / (1.0 + 1e-13), 1e-15);
    EXPECT_NEAR(image.y, 2.0 / (1.0 + 1e-13), 1e-15);
    EXPECT_NEAR(image.z, 3.0 / (1.0 + 1e-13), 1e-15);

    Mat4d singular;
    singular(3, 3) = 0.0;
    const Point3d degenerate = singular * Point3d(0.0, 0.0, 0.0);
    EXPECT_FALSE(degenerate.isFinite());
    EXPECT_TRUE(std::isnan(degenerate.x));
}
