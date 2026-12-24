#pragma once

#include "math_global.hpp"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <limits>

#include "Math.hpp"
#include "Vector3.hpp"

VN_MATH_NS_BEGIN
template <typename T>
class Vector3;

/**
 * @brief A class representing a vector in 4D space
 * @tparam T Only accepts float double and integers(include boolean)
 */
template <typename T>
class Vector4 {
  public:
    using value_type = T;

  public:
    /**
     * @brief Construct a zero vector.
     */
    constexpr Vector4()
      : x(T())
      , y(T())
      , z(T())
      , w(T())
    {}

    /**
     * @brief Construct a 4D vector from a 3D vector and w component.
     * @param vec3 Source 3D vector.
     * @param ww W component.
     */
    constexpr Vector4(const Vector3<T>& vec3, T ww = 1.0)
      : x(vec3.x)
      , y(vec3.y)
      , z(vec3.z)
      , w(ww)
    {}

    /**
     * @brief Construct a vector from components.
     * @param xx X component.
     * @param yy Y component.
     * @param zz Z component.
     * @param ww W component.
     */
    constexpr Vector4(T xx, T yy, T zz, T ww)
      : x(xx)
      , y(yy)
      , z(zz)
      , w(ww)
    {}

  public:
    /**
     * @brief Set x/y/z from a 3D vector.
     * @param vec3 Source 3D vector.
     */
    constexpr void set(const Vector3<T>& vec3)
    {
        x = vec3.x;
        y = vec3.y;
        z = vec3.z;
    }

    /**
     * @brief Set x/y/z from a 3D vector and w explicitly.
     * @param vec3 Source 3D vector.
     * @param ww W component.
     */
    constexpr void set(const Vector3<T>& vec3, T ww)
    {
        x = vec3.x;
        y = vec3.y;
        z = vec3.z;
        w = ww;
    }

    /**
     * @brief Set all components.
     * @param xx X component.
     * @param yy Y component.
     * @param zz Z component.
     * @param ww W component.
     */
    constexpr void set(T xx, T yy, T zz, T ww)
    {
        x = xx;
        y = yy;
        z = zz;
        w = ww;
    }

    /**
     * @brief Output all components.
     * @param xx Output X component.
     * @param yy Output Y component.
     * @param zz Output Z component.
     * @param ww Output W component.
     */
    constexpr void get(T& xx, T& yy, T& zz, T& ww) const
    {
        xx = x;
        yy = y;
        zz = z;
        ww = w;
    }

    /**
     * @brief View this vector as a 3D vector without copying.
     * @return Const reference to x/y/z part.
     */
    constexpr const Vector3<T>& asVector3() const
    {
        return reinterpret_cast<const Vector3<T>&>(*this);
    }

    /**
     * @brief Dot product.
     *        only for real types (floating point and integers) not boolean.
     *        for integer types, overflow is possible.
     * @param other Right-hand vector.
     * @return Dot product value.
     */

    constexpr T dot(const Vector4<T>& other) const requires(Real<T>)
    {
        return static_cast<T>(x * other.x + y * other.y + z * other.z + w * other.w);
    }

    /**
     * @brief Compute squared vector length.
     * @return Squared length value.
     */
    constexpr TypeF<T> length2() const requires(Real<T>)
    {
        return safeLengthSquared(x, y, z, w);
    }

    /**
     * @brief Length of the vector.
     *        only for real types (floating point and integers) not boolean.
     * @return Vector length.
     */
    constexpr TypeF<T> length() const requires(Real<T>)
    {
        return safeLength(x, y, z, w);
    }

    /**
     * @brief Compute angle to another vector.
     *
     * Uses the normalized-vector identity angle = 2 * atan2(|u - v|, |u + v|), which avoids acos precision loss near
     * 0/π and the overflow/cancellation of the squared-norm formula. A zero vector yields angle 0.
     *
     * @param other Right-hand vector.
     * @return Angle in radians in [0, π], or 0 when either vector is zero.
     */
    constexpr TypeF<T> angleTo(const Vector4<T>& other) const requires(Real<T>)
    {
        using ft = TypeF<T>;

        Vector4<ft> self(static_cast<ft>(x), static_cast<ft>(y), static_cast<ft>(z), static_cast<ft>(w));
        Vector4<ft> target(static_cast<ft>(other.x), static_cast<ft>(other.y), static_cast<ft>(other.z), static_cast<ft>(other.w));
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
     * When the vector is exactly zero, it is set to (0, 0, 0, 0) to avoid
     * division by zero, and the returned length is 0. A non-finite
     * component sets every component to quiet NaN and returns NaN.
     *
     * This operation is enabled only for floating-point types.
     *
     * @return The original vector length before normalization.
     */
    constexpr T normalize() requires(FP<T>)
    {
        const T sum = x * x + y * y + z * z + w * w;
        if (math::isFinite(sum) && sum >= std::numeric_limits<T>::min()) {
            const T len = std::sqrt(sum);
            const T inv = T(1) / len;
            x           = x * inv;
            y           = y * inv;
            z           = z * inv;
            w           = w * inv;
            return len;
        }

        if (!math::isFinite(x) || !math::isFinite(y) || !math::isFinite(z) || !math::isFinite(w)) {
            const T nan = std::numeric_limits<T>::quiet_NaN();
            x           = nan;
            y           = nan;
            z           = nan;
            w           = nan;
            return nan;
        }

        const T ax    = std::abs(x);
        const T ay    = std::abs(y);
        const T az    = std::abs(z);
        const T aw    = std::abs(w);
        const T scale = (std::max)((std::max)(ax, ay), (std::max)(az, aw));
        if (scale == T(0)) {
            x = T(0);
            y = T(0);
            z = T(0);
            w = T(0);
            return T(0);
        }

        const T sx   = x / scale;
        const T sy   = y / scale;
        const T sz   = z / scale;
        const T sw   = w / scale;
        const T norm = std::sqrt(sx * sx + sy * sy + sz * sz + sw * sw);
        const T inv  = T(1) / norm;
        x            = sx * inv;
        y            = sy * inv;
        z            = sz * inv;
        w            = sw * inv;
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
    constexpr Vector4<T> normalized() const requires(FP<T>)
    {
        Vector4<T> result = *this;
        result.normalize();
        return result;
    }

    /**
     * @brief Check whether all components are zero.
     * @return True when x/y/z/w are exactly zero.
     */
    constexpr bool isZero() const
    {
        return x == T() && y == T() && z == T() && w == T();
    }

    /**
     * @brief Check whether all components are near zero.
     * @param eps Tolerance used for comparison.
     * @return True when all components are within tolerance of zero.
     */
    constexpr bool isZero(T eps) const requires(Real<T>)
    {
        return math::isZero<T>(x, eps) && math::isZero<T>(y, eps) && math::isZero<T>(z, eps) && math::isZero<T>(w, eps);
    }

    /**
     * @brief Check whether all components are finite.
     * @return True when x, y, z and w are finite (not NaN or ±Inf).
     */
    constexpr bool isFinite() const requires(Real<T>)
    {
        return math::isFinite(x) && math::isFinite(y) && math::isFinite(z) && math::isFinite(w);
    }

    /**
     * @brief Compare with another vector using exact equality.
     * @param other Vector to compare.
     * @return True when components are equal.
     */
    constexpr bool isEqual(const Vector4<T>& other) const
    {
        return x == other.x && y == other.y && z == other.z && w == other.w;
    }

    /**
     * @brief Compare with another vector using tolerance.
     * @param other Vector to compare.
     * @param eps Tolerance used for comparison.
     * @return True when components are equal within tolerance.
     */
    constexpr bool isEqual(const Vector4<T>& other, T eps) const requires(Real<T>)
    {
        return math::isEqual<T>(x, other.x, eps) && math::isEqual<T>(y, other.y, eps) && math::isEqual<T>(z, other.z, eps) && math::isEqual<T>(w, other.w, eps);
    }

  public:
    /**
     * @brief Equality operator.
     * @param right Right-hand vector.
     * @return True when vectors are equal.
     */
    constexpr bool operator==(const Vector4<T>& right) const
    {
        return x == right.x && y == right.y && z == right.z && w == right.w;
    }

    /**
     * @brief Inequality operator.
     * @param right Right-hand vector.
     * @return True when vectors are not equal.
     */
    constexpr bool operator!=(const Vector4<T>& right) const
    {
        return !(*this == right);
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
    constexpr Vector4<T> operator+(const Vector4<T>& right) const
    {
        return Vector4<T>(arithmeticAdd(x, right.x), arithmeticAdd(y, right.y), arithmeticAdd(z, right.z), arithmeticAdd(w, right.w));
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
    constexpr Vector4<T> operator-(const Vector4<T>& right) const
    {
        return Vector4<T>(arithmeticSub(x, right.x), arithmeticSub(y, right.y), arithmeticSub(z, right.z), arithmeticSub(w, right.w));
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
    constexpr Vector4<T> operator*(T scale) const
    {
        return Vector4<T>(arithmeticMultiply(x, scale), arithmeticMultiply(y, scale), arithmeticMultiply(z, scale), arithmeticMultiply(w, scale));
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
    constexpr Vector4<T> operator/(T scale) const
    {
        return Vector4<T>(arithmeticDivision(x, scale), arithmeticDivision(y, scale), arithmeticDivision(z, scale), arithmeticDivision(w, scale));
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
    constexpr Vector4<T>& operator+=(const Vector4<T>& right)
    {
        x = arithmeticAdd(x, right.x);
        y = arithmeticAdd(y, right.y);
        z = arithmeticAdd(z, right.z);
        w = arithmeticAdd(w, right.w);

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
    constexpr Vector4<T>& operator-=(const Vector4<T>& right)
    {
        x = arithmeticSub(x, right.x);
        y = arithmeticSub(y, right.y);
        z = arithmeticSub(z, right.z);
        w = arithmeticSub(w, right.w);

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
    constexpr Vector4<T>& operator*=(T scale)
    {
        x = arithmeticMultiply(x, scale);
        y = arithmeticMultiply(y, scale);
        z = arithmeticMultiply(z, scale);
        w = arithmeticMultiply(w, scale);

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
    constexpr Vector4<T>& operator/=(T scale)
    {
        x = arithmeticDivision(x, scale);
        y = arithmeticDivision(y, scale);
        z = arithmeticDivision(z, scale);
        w = arithmeticDivision(w, scale);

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
    constexpr Vector4<T> operator-() const
    {
        return Vector4<T>(arithmeticNagate(x), arithmeticNagate(y), arithmeticNagate(z), arithmeticNagate(w));
    }

    /**
     * @brief Dot product.
     * @param other Right-hand vector.
     * @return Dot product value.
     */
    constexpr T operator*(const Vector4<T>& other) const requires(Real<T>)
    {
        return dot(other);
    }

    /**
     * @brief Access component by index.
     * @param index Component index in [0, 3].
     * @return Mutable component reference.
     */
    constexpr T& operator[](size_t index)
    {
        assert(index < 4);
        return data[index];
    }

    /**
     * @brief Access component by index.
     * @param index Component index in [0, 3].
     * @return Const component reference.
     */
    constexpr const T& operator[](size_t index) const
    {
        assert(index < 4);
        return data[index];
    }

  public:
    /**
     * @brief Unit vector along the X axis (1, 0, 0, 0).
     */
    static constexpr Vector4<T> unitX()
    {
        return Vector4<T>(T(1), T(0), T(0), T(0));
    }

    /**
     * @brief Unit vector along the Y axis (0, 1, 0, 0).
     */
    static constexpr Vector4<T> unitY()
    {
        return Vector4<T>(T(0), T(1), T(0), T(0));
    }

    /**
     * @brief Unit vector along the Z axis (0, 0, 1, 0).
     */
    static constexpr Vector4<T> unitZ()
    {
        return Vector4<T>(T(0), T(0), T(1), T(0));
    }

    /**
     * @brief Unit vector along the W axis (0, 0, 0, 1).
     */
    static constexpr Vector4<T> unitW()
    {
        return Vector4<T>(T(0), T(0), T(0), T(1));
    }

    /**
     * @brief Zero vector (0, 0, 0, 0).
     */
    static constexpr Vector4<T> zero()
    {
        return Vector4<T>(T(0), T(0), T(0), T(0));
    }

  public:
    union
    {
        struct {
            T x, y, z, w;
        };

        T data[4];
    };
};

using Vec4b    = Vector4<bool>;
using Vec4i8   = Vector4<int8_t>;
using Vec4ui8  = Vector4<uint8_t>;
using Vec4i16  = Vector4<int16_t>;
using Vec4ui16 = Vector4<uint16_t>;
using Vec4i32  = Vector4<int32_t>;
using Vec4ui32 = Vector4<uint32_t>;
using Vec4i64  = Vector4<int64_t>;
using Vec4ui64 = Vector4<uint64_t>;
using Vec4i    = Vec4i32;
using Vec4ui   = Vec4ui32;
using Vec4f    = Vector4<float>;
using Vec4d    = Vector4<double>;

VN_MATH_NS_END
