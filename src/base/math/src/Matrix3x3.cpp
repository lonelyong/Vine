#include <vine/math/Matrix3x3.hpp>

#include "MatrixInverse.hpp"

VN_MATH_NS_BEGIN

#define TMPL_PREFIX template <typename T, typename Order>

TMPL_PREFIX bool Matrix3x3<T, Order>::invert()
{
    return detail::invertMatrix3x3(*this);
}

#undef TMPL_PREFIX

template class VN_MATH_API Matrix3x3<float, ColMajor>;
template class VN_MATH_API Matrix3x3<double, ColMajor>;
template class VN_MATH_API Matrix3x3<float, RowMajor>;
template class VN_MATH_API Matrix3x3<double, RowMajor>;

VN_MATH_NS_END
