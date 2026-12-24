#pragma once

#include "math_global.hpp"

#include <cmath>
#include <limits>

#include "Isometry2.hpp"
#include "Matrix3x3.hpp"
#include "Point2.hpp"
#include "Vector2.hpp"

VN_MATH_NS_BEGIN

/**
 * @brief Create a translation matrix from vector.
 * @param offset Translation offset.
 * @return Translation matrix.
 */
template <typename T, typename Order = ColMajor>
Matrix3x3<T, Order> translate(const Vector2<T>& offset)
{
    Matrix3x3<T, Order> m;
    m.makeIdentity();
    m(0, 2) = offset.x;
    m(1, 2) = offset.y;
    return m;
}

/**
 * @brief Create a translation matrix from components.
 * @param x Translation along X axis.
 * @param y Translation along Y axis.
 * @return Translation matrix.
 */
template <typename T, typename Order = ColMajor>
Matrix3x3<T, Order> translate(T x, T y)
{
    Matrix3x3<T, Order> m;
    m.makeIdentity();
    m(0, 2) = x;
    m(1, 2) = y;
    return m;
}

/**
 * @brief Create a 2D rotation matrix (CCW).
 * @param angle Rotation angle in radians.
 * @return Rotation matrix.
 */
template <typename T, typename Order = ColMajor>
Matrix3x3<T, Order> rotate(T angle)
{
    const auto c = std::cos(angle);
    const auto s = std::sin(angle);

    Matrix3x3<T, Order> m;
    m(0, 0) = c;
    m(0, 1) = -s;
    m(0, 2) = T(0);
    m(1, 0) = s;
    m(1, 1) = c;
    m(1, 2) = T(0);
    m(2, 0) = T(0);
    m(2, 1) = T(0);
    m(2, 2) = T(1);
    return m;
}

/**
 * @brief Create a 2D rotation matrix from start and end direction vectors.
 *
 * @details
 * - Both directions are normalized by their magnitudes; only the angle between them matters.
 * - A zero-length direction yields the identity matrix.
 * - Non-finite components yield a matrix of NaN values so the invalid input is visible.
 *
 * @param from Source direction vector.
 * @param to   Target direction vector.
 * @return Rotation matrix taking the direction of @p from towards @p to.
 */
template <typename T, typename Order = ColMajor>
Matrix3x3<T, Order> rotate(const Vector2<T>& from, const Vector2<T>& to)
{
    Matrix3x3<T, Order> m;
    if (!math::isFinite(from.x) || !math::isFinite(from.y) || !math::isFinite(to.x) || !math::isFinite(to.y)) {
        const T nan = std::numeric_limits<T>::quiet_NaN();
        return Matrix3x3<T, Order>(nan, nan, nan, nan, nan, nan, nan, nan, nan);
    }

    const T from_scale = (std::abs(from.x) > std::abs(from.y)) ? std::abs(from.x) : std::abs(from.y);
    const T to_scale   = (std::abs(to.x) > std::abs(to.y)) ? std::abs(to.x) : std::abs(to.y);
    if (from_scale == T(0) || to_scale == T(0))
        return m;

    // Normalize by the largest component first so extreme magnitudes neither
    // overflow nor underflow the direction vectors.
    const T fx = from.x / from_scale;
    const T fy = from.y / from_scale;
    const T tx = to.x / to_scale;
    const T ty = to.y / to_scale;

    const T norm = std::sqrt(fx * fx + fy * fy) * std::sqrt(tx * tx + ty * ty);
    const T c    = (fx * tx + fy * ty) / norm;
    const T s    = (fx * ty - fy * tx) / norm;

    m(0, 0) = c;
    m(0, 1) = -s;
    m(0, 2) = T(0);
    m(1, 0) = s;
    m(1, 1) = c;
    m(1, 2) = T(0);
    m(2, 0) = T(0);
    m(2, 1) = T(0);
    m(2, 2) = T(1);
    return m;
}

/**
 * @brief Create a non-uniform scale matrix from vector.
 * @param vec Scale factors for x/y.
 * @return Scale matrix.
 */
template <typename T, typename Order = ColMajor>
Matrix3x3<T, Order> scale(const Vector2<T>& vec)
{
    Matrix3x3<T, Order> m;
    m.makeIdentity();
    m(0, 0) = vec.x;
    m(1, 1) = vec.y;
    return m;
}

/**
 * @brief Create a non-uniform scale matrix from components.
 * @param x Scale factor along X axis.
 * @param y Scale factor along Y axis.
 * @return Scale matrix.
 */
template <typename T, typename Order = ColMajor>
Matrix3x3<T, Order> scale(T x, T y)
{
    Matrix3x3<T, Order> m;
    m.makeIdentity();
    m(0, 0) = x;
    m(1, 1) = y;
    return m;
}

/**
 * @brief Create a uniform scale matrix.
 * @param factor Uniform scale factor.
 * @return Scale matrix.
 */
template <typename T, typename Order = ColMajor>
Matrix3x3<T, Order> scale(T factor)
{
    Matrix3x3<T, Order> m;
    m.makeIdentity();
    m(0, 0) = factor;
    m(1, 1) = factor;
    return m;
}

/**
 * @brief Decompose an affine 2D matrix into translation, rotation, and scale.
 *
 * Assumes M = translate(t) × rotate(θ) × scale(s).
 * Scale is column vector lengths; angle from atan2 after normalization.
 * Reflection is handled by moving the minus sign into s.x.
 *
 * - Non-finite matrices, degenerate columns, shear, and determinants other than ±1 are rejected.
 * - Scale factors are column lengths, so any non-zero magnitude is accepted and reflection moves into `s.x`.
 * - Outputs are written only on success; on failure they are left unchanged.
 *
 * @param[in]  m Input 3×3 affine matrix.
 * @param[out] t Translation vector (column 2).
 * @param[out] a Rotation angle in radians (CCW).
 * @param[out] s Per-axis scale factors (column vector lengths).
 * @return true if decomposition succeeded.
 */
template <typename T, typename Order>
bool decompose(const Matrix3x3<T, Order>& m, Vector2<T>& t, T& a, Vector2<T>& s)
{
    using namespace math;

    // Write outputs only after the whole decomposition succeeds.
    const Vector2<T> translation(m(0, 2), m(1, 2));

    if (!m.isFinite() || !m.isAffine(EPS<T>()))
        return false;

    const Vector2<T> cx(m(0, 0), m(1, 0));
    const Vector2<T> cy(m(0, 1), m(1, 1));

    const T col0_len = safeLength(cx.x, cx.y);
    const T col1_len = safeLength(cy.x, cy.y);

    if (col0_len == T(0) || col1_len == T(0) || !math::isFinite(col0_len) || !math::isFinite(col1_len))
        return false;

    const T m00 = cx.x / col0_len, m10 = cx.y / col0_len;
    const T m01 = cy.x / col1_len, m11 = cy.y / col1_len;

    if (!math::isZero(m00 * m01 + m10 * m11, EPS<T>()))
        return false;

    const T det = m00 * m11 - m10 * m01;
    T          angle;
    Vector2<T> scale_out(col0_len, col1_len);

    if (math::isEqual(det, T(1), EPS<T>())) {
        angle = std::atan2(m10, m00);
    }
    else if (math::isEqual(det, T(-1), EPS<T>())) {
        scale_out.x = -scale_out.x;
        angle       = std::atan2(-m10, -m00);
    }
    else {
        return false;
    }

    t = translation;
    a = angle;
    s = scale_out;
    return true;
}

/**
 * @brief Transform a direction vector (w = 0, translation ignored).
 * @param m Transform matrix.
 * @param v Input vector.
 * @return Transformed vector.
 */
template <typename T, typename Order>
Vector2<T> operator*(const Matrix3x3<T, Order>& m, const Vector2<T>& v)
{
    return Vector2<T>(m(0, 0) * v.x + m(0, 1) * v.y, m(1, 0) * v.x + m(1, 1) * v.y);
}

/**
 * @brief Transform a point (w = 1, full affine with homogeneous divide).
 * @param m Transform matrix.
 * @param p Input point.
 * @return Transformed point divided by homogeneous w (w == 1 skips the division; w == 0 propagates non-finite).
 */
template <typename T, typename Order>
Point2<T> operator*(const Matrix3x3<T, Order>& m, const Point2<T>& p)
{
    const auto x = m(0, 0) * p.x + m(0, 1) * p.y + m(0, 2);
    const auto y = m(1, 0) * p.x + m(1, 1) * p.y + m(1, 2);
    const auto w = m(2, 0) * p.x + m(2, 1) * p.y + m(2, 2);

    // Affine transforms have w == 1 exactly; any other w denotes a projective matrix and must divide.
    // A degenerate w == 0 propagates as a non-finite coordinate rather than returning an undivided point.
    if (w == T(1))
        return Point2<T>(x, y);
    return Point2<T>(x / w, y / w);
}

/**
 * @brief Construct a 3x3 rigid transform matrix from an Isometry2 object.
 * @param tf Isometry2 object containing translation and rotation angle.
 * @return 3x3 rigid transform matrix.
 */
template <typename T, typename Order = ColMajor>
Matrix3x3<T, Order> matrix3x3(const Isometry2<T>& tf)
{
    const auto c = std::cos(tf.angle);
    const auto s = std::sin(tf.angle);

    Matrix3x3<T, Order> m;
    m(0, 0) = c;
    m(0, 1) = -s;
    m(0, 2) = tf.translation.x;
    m(1, 0) = s;
    m(1, 1) = c;
    m(1, 2) = tf.translation.y;
    m(2, 0) = T(0);
    m(2, 1) = T(0);
    m(2, 2) = T(1);
    return m;
}

VN_MATH_NS_END
