#include <vine/math/Matrix3x3.hpp>

#include <cmath>
#include <limits>

#include <vine/math/Math.hpp>

VN_MATH_NS_BEGIN

#define TMPL_PREFIX template <typename T, typename Order>

TMPL_PREFIX bool Matrix3x3<T, Order>::invert()
{
    // Solve on a scale-normalized copy so both the singularity test and the
    // adjugate are unaffected by uniform scaling (det scales as scale³).
    T scale = T(0);
    for (int i = 0; i < 9; ++i) {
        if (!math::isFinite(data[i]))
            return false;
        const T magnitude = std::abs(data[i]);
        if (magnitude > scale)
            scale = magnitude;
    }
    if (scale == T(0))
        return false;

    Matrix3x3 normalized(*this);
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
    constexpr T kMinHadamardRatio = T(16) * std::numeric_limits<T>::epsilon();
    if (!(ratio > kMinHadamardRatio))
        return false;

    const T inv_det = T(1) / det;
    // THE ADJUGATE IS THE TRANSPOSE OF THE COFACTOR MATRIX: inverse(r, c) = cofactor(c, r) / det, so each cofactor
    // goes to (column, row). Storing it at (row, column) gave the inverse TRANSPOSE - which equals the inverse only
    // for a symmetric matrix, and a diagonal-only test could not tell the two apart.
    Matrix3x3 adj;
    adj.element(0, 0) = (e * i - f * h);
    adj.element(0, 1) = -(b * i - c * h);
    adj.element(0, 2) = (b * f - c * e);
    adj.element(1, 0) = -(d * i - f * g);
    adj.element(1, 1) = (a * i - c * g);
    adj.element(1, 2) = -(a * f - c * d);
    adj.element(2, 0) = (d * h - e * g);
    adj.element(2, 1) = -(a * h - b * g);
    adj.element(2, 2) = (a * e - b * d);

    const T factor = inv_det / scale;
    Matrix3x3 result;
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) {
            const T value = adj.element(row, column) * factor;
            if (!math::isFinite(value))
                return false;
            result.element(row, column) = value;
        }
    }

    *this = result;
    return true;
}

#undef TMPL_PREFIX

template class VN_MATH_API Matrix3x3<float, ColMajor>;
template class VN_MATH_API Matrix3x3<double, ColMajor>;
template class VN_MATH_API Matrix3x3<float, RowMajor>;
template class VN_MATH_API Matrix3x3<double, RowMajor>;

VN_MATH_NS_END