#pragma once

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <optional>
#include <span>
#include <vector>

#include <vine/math/Math.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/robotics/kinematics/DHParameter.hpp>

VN_ROBOTICS_KINEMATICS_NS_BEGIN

namespace detail
{

/// Geometric tolerance for link offsets and position-singularity classification.
inline constexpr double kArmGeomTol = 1e-10;
/// Tolerance for classifying two consecutive axes as parallel or anti-parallel.
inline constexpr double kArmParallelTol = 1e-6;
/// Dedup tolerance in the arm's 2π-equivalent angle space.
inline constexpr double kArmAngleTol = 1e-4;

/**
 * @brief Position geometry of the first three revolute joints in a converted MDH table.
 *
 * @details
 * - Fields carry the MDH row indices 1..3 (`mdh[1]`..`mdh[3]`), matching the first three joints after the
 *   converter's row-0 base rotation. `mdh[0]` has `alpha = a = 0`, so its base transform commutes with `Rz(q0)`.
 * - `p_w` is expressed in the frame after the row-0 fixed translation (`T0_fixed⁻¹` applied to the world wrist
 *   centre): `p_w = Rz(w0) * v(w1, w2)` with `v = T1(w1) * T2(w2) * t3`. The residual offset `t3` is row 3's
 *   translation `(a3, -d3*sin(alpha3), d3*cos(alpha3))`.
 * - The derived fields are cached here so validation and the solver share one interpretation of the table.
 */
struct ThreeAxisArmModel {
    double alpha1{};
    double a1{};
    double d1{};
    double alpha2{};
    double a2{};
    double d2{};
    double alpha3{};
    double a3{};
    double d3{};

    /// Sine and cosine of alpha1/alpha2, fixed geometry of the first two links.
    double sa1{};
    double ca1{};
    double sa2{};
    double ca2{};
    /// Squared distance from the joint-3 axis to the wrist centre in the plane perpendicular to that axis.
    double rho3Sq{};
    /// `d2 + d3*cos(alpha3)`: wrist-centre offset along joint 3 after the row-3 twist.
    double d23{};
    /// Row-3 translation components `(t3x, t3y)` perpendicular to the joint-3 axis in frame 2.
    double t3x{};
    double t3y{};
};

/**
 * @brief Builds the first-three-joint position model from a converted MDH table.
 *
 * @param mdh Converted MDH table with at least the first four rows.
 * @return The derived model, or `std::nullopt` when rows 1..3 contain a non-finite parameter.
 */
inline std::optional<ThreeAxisArmModel> makeThreeAxisArmModel(std::span<const DHParameter> mdh)
{
    if (mdh.size() < 4)
        return std::nullopt;
    for (std::size_t i = 1; i <= 3; ++i) {
        if (!math::isFinite(mdh[i].alpha) || !math::isFinite(mdh[i].a) || !math::isFinite(mdh[i].d))
            return std::nullopt;
    }

    ThreeAxisArmModel model;
    model.alpha1 = mdh[1].alpha;
    model.a1     = mdh[1].a;
    model.d1     = mdh[1].d;
    model.alpha2 = mdh[2].alpha;
    model.a2     = mdh[2].a;
    model.d2     = mdh[2].d;
    model.alpha3 = mdh[3].alpha;
    model.a3     = mdh[3].a;
    model.d3     = mdh[3].d;

    model.sa1    = std::sin(model.alpha1);
    model.ca1    = std::cos(model.alpha1);
    model.sa2    = std::sin(model.alpha2);
    model.ca2    = std::cos(model.alpha2);
    model.t3x    = model.a3;
    model.t3y    = -model.d3 * std::sin(model.alpha3);
    model.rho3Sq = model.t3x * model.t3x + model.t3y * model.t3y;
    model.d23    = model.d2 + model.d3 * std::cos(model.alpha3);
    return model;
}

/**
 * @brief Checks that the first three joints can position the wrist centre in three dimensions.
 *
 * @details
 * Each rejected case is a structural loss of a positioning degree of freedom, not a limitation of one derivation:
 * - `rho3Sq == 0`: the wrist centre lies on the joint-3 axis, so joint 3 cannot move it;
 * - all three arm axes parallel (`sin(alpha1) = sin(alpha2) = 0`): the wrist centre is confined to a plane;
 * - coaxial consecutive pairs (`sin(alpha_k) = 0` with the corresponding lateral offset zero): one joint is redundant;
 * - all three axes concurrent at the origin (`a1 = d1 = a2 = 0`): rotations preserve the wrist-centre distance to
 *   that point, so the workspace is a sphere (two-dimensional).
 *
 * They are checked on the converted table so any chain whose axes satisfy them reports `isValid() == false`
 * regardless of how its origins were authored.
 *
 * @param model First-three-joint position model.
 * @return True when the arm can generically possess three independent positioning degrees of freedom.
 */
inline bool hasFullArmPositioningRank(const ThreeAxisArmModel& model)
{
    if (!math::isFinite(model.rho3Sq) || model.rho3Sq <= kArmGeomTol * kArmGeomTol)
        return false;

    const bool axes12Parallel = std::abs(model.sa1) <= kArmParallelTol;
    const bool axes23Parallel = std::abs(model.sa2) <= kArmParallelTol;
    if (axes12Parallel && axes23Parallel)
        return false;
    if (axes12Parallel && std::abs(model.a1) <= kArmGeomTol)
        return false;
    if (axes23Parallel && std::abs(model.a2) <= kArmGeomTol)
        return false;
    if (std::abs(model.a1) <= kArmGeomTol && std::abs(model.d1) <= kArmGeomTol
        && std::abs(model.a2) <= kArmGeomTol) {
        return false;
    }
    return true;
}

namespace three_axis_arm_detail
{

constexpr std::size_t kMaxPolynomialDegree = 8;
constexpr double      kCoefficientTrimTol  = 1e-14;
constexpr double      kRootValueTol        = 1e-13;
constexpr double      kRootMergeTol        = 1e-9;

struct Polynomial {
    std::array<double, kMaxPolynomialDegree + 1> coefficients{};
    std::size_t                                 degree = 0;
};

inline Polynomial constantPolynomial(double value)
{
    Polynomial p;
    p.coefficients[0] = value;
    p.degree          = 0;
    return p;
}

inline Polynomial addPolynomials(const Polynomial& lhs, const Polynomial& rhs)
{
    Polynomial sum;
    sum.degree = std::max(lhs.degree, rhs.degree);
    for (std::size_t i = 0; i <= sum.degree; ++i)
        sum.coefficients[i] = lhs.coefficients[i] + rhs.coefficients[i];
    return sum;
}

inline Polynomial subtractPolynomials(const Polynomial& lhs, const Polynomial& rhs)
{
    Polynomial diff;
    diff.degree = std::max(lhs.degree, rhs.degree);
    for (std::size_t i = 0; i <= diff.degree; ++i)
        diff.coefficients[i] = lhs.coefficients[i] - rhs.coefficients[i];
    return diff;
}

inline Polynomial scalePolynomial(const Polynomial& p, double scale)
{
    Polynomial result = p;
    for (std::size_t i = 0; i <= result.degree; ++i)
        result.coefficients[i] *= scale;
    return result;
}

inline Polynomial multiplyPolynomials(const Polynomial& lhs, const Polynomial& rhs)
{
    assert(lhs.degree + rhs.degree <= kMaxPolynomialDegree);
    Polynomial product;
    product.degree = lhs.degree + rhs.degree;
    for (std::size_t i = 0; i <= lhs.degree; ++i)
        for (std::size_t j = 0; j <= rhs.degree; ++j)
            product.coefficients[i + j] += lhs.coefficients[i] * rhs.coefficients[j];
    return product;
}

inline Polynomial derivativePolynomial(const Polynomial& p)
{
    if (p.degree == 0)
        return constantPolynomial(0.0);
    Polynomial derivative;
    derivative.degree = p.degree - 1;
    for (std::size_t i = 1; i <= p.degree; ++i)
        derivative.coefficients[i - 1] = p.coefficients[i] * static_cast<double>(i);
    return derivative;
}

inline double evaluatePolynomial(const Polynomial& p, double x)
{
    double result = 0.0;
    for (std::size_t i = p.degree + 1; i-- > 0;)
        result = result * x + p.coefficients[i];
    return result;
}

/// Normalises a polynomial by its largest coefficient and drops numerical trailing zeros.
inline bool normalizePolynomial(Polynomial& p)
{
    double max_abs = 0.0;
    for (std::size_t i = 0; i <= p.degree; ++i) {
        if (!math::isFinite(p.coefficients[i]))
            return false;
        max_abs = std::max(max_abs, std::abs(p.coefficients[i]));
    }
    if (!(max_abs > 0.0))
        return false;
    for (std::size_t i = 0; i <= p.degree; ++i)
        p.coefficients[i] /= max_abs;
    while (p.degree > 0 && std::abs(p.coefficients[p.degree]) <= kCoefficientTrimTol) {
        p.coefficients[p.degree] = 0.0;
        --p.degree;
    }
    return true;
}

inline void appendRoot(std::vector<double>& roots, double value, double lo, double hi)
{
    if (!math::isFinite(value))
        return;
    if (value < lo || value > hi) {
        if (value < lo - kRootMergeTol || value > hi + kRootMergeTol)
            return;
        value = std::clamp(value, lo, hi);
    }
    for (double existing : roots)
        if (std::abs(existing - value) <= kRootMergeTol)
            return;
    roots.push_back(value);
}

/**
 * @brief Finds every real root of a polynomial on a bounded interval.
 *
 * @details Recursive derivative isolation splits the interval into monotone pieces. Endpoint/critical-point
 * values within `kRootValueTol` count as roots (even-multiplicity or near-tangent roots), and intervals whose
 * endpoints have opposite signs are bisected. Normalisation keeps the value test scale-independent.
 */
inline void collectRealRoots(const Polynomial& input, double lo, double hi, std::vector<double>& roots)
{
    Polynomial p = input;
    if (!normalizePolynomial(p) || p.degree == 0)
        return;
    if (p.degree == 1) {
        appendRoot(roots, -p.coefficients[0] / p.coefficients[1], lo, hi);
        return;
    }

    std::vector<double> critical;
    collectRealRoots(derivativePolynomial(p), lo, hi, critical);

    std::vector<double> partition;
    partition.reserve(critical.size() + 2);
    partition.push_back(lo);
    for (double c : critical)
        if (c > lo + kRootMergeTol && c < hi - kRootMergeTol)
            partition.push_back(c);
    partition.push_back(hi);
    std::sort(partition.begin(), partition.end());
    partition.erase(std::unique(partition.begin(), partition.end(),
                                [](double a, double b) { return std::abs(a - b) <= kRootMergeTol; }),
                    partition.end());

    std::vector<bool> interval_crosses(partition.size() > 1 ? partition.size() - 1 : 0, false);
    for (std::size_t i = 0; i + 1 < partition.size(); ++i) {
        const double x0 = partition[i];
        const double x1 = partition[i + 1];
        if (x1 - x0 <= 1e-14)
            continue;
        const double f0 = evaluatePolynomial(p, x0);
        const double f1 = evaluatePolynomial(p, x1);
        if (!((f0 < 0.0 && f1 > 0.0) || (f0 > 0.0 && f1 < 0.0)))
            continue;
        interval_crosses[i] = true;
        double left  = x0;
        double right = x1;
        double fleft = f0;
        for (int iteration = 0; iteration < 80; ++iteration) {
            const double mid  = 0.5 * (left + right);
            const double fmid = evaluatePolynomial(p, mid);
            if (fmid == 0.0) {
                left  = mid;
                right = mid;
                break;
            }
            if ((fleft < 0.0 && fmid < 0.0) || (fleft > 0.0 && fmid > 0.0)) {
                left  = mid;
                fleft = fmid;
            }
            else {
                right = mid;
            }
        }
        appendRoot(roots, 0.5 * (left + right), lo, hi);
    }

    for (std::size_t i = 0; i < partition.size(); ++i) {
        const bool adjacent_cross =
            (i > 0 && interval_crosses[i - 1]) || (i < interval_crosses.size() && interval_crosses[i]);
        if (!adjacent_cross && std::abs(evaluatePolynomial(p, partition[i])) <= kRootValueTol)
            appendRoot(roots, partition[i], lo, hi);
    }
}

/// Affine trigonometric expression `c0 + cs*sin(w) + cc*cos(w)`.
struct TrigAffine {
    double c0{};
    double cs{};
    double cc{};

    double evaluate(double S, double C) const { return c0 + cs * S + cc * C; }
};

/// The two arm position constraints written as a 2×2 system in `(q, u)` for fixed `w1`.
struct ArmAffineSystem {
    TrigAffine A11;
    TrigAffine A12;
    TrigAffine A21;
    TrigAffine A22;
    TrigAffine B1;
    TrigAffine B2;
};

/**
 * @brief Converts an expression `c0 + cs*sin(w) + cc*cos(w)` to a chart numerator polynomial.
 *
 * @details The two charts map `tan(w/2) = t` for `w in [-π/2, π/2]` and `tan((w - π)/2) = t` for
 * `w in [π/2, 3π/2]`, both with `t in [-1, 1]`. The shared denominator is `1 + t² > 0`, so roots of the
 * numerator are exactly roots of the expression and no chart has an unbounded root.
 */
inline Polynomial affineToChartPolynomial(double c0, double cs, double cc, bool second_half)
{
    Polynomial p;
    p.degree          = 2;
    p.coefficients[0] = second_half ? (c0 - cc) : (c0 + cc);
    p.coefficients[1] = (second_half ? -2.0 : 2.0) * cs;
    p.coefficients[2] = second_half ? (c0 + cc) : (c0 - cc);
    return p;
}

} // namespace three_axis_arm_detail

/**
 * @brief Solves the general three-revolute-joint position subproblem for the wrist centre.
 *
 * @details
 * Working in the frame before the row-0 rotation, let `p_w` be the desired wrist centre and
 * `v(w1, w2) = t1 + R1(w1) * (t2 + R2(w2) * t3)`. Joint 1 only rotates `v` about z, so the remaining joints
 * must satisfy `v_z = p_w.z` and `|v|² = |p_w|²`. With `W = t2 + R2(w2)*t3` written as
 * `W_x = a2 + q`, `W_y = -sa2*d23 + ca2*u`, `W_z = ca2*d23 + sa2*u`, the pair `(q, u)` lies on the circle
 * `q² + u² = rho3²`, and both position constraints are linear in `(q, u)` for a fixed `w1`. Eliminating
 * `(q, u)` gives a univariate trig polynomial in `w1` (degree ≤ 8 after clearing denominators), solved by
 * root isolation on two bounded tangent charts. Each root recovers the one or two `(q, u)` points on its
 * line/circle intersection, filters them by the other linear equation, recovers `w2`, and finally chooses `w0`
 * from the horizontal direction of `p_w` and `v`.
 *
 * At a shoulder singularity (`p_w` and `v` both on the base z axis) `w0` is unobservable; the solver uses
 * `preferred_shoulder_w0` (the caller's in-bounds seed representative) and relies on wrist solving and final FK
 * verification for soundness.
 *
 * @param model Validated first-three-joint position model.
 * @param wrist_center Desired wrist centre in the frame after the row-0 fixed translation (`T0_fixed⁻¹`).
 * @param preferred_shoulder_w0 Representative used for the unobservable joint-1 angle at a shoulder singularity.
 * @return Up to the distinct 2π-equivalent arm angle triples `{w0, w1, w2}`; empty when unreachable.
 */
inline std::vector<std::array<double, 3>> solveThreeAxisArm(const ThreeAxisArmModel& model,
                                                           const math::Vec3d&      wrist_center,
                                                           double preferred_shoulder_w0 = 0.0)
{
    using namespace math;
    using namespace three_axis_arm_detail;

    struct SolutionCandidate {
        std::array<double, 3> angles{};
        double                residual{};
    };
    std::vector<SolutionCandidate> candidates;
    const double                   px             = wrist_center.x;
    const double                   py             = wrist_center.y;
    const double                   pz             = wrist_center.z;
    const double                   target_norm_sq = px * px + py * py + pz * pz;
    if (!isFinite(px) || !isFinite(py) || !isFinite(pz) || !isFinite(target_norm_sq))
        return {};
    if (!isFinite(model.rho3Sq) || !(model.rho3Sq > 0.0))
        return {};

    const double a1      = model.a1;
    const double d1      = model.d1;
    const double a2      = model.a2;
    const double sa1     = model.sa1;
    const double ca1     = model.ca1;
    const double sa2     = model.sa2;
    const double ca2     = model.ca2;
    const double d23     = model.d23;
    const double rho3_sq = model.rho3Sq;

    const double z1 = pz - d1 * ca1;
    const double k =
        0.5 * (target_norm_sq - (a1 * a1 + d1 * d1 + a2 * a2 + d23 * d23 + rho3_sq));
    if (!isFinite(z1) || !isFinite(k))
        return {};
    const double length_scale =
        std::max({ std::abs(pz), std::hypot(a1, d1), std::hypot(a2, d23), std::sqrt(rho3_sq) });
    if (!(length_scale > 0.0))
        return {};

    const ArmAffineSystem affine{
        .A11 = { 0.0, sa1, 0.0 },
        .A12 = { ca1 * sa2, 0.0, sa1 * ca2 },
        .A21 = { a2, 0.0, a1 },
        .A22 = { d1 * sa2, -a1 * ca2, 0.0 },
        .B1  = { z1 - ca1 * ca2 * d23, -sa1 * a2, sa1 * sa2 * d23 },
        .B2  = { k - d1 * ca2 * d23, -a1 * sa2 * d23, -a1 * a2 },
    };

    auto constraintPolynomial = [&](bool second_half) -> std::optional<Polynomial> {
        // Every system entry is affine in sin(w1)/cos(w1); clear the positive chart denominator (1+t²).
        const auto make = [&](const TrigAffine& expression) {
            return affineToChartPolynomial(expression.c0, expression.cs, expression.cc, second_half);
        };
        const Polynomial A11 = make(affine.A11);
        const Polynomial A12 = make(affine.A12);
        const Polynomial A21 = make(affine.A21);
        const Polynomial A22 = make(affine.A22);
        const Polynomial B1  = make(affine.B1);
        const Polynomial B2  = make(affine.B2);

        const Polynomial det =
            subtractPolynomials(multiplyPolynomials(A11, A22), multiplyPolynomials(A12, A21));
        const Polynomial nq =
            subtractPolynomials(multiplyPolynomials(B1, A22), multiplyPolynomials(A12, B2));
        const Polynomial nu =
            subtractPolynomials(multiplyPolynomials(A11, B2), multiplyPolynomials(B1, A21));
        Polynomial g = addPolynomials(multiplyPolynomials(nq, nq), multiplyPolynomials(nu, nu));
        g            = subtractPolynomials(
            g, scalePolynomial(multiplyPolynomials(det, det), rho3_sq));
        Polynomial normalized = g;
        if (!normalizePolynomial(normalized))
            return std::nullopt;
        return g;
    };

    auto appendSolution = [&](const std::array<double, 3>& candidate, double residual) {
        for (double value : candidate)
            if (!isFinite(value))
                return;
        for (auto& existing : candidates) {
            bool same = true;
            for (std::size_t i = 0; i < candidate.size(); ++i) {
                if (std::abs(normalizeAngle(existing.angles[i] - candidate[i])) > kArmAngleTol) {
                    same = false;
                    break;
                }
            }
            if (same) {
                if (residual < existing.residual)
                    existing = { candidate, residual };
                return;
            }
        }
        candidates.push_back({ candidate, residual });
    };

    auto recoverArmCandidate = [&](double w1, double q, double u, std::array<double, 3>& candidate,
                                   double& residual) -> bool {
        const double c2_num = model.t3x * q + model.t3y * u;
        const double s2_num = -model.t3y * q + model.t3x * u;
        const double norm   = std::hypot(c2_num, s2_num);
        if (!isFinite(norm) || !(norm > 0.0))
            return false;
        const double w2 = std::atan2(s2_num, c2_num);
        if (!isFinite(w2))
            return false;

        // Recompute q/u from the emitted angle so the wrist-centre residual reflects the actual joint value.
        const double c2 = std::cos(w2);
        const double s2 = std::sin(w2);
        const double q_used = c2 * model.t3x - s2 * model.t3y;
        const double u_used = s2 * model.t3x + c2 * model.t3y;

        const double W_x = a2 + q_used;
        const double W_y = -sa2 * d23 + ca2 * u_used;
        const double W_z = ca2 * d23 + sa2 * u_used;

        const double S = std::sin(w1);
        const double C = std::cos(w1);
        const double U = C * W_x - S * W_y;
        const double V = S * W_x + C * W_y;

        const double vx = a1 + U;
        const double vy = -d1 * sa1 + ca1 * V - sa1 * W_z;
        const double vz = d1 * ca1 + sa1 * V + ca1 * W_z;

        const double rho_p = std::hypot(px, py);
        const double geometry_scale = std::max(
            { std::abs(pz), std::hypot(a1, d1), std::hypot(a2, d23), std::sqrt(rho3_sq) });
        const double shoulder_tol = kArmGeomTol * geometry_scale;
        double       w0 = 0.0;
        if (!(rho_p <= shoulder_tol)) {
            w0 = normalizeAngle(std::atan2(py, px) - std::atan2(vy, vx));
            if (!isFinite(w0))
                return false;
        }
        else if (isFinite(preferred_shoulder_w0)) {
            w0 = preferred_shoulder_w0;
        }
        const double c0 = std::cos(w0);
        const double s0 = std::sin(w0);
        const double px_est = c0 * vx - s0 * vy;
        const double py_est = s0 * vx + c0 * vy;
        residual = std::hypot(px_est - px, py_est - py, vz - pz);

        candidate = { w0, w1, w2 };
        return true;
    };

    for (int chart = 0; chart < 2; ++chart) {
        const auto poly = constraintPolynomial(chart == 1);
        if (!poly)
            continue;
        std::vector<double> roots;
        roots.reserve(8);
        collectRealRoots(*poly, -1.0, 1.0, roots);

        for (double t : roots) {
            const double w1 = (chart == 0) ? 2.0 * std::atan(t) : PI + 2.0 * std::atan(t);
            if (!isFinite(w1))
                continue;

            const double S   = std::sin(w1);
            const double C   = std::cos(w1);
            const double A11 = affine.A11.evaluate(S, C);
            const double A12 = affine.A12.evaluate(S, C);
            const double A21 = affine.A21.evaluate(S, C);
            const double A22 = affine.A22.evaluate(S, C);
            const double B1  = affine.B1.evaluate(S, C);
            const double B2  = affine.B2.evaluate(S, C);
            if (!isFinite(A11) || !isFinite(A12) || !isFinite(A21) || !isFinite(A22) || !isFinite(B1)
                || !isFinite(B2))
                continue;

            // Intersect one linear equation (the better-conditioned row) with the radial circle
            // q² + u² = rho3², then filter candidates by the other equation. This avoids dividing by a nearly
            // zero determinant at an arm singularity and returns both q2 branches when the rows are dependent.
            const double norm1_sq = A11 * A11 + A12 * A12;
            const double norm2_sq = A21 * A21 + A22 * A22;
            const bool   use_row2 = norm2_sq > norm1_sq;
            const double a        = use_row2 ? A21 : A11;
            const double b        = use_row2 ? A22 : A12;
            const double c        = use_row2 ? B2 : B1;
            const double oa       = use_row2 ? A11 : A21;
            const double ob       = use_row2 ? A12 : A22;
            const double oc       = use_row2 ? B1 : B2;
            const double row_norm = std::hypot(a, b);
            if (!(row_norm > 0.0) || !isFinite(row_norm))
                continue;

            const double an = a / row_norm;
            const double bn = b / row_norm;
            const double cn = c / row_norm;
            if (!isFinite(an) || !isFinite(bn) || !isFinite(cn))
                continue;

            const double circle_tol = 1e-6 * length_scale * length_scale;
            double       h_sq       = rho3_sq - cn * cn;
            if (h_sq < -circle_tol)
                continue;
            h_sq = std::max(0.0, h_sq);
            const double h      = std::sqrt(h_sq);
            const double foot_x = cn * an;
            const double foot_u = cn * bn;
            const double perp_x = -bn;
            const double perp_u = an;

            const double other_norm = std::hypot(oa, ob);
            const double row_scale  = use_row2 ? length_scale : length_scale * length_scale;
            const double other_scale =
                std::max({ row_scale, std::abs(oc), other_norm * std::sqrt(std::max(0.0, rho3_sq)) });
            const double other_tol = 1e-7 * other_scale;

            const int branches = (h <= 1e-12 * length_scale) ? 1 : 2;
            for (int branch = 0; branch < branches; ++branch) {
                const double sign = (branch == 0) ? 1.0 : -1.0;
                const double q    = foot_x + sign * h * perp_x;
                const double u    = foot_u + sign * h * perp_u;
                if (!isFinite(q) || !isFinite(u))
                    continue;
                if (std::abs(oa * q + ob * u - oc) > other_tol)
                    continue;

                std::array<double, 3> candidate{};
                double                residual = 0.0;
                if (recoverArmCandidate(w1, q, u, candidate, residual))
                    appendSolution(candidate, residual);
            }
        }
    }
    std::vector<std::array<double, 3>> solutions;
    solutions.reserve(candidates.size());
    for (const auto& candidate : candidates)
        solutions.push_back(candidate.angles);
    return solutions;
}

} // namespace detail

VN_ROBOTICS_KINEMATICS_NS_END
