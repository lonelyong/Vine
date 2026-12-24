#pragma once

#include "math_global.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <limits>

#include "Math.hpp"
#include "Vector3.hpp"
#include "Vector4.hpp"

VN_MATH_NS_BEGIN

template <typename T>
class Point3;

/**
 * @brief Quaternion for 3D rotations, stored as (x, y, z, w) = (v, s).
 *
 * Convention: identity quaternion is (0, 0, 0, 1). Rotation of a vector
 * v is computed as q * v * q⁻¹ where q is a unit quaternion.
 *
 * Components:
 * - x, y, z: imaginary (vector) part.
 * - w: real (scalar) part.
 *
 * @tparam T Only accepts float and double.
 */
template <FP T>
class Quaternion {
  public:
    using value_type = T;

  public:
    /**
     * @brief Construct a identity quaternion.
     */
    constexpr Quaternion()
      : x(T())
      , y(T())
      , z(T())
      , w(T(1))
    {}

    /**
     * @brief Construct quaternion from components.
     * @param x X component.
     * @param y Y component.
     * @param z Z component.
     * @param w W component.
     */
    constexpr Quaternion(T x, T y, T z, T w)
      : x(x)
      , y(y)
      , z(z)
      , w(w)
    {}

    /**
     * @brief Construct a unit quaternion from axis-angle rotation.
     *
     * q = (sin(θ/2)·axis_x, sin(θ/2)·axis_y, sin(θ/2)·axis_z, cos(θ/2)).
     *
     * @param angle Rotation angle θ in radians.
     * @param axis  Rotation axis (normalized internally, any non-zero vector is safe).
     */
    Quaternion(T angle, const Vector3<T>& axis)
    {
        makeRotate(angle, axis);
    }

    /**
     * @brief Construct a unit quaternion that rotates from one direction to another.
     *
     * Computes the shortest-arc rotation between two unit vectors.
     *
     * @param from Source direction (normalized internally, any non-zero vector is safe).
     * @param to   Target direction (normalized internally, any non-zero vector is safe).
     */
    Quaternion(const Vector3<T>& from, const Vector3<T>& to)
    {
        makeRotate(from, to);
    }

  public:
    /**
     * @brief Convert quaternion to 4D vector.
     * @return Vector containing x/y/z/w.
     */
    constexpr Vector4<T> toVector() const
    {
        return Vector4<T>(x, y, z, w);
    }

    /**
     * @brief View quaternion as a 4D vector without copying.
     * @return Const reference to same memory as vector.
     */
    constexpr const Vector4<T>& asVector() const
    {
        static_assert(sizeof(Quaternion<T>) == sizeof(Vector4<T>));
        static_assert(std::is_standard_layout_v<Quaternion<T>>);
        static_assert(std::is_standard_layout_v<Vector4<T>>);

        return reinterpret_cast<const Vector4<T>&>(*this);
    }

    /**
     * @brief Check whether this quaternion is the +identity quaternion (0, 0, 0, 1).
     *
     * @note The negated quaternion (0, 0, 0, -1) represents the same rotation but is not component-identical.
     *
     * @param eps Tolerance used for comparison.
     */
    constexpr bool isIdentity(T eps = EPS<T>()) const
    {
        return math::isZero(x, eps) && math::isZero(y, eps) && math::isZero(z, eps) && math::isEqual(w, T(1), eps);
    }

    /**
     * @brief Check whether all quaternion components are finite.
     *
     * This tests numeric finiteness only; it does not require unit length.
     * @return True when x, y, z and w are finite (not NaN or ±Inf).
     */
    constexpr bool isFinite() const requires(Real<T>)
    {
        return math::isFinite(x) && math::isFinite(y) && math::isFinite(z) && math::isFinite(w);
    }

    /**
     * @brief Check whether this quaternion has unit length within @p eps.
     *
     * Compares the squared norm directly: | |q|² − 1 | <= eps. Non-finite components are never unit.
     * @param eps Tolerance on the squared-norm deviation from 1.
     * @return True when the quaternion represents a unit (or near-unit) rotation.
     */
    constexpr bool isUnit(T eps = EPS<T>()) const
    {
        const T norm2 = length2();
        return math::isFinite(norm2) && std::abs(norm2 - T(1)) <= eps;
    }

    /**
     * @brief Compute quaternion length.
     * @return Euclidean length.
     */
    constexpr T length() const
    {
        return safeLength(x, y, z, w);
    }

    /**
     * @brief Compute squared quaternion length.
     * @return Squared length.
     */
    constexpr T length2() const
    {
        return safeLengthSquared(x, y, z, w);
    }

    /**
     * @brief Compute the conjugate: q* = (-x, -y, -z, w).
     *
     * For a unit quaternion, the conjugate equals the inverse.
     *
     * @return Conjugated quaternion.
     */
    constexpr Quaternion<T> conj() const
    {
        return Quaternion<T>(-x, -y, -z, w);
    }

    /**
     * @brief Invert this quaternion in place: q⁻¹ = conj(q) / |q|².
     *
     * For a unit quaternion, this is equivalent to conjugation. Finite components are scaled by the largest
     * magnitude before forming the norm when the direct norm is not finite/normal, so tiny and huge quaternions
     * do not underflow or overflow |q|². A non-finite component sets every component to quiet NaN.
     *
     * @note For a zero-length quaternion (|q| = 0), the quaternion is left unchanged.
     */
    constexpr void invert()
    {
        // q⁻¹ = conj(q) / |q|²
        const T len2 = x * x + y * y + z * z + w * w;
        if (math::isFinite(len2) && len2 >= std::numeric_limits<T>::min()) {
            const T rcp = T(1) / len2;
            x           = -x * rcp;
            y           = -y * rcp;
            z           = -z * rcp;
            w           = w * rcp;
            return;
        }

        if (!math::isFinite(x) || !math::isFinite(y) || !math::isFinite(z) || !math::isFinite(w)) {
            const T nan = std::numeric_limits<T>::quiet_NaN();
            x           = nan;
            y           = nan;
            z           = nan;
            w           = nan;
            return;
        }

        const T scale = (std::max)((std::max)(std::abs(x), std::abs(y)), (std::max)(std::abs(z), std::abs(w)));
        if (scale == T(0))
            return;

        const T sx  = x / scale;
        const T sy  = y / scale;
        const T sz  = z / scale;
        const T sw  = w / scale;
        const T rcp = (T(1) / scale) / (sx * sx + sy * sy + sz * sz + sw * sw);
        x           = -sx * rcp;
        y           = -sy * rcp;
        z           = -sz * rcp;
        w           = sw * rcp;
    }

    /**
     * @brief Return an inverted copy without modifying the original quaternion.
     *
     * For a zero-length quaternion, returns the identity (0, 0, 0, 1). A non-finite component is preserved as
     * a NaN quaternion (not replaced with the identity).
     *
     * @return Inverted quaternion.
     */
    constexpr Quaternion<T> inverted() const
    {
        Quaternion<T> result = *this;
        result.invert();
        if (result.x == T(0) && result.y == T(0) && result.z == T(0) && result.w == T(0))
            return Quaternion<T>(T(0), T(0), T(0), T(1));
        return result;
    }

    /**
     * @brief Normalise this quaternion in place to unit length.
     *
     * Sums squares directly when that is finite and normal; otherwise scales by the largest component before the
     * square root, so huge and tiny finite quaternions do not overflow or underflow. A zero-length quaternion is
     * left unchanged; a non-finite component sets every component to quiet NaN.
     */
    constexpr void normalize()
    {
        const T sum = x * x + y * y + z * z + w * w;
        if (math::isFinite(sum) && sum >= std::numeric_limits<T>::min()) {
            const T len = std::sqrt(sum);
            const T inv = T(1) / len;
            x           = x * inv;
            y           = y * inv;
            z           = z * inv;
            w           = w * inv;
            return;
        }

        if (!math::isFinite(x) || !math::isFinite(y) || !math::isFinite(z) || !math::isFinite(w)) {
            const T nan = std::numeric_limits<T>::quiet_NaN();
            x           = nan;
            y           = nan;
            z           = nan;
            w           = nan;
            return;
        }

        const T scale = (std::max)((std::max)(std::abs(x), std::abs(y)), (std::max)(std::abs(z), std::abs(w)));
        if (scale == T(0))
            return;

        const T sx  = x / scale;
        const T sy  = y / scale;
        const T sz  = z / scale;
        const T sw  = w / scale;
        const T inv = T(1) / std::sqrt(sx * sx + sy * sy + sz * sz + sw * sw);
        x           = sx * inv;
        y           = sy * inv;
        z           = sz * inv;
        w           = sw * inv;
    }

    /**
     * @brief Return a normalised copy of this quaternion.
     *
     * For a zero-length quaternion, returns the identity (0, 0, 0, 1). A non-finite component is preserved as a
     * NaN quaternion (not replaced with the identity).
     *
     * @return Normalised unit quaternion.
     */
    constexpr Quaternion<T> normalized() const
    {
        Quaternion<T> result = *this;
        result.normalize();
        if (result.x == T(0) && result.y == T(0) && result.z == T(0) && result.w == T(0))
            return Quaternion<T>(T(0), T(0), T(0), T(1));
        return result;
    }

    /**
     * @brief Set this quaternion from axis-angle: q = (sin(θ/2)·axis, cos(θ/2)).
     *
     * @details
     * - The axis is normalized internally; only its direction matters.
     * - A zero angle or zero axis sets the identity quaternion.
     * - Non-finite inputs propagate through the components.
     *
     * @param angle Rotation angle θ in radians.
     * @param axis  Rotation axis.
     */
    void makeRotate(T angle, const Vector3<T>& axis);

    /**
     * @brief Set this quaternion to the shortest-arc rotation from one direction to another.
     *
     * @details
     * - Both directions are normalized internally, so input magnitudes do not affect the result.
     * - A zero-length direction sets the identity quaternion (as does a zero result from the other side).
     * - Anti-parallel directions produce a 180° rotation around a deterministic perpendicular axis.
     * - Non-finite inputs propagate through the components.
     *
     * @param from Source direction.
     * @param to   Target direction.
     */
    void makeRotate(const Vector3<T>& from, const Vector3<T>& to);

    /**
     * @brief Extract axis-angle representation from this quaternion.
     *
     * @details
     * - `q` and `-q` represent the same rotation and return the same answer: the quaternion is canonicalized to
     *   `w > 0`, or `w == 0` with its lexicographically first non-zero vector component positive. The angle lands
     *   in `[0, π]`.
     * - The identity quaternion (0,0,0,1) and its negation return angle 0 and axis (1,0,0).
     * - A quaternion whose vector part is zero returns the identity axis; otherwise the axis is normalized.
     *
     * @param o_angle Output rotation angle in radians, in [0, π].
     * @param o_axis  Output rotation axis, normalized.
     */
    void getRotate(T& o_angle, Vector3<T>& o_axis) const;

    // Vector3<T> toEuler() const;
    // void       fromEuler(const Vector3<T>& euler);

    /**
     * @brief Spherical linear interpolation (slerp) between two unit quaternions.
     *
     * Computes the shortest path on the 4D unit sphere:
     * slerp(q₀, q₁, t) = q₀ * (q₀⁻¹ * q₁)^t.
     *
     * @param from Start quaternion (should be unit).
     * @param to   End quaternion (should be unit).
     * @param t    Interpolation factor in [0, 1].
     * @return Interpolated unit quaternion.
     */
    static Quaternion<T> slerp(const Quaternion<T>& from, const Quaternion<T>& to, T t);

  public:
    /**
     * @brief Equality operator.
     * @param right Right-hand quaternion.
     * @return True when components are equal.
     */
    constexpr bool operator==(const Quaternion& right) const
    {
        return x == right.x && y == right.y && z == right.z && w == right.w;
    }

    /**
     * @brief Inequality operator.
     * @param right Right-hand quaternion.
     * @return True when any component differs.
     */
    constexpr bool operator!=(const Quaternion& right) const
    {
        return !(*this == right);
    }

    /**
     * @brief Multiply quaternion by scalar: q' = (x·s, y·s, z·s, w·s).
     *
     * @note Scalar multiplication does not preserve unit length; the result
     *       generally does not represent a valid rotation. Used internally
     *       for normalization and interpolation.
     *
     * @param right Scalar multiplier.
     * @return Scaled quaternion.
     */
    constexpr Quaternion<T> operator*(T right) const
    {
        Quaternion<T> q;
        q.x = x * right;
        q.y = y * right;
        q.z = z * right;
        q.w = w * right;
        return q;
    }

    /**
     * @brief Multiply quaternion by scalar in place: q = (x·s, y·s, z·s, w·s).
     *
     * @note See operator*(T) for caveats about unit length.
     *
     * @param right Scalar multiplier.
     * @return Reference to this quaternion.
     */
    constexpr Quaternion<T>& operator*=(T right)
    {
        x *= right;
        y *= right;
        z *= right;
        w *= right;
        return *this;
    }

    /**
     * @brief Divide quaternion by scalar: q' = (x/s, y/s, z/s, w/s).
     *
     * @note Scalar division does not preserve unit length and has no direct
     *       rotation meaning. Used internally (e.g. q / |q|² in inversion,
     *       normalization).
     *
     * @param right Scalar divisor.
     * @return Scaled quaternion.
     */
    constexpr Quaternion<T> operator/(T right) const
    {
        auto          rcp = T(1) / right;
        Quaternion<T> q;
        q.x = x * rcp;
        q.y = y * rcp;
        q.z = z * rcp;
        q.w = w * rcp;
        return q;
    }

    /**
     * @brief Divide quaternion by scalar in place: q = (x/s, y/s, z/s, w/s).
     *
     * @note See operator/(T) for caveats about unit length.
     *
     * @param right Scalar divisor.
     * @return Reference to this quaternion.
     */
    constexpr Quaternion<T>& operator/=(T right)
    {
        auto rcp = T(1) / right;
        x *= rcp;
        y *= rcp;
        z *= rcp;
        w *= rcp;
        return *this;
    }

    /**
     * @brief Quaternion addition: component-wise sum.
     *
     * @note Addition has no direct geometric (rotation) meaning — the result
     *       is generally not a unit quaternion. It exists primarily as an
     *       algebraic utility (e.g. for averaging with subsequent normalization).
     *
     * @param right Right-hand quaternion.
     * @return Sum quaternion.
     */
    constexpr Quaternion<T> operator+(const Quaternion& right) const
    {
        Quaternion<T> q;
        q.x = x + right.x;
        q.y = y + right.y;
        q.z = z + right.z;
        q.w = w + right.w;
        return q;
    }

    /**
     * @brief Quaternion addition in place: component-wise sum.
     *
     * @note See operator+ for caveats about geometric meaning.
     *
     * @param right Right-hand quaternion.
     * @return Reference to this quaternion.
     */
    constexpr Quaternion<T>& operator+=(const Quaternion& right)
    {
        x += right.x;
        y += right.y;
        z += right.z;
        w += right.w;
        return *this;
    }

    /**
     * @brief Quaternion subtraction: component-wise difference.
     *
     * @note Like addition, subtraction has no direct rotation meaning and
     *       exists as an algebraic utility.
     *
     * @param right Right-hand quaternion.
     * @return Difference quaternion.
     */
    constexpr Quaternion<T> operator-(const Quaternion& right) const
    {
        Quaternion<T> q;
        q.x = x - right.x;
        q.y = y - right.y;
        q.z = z - right.z;
        q.w = w - right.w;
        return q;
    }

    /**
     * @brief Quaternion subtraction in place: component-wise difference.
     *
     * @note See operator- for caveats about geometric meaning.
     *
     * @param right Right-hand quaternion.
     * @return Reference to this quaternion.
     */
    constexpr Quaternion<T>& operator-=(const Quaternion& right)
    {
        x -= right.x;
        y -= right.y;
        z -= right.z;
        w -= right.w;
        return *this;
    }

    /**
     * @brief Quaternion multiplication: q₁ * q₂.
     *
     * Represents rotation composition — applies q₂ first, then q₁:
     * rotate(v) = q₁ * (q₂ * v * q₂⁻¹) * q₁⁻¹ = (q₁q₂) * v * (q₁q₂)⁻¹.
     *
     * @param right Right-hand quaternion (applied first).
     * @return Product quaternion.
     */
    Quaternion<T> operator*(const Quaternion& right) const;
    /**
     * @brief Quaternion multiplication in place: q = q * r.
     *
     * Represents rotation composition — applies r first, then the original q.
     *
     * @param right Right-hand quaternion (applied first).
     * @return Reference to this quaternion.
     */
    Quaternion<T>& operator*=(const Quaternion& right);

    /**
     * @brief Quaternion division: q₁ / q₂ = q₁ * q₂⁻¹.
     *
     * Represents the "difference" rotation from q₂ to q₁:
     * if q₁ = q_diff * q₂, then q_diff = q₁ / q₂.
     *
     * @param right Divisor quaternion.
     * @return Quotient quaternion.
     */
    Quaternion<T> operator/(const Quaternion& right) const;
    /**
     * @brief Quaternion division assignment: q /= r  →  q = q * r⁻¹.
     *
     * Replaces q with the "difference" rotation from r to the original q:
     * after this operation, q * r equals the original q (up to the same
     * rotation, since q and -q are equivalent).
     *
     * @param right Divisor quaternion.
     * @return Reference to this quaternion.
     */
    Quaternion<T>& operator/=(const Quaternion& right);

    /**
     * @brief Unary negation: -q = (-x, -y, -z, -w).
     *
     * For unit quaternions, q and -q represent the **same rotation**
     * (quaternions double-cover SO(3)). This is because the rotation
     * formula q·v·q⁻¹ is invariant under q → -q.
     *
     * For non-unit quaternions, this is simply component-wise negation.
     *
     * @return Negated quaternion.
     */
    constexpr Quaternion<T> operator-() const
    {
        return Quaternion<T>(-x, -y, -z, -w);
    }

    /**
     * @brief Access component by index.
     * @param i Component index in [0, 3].
     * @return Mutable component reference.
     */
    constexpr T& operator[](size_t i)
    {
        assert(i < 4);
        return data[i];
    }

    /**
     * @brief Access component by index.
     * @param i Component index in [0, 3].
     * @return Component value.
     */
    constexpr T operator[](size_t i) const
    {
        assert(i < 4);
        return data[i];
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

using Quatf = Quaternion<float>;
using Quatd = Quaternion<double>;

template <FP T>
Vector3<T> operator*(const Quaternion<T>& left, const Vector3<T>& right);

template <FP T>
Point3<T> operator*(const Quaternion<T>& left, const Point3<T>& right);

VN_MATH_NS_END
