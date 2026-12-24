#include <gtest/gtest.h>

#include <cmath>
#include <limits>

#include <vine/math/Matrix3x3.hpp>
#include <vine/math/Transform2.hpp>

using namespace vn::math;

TEST(Matrix3x3, setToIdentity)
{
    Mat3d m;
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            if (i == j) {
                ASSERT_EQ(m(i, j), 1.0);
            }
            else {
                ASSERT_EQ(m(i, j), 0.0);
            }
        }
    }
}

TEST(Matrix3x3, isIdentity)
{
    Mat3d m;
    ASSERT_TRUE(m.isIdentity());
}

TEST(Matrix3x3, scalarConstructor)
{
    Mat3d m(1, 2, 3, 4, 5, 6, 7, 8, 9);
    EXPECT_EQ(m(0, 0), 1);
    EXPECT_EQ(m(0, 1), 2);
    EXPECT_EQ(m(0, 2), 3);
    EXPECT_EQ(m(1, 0), 4);
    EXPECT_EQ(m(1, 1), 5);
    EXPECT_EQ(m(1, 2), 6);
    EXPECT_EQ(m(2, 0), 7);
    EXPECT_EQ(m(2, 1), 8);
    EXPECT_EQ(m(2, 2), 9);
}

TEST(Matrix3x3, transpose)
{
    Mat3d m;
    m(0, 1) = 5;
    m(2, 0) = 7;
    m.transpose();
    EXPECT_EQ(m(1, 0), 5);
    EXPECT_EQ(m(0, 2), 7);
}

TEST(Matrix3x3, determinant)
{
    Mat3d m(1, 0, 0, 0, 2, 0, 0, 0, 3);
    EXPECT_DOUBLE_EQ(m.determinant(), 6.0);
}

TEST(Matrix3x3, invertRoundTrip)
{
    Mat3d m(2, 0, 0, 0, 3, 0, 0, 0, 4);
    Mat3d inv = m.inverted();
    Mat3d id  = m * inv;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            if (i == j)
                EXPECT_NEAR(id(i, j), 1.0, 1e-12);
            else
                EXPECT_NEAR(id(i, j), 0.0, 1e-12);
}

TEST(Matrix3x3, invertIsTheTrueInverseNotItsTranspose)
{
    // A NON-SYMMETRIC matrix is the only one that tells the inverse from its transpose (a diagonal or symmetric
    // matrix is its own transpose): the round trip above passed on a diagonal matrix while the inverse returned
    // M^-T. The shear's inverse has -2 at (0, 1) and 0 at (1, 0); the inverse transpose has the two swapped.
    Mat3d m(1, 2, 0, 0, 1, 0, 0, 0, 1);
    Mat3d inv = m.inverted();
    EXPECT_DOUBLE_EQ(inv(0, 1), -2.0);
    EXPECT_DOUBLE_EQ(inv(1, 0), 0.0);

    const Mat3d id = m * inv;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            EXPECT_NEAR(id(i, j), (i == j) ? 1.0 : 0.0, 1e-12);

    // A general non-symmetric matrix: M * M^-1 is the identity, and the two off-diagonal entries differ (so this is
    // not the transpose of the inverse either).
    Mat3d       g(1, 2, 3, 0, 1, 4, 5, 6, 0);
    const Mat3d g_inv = g.inverted();
    const Mat3d g_id  = g * g_inv;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            EXPECT_NEAR(g_id(i, j), (i == j) ? 1.0 : 0.0, 1e-12);
    EXPECT_NE(g_inv(0, 1), g_inv(1, 0));
}

TEST(Matrix3x3, multiply)
{
    Mat3d a(1, 2, 3, 4, 5, 6, 7, 8, 9);
    Mat3d b(9, 8, 7, 6, 5, 4, 3, 2, 1);
    Mat3d c = a * b;
    EXPECT_EQ(c(0, 0), 30);
    EXPECT_EQ(c(0, 1), 24);
    EXPECT_EQ(c(0, 2), 18);
    EXPECT_EQ(c(1, 0), 84);
    EXPECT_EQ(c(1, 1), 69);
    EXPECT_EQ(c(1, 2), 54);
    EXPECT_EQ(c(2, 0), 138);
    EXPECT_EQ(c(2, 1), 114);
    EXPECT_EQ(c(2, 2), 90);
}

TEST(Matrix3x3, isAffine)
{
    Mat3d m;
    ASSERT_TRUE(m.isAffine());

    m(2, 0) = 0.5;
    ASSERT_FALSE(m.isAffine());
}

TEST(Matrix3x3, invertHandlesSmallButInvertibleScale)
{
    Mat3d tiny = scale(1.0e-4);
    Mat3d inv  = tiny;
    ASSERT_TRUE(inv.invert());

    const Mat3d id = tiny * inv;
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) {
            EXPECT_NEAR(id(row, column), (row == column) ? 1.0 : 0.0, 1e-12);
        }
    }
}

TEST(Matrix3x3, invertRejectsNonFiniteAndLeavesTheMatrixUnchanged)
{
    const double nan = std::numeric_limits<double>::quiet_NaN();

    Mat3d bad;
    bad(0, 0) = nan;
    EXPECT_FALSE(bad.invert());
    EXPECT_TRUE(std::isnan(bad(0, 0)));
    EXPECT_DOUBLE_EQ(bad(1, 1), 1.0);
    EXPECT_DOUBLE_EQ(bad(2, 2), 1.0);

    const Mat3d singular(1.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 1.0);
    Mat3d       copy = singular;
    EXPECT_FALSE(copy.invert());
    EXPECT_TRUE(copy == singular);
}

TEST(Matrix3x3, equalityIsExact)
{
    const Mat3d a(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0);
    const Mat3d b(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0);
    Mat3d       c = a;
    c(1, 2) += 1e-15;

    EXPECT_TRUE(a == b);
    EXPECT_FALSE(a != b);
    EXPECT_FALSE(a == c);
    EXPECT_TRUE(a != c);
}

TEST(Matrix3x3, preMultiAndPostMultiAreAliasSafe)
{
    const Mat3d m(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0);
    const Mat3d expected = m * m;

    Mat3d pre = m;
    pre.preMulti(pre);
    Mat3d post = m;
    post.postMulti(post);
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            EXPECT_DOUBLE_EQ(pre(i, j), expected(i, j));
            EXPECT_DOUBLE_EQ(post(i, j), expected(i, j));
        }
    }
}

TEST(Matrix3x3, invertHandlesLargeAffineTranslation)
{
    const Mat3d m   = translate(Vec2d(1.0e100, -1.0e100));
    Mat3d       inv = m;
    ASSERT_TRUE(inv.invert());
    EXPECT_DOUBLE_EQ(inv(0, 0), 1.0);
    EXPECT_DOUBLE_EQ(inv(1, 1), 1.0);
    EXPECT_DOUBLE_EQ(inv(0, 2), -1.0e100);
    EXPECT_DOUBLE_EQ(inv(1, 2), 1.0e100);

    const Mat3d id = m * inv;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            EXPECT_NEAR(id(i, j), (i == j) ? 1.0 : 0.0, 1e-12);

    Matrix3x3<double, RowMajor> row_major = translate<double, RowMajor>(Vec2d(1.0e100, -1.0e100));
    ASSERT_TRUE(row_major.invert());
    EXPECT_DOUBLE_EQ(row_major(0, 2), -1.0e100);
}

TEST(Matrix3x3, invertNonAffineUsesGeneralPath)
{
    Mat3d m;
    m(2, 0) = 0.5;

    Mat3d inv = m;
    ASSERT_TRUE(inv.invert());
    const Mat3d id = m * inv;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            EXPECT_NEAR(id(i, j), (i == j) ? 1.0 : 0.0, 1e-12);
}

TEST(Matrix3x3, rowMajorStorage)
{
    Matrix3x3<double, RowMajor> m(1, 2, 3, 4, 5, 6, 7, 8, 9);
    EXPECT_EQ(m(0, 0), 1);
    EXPECT_EQ(m(1, 2), 6);
    EXPECT_EQ(m(2, 0), 7);

    Matrix3x3<double, ColMajor> cm(1, 2, 3, 4, 5, 6, 7, 8, 9);
    EXPECT_DOUBLE_EQ(m.determinant(), cm.determinant());
}
