#include <vine/math/Transform3.hpp>

#include <cmath>

#include <vine/math/Math.hpp>

VN_MATH_NS_BEGIN

#define TMPL_PREFIX template <typename T, typename Order>

TMPL_PREFIX Matrix4x4<T, Order> rotate(const Vector3<T>& axis, T angle)
{
    // Axis-angle → rotation matrix (Rodrigues' formula):
    //   For unit axis k=(x,y,z) and angle θ, decompose v into parallel
    //   and perpendicular parts:  v' = v∥ + cos(θ)·v⊥ + sin(θ)·(k × v)
    //   Matrix form:  R = I + sin(θ)·[k]× + (1-cos(θ))·[k]×²
    //   e.g. R(0,0) = (1-c)x² + c,  R(1,0) = (1-c)xy + sin(θ)z
    //   Zero angle or zero axis → identity.
    Matrix4x4<T, Order> m;
    if (angle == T(0) || axis.isZero()) {
        m.makeIdentity();
        return m;
    }

    Vector3<T> naxis = axis;
    naxis.normalize();

    const auto c  = std::cos(angle); // cos(θ)
    const auto ic = T(1) - c;        // 1 - cos(θ)
    const auto s  = std::sin(angle); // sin(θ)
    const auto x  = naxis.x;
    const auto y  = naxis.y;
    const auto z  = naxis.z;

    // R = I + sin(θ)·[k]× + (1-cos(θ))·[k]×²
    // Column 0 = image of X-axis (1,0,0) under rotation
    m(0, 0) = x * x * ic + c;     // = 1 + (1-c)(x²-1)
    m(1, 0) = x * y * ic + z * s; // = (1-c)xy + sin(θ)z
    m(2, 0) = x * z * ic - y * s; // = (1-c)xz - sin(θ)y
    m(3, 0) = T(0);
    // Column 1 = image of Y-axis (0,1,0) under rotation
    m(0, 1) = x * y * ic - z * s; // = (1-c)xy - sin(θ)z
    m(1, 1) = y * y * ic + c;     // = 1 + (1-c)(y²-1)
    m(2, 1) = y * z * ic + x * s; // = (1-c)yz + sin(θ)x
    m(3, 1) = T(0);
    // Column 2 = image of Z-axis (0,0,1) under rotation
    m(0, 2) = x * z * ic + y * s; // = (1-c)xz + sin(θ)y
    m(1, 2) = y * z * ic - x * s; // = (1-c)yz - sin(θ)x
    m(2, 2) = z * z * ic + c;     // = 1 + (1-c)(z²-1)
    m(3, 2) = T(0);
    // Column 3 — pure rotation, no translation
    m(0, 3) = T(0);
    m(1, 3) = T(0);
    m(2, 3) = T(0);
    m(3, 3) = T(1);

    return m;
}

TMPL_PREFIX Matrix4x4<T, Order> lookAt(const Point3<T>& eye, const Point3<T>& target, const Vector3<T>& up)
{
    Matrix4x4<T, Order> m;

    // Camera backward direction (+Z)
    Vector3<T> f = eye - target;
    if (f.normalize() == T(0)) {
        m.makeIdentity();
        return m;
    }

    // Camera right direction (+X); normalize up first so its magnitude cannot
    // make a valid direction look parallel and the parallel check is scale-free.
    Vector3<T> up_dir = up;
    up_dir.normalize();
    Vector3<T> s = up_dir.cross(f);

    if (math::isZero(s.length2(), EPS<T>())) {
        // Pick the axis least parallel to f.
        Vector3<T> ref;

        const auto ax = std::abs(f.x);
        const auto ay = std::abs(f.y);
        const auto az = std::abs(f.z);

        if (ax <= ay && ax <= az)
            ref = Vector3<T>(T(1), T(0), T(0));
        else if (ay <= az)
            ref = Vector3<T>(T(0), T(1), T(0));
        else
            ref = Vector3<T>(T(0), T(0), T(1));

        s = ref.cross(f);
    }

    s.normalize();

    // True camera up direction (+Y)
    Vector3<T> u = f.cross(s);
    u.normalize();

    // Rotation part
    m(0, 0) = s.x;
    m(0, 1) = s.y;
    m(0, 2) = s.z;

    m(1, 0) = u.x;
    m(1, 1) = u.y;
    m(1, 2) = u.z;

    m(2, 0) = f.x;
    m(2, 1) = f.y;
    m(2, 2) = f.z;

    // Translation part
    m(0, 3) = -s.dot(Vector3<T>(eye.x, eye.y, eye.z));
    m(1, 3) = -u.dot(Vector3<T>(eye.x, eye.y, eye.z));
    m(2, 3) = -f.dot(Vector3<T>(eye.x, eye.y, eye.z));

    m(3, 0) = T(0);
    m(3, 1) = T(0);
    m(3, 2) = T(0);
    m(3, 3) = T(1);

    return m;
}

TMPL_PREFIX Matrix4x4<T, Order> reflect(const Vector3<T>& plane_normal, T plane_offset)
{
    // Householder reflection across plane n·p + d = 0:
    //   p' = p - 2(n·p + d)n
    //   Linear part:  H₃ = I - 2nnᵀ  (det = -1, involution: H₃·H₃ = I)
    //   Translation:  t = -2dn
    //   Full 4×4:
    //       | 1-2a²  -2ab   -2ac  -2ad |
    //   H = | -2ab  1-2b²  -2bc  -2bd |
    //       | -2ac  -2bc  1-2c² -2cd |
    //       |   0      0     0     1  |
    Matrix4x4<T, Order> m;
    Vector3<T>          n = plane_normal;
    n.normalize();

    const T a = n.x, b = n.y, c = n.z, d = plane_offset;

    // H₃ = I - 2nnᵀ  (upper-left 3×3, applied column by column)
    // Column 0 = H₃ · (1,0,0)ᵀ = e₀ - 2a·n
    m(0, 0) = T(1) - T(2) * a * a;
    m(1, 0) = T(-2) * a * b;
    m(2, 0) = T(-2) * a * c;
    m(3, 0) = T(0);
    // Column 1 = H₃ · (0,1,0)ᵀ = e₁ - 2b·n
    m(0, 1) = T(-2) * a * b;
    m(1, 1) = T(1) - T(2) * b * b;
    m(2, 1) = T(-2) * b * c;
    m(3, 1) = T(0);
    // Column 2 = H₃ · (0,0,1)ᵀ = e₂ - 2c·n
    m(0, 2) = T(-2) * a * c;
    m(1, 2) = T(-2) * b * c;
    m(2, 2) = T(1) - T(2) * c * c;
    m(3, 2) = T(0);
    // Column 3 = translation: t = -2d·n
    m(0, 3) = T(-2) * a * d;
    m(1, 3) = T(-2) * b * d;
    m(2, 3) = T(-2) * c * d;
    m(3, 3) = T(1);

    return m;
}

TMPL_PREFIX Quaternion<T> toQuaternion(const Matrix3x3<T, Order>& m)
{
    const T m00   = m(0, 0);
    const T m11   = m(1, 1);
    const T m22   = m(2, 2);
    const T trace = m00 + m11 + m22;

    Quaternion<T> q;

    // Branch on the largest diagonal term, so the divisor is the largest of the four candidates.
    if (trace > T(0)) {
        const T s = std::sqrt(trace + T(1)) * T(2);
        q.w       = T(0.25) * s;
        q.x       = (m(2, 1) - m(1, 2)) / s;
        q.y       = (m(0, 2) - m(2, 0)) / s;
        q.z       = (m(1, 0) - m(0, 1)) / s;
    }
    else if (m00 > m11 && m00 > m22) {
        const T s = std::sqrt(T(1) + m00 - m11 - m22) * T(2);
        q.w       = (m(2, 1) - m(1, 2)) / s;
        q.x       = T(0.25) * s;
        q.y       = (m(0, 1) + m(1, 0)) / s;
        q.z       = (m(0, 2) + m(2, 0)) / s;
    }
    else if (m11 > m22) {
        const T s = std::sqrt(T(1) + m11 - m00 - m22) * T(2);
        q.w       = (m(0, 2) - m(2, 0)) / s;
        q.x       = (m(0, 1) + m(1, 0)) / s;
        q.y       = T(0.25) * s;
        q.z       = (m(1, 2) + m(2, 1)) / s;
    }
    else {
        const T s = std::sqrt(T(1) + m22 - m00 - m11) * T(2);
        q.w       = (m(1, 0) - m(0, 1)) / s;
        q.x       = (m(0, 2) + m(2, 0)) / s;
        q.y       = (m(1, 2) + m(2, 1)) / s;
        q.z       = T(0.25) * s;
    }

    return q.normalized();
}

TMPL_PREFIX bool decompose(const Matrix4x4<T, Order>& m, Vector3<T>& t, Quaternion<T>& r, Vector3<T>& s)
{
    using namespace math;

    if (!m.isFinite() || !m.isAffine(EPS<T>()))
        return false;

    const Vector3<T> translation(m(0, 3), m(1, 3), m(2, 3));

    // Column lengths are the per-axis scale factors. They are computed before
    // normalization so reflection can move a minus sign into s.x.
    const Vector3<T> cx(m(0, 0), m(1, 0), m(2, 0));
    const Vector3<T> cy(m(0, 1), m(1, 1), m(2, 1));
    const Vector3<T> cz(m(0, 2), m(1, 2), m(2, 2));

    const T col0_len = safeLength(cx.x, cx.y, cx.z);
    const T col1_len = safeLength(cy.x, cy.y, cy.z);
    const T col2_len = safeLength(cz.x, cz.y, cz.z);
    if (col0_len == T(0) || col1_len == T(0) || col2_len == T(0))
        return false;

    Vector3<T> scale_out(col0_len, col1_len, col2_len);

    // Dividing each column by its length factors out scale, leaving the
    // linear part R. Pure rotation/reflection is already unit length.
    T m00 = cx.x / col0_len, m10 = cx.y / col0_len, m20 = cx.z / col0_len;
    T m01 = cy.x / col1_len, m11 = cy.y / col1_len, m21 = cy.z / col1_len;
    T m02 = cz.x / col2_len, m12 = cz.y / col2_len, m22 = cz.z / col2_len;

    // After removing scale, columns must be mutually orthogonal; otherwise the
    // matrix contains shear and cannot be expressed as R·S.
    if (!math::isZero(m00 * m01 + m10 * m11 + m20 * m21, EPS<T>()) || !math::isZero(m00 * m02 + m10 * m12 + m20 * m22, EPS<T>()) ||
        !math::isZero(m01 * m02 + m11 * m12 + m21 * m22, EPS<T>()))
        return false;

    // A normalized orthogonal matrix has determinant ±1. Move a reflection's
    // minus sign into s.x so the remaining matrix is a proper rotation.
    const T det = m00 * (m11 * m22 - m21 * m12) - m10 * (m01 * m22 - m21 * m02) + m20 * (m01 * m12 - m11 * m02);
    if (math::isEqual(det, T(-1), EPS<T>())) {
        m00 = -m00;
        m10 = -m10;
        m20 = -m20;
        scale_out.x = -scale_out.x;
    }
    else if (!math::isEqual(det, T(1), EPS<T>())) {
        return false;
    }

    // Orthonormal matrix → quaternion. The branch on the largest diagonal term
    // keeps the divisor away from zero for rotations near 180°.
    const auto trace = m00 + m11 + m22;

    Quaternion<T> quat;
    if (trace > T(0)) {
        const auto factor = T(2) * std::sqrt(trace + T(1));
        quat.w            = T(0.25) * factor;
        quat.x            = (m21 - m12) / factor;
        quat.y            = (m02 - m20) / factor;
        quat.z            = (m10 - m01) / factor;
    }
    else if (m00 > m11 && m00 > m22) {
        const auto factor = T(2) * std::sqrt(T(1) + m00 - m11 - m22);
        quat.w            = (m21 - m12) / factor;
        quat.x            = T(0.25) * factor;
        quat.y            = (m01 + m10) / factor;
        quat.z            = (m02 + m20) / factor;
    }
    else if (m11 > m22) {
        const auto factor = T(2) * std::sqrt(T(1) + m11 - m00 - m22);
        quat.w            = (m02 - m20) / factor;
        quat.x            = (m01 + m10) / factor;
        quat.y            = T(0.25) * factor;
        quat.z            = (m12 + m21) / factor;
    }
    else {
        const auto factor = T(2) * std::sqrt(T(1) + m22 - m00 - m11);
        quat.w            = (m10 - m01) / factor;
        quat.x            = (m02 + m20) / factor;
        quat.y            = (m12 + m21) / factor;
        quat.z            = T(0.25) * factor;
    }

    if (quat.length2() == T(0))
        return false;
    quat.normalize();

    t = translation;
    r = quat;
    s = scale_out;
    return true;
}

#undef TMPL_PREFIX

template VN_MATH_API bool decompose(const Matrix4x4<float, ColMajor>&, Vector3<float>&, Quaternion<float>&, Vector3<float>&);
template VN_MATH_API bool decompose(const Matrix4x4<double, ColMajor>&, Vector3<double>&, Quaternion<double>&, Vector3<double>&);
template VN_MATH_API bool decompose(const Matrix4x4<float, RowMajor>&, Vector3<float>&, Quaternion<float>&, Vector3<float>&);
template VN_MATH_API bool decompose(const Matrix4x4<double, RowMajor>&, Vector3<double>&, Quaternion<double>&, Vector3<double>&);

template VN_MATH_API Quaternion<float> toQuaternion(const Matrix3x3<float, ColMajor>&);
template VN_MATH_API Quaternion<double> toQuaternion(const Matrix3x3<double, ColMajor>&);
template VN_MATH_API Quaternion<float> toQuaternion(const Matrix3x3<float, RowMajor>&);
template VN_MATH_API Quaternion<double> toQuaternion(const Matrix3x3<double, RowMajor>&);

template VN_MATH_API Matrix4x4<float, ColMajor> rotate(const Vector3<float>&, float);
template VN_MATH_API Matrix4x4<double, ColMajor> rotate(const Vector3<double>&, double);
template VN_MATH_API Matrix4x4<float, RowMajor> rotate(const Vector3<float>&, float);
template VN_MATH_API Matrix4x4<double, RowMajor> rotate(const Vector3<double>&, double);

template VN_MATH_API Matrix4x4<float, ColMajor> lookAt(const Point3<float>&, const Point3<float>&, const Vector3<float>&);
template VN_MATH_API Matrix4x4<double, ColMajor> lookAt(const Point3<double>&, const Point3<double>&, const Vector3<double>&);
template VN_MATH_API Matrix4x4<float, RowMajor> lookAt(const Point3<float>&, const Point3<float>&, const Vector3<float>&);
template VN_MATH_API Matrix4x4<double, RowMajor> lookAt(const Point3<double>&, const Point3<double>&, const Vector3<double>&);

template VN_MATH_API Matrix4x4<float, ColMajor> reflect(const Vector3<float>&, float);
template VN_MATH_API Matrix4x4<double, ColMajor> reflect(const Vector3<double>&, double);
template VN_MATH_API Matrix4x4<float, RowMajor> reflect(const Vector3<float>&, float);
template VN_MATH_API Matrix4x4<double, RowMajor> reflect(const Vector3<double>&, double);

VN_MATH_NS_END
