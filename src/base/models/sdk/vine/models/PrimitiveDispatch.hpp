#pragma once

#include <vine/models/models_global.hpp>

#include <vine/math/Math.hpp>
#include <vine/math/Types.hpp>

#include <vine/models/Box.hpp>
#include <vine/models/Cone.hpp>
#include <vine/models/Cylinder.hpp>
#include <vine/models/Ellipsoid.hpp>
#include <vine/models/Primitive.hpp>
#include <vine/models/Sphere.hpp>

VN_MODELS_NS_BEGIN

namespace detail {

/**
 * @brief Calls @p visitor with @p primitive as a @p T, when that is what it is.
 *
 * @details
 * - The tag says which class a primitive CLAIMS to be; the cast is what makes the claim true. A subclass can hand
 *   the base a tag it is not (nothing refuses that at compile time), so the cast is checked instead of assumed: the
 *   visitor is not called and the answer is false.
 *
 * @tparam T The concrete primitive the enclosing case names.
 * @tparam Visitor Callable taking `const T&`.
 * @param primitive The primitive the case selected.
 * @param visitor The callable to call with the concrete primitive.
 * @return `true` when the primitive is a @p T, so the visitor was called.
 */
template <class T, class Visitor>
bool visitAs(const Primitive& primitive, Visitor&& visitor)
{
    if (const T* concrete = vn::obj_cast<T>(&primitive)) {
        visitor(*concrete);
        return true;
    }
    return false;
}

} // namespace detail

/**
 * @brief Calls @p visitor with the concrete subclass @p primitive is.
 *
 * @details
 * - The five subclasses are a closed set, so a consumer that must answer per kind gets the concrete type without a
 *   `dynamic_cast` of its own and without a `default:` branch that silently skips a new kind.
 * - The tag checked here and the cast that follows agree by construction: every subclass hands its own tag to the
 *   base. A primitive that reports a tag it is not is refused rather than cast, so the visitor can rely on the type
 *   it is handed.
 *
 * @tparam Visitor Callable taking `const Box&`, `const Sphere&`, `const Cylinder&`, `const Cone&` or `const Ellipsoid&`.
 * @param primitive The primitive to visit.
 * @param visitor The callable to call with the concrete primitive.
 * @return `true` when the visitor was called; `false` when the tag is not one of the five, or when the object is not
 *         the class its tag names.
 */
template <class Visitor>
bool visitPrimitive(const Primitive& primitive, Visitor&& visitor)
{
    switch (primitive.shapeType()) {
    case ShapeType::Box: return detail::visitAs<Box>(primitive, visitor);
    case ShapeType::Sphere: return detail::visitAs<Sphere>(primitive, visitor);
    case ShapeType::Cylinder: return detail::visitAs<Cylinder>(primitive, visitor);
    case ShapeType::Cone: return detail::visitAs<Cone>(primitive, visitor);
    case ShapeType::Ellipsoid: return detail::visitAs<Ellipsoid>(primitive, visitor);
    default: return false;
    }
}

VN_MODELS_NS_END
