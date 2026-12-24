#pragma once

#include <algorithm>
#include <cmath>
#include <limits>

#include <vine/math/Math.hpp>
#include <vine/math/Matrix3x3.hpp>
#include <vine/math/Matrix4x4.hpp>

VN_MATH_NS_BEGIN

namespace detail
{

/// Hadamard floor shared by the 3×3 and 4×4 singularity tests.
template <typename T>
inline constexpr T kMinHadamardRatio = T(16) * std::numeric_limits<T>::epsilon();

/**
 * @brief Invert a 3×3 matrix in place.
 *
 * @details
 * - Affine matrices (m20 = m21 = 0, m22 = 1) invert as a 2×2 linear block plus
 *   translation, normalized by the linear block rather than the translation column.
 * - Other matrices use the scale-normalized adjugate; failure leaves the matrix unchanged.
 */
template <typename T, typename Order>
bool invertMatrix3x3(Matrix3x3<T, Order>& matrix)
{
    T scale = T(0);
    for (int i = 0; i < 9; ++i) {
        if (!math::isFinite(matrix.data[i]))
            return false;
        const T magnitude = std::abs(matrix.data[i]);
        if (magnitude > scale)
            scale = magnitude;
    }
    if (scale == T(0))
        return false;

    // Affine matrices (m20 = m21 = 0, m22 = 1) invert as a 2×2 linear block plus
    // translation. Normalizing by the translation column would otherwise shrink
    // a well-conditioned linear block and reject large world coordinates.
    if (matrix.element(2, 0) == T(0) && matrix.element(2, 1) == T(0) && matrix.element(2, 2) == T(1)) {
        const T m00 = matrix.element(0, 0);
        const T m01 = matrix.element(0, 1);
        const T m10 = matrix.element(1, 0);
        const T m11 = matrix.element(1, 1);

        const T linear_scale = std::max(std::max(std::abs(m00), std::abs(m01)), std::max(std::abs(m10), std::abs(m11)));
        if (linear_scale == T(0))
            return false;

        const T a     = m00 / linear_scale, b = m01 / linear_scale;
        const T c     = m10 / linear_scale, d = m11 / linear_scale;
        const T det   = a * d - b * c;
        const T ratio = std::abs(det) / std::sqrt((a * a + c * c) * (b * b + d * d));
        if (!(ratio > kMinHadamardRatio<T>))
            return false;

        const T factor = T(1) / (det * linear_scale);
        const T inv00  = d * factor, inv01 = -b * factor;
        const T inv10  = -c * factor, inv11 = a * factor;
        const T tx     = matrix.element(0, 2);
        const T ty     = matrix.element(1, 2);
        const T inv_tx = -(inv00 * tx + inv01 * ty);
        const T inv_ty = -(inv10 * tx + inv11 * ty);
        if (!math::isFinite(inv00) || !math::isFinite(inv01) || !math::isFinite(inv10) || !math::isFinite(inv11) || !math::isFinite(inv_tx) ||
            !math::isFinite(inv_ty))
            return false;

        Matrix3x3<T, Order> result;
        result.element(0, 0) = inv00;
        result.element(0, 1) = inv01;
        result.element(0, 2) = inv_tx;
        result.element(1, 0) = inv10;
        result.element(1, 1) = inv11;
        result.element(1, 2) = inv_ty;
        matrix = result;
        return true;
    }

    // Solve on a scale-normalized copy so both the singularity test and the
    // adjugate are unaffected by uniform scaling (det scales as scale³).
    Matrix3x3<T, Order> normalized(matrix);
    for (int i = 0; i < 9; ++i)
        normalized.data[i] /= scale;

    const auto a = normalized.element(0, 0), b = normalized.element(0, 1), c = normalized.element(0, 2);
    const auto d = normalized.element(1, 0), e = normalized.element(1, 1), f = normalized.element(1, 2);
    const auto g = normalized.element(2, 0), h = normalized.element(2, 1), i = normalized.element(2, 2);

    const T det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);

    // Hadamard ratio |det| / (|col0| |col1| |col2|) is 1 for orthogonal axes
    // and approaches 0 only as the columns become linearly dependent, so the
    // check is independent of per-axis scale. The 16-epsilon floor covers the
    // cofactor-product roundoff while rejecting matrices whose inverse would be
    // dominated by that roundoff.
    const T col0 = std::sqrt(a * a + d * d + g * g);
    const T col1 = std::sqrt(b * b + e * e + h * h);
    const T col2 = std::sqrt(c * c + f * f + i * i);
    if (!(col0 > T(0)) || !(col1 > T(0)) || !(col2 > T(0)))
        return false;
    const T ratio = std::abs(det) / col0 / col1 / col2;
    if (!(ratio > kMinHadamardRatio<T>))
        return false;

    const T inv_det = T(1) / det;
    // THE ADJUGATE IS THE TRANSPOSE OF THE COFACTOR MATRIX: inverse(r, c) = cofactor(c, r) / det, so each cofactor
    // goes to (column, row). Storing it at (row, column) gave the inverse TRANSPOSE - which equals the inverse only
    // for a symmetric matrix, and a diagonal-only test could not tell the two apart.
    Matrix3x3<T, Order> adj;
    adj.element(0, 0) = (e * i - f * h);
    adj.element(0, 1) = -(b * i - c * h);
    adj.element(0, 2) = (b * f - c * e);
    adj.element(1, 0) = -(d * i - f * g);
    adj.element(1, 1) = (a * i - c * g);
    adj.element(1, 2) = -(a * f - c * d);
    adj.element(2, 0) = (d * h - e * g);
    adj.element(2, 1) = -(a * h - b * g);
    adj.element(2, 2) = (a * e - b * d);

    const T             factor = inv_det / scale;
    Matrix3x3<T, Order> result;
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) {
            const T value = adj.element(row, column) * factor;
            if (!math::isFinite(value))
                return false;
            result.element(row, column) = value;
        }
    }

    matrix = result;
    return true;
}

/**
 * @brief Invert a 4×4 matrix in place.
 *
 * @details
 * - Affine matrices (last row = [0 0 0 1]) use the 3×3 helper on the linear block and
 *   then `-A⁻¹t`; other matrices use the scale-normalized 4×4 adjugate.
 * - Failure leaves the matrix unchanged.
 */
template <typename T, typename Order>
bool invertMatrix4x4(Matrix4x4<T, Order>& matrix)
{
    // Affine fast path: M = [A t; 0 1] has inverse [A^-1, -A^-1 t; 0 1].
    // It also prevents a large translation column from shrinking A's scale.
    if (matrix.element(3, 0) == T(0) && matrix.element(3, 1) == T(0) && matrix.element(3, 2) == T(0) && matrix.element(3, 3) == T(1)) {
        Matrix3x3<T> linear(matrix.element(0, 0), matrix.element(0, 1), matrix.element(0, 2),
                            matrix.element(1, 0), matrix.element(1, 1), matrix.element(1, 2),
                            matrix.element(2, 0), matrix.element(2, 1), matrix.element(2, 2));
        if (!invertMatrix3x3(linear))
            return false;

        const T tx     = matrix.element(0, 3);
        const T ty     = matrix.element(1, 3);
        const T tz     = matrix.element(2, 3);
        const T inv_tx = -(linear(0, 0) * tx + linear(0, 1) * ty + linear(0, 2) * tz);
        const T inv_ty = -(linear(1, 0) * tx + linear(1, 1) * ty + linear(1, 2) * tz);
        const T inv_tz = -(linear(2, 0) * tx + linear(2, 1) * ty + linear(2, 2) * tz);
        if (!math::isFinite(inv_tx) || !math::isFinite(inv_ty) || !math::isFinite(inv_tz))
            return false;

        Matrix4x4<T, Order> result;
        for (int row = 0; row < 3; ++row)
            for (int column = 0; column < 3; ++column)
                result.element(row, column) = linear(row, column);
        result.element(0, 3) = inv_tx;
        result.element(1, 3) = inv_ty;
        result.element(2, 3) = inv_tz;
        matrix = result;
        return true;
    }

    // Invert via adjugate on a scale-normalized copy: M = scale * N, so
    // M^-1 = (adj(N) / det(N)) / scale. This keeps the singularity test and
    // every minor independent of uniform matrix scaling.
    T scale = T(0);
    for (int i = 0; i < 16; ++i) {
        if (!math::isFinite(matrix.data[i]))
            return false;
        const T magnitude = std::abs(matrix.data[i]);
        if (magnitude > scale)
            scale = magnitude;
    }
    if (scale == T(0))
        return false;

    Matrix4x4<T, Order> n(matrix);
    for (int i = 0; i < 16; ++i)
        n.data[i] /= scale;

    // 2x2 minors (building blocks for 3x3 cofactors).
    const T a2323 = n.element(2, 2) * n.element(3, 3) - n.element(3, 2) * n.element(2, 3);
    const T a1323 = n.element(1, 2) * n.element(3, 3) - n.element(3, 2) * n.element(1, 3);
    const T a1223 = n.element(1, 2) * n.element(2, 3) - n.element(2, 2) * n.element(1, 3);
    const T a0323 = n.element(0, 2) * n.element(3, 3) - n.element(3, 2) * n.element(0, 3);
    const T a0223 = n.element(0, 2) * n.element(2, 3) - n.element(2, 2) * n.element(0, 3);
    const T a0123 = n.element(0, 2) * n.element(1, 3) - n.element(1, 2) * n.element(0, 3);
    const T a2313 = n.element(2, 1) * n.element(3, 3) - n.element(3, 1) * n.element(2, 3);
    const T a1313 = n.element(1, 1) * n.element(3, 3) - n.element(3, 1) * n.element(1, 3);
    const T a1213 = n.element(1, 1) * n.element(2, 3) - n.element(2, 1) * n.element(1, 3);
    const T a2312 = n.element(2, 1) * n.element(3, 2) - n.element(3, 1) * n.element(2, 2);
    const T a1312 = n.element(1, 1) * n.element(3, 2) - n.element(3, 1) * n.element(1, 2);
    const T a1212 = n.element(1, 1) * n.element(2, 2) - n.element(2, 1) * n.element(1, 2);
    const T a0313 = n.element(0, 1) * n.element(3, 3) - n.element(3, 1) * n.element(0, 3);
    const T a0213 = n.element(0, 1) * n.element(2, 3) - n.element(2, 1) * n.element(0, 3);
    const T a0312 = n.element(0, 1) * n.element(3, 2) - n.element(3, 1) * n.element(0, 2);
    const T a0212 = n.element(0, 1) * n.element(2, 2) - n.element(2, 1) * n.element(0, 2);
    const T a0113 = n.element(0, 1) * n.element(1, 3) - n.element(1, 1) * n.element(0, 3);
    const T a0112 = n.element(0, 1) * n.element(1, 2) - n.element(1, 1) * n.element(0, 2);

    // Assemble adjugate:  adj(i,j) = (-1)^(i+j) * minor(j,i)
    Matrix4x4<T, Order> adj;

    adj.element(0, 0) = (n.element(1, 1) * a2323 - n.element(2, 1) * a1323 + n.element(3, 1) * a1223);
    adj.element(1, 0) = -(n.element(1, 0) * a2323 - n.element(2, 0) * a1323 + n.element(3, 0) * a1223);
    adj.element(2, 0) = (n.element(1, 0) * a2313 - n.element(2, 0) * a1313 + n.element(3, 0) * a1213);
    adj.element(3, 0) = -(n.element(1, 0) * a2312 - n.element(2, 0) * a1312 + n.element(3, 0) * a1212);

    adj.element(0, 1) = -(n.element(0, 1) * a2323 - n.element(2, 1) * a0323 + n.element(3, 1) * a0223);
    adj.element(1, 1) = (n.element(0, 0) * a2323 - n.element(2, 0) * a0323 + n.element(3, 0) * a0223);
    adj.element(2, 1) = -(n.element(0, 0) * a2313 - n.element(2, 0) * a0313 + n.element(3, 0) * a0213);
    adj.element(3, 1) = (n.element(0, 0) * a2312 - n.element(2, 0) * a0312 + n.element(3, 0) * a0212);

    adj.element(0, 2) = (n.element(0, 1) * a1323 - n.element(1, 1) * a0323 + n.element(3, 1) * a0123);
    adj.element(1, 2) = -(n.element(0, 0) * a1323 - n.element(1, 0) * a0323 + n.element(3, 0) * a0123);
    adj.element(2, 2) = (n.element(0, 0) * a1313 - n.element(1, 0) * a0313 + n.element(3, 0) * a0113);
    adj.element(3, 2) = -(n.element(0, 0) * a1312 - n.element(1, 0) * a0312 + n.element(3, 0) * a0112);

    adj.element(0, 3) = -(n.element(0, 1) * a1223 - n.element(1, 1) * a0223 + n.element(2, 1) * a0123);
    adj.element(1, 3) = (n.element(0, 0) * a1223 - n.element(1, 0) * a0223 + n.element(2, 0) * a0123);
    adj.element(2, 3) = -(n.element(0, 0) * a1213 - n.element(1, 0) * a0213 + n.element(2, 0) * a0113);
    adj.element(3, 3) = (n.element(0, 0) * a1212 - n.element(1, 0) * a0212 + n.element(2, 0) * a0112);

    const T det = n.element(0, 0) * adj.element(0, 0) + n.element(1, 0) * adj.element(0, 1) + n.element(2, 0) * adj.element(0, 2) +
                  n.element(3, 0) * adj.element(0, 3);

    // Hadamard ratio |det| / (|col0| |col1| |col2| |col3|) is 1 for orthogonal
    // axes and reaches 0 only as the columns become linearly dependent.
    T col_norm[4];
    for (int col = 0; col < 4; ++col) {
        const T x = n.element(0, col);
        const T y = n.element(1, col);
        const T z = n.element(2, col);
        const T w = n.element(3, col);
        col_norm[col] = std::sqrt(x * x + y * y + z * z + w * w);
        if (!(col_norm[col] > T(0)))
            return false;
    }
    const T ratio = std::abs(det) / col_norm[0] / col_norm[1] / col_norm[2] / col_norm[3];
    if (!(ratio > kMinHadamardRatio<T>))
        return false;

    const T             factor = (T(1) / det) / scale;
    Matrix4x4<T, Order> result;
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            const T value = adj.element(i, j) * factor;
            if (!math::isFinite(value))
                return false;
            result.element(i, j) = value;
        }
    }

    matrix = result;
    return true;
}

} // namespace detail

VN_MATH_NS_END
