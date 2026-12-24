#include <vine/math/Matrix4x4.hpp>

#include <vine/math/Math.hpp>
#include <vine/math/Vector3.hpp>

#include "MatrixInverse.hpp"

VN_MATH_NS_BEGIN

#define TMPL_PREFIX template <typename T, typename Order>

TMPL_PREFIX bool Matrix4x4<T, Order>::invert()
{
    return detail::invertMatrix4x4(*this);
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
