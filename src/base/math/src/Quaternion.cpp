#include <vine/math/Quaternion.hpp>

#include <cmath>
#include <limits>

#include <vine/math/Point3.hpp>

VN_MATH_NS_BEGIN

#define TMPL_PREFIX template <FP T>

namespace {

template <FP T>
constexpr bool needsNegationForCanonicalHemisphere(T x, T y, T z, T w)
{
    if (w != T(0))
        return w < T(0);
    if (x != T(0))
        return x < T(0);
    if (y != T(0))
        return y < T(0);
    return z < T(0);
}

} // namespace

TMPL_PREFIX void Quaternion<T>::makeRotate(T angle, const Vector3<T>& axis)
{
    // q = axis * sin(angle/2), cos(angle/2)
    if (angle != T(0) && !axis.isZero()) {
        Vector3<T> unit_axis = axis;
        unit_axis.normalize();

        const T s = std::sin(angle * T(0.5));
        const T c = std::cos(angle * T(0.5));
        x         = unit_axis.x * s;
        y         = unit_axis.y * s;
        z         = unit_axis.z * s;
        w         = c;
        return;
    }

    x = T(0);
    y = T(0);
    z = T(0);
    w = T(1);
}

TMPL_PREFIX void Quaternion<T>::makeRotate(const Vector3<T>& from, const Vector3<T>& to)
{
    // Normalize both directions first so the construction depends only on
    // direction, never on the input magnitudes.
    Vector3<T> f = from;
    Vector3<T> t = to;
    f.normalize();
    t.normalize();

    T dot = f.dot(t);
    if (dot > T(1))
        dot = T(1);
    else if (dot < T(-1))
        dot = T(-1);

    const Vector3<T> cross     = f.cross(t);
    const T          scalar    = T(1) + dot;
    const T          cross_len2 = cross.length2();
    const T          len2      = cross_len2 + scalar * scalar;

    if (!math::isFinite(len2)) {
        // Non-finite input propagates through the components rather than becoming a
        // silent identity.
        x = cross.x;
        y = cross.y;
        z = cross.z;
        w = scalar;
        return;
    }

    // Normalization can round an exact half-turn to 1 + dot = O(epsilon); the
    // cross magnitude, not len2 == 0, decides whether the turn has a direction.
    const T axis_tolerance = T(8) * std::numeric_limits<T>::epsilon();
    if (dot < T(0) && cross_len2 <= axis_tolerance * axis_tolerance) {
        const T ax = std::abs(f.x);
        const T ay = std::abs(f.y);
        const T az = std::abs(f.z);

        Vector3<T> axis;
        if (ax <= ay && ax <= az)
            axis = Vector3<T>(T(0), f.z, -f.y);
        else if (ay <= az)
            axis = Vector3<T>(-f.z, T(0), f.x);
        else
            axis = Vector3<T>(f.y, -f.x, T(0));

        axis.normalize();
        x = axis.x;
        y = axis.y;
        z = axis.z;
        w = T(0);
        return;
    }

    if (len2 > T(0)) {
        const T inv = T(1) / std::sqrt(len2);
        x           = cross.x * inv;
        y           = cross.y * inv;
        z           = cross.z * inv;
        w           = scalar * inv;
        return;
    }

    x = cross.x;
    y = cross.y;
    z = cross.z;
    w = scalar;
}

TMPL_PREFIX void Quaternion<T>::getRotate(T& o_angle, Vector3<T>& o_axis) const
{
    // Canonicalize the double cover so w >= 0 and a w == 0 half-turn keeps a deterministic axis:
    // negate only when q would otherwise precede -q by the (w, x, y, z) sign rule.
    T qx = x;
    T qy = y;
    T qz = z;
    T qw = w;
    if (needsNegationForCanonicalHemisphere(qx, qy, qz, qw)) {
        qx = -qx;
        qy = -qy;
        qz = -qz;
        qw = -qw;
    }

    // Canonicalize the scalar's signed zero: with a zero vector, atan2(+0, -0)
    // would report a full turn instead of the identity angle 0.
    if (qw == T(0))
        qw = T(0);

    // 2 * atan2(sin(θ/2), cos(θ/2)) stays accurate near identity, unlike acos(w).
    const T s     = math::safeLength(qx, qy, qz);
    o_angle       = T(2) * std::atan2(s, qw);
    if (s > T(0)) {
        o_axis.x = qx / s;
        o_axis.y = qy / s;
        o_axis.z = qz / s;
    }
    else {
        o_axis.x = T(1);
        o_axis.y = T(0);
        o_axis.z = T(0);
    }
}

TMPL_PREFIX Quaternion<T> Quaternion<T>::slerp(const Quaternion<T>& from, const Quaternion<T>& to, T t)
{
    /**
     * Spherical Linear Interpolation (SLERP) between two quaternions
     *
     * Algorithm:
     *   slerp(q1, q2, t) = (sin((1-t)θ) / sinθ) * q1 + (sin(tθ) / sinθ) * q2
     *   where θ = acos(q1 · q2) is the angle between quaternions
     *
     * Properties:
     *   - Produces constant angular velocity interpolation
     *   - Result is always on the unit sphere (if inputs are unit quaternions)
     *   - Always takes the shortest path between rotations
     *
     * Special cases:
     *   - t = 0: returns from
     *   - t = 1: returns to
     *   - θ near 0 (quaternions very close): use linear interpolation to avoid division by small sinθ
     *   - dot < 0: negate one quaternion to take shorter path
     *
     * Performance note:
     *   For many sequential interpolations, consider using normalized lerp (nlerp) as approximation
     */

    Quaternion<T> result;

    // Compute dot product (cosine of angle between quaternions)
    T dot = from.x * to.x + from.y * to.y + from.z * to.z + from.w * to.w;

    // If dot product is negative, negate one quaternion to take the shorter path
    // This is because q and -q represent the same rotation, but we want the shorter arc
    Quaternion<T> to_adjusted = to;
    if (dot < T(0)) {
        to_adjusted.x = -to.x;
        to_adjusted.y = -to.y;
        to_adjusted.z = -to.z;
        to_adjusted.w = -to.w;
        dot           = -dot;
    }

    // Clamp dot product to avoid numerical issues with acos
    if (dot > T(1)) {
        dot = T(1);
    }

    // Above this dot product (~1.8° separation), sin(theta) is small enough that normalized
    // linear interpolation is accurate and avoids the 1/sin(theta) amplification.
    constexpr T kDotLinearThreshold = T(0.9995);

    if (dot > kDotLinearThreshold) {
        // Quaternions are very close, use linear interpolation (LERP)
        // to avoid division by near-zero sin(theta)
        result.x = from.x + t * (to_adjusted.x - from.x);
        result.y = from.y + t * (to_adjusted.y - from.y);
        result.z = from.z + t * (to_adjusted.z - from.z);
        result.w = from.w + t * (to_adjusted.w - from.w);

        // Normalize the result
        T len = std::sqrt(result.x * result.x + result.y * result.y + result.z * result.z + result.w * result.w);
        if (len > T(0)) {
            T len_rcp = T(1) / len;
            result.x *= len_rcp;
            result.y *= len_rcp;
            result.z *= len_rcp;
            result.w *= len_rcp;
        }
        else {
            // Fallback to 'from'
            result = from;
        }
    }
    else {
        // Standard SLERP
        T theta     = std::acos(dot);  // Angle between quaternions
        T sin_theta = std::sin(theta); // sin(theta)

        T weight_from = std::sin((T(1) - t) * theta) / sin_theta;
        T weight_to   = std::sin(t * theta) / sin_theta;

        result.x = weight_from * from.x + weight_to * to_adjusted.x;
        result.y = weight_from * from.y + weight_to * to_adjusted.y;
        result.z = weight_from * from.z + weight_to * to_adjusted.z;
        result.w = weight_from * from.w + weight_to * to_adjusted.w;
    }

    return result;
}

TMPL_PREFIX Quaternion<T> Quaternion<T>::operator*(const Quaternion& right) const
{
    /**
     * Hamilton quaternion multiplication: q1 * q2
     *
     * Quaternion representation: q = xi + yj + zk + w
     * where i, j, k are imaginary units satisfying:
     *   i² = j² = k² = ijk = -1
     *   ij = k,  jk = i,  ki = j
     *   ji = -k, kj = -i, ik = -j  (non-commutative)
     *
     * Alternative form: q = (v, w) where v = (x, y, z) is the vector part
     *
     * Multiplication formula:
     *   q1 * q2 = (w1*w2 - v1·v2,  w1*v2 + w2*v1 + v1×v2)
     *
     * Expanded component-wise:
     *   w = w1*w2 - x1*x2 - y1*y2 - z1*z2    (scalar part: w1*w2 - dot product)
     *   x = w1*x2 + x1*w2 + y1*z2 - z1*y2    (vector part: cross product + scalar terms)
     *   y = w1*y2 - x1*z2 + y1*w2 + z1*x2
     *   z = w1*z2 + x1*y2 - y1*x2 + z1*w2
     *
     * Physical meaning: Composing rotations
     *   If q1 and q2 represent rotations, q1*q2 applies rotation q2 first, then q1
     *   (Note: order matters due to non-commutativity)
     *
     * Verification examples:
     *   i * j = k,  j * k = i,  k * i = j
     *   i * i = -1, j * j = -1, k * k = -1
     */
    Quaternion<T> q;
    q.w = w * right.w - x * right.x - y * right.y - z * right.z;
    q.x = w * right.x + x * right.w + y * right.z - z * right.y;
    q.y = w * right.y - x * right.z + y * right.w + z * right.x;
    q.z = w * right.z + x * right.y - y * right.x + z * right.w;
    return q;
}

TMPL_PREFIX Quaternion<T>& Quaternion<T>::operator*=(const Quaternion& right)
{
    auto w2 = w * right.w - x * right.x - y * right.y - z * right.z;
    auto x2 = w * right.x + x * right.w + y * right.z - z * right.y;
    auto y2 = w * right.y - x * right.z + y * right.w + z * right.x;
    auto z2 = w * right.z + x * right.y - y * right.x + z * right.w;

    w = w2;
    x = x2;
    y = y2;
    z = z2;

    return *this;
}

TMPL_PREFIX Quaternion<T> Quaternion<T>::operator/(const Quaternion& right) const
{
    auto q = (*this * right.inverted());
    return q;
}

TMPL_PREFIX Quaternion<T>& Quaternion<T>::operator/=(const Quaternion& right)
{
    *this = *this * right.inverted();
    return *this;
}

#undef TMPL_PREFIX

// ---------------------------------------------------------------------------
// Quaternion-vector rotation (global operator)
// ---------------------------------------------------------------------------

template <FP T>
Vector3<T> operator*(const Quaternion<T>& left, const Vector3<T>& right)
{
    // Rotate vector v by unit quaternion q: v' = q * v * q⁻¹
    // Efficient formula: v' = v + 2 * cross(q_v, cross(q_v, v) + q_w * v)
    //                     = v + q_w * t + cross(q_v, t)   where t = 2 * cross(q_v, v)
    const auto qv = Vector3<T>(left.x, left.y, left.z);
    const auto t  = qv.cross(right) * T(2);
    return right + t * left.w + qv.cross(t);
}

template <FP T>
Point3<T> operator*(const Quaternion<T>& left, const Point3<T>& right)
{
    const auto rotated = left * right.asVector();
    return Point3<T>(rotated.x, rotated.y, rotated.z);
}

template class VN_MATH_API Quaternion<float>;
template class VN_MATH_API Quaternion<double>;

template VN_MATH_API Vector3<float> operator*(const Quaternion<float>&, const Vector3<float>&);
template VN_MATH_API Vector3<double> operator*(const Quaternion<double>&, const Vector3<double>&);
template VN_MATH_API Point3<float> operator*(const Quaternion<float>&, const Point3<float>&);
template VN_MATH_API Point3<double> operator*(const Quaternion<double>&, const Point3<double>&);

VN_MATH_NS_END
