#include <vine/math/Matrix4x4.hpp>

#include <cmath>
#include <limits>

#include <vine/math/Math.hpp>
#include <vine/math/Vector3.hpp>

VN_MATH_NS_BEGIN

#define TMPL_PREFIX template <typename T, typename Order>

TMPL_PREFIX bool Matrix4x4<T, Order>::invert()
{
    // Invert via adjugate on a scale-normalized copy: M = scale * N, so
    // M^-1 = (adj(N) / det(N)) / scale. This keeps the singularity test and
    // every minor independent of uniform matrix scaling.
    T scale = T(0);
    for (int i = 0; i < 16; ++i) {
        if (!math::isFinite(data[i]))
            return false;
        const T magnitude = std::abs(data[i]);
        if (magnitude > scale)
            scale = magnitude;
    }
    if (scale == T(0))
        return false;

    Matrix4x4 n(*this);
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
    Matrix4x4 adj;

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
    // The 16-epsilon floor covers the cofactor-product roundoff while rejecting
    // matrices whose inverse would be dominated by that roundoff.
    constexpr T kMinHadamardRatio = T(16) * std::numeric_limits<T>::epsilon();
    if (!(ratio > kMinHadamardRatio))
        return false;

    const T factor = (T(1) / det) / scale;
    Matrix4x4 result;
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            const T value = adj.element(i, j) * factor;
            if (!math::isFinite(value))
                return false;
            result.element(i, j) = value;
        }
    }

    *this = result;
    return true;
}

TMPL_PREFIX bool Matrix4x4<T, Order>::isRigid(T eps) const
{
    if (!isAffine(eps))
        return false;

    const Vector3<T> x(element(0, 0), element(1, 0), element(2, 0));
    const Vector3<T> y(element(0, 1), element(1, 1), element(2, 1));
    const Vector3<T> z(element(0, 2), element(1, 2), element(2, 2));

    const auto len2_x  = x.length2();
    const auto len2_y  = y.length2();
    const auto len2_z  = z.length2();
    const auto eps_len = T(2) * eps + eps * eps;

    if (!math::isEqual(len2_x, T(1), eps_len) || !math::isEqual(len2_y, T(1), eps_len) || !math::isEqual(len2_z, T(1), eps_len))
        return false;

    if (!math::isZero(x.dot(y), eps) || !math::isZero(y.dot(z), eps) || !math::isZero(z.dot(x), eps))
        return false;

    if (!math::isEqual(x.cross(y).dot(z), T(1), eps))
        return false;

    return true;
}

#undef TMPL_PREFIX

template class VN_MATH_API Matrix4x4<float, ColMajor>;
template class VN_MATH_API Matrix4x4<double, ColMajor>;
template class VN_MATH_API Matrix4x4<float, RowMajor>;
template class VN_MATH_API Matrix4x4<double, RowMajor>;

VN_MATH_NS_END
