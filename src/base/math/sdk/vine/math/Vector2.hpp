#pragma once

#include "math_global.hpp"

#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

#include "Math.hpp"

VN_MATH_NS_BEGIN
template <typename T>
class Point2;

/**
 * @brief A class representing a vector in 2D space
 * @tparam T Only accepts float double and integers(include boolean)
 */
template <typename T>
class Vector2 {
  public:
    using value_type = T;

  public:
    /**
     * @brief Construct a zero vector.
     */
    constexpr Vector2()
      : x(T())
      , y(T())
    {}

    /**
     * @brief Construct a vector from coordinates.
     * @param xx X component.
     * @param yy Y component.
     */
    constexpr Vector2(T xx, T yy)
      : x(xx)
      , y(yy)
    {}

  public:
    /**
     * @brief Set vector components.
     * @param xx X component.
     * @param yy Y component.
     */
    constexpr void set(T xx, T yy)
    {
        x = xx;
        y = yy;
    }

    /**
     * @brief Output vector components.
     * @param xx Output X component.
     * @param yy Output Y component.
     */
    constexpr void get(T& xx, T& yy) const
    {
        xx = x;
        yy = y;
    }

    /**
     * @brief View this vector as a point without copying.
     * @return Const reference to the same memory as a point.
     */
    constexpr const Point2<T>& asPoint() const
    {
        return reinterpret_cast<const Point2<T>&>(*this);
    }

    /**
     * @brief Dot product.
     *        only for real types (floating point and integers) not boolean.
     *        for integer types, overflow is possible.
     * @param other Right-hand vector.
     * @return Dot product value.
     */
    T dot(const Vector2<T>& other) const requires(Real<T>)
    {
        return static_cast<T>(x * other.x + y * other.y);
    }

    /**
     * @brief Cross product (in 2D, it is a scalar).
     *        only for real types (floating point and integers) not boolean.
     *        for integer types, overflow is possible.
     * @param other Right-hand vector.
     * @return Signed scalar cross product.
     */
    T cross(const Vector2<T>& other) const requires(Real<T>)
    {
        return static_cast<T>(x * other.y - y * other.x);
    }

    /**
     * @brief Length squared of the vector.
     *        only for real types (floating point and integers) not boolean.
     *        for integer types, overflow is possible.
     * @return Squared vector length.
     */
    constexpr TypeF<T> length2() const requires(Real<T>)
    {
        return safeLengthSquared(x, y);
    }

    /**
     * @brief Length of the vector.
     *        only for real types (floating point and integers) not boolean.
     * @return Vector length.
     */
    constexpr TypeF<T> length() const requires(Real<T>)
    {
        return safeLength(x, y);
    }

    /**
     * @brief Calculate the angle between this vector and another vector.
     *
     * Uses the normalized-vector identity angle = 2 * atan2(|u - v|, |u + v|), which stays accurate near 0 and π
     * and works for integer inputs through the floating-point return type. A zero vector yields angle 0.
     *
     * @param other The other vector.
     * @return Angle in radians in [0, π], or 0 when either vector is zero.
     */
    constexpr TypeF<T> angleTo(const Vector2<T>& other) const requires(Real<T>)
    {
        using ft = TypeF<T>;

        Vector2<ft> self(static_cast<ft>(x), static_cast<ft>(y));
        Vector2<ft> target(static_cast<ft>(other.x), static_cast<ft>(other.y));
        if (self.isZero() || target.isZero())
            return ft(0);

        self.normalize();
        target.normalize();
        return ft(2) * std::atan2((self - target).length(), (self + target).length());
    }

    /**
     * @brief Normalizes the vector to unit length in-place.
     *
     * Normalization divides each component by the vector's length:
     *
     *     v̂ = v / |v|
     *
     * After normalization, the vector satisfies |v̂| = 1 (within
     * floating-point precision), preserving its original direction.
     *
     * When the vector is exactly zero, it is set to (0, 0) to avoid
     * division by zero, and the returned length is 0. A non-finite
     * component sets both components to quiet NaN and returns NaN.
     *
     * This operation is enabled only for floating-point types.
     *
     * @return The original vector length before normalization.
     */
    constexpr T normalize() requires(FP<T>)
    {
        const T sum = x * x + y * y;
        if (math::isFinite(sum) && sum >= std::numeric_limits<T>::min()) {
            const T len = std::sqrt(sum);
            const T inv = T(1) / len;
            x           = x * inv;
            y           = y * inv;
            return len;
        }

        if (!math::isFinite(x) || !math::isFinite(y)) {
            const T nan = std::numeric_limits<T>::quiet_NaN();
            x           = nan;
            y           = nan;
            return nan;
        }

        const T ax    = std::abs(x);
        const T ay    = std::abs(y);
        const T scale = (ax > ay) ? ax : ay;
        if (scale == T(0)) {
            x = T(0);
            y = T(0);
            return T(0);
        }

        const T sx   = x / scale;
        const T sy   = y / scale;
        const T norm = std::sqrt(sx * sx + sy * sy);
        const T inv  = T(1) / norm;
        x            = sx * inv;
        y            = sy * inv;
        return scale * norm;
    }

    /**
     * @brief Returns a normalized copy of the vector.
     *
     * This is equivalent to calling normalize() on a copy of the vector.
     * The original vector remains unchanged.
     *
     * This operation is enabled only for floating-point types.
     *
     * @return A new vector with unit length in the same direction.
     */
    constexpr Vector2<T> normalized() const requires(FP<T>)
    {
        Vector2<T> result = *this;
        result.normalize();
        return result;
    }

    /**
     * @brief Check whether all components are zero.
     * @return True when x and y are exactly zero.
     */
    constexpr bool isZero() const
    {
        return x == T(0) && y == T(0);
    }

    /**
     * @brief Check whether all components are near zero.
     * @param eps Tolerance used for comparison.
     * @return True when both components are within tolerance of zero.
     */
    constexpr bool isZero(T eps) const requires(Real<T>)
    {
        return math::isZero<T>(x, eps) && math::isZero<T>(y, eps);
    }

    /**
     * @brief Check whether both components are finite.
     * @return True when x and y are finite (not NaN or ±Inf).
     */
    constexpr bool isFinite() const requires(Real<T>)
    {
        return math::isFinite(x) && math::isFinite(y);
    }

    /**
     * @brief Compare with another vector using exact equality.
     * @param other Vector to compare.
     * @return True when components are equal.
     */
    constexpr bool isEqual(const Vector2<T>& other) const
    {
        return x == other.x && y == other.y;
    }

    /**
     * @brief Compare with another vector using tolerance.
     * @param other Vector to compare.
     * @param eps Tolerance used for comparison.
     * @return True when components are equal within tolerance.
     */
    constexpr bool isEqual(const Vector2<T>& other, T eps) const requires(Real<T>)
    {
        return math::isEqual<T>(x, other.x, eps) && math::isEqual<T>(y, other.y, eps);
    }

  public:
    /**
     * @brief Equality operator.
     * @param right Right-hand vector.
     * @return True when vectors are equal.
     */
    constexpr bool operator==(const Vector2<T>& right) const
    {
        return x == right.x && y == right.y;
    }

    /**
     * @brief Inequality operator.
     * @param right Right-hand vector.
     * @return True when vectors are not equal.
     */
    constexpr bool operator!=(const Vector2<T>& right) const
    {
        return x != right.x || y != right.y;
    }

    /**
     * @brief Vector addition.
     *
     * - For boolean type: `+` treated as logical OR.
     * - For other types: normal addition.
     *
     * @param right Right-hand vector.
     * @return Sum vector.
     */
    constexpr Vector2<T> operator+(const Vector2<T>& right) const
    {
        return Vector2<T>(arithmeticAdd(x, right.x), arithmeticAdd(y, right.y));
    }

    /**
     * @brief Vector subtraction.
     *
     * - For boolean type: `-` treated as left AND (NOT right).
     * - For other types: normal subtraction.
     *
     * @param right Right-hand vector.
     * @return Difference vector.
     */
    constexpr Vector2<T> operator-(const Vector2<T>& right) const
    {
        return Vector2<T>(arithmeticSub(x, right.x), arithmeticSub(y, right.y));
    }

    /**
     * @brief Scale this vector.
     *
     * - For boolean type: `*` treated as logical AND.
     * - For other types: normal multiplication.
     *
     * @param scale Scalar multiplier.
     * @return Scaled vector.
     */
    constexpr Vector2<T> operator*(T scale) const
    {
        Vector2<T> v;

        v.x = arithmeticMultiply(x, scale);
        v.y = arithmeticMultiply(y, scale);

        return v;
    }

    /**
     * @brief Divide this vector by a scalar.
     *
     * - For boolean type: `/` treated as logical AND.
     * - For other types: normal division.
     *
     * @param scale Scalar divisor.
     * @return Scaled vector.
     */
    constexpr Vector2<T> operator/(T scale) const
    {
        Vector2<T> v;

        v.x = arithmeticDivision(x, scale);
        v.y = arithmeticDivision(y, scale);

        return v;
    }

    /**
     * @brief Add another vector in-place.
     *
     * - For boolean type: `+` treated as logical OR.
     * - For other types: normal addition.
     *
     * @param right Right-hand vector.
     * @return Reference to this vector.
     */
    constexpr Vector2<T>& operator+=(const Vector2<T>& right)
    {
        x = arithmeticAdd(x, right.x);
        y = arithmeticAdd(y, right.y);

        return *this;
    }

    /**
     * @brief Subtract another vector in-place.
     *
     * - For boolean type: `-` treated as left AND (NOT right).
     * - For other types: normal subtraction.
     *
     * @param right Right-hand vector.
     * @return Reference to this vector.
     */
    constexpr Vector2<T>& operator-=(const Vector2<T>& right)
    {
        x = arithmeticSub(x, right.x);
        y = arithmeticSub(y, right.y);

        return *this;
    }

    /**
     * @brief Multiply by scalar in-place.
     *
     * - For boolean type: `*` treated as logical AND.
     * - For other types: normal multiplication.
     *
     * @param scale Scalar multiplier.
     * @return Reference to this vector.
     */
    constexpr Vector2<T>& operator*=(T scale)
    {
        x = arithmeticMultiply(x, scale);
        y = arithmeticMultiply(y, scale);

        return *this;
    }

    /**
     * @brief Divide by scalar in-place.
     *
     * - For boolean type: `/` treated as logical AND.
     * - For other types: normal division.
     *
     * @param scale Scalar divisor.
     * @return Reference to this vector.
     */
    constexpr Vector2<T>& operator/=(T scale)
    {
        x = arithmeticDivision(x, scale);
        y = arithmeticDivision(y, scale);

        return *this;
    }

    /**
     * @brief Unary negation.
     *
     * - For boolean type: `-` treated as logical NOT.
     * - For other types: normal negation.
     *
     * @return Vector with negated components.
     */
    constexpr Vector2<T> operator-() const
    {
        return Vector2<T>(arithmeticNagate(x), arithmeticNagate(y));
    }

    /**
     * @brief Dot product.
     * @param other Right-hand vector.
     * @return Dot product value.
     */
    constexpr T operator*(const Vector2<T>& other) const requires(Real<T>)
    {
        return dot(other);
    }

    /**
     * @brief Cross product.
     * @param other Right-hand vector.
     * @return Signed scalar cross product.
     */
    constexpr T operator^(const Vector2<T>& other) const requires(Real<T>)
    {
        return cross(other);
    }

    /**
     * @brief Access component by index.
     * @param index Component index (0 for x, 1 for y).
     * @return Mutable component reference.
     */
    constexpr T& operator[](size_t index)
    {
        assert(index < 2);
        return data[index];
    }

    /**
     * @brief Access component by index.
     * @param index Component index (0 for x, 1 for y).
     * @return Const component reference.
     */
    constexpr const T& operator[](size_t index) const
    {
        assert(index < 2);
        return data[index];
    }

  public:
    /**
     * @brief Unit vector along the X axis (1, 0).
     */
    static constexpr Vector2<T> unitX()
    {
        return Vector2<T>(T(1), T(0));
    }

    /**
     * @brief Unit vector along the Y axis (0, 1).
     */
    static constexpr Vector2<T> unitY()
    {
        return Vector2<T>(T(0), T(1));
    }

    /**
     * @brief Zero vector (0, 0).
     */
    static constexpr Vector2<T> zero()
    {
        return Vector2<T>(T(0), T(0));
    }

  public:
    union
    {
        struct {
            T x, y;
        };

        T data[2];
    };
};

using Vec2b    = Vector2<bool>;
using Vec2i8   = Vector2<int8_t>;
using Vec2ui8  = Vector2<uint8_t>;
using Vec2i16  = Vector2<int16_t>;
using Vec2ui16 = Vector2<uint16_t>;
using Vec2i32  = Vector2<int32_t>;
using Vec2ui32 = Vector2<uint32_t>;
using Vec2i64  = Vector2<int64_t>;
using Vec2ui64 = Vector2<uint64_t>;
using Vec2i    = Vec2i32;
using Vec2ui   = Vec2ui32;
using Vec2f    = Vector2<float>;
using Vec2d    = Vector2<double>;

VN_MATH_NS_END
