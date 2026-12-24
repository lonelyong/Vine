#include <gtest/gtest.h>

#include <cmath>

#include <vine/math/Matrix3x3.hpp>
#include <vine/math/Quaternion.hpp>
#include <vine/math/Transform3.hpp>
#include <vine/math/Vector3.hpp>

using namespace vn::math;

namespace {

template <typename T>
T quaternionDot(const Quaternion<T>& a, const Quaternion<T>& b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
}

template <typename T>
void expectSameRotation(const Quaternion<T>& actual, const Quaternion<T>& expected, T eps)
{
    // q and -q are the same rotation.
    EXPECT_NEAR(std::abs(quaternionDot(actual, expected)), T(1), eps);
}

} // namespace

TEST(Transform3, toQuaternionRoundTripsAxisAngleRotations)
{
    const Vec3d axes[] = { Vec3d(1.0, 0.0, 0.0), Vec3d(0.0, 1.0, 0.0), Vec3d(0.0, 0.0, 1.0), Vec3d(1.0, 2.0, 3.0).normalized() };
    const double   angles[] = { 0.0, 0.3, 1.0, 2.5, 3.0 };

    for (const auto& axis : axes) {
        for (const double angle : angles) {
            const Quatd source(angle, axis);

            const Mat3d matrix = rotate3x3(source);
            const Quatd result = toQuaternion(matrix);

            EXPECT_NEAR(result.length(), 1.0, 1e-12);
            expectSameRotation(result, source, 1e-12);
        }
    }
}

TEST(Transform3, toQuaternionHandlesHalfTurns)
{
    // A 180° turn has trace <= 0, which exercises the diagonal branches instead of the trace branch.
    const Vec3d axes[] = { Vec3d(1.0, 0.0, 0.0), Vec3d(0.0, 1.0, 0.0), Vec3d(0.0, 0.0, 1.0) };

    for (const auto& axis : axes) {
        const Quatd source(PI, axis);
        const Quatd result = toQuaternion(rotate3x3(source));
        expectSameRotation(result, source, 1e-12);
    }
}

TEST(Transform3, toQuaternionReturnsIdentityForTheIdentityMatrix)
{
    const Quatd result = toQuaternion(Mat3d());
    EXPECT_TRUE(result.isIdentity(1e-12));
}

TEST(Transform3, toQuaternionAgreesAcrossStorageOrders)
{
    const Quatd source(0.7, Vec3d(1.0, -2.0, 0.5).normalized());

    const Mat3d col_major = rotate3x3(source);
    const Matrix3x3<double, RowMajor> row_major(col_major(0, 0),
                                                col_major(0, 1),
                                                col_major(0, 2),
                                                col_major(1, 0),
                                                col_major(1, 1),
                                                col_major(1, 2),
                                                col_major(2, 0),
                                                col_major(2, 1),
                                                col_major(2, 2));

    expectSameRotation(toQuaternion(col_major), source, 1e-12);
    expectSameRotation(toQuaternion(row_major), source, 1e-12);
}

TEST(Transform3, rotateUsesDirectionNotAxisMagnitude)
{
    constexpr double half_pi = 1.5707963267948966;

    const Mat4d tiny = rotate(Vec3d(1.0e-12, 0.0, 0.0), half_pi);
    const Vec3d axis_y(0.0, 1.0, 0.0);
    const Vec3d image = tiny * axis_y;
    EXPECT_NEAR(image.x, 0.0, 1e-12);
    EXPECT_NEAR(image.y, 0.0, 1e-12);
    EXPECT_NEAR(image.z, 1.0, 1e-12);
    EXPECT_TRUE(tiny.isRigid(1e-12));

    const Mat4d huge = rotate(Vec3d(1.0e300, 0.0, 0.0), half_pi);
    EXPECT_TRUE(huge.isFinite());
    EXPECT_TRUE(huge.isRigid(1e-12));

    EXPECT_TRUE(rotate(Vec3d(0.0, 0.0, 0.0), half_pi).isIdentity());
}

TEST(Transform3, rotateFromToHandlesArbitraryAntiParallelDirections)
{
    const Vec3d from(2.0, 11.0, 11.0);
    const Vec3d to(-2.0, -11.0, -11.0);

    const Mat4d rotation = rotate(from, to);
    const Vec3d unit_from = from.normalized();
    const Vec3d image     = rotation * unit_from;

    EXPECT_NEAR(image.x, -unit_from.x, 1e-12);
    EXPECT_NEAR(image.y, -unit_from.y, 1e-12);
    EXPECT_NEAR(image.z, -unit_from.z, 1e-12);
    EXPECT_TRUE(rotation.isRigid(1e-12));
}

TEST(Transform3, RowMajorSupportsRotateFromToAndMatrix3x3VectorTransform)
{
    const Quatd source(0.7, Vec3d(1.0, -2.0, 0.5).normalized());

    const Matrix4x4<double, RowMajor> row_rotation =
        rotate<double, RowMajor>(Vec3d(1.0, 0.0, 0.0), Vec3d(0.0, 1.0, 0.0));
    const Vec3d row_image = row_rotation * Vec3d(1.0, 0.0, 0.0);
    EXPECT_NEAR(row_image.x, 0.0, 1e-12);
    EXPECT_NEAR(row_image.y, 1.0, 1e-12);

    const Matrix4x4<double, RowMajor> row_quaternion = rotate<double, RowMajor>(source);
    const Vec3d                       expected_quaternion = rotate(source) * Vec3d(1.0, 0.0, 0.0);
    const Vec3d                       actual_quaternion   = row_quaternion * Vec3d(1.0, 0.0, 0.0);
    EXPECT_NEAR(actual_quaternion.x, expected_quaternion.x, 1e-12);
    EXPECT_NEAR(actual_quaternion.y, expected_quaternion.y, 1e-12);
    EXPECT_NEAR(actual_quaternion.z, expected_quaternion.z, 1e-12);

    const Matrix3x3<double, RowMajor> row_linear = rotate3x3<double, RowMajor>(source);
    const Vec3d                       expected   = rotate3x3(source) * Vec3d(1.0, 0.0, 0.0);
    const Vec3d                       actual     = row_linear * Vec3d(1.0, 0.0, 0.0);
    EXPECT_NEAR(actual.x, expected.x, 1e-12);
    EXPECT_NEAR(actual.y, expected.y, 1e-12);
    EXPECT_NEAR(actual.z, expected.z, 1e-12);
}

TEST(Transform3, matrix4x4MatchesQuaternionRotationAndTranslation)
{
    const Quatd   rotation(0.6, Vec3d(1.0, 2.0, 3.0).normalized());
    const Point3d translation(4.0, -5.0, 6.0);
    const Isometry3d iso(translation, rotation);

    const Mat4d expected = translate(translation.toVector()) * rotate(rotation);
    const Mat4d actual   = matrix4x4(iso);
    for (int row = 0; row < 4; ++row)
        for (int column = 0; column < 4; ++column)
            EXPECT_NEAR(actual(row, column), expected(row, column), 1e-12);

    const Matrix4x4<double, RowMajor> row_major = matrix4x4<double, RowMajor>(iso);
    for (int row = 0; row < 4; ++row)
        for (int column = 0; column < 4; ++column)
            EXPECT_NEAR(row_major(row, column), actual(row, column), 1e-12);
}

TEST(Transform3, lookAtKeepsTiltedUpBeyondLinearTolerance)
{
    const double tilt = 1.0e-5;
    const Mat4d  view = lookAt(Point3d(0.0, 0.0, 0.0), Point3d(0.0, 0.0, -1.0), Vec3d(0.0, std::sin(tilt), std::cos(tilt)));

    EXPECT_NEAR(view(0, 0), 1.0, 1e-6);
    EXPECT_NEAR(view(1, 1), 1.0, 1e-6);
    EXPECT_TRUE(view.isRigid(1e-12));
}

TEST(Transform3, lookAtHasExplicitDegenerateAndScaleIndependentBehavior)
{
    const Point3d eye(1.0, 2.0, 3.0);
    const Vec3d   up(0.0, 1.0, 0.0);
    EXPECT_TRUE(lookAt(eye, eye, up).isIdentity());

    // A tiny but non-zero separation is still a valid view direction.
    constexpr double tiny_separation = 1.0e-10;
    const Mat4d view = lookAt(eye, Point3d(eye.x, eye.y, eye.z - tiny_separation), up);
    EXPECT_FALSE(view.isIdentity());
    EXPECT_TRUE(view.isRigid(1e-12));

    // up is only a direction: scaling it down must not turn it into a degenerate input.
    const Vec3d tiny_up(1.0e-150, 1.0e-150, 0.0);
    const Mat4d tilted = lookAt(Point3d(0.0, 0.0, 0.0), Point3d(0.0, 0.0, -1.0), tiny_up);
    EXPECT_NEAR(std::abs(tilted(0, 0)), std::sqrt(0.5), 1e-12);
    EXPECT_NEAR(std::abs(tilted(0, 1)), std::sqrt(0.5), 1e-12);
}

TEST(Transform3, reflectWithZeroNormalIsIdentity)
{
    EXPECT_TRUE(reflect(Vec3d(0.0, 0.0, 0.0), 5.0).isIdentity());
}

TEST(Transform3, rotate3x3NormalizesExtremeQuaternionMagnitudes)
{
    const Quatd huge(0.0, 0.0, 1.0e300, 0.0);
    const Mat3d rotation = rotate3x3(huge);
    EXPECT_TRUE(rotation.isFinite());
    EXPECT_TRUE(rotation.isRigid(1e-12));
    EXPECT_NEAR(rotation(0, 0), -1.0, 1e-12);
    EXPECT_NEAR(rotation(1, 1), -1.0, 1e-12);
    EXPECT_NEAR(rotation(2, 2), 1.0, 1e-12);
}

TEST(Transform3, decomposeRoundTripsSmallScale)
{
    const Mat4d trs = translate(Vec3d(1.0, -2.0, 3.0)) * rotate(Vec3d(0.0, 0.0, 1.0), 0.5) * scale(Vec3d(1.0e-6, 2.0e-6, 3.0e-6));

    Vec3d translation;
    Quatd    rotation;
    Vec3d scale_out;
    ASSERT_TRUE(decompose(trs, translation, rotation, scale_out));
    EXPECT_NEAR(translation.x, 1.0, 1e-12);
    EXPECT_NEAR(translation.y, -2.0, 1e-12);
    EXPECT_NEAR(translation.z, 3.0, 1e-12);
    EXPECT_NEAR(scale_out.x, 1.0e-6, 1e-18);
    EXPECT_NEAR(scale_out.y, 2.0e-6, 1e-18);
    EXPECT_NEAR(scale_out.z, 3.0e-6, 1e-18);

    const Mat4d rebuilt = translate(translation) * rotate(rotation) * scale(scale_out);
    for (int row = 0; row < 4; ++row) {
        for (int column = 0; column < 4; ++column) {
            EXPECT_NEAR(rebuilt(row, column), trs(row, column), 1e-12);
        }
    }
}

TEST(Transform3, decomposeFailureLeavesOutputsUnchanged)
{
    Vec3d translation(7.0, 8.0, 9.0);
    Quatd    rotation(0.0, 0.0, 0.0, 1.0);
    Vec3d scale_out(10.0, 11.0, 12.0);

    const Mat4d shear(1.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0);
    EXPECT_FALSE(decompose(shear, translation, rotation, scale_out));
    EXPECT_DOUBLE_EQ(translation.x, 7.0);
    EXPECT_DOUBLE_EQ(translation.y, 8.0);
    EXPECT_DOUBLE_EQ(translation.z, 9.0);
    EXPECT_TRUE(rotation.isIdentity());
    EXPECT_DOUBLE_EQ(scale_out.x, 10.0);
    EXPECT_DOUBLE_EQ(scale_out.y, 11.0);
    EXPECT_DOUBLE_EQ(scale_out.z, 12.0);

    const Mat4d projection = perspective<double>(1.0, 1.0, 0.1, 100.0);
    EXPECT_FALSE(decompose(projection, translation, rotation, scale_out));
    EXPECT_DOUBLE_EQ(translation.x, 7.0);
    EXPECT_DOUBLE_EQ(scale_out.x, 10.0);
    EXPECT_TRUE(rotation.isIdentity());
}

TEST(Transform3, DecomposeRejectsOverflowingColumnLengthsWithoutWritingOutputs)
{
    Vec3d translation(7.0, 8.0, 9.0);
    Quatd rotation(0.0, 0.0, 0.0, 1.0);
    Vec3d scale_out(10.0, 11.0, 12.0);

    Mat4d huge;
    huge(0, 0) = 1.7e308;
    huge(1, 0) = 1.7e308;
    EXPECT_TRUE(huge.isFinite());
    EXPECT_FALSE(decompose(huge, translation, rotation, scale_out));
    EXPECT_DOUBLE_EQ(translation.x, 7.0);
    EXPECT_DOUBLE_EQ(translation.y, 8.0);
    EXPECT_DOUBLE_EQ(translation.z, 9.0);
    EXPECT_TRUE(rotation.isIdentity());
    EXPECT_DOUBLE_EQ(scale_out.x, 10.0);
    EXPECT_DOUBLE_EQ(scale_out.y, 11.0);
    EXPECT_DOUBLE_EQ(scale_out.z, 12.0);
}
