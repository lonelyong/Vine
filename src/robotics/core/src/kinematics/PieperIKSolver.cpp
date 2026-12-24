#include <vine/robotics/kinematics/PieperIKSolver.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <span>

#include <vine/math/Math.hpp>
#include <vine/math/Transform3.hpp>
#include <vine/robotics/kinematics/DHParameter.hpp>
#include <vine/robotics/kinematics/DHTransformConverter.hpp>

#include "JointLimitUtils.hpp"
#include "MdhChainConverter.hpp"
#include "PoseValidation.hpp"
#include "ThreeAxisArmSolver.hpp"

VN_ROBOTICS_KINEMATICS_NS_BEGIN

namespace
{

/* Tolerances */
constexpr double kEpsAbs   = 1e-8;
constexpr double kEpsGeom  = 1e-10;
constexpr double kEpsSin   = 1e-6; // twist parallelism / perpendicularity
constexpr double kPosTol   = 1e-4;
constexpr double kRotTol   = 1e-4;
constexpr double kJointTol = 1e-6;
constexpr double kAngleTol = 1e-8;
constexpr double kWristRegularTol = 1e-20;

template <std::size_t N>
bool allFinite(const std::array<double, N>& values)
{
    for (double value : values) {
        if (!std::isfinite(value))
            return false;
    }
    return true;
}

bool hasFiniteMdhTable(const std::array<DHParameter, 6>& mdh)
{
    for (const DHParameter& row : mdh) {
        if (!std::isfinite(row.a) || !std::isfinite(row.alpha) || !std::isfinite(row.d)
            || !std::isfinite(row.theta))
            return false;
    }
    return true;
}

/// Geometric spherical-wrist check on the converted table: axes of joints 4, 5 and 6 share one point.
bool hasSphericalWrist(const std::array<DHParameter, 6>& mdh)
{
    // a4 = 0 and d5 = 0 put the joint-5 origin (and its axis line) at the joint-4 frame origin; a5 = 0 puts the
    // joint-6 axis through that same point. The joint-4 axis itself already passes through its output origin.
    return std::abs(mdh[4].a) <= kEpsGeom && std::abs(mdh[4].d) <= kEpsGeom
           && std::abs(mdh[5].a) <= kEpsGeom;
}

/// Consecutive wrist axes may not be parallel/anti-parallel: that leaves the wrist orientation under-determined.
bool hasNonDegenerateWristTwists(const std::array<DHParameter, 6>& mdh)
{
    return std::abs(std::sin(mdh[4].alpha)) > kEpsSin && std::abs(std::sin(mdh[5].alpha)) > kEpsSin;
}

} // namespace

PieperIKSolver::PieperIKSolver(const std::vector<DofInfo>& dofs)
  : ClosedFormIKSolver(dofs)
{
    // Assume "unsupported" until every structural precondition below has passed, but retain the base-class
    // rejection of non-finite/degenerate descriptors.
    const bool base_valid = is_valid_;
    is_valid_             = false;
    if (!base_valid)
        return;

    // Convert the chain from axis/origin form into an equivalent MDH parameterization; the physical joint axes
    // alone decide whether a real device definition (translations plus x/y axes) is a spherical-wrist Pieper robot.
    const auto model = detail::mdhChainFromDofs(std::span<const DofInfo>(dofs_));
    if (!model)
        return;

    mdh_base_ = model->base;
    mdh_end_  = model->end;
    for (int i = 0; i < 6; ++i) {
        // Solve in the total angle wᵢ = θᵢ + qᵢ: the nominal θ of a converted MDH row commutes with Tz and can be
        // folded into the joint variable, so the solver stores θ = 0 and converts q at the boundary.
        theta_offset_[i] = model->mdh[i].theta;
        mdh_[i]          = model->mdh[i];
        mdh_[i].theta    = 0.0;
    }
    if (!hasFiniteMdhTable(mdh_))
        return;

    // Geometric class validation is separate from the closed-form derivation: it names the actual structural
    // preconditions of the 456 spherical-wrist class rather than the parameters one arm formula happened to divide by.
    if (!hasSphericalWrist(mdh_))
        return;
    if (!hasNonDegenerateWristTwists(mdh_))
        return;
    const auto arm_model = detail::makeThreeAxisArmModel(mdh_);
    if (!arm_model || !detail::hasFullArmPositioningRank(*arm_model))
        return;

    is_valid_ = true;
}

namespace
{

/* Angle utilities */
inline double wrapAngle(double a)
{
    return math::normalizeAngle(a);
}

inline double angleDiff(double a, double b)
{
    double d = std::abs(wrapAngle(a) - wrapAngle(b));
    return (d > math::PI) ? math::PI_TWO - d : d;
}

/* Pose error */
struct PoseError {
    double pos;
    double rot;
};

inline PoseError computePoseError(const math::Isometry3d& T, const math::Isometry3d& target)
{
    using namespace math;
    const double dx = T.translation.x - target.translation.x;
    const double dy = T.translation.y - target.translation.y;
    const double dz = T.translation.z - target.translation.z;
    if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(dz))
        return { std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity() };

    // Normalise explicitly and reject a degenerate relative quaternion, so a zero/NaN quaternion cannot read as a
    // zero rotation error. atan2(|v|, |w|) is numerically stable near both identity (unlike acos(1 - ε)) and π.
    Quatd      q  = T.rotation * target.rotation.conj();
    const double n2 = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    if (!std::isfinite(n2) || !(n2 > 0.0))
        return { std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity() };
    const double inv_n = 1.0 / std::sqrt(n2);
    q.x *= inv_n;
    q.y *= inv_n;
    q.z *= inv_n;
    q.w *= inv_n;
    const double v = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z);
    const double angle = 2.0 * std::atan2(v, std::abs(q.w));
    return { std::sqrt(dx * dx + dy * dy + dz * dz), angle };
}

/* MDH forward kinematics */
math::Isometry3d fkMdh(std::span<const DHParameter> dh, std::span<const double> q)
{
    math::Isometry3d T;
    for (size_t i = 0; i < dh.size(); ++i) T = T * mdhToTransform(dh[i], 0.0, q[i]);
    return T;
}

/* Physical MDH FK keeping each row's nominal angle separate from the joint value. This evaluates the same chain as
 * the public axis/origin form (`origin_i * Rot(z, q_i)`) and does not lose nominal offsets when q_i is huge. */
math::Isometry3d fkMdhSeparated(std::span<const DHParameter> mdh,
                                const std::array<double, 6>& theta_offset,
                                const std::array<double, 6>& q_real)
{
    using namespace math;
    Isometry3d T;
    for (std::size_t i = 0; i < mdh.size() && i < 6; ++i) {
        DHParameter row = mdh[i];
        row.theta       = theta_offset[i];
        const Isometry3d origin = mdhToTransform(row, 0.0, 0.0);
        const Isometry3d motion(Point3d(0.0, 0.0, 0.0), Quatd(q_real[i], Vec3d(0.0, 0.0, 1.0)));
        T = T * origin * motion;
    }
    return T;
}

/* Public axis/origin chain FK for final soundness verification. */
math::Isometry3d fkAxisChain(const std::vector<DofInfo>& dofs, const Q& q)
{
    using namespace math;
    Isometry3d T;
    for (std::size_t i = 0; i < dofs.size() && i < q.size(); ++i) {
        T = T * dofs[i].origin
            * Isometry3d(Point3d(0.0, 0.0, 0.0), Quatd(q[i], dofs[i].axis));
    }
    return T;
}

/* A·cos(x) + B·sin(x) = C */
int solveTrig(double A, double B, double C, double sol[2])
{
    if (!std::isfinite(A) || !std::isfinite(B) || !std::isfinite(C))
        return 0;
    const double norm = std::hypot(A, B);
    if (!std::isfinite(norm) || norm < kEpsAbs)
        return 0;
    double rhs = C / norm;
    if (!std::isfinite(rhs) || rhs > 1.0 + kEpsAbs || rhs < -1.0 - kEpsAbs)
        return 0;
    rhs              = std::clamp(rhs, -1.0, 1.0);
    const double phi = std::atan2(B, A);
    const double ac  = std::acos(rhs);
    if (!std::isfinite(phi) || !std::isfinite(ac))
        return 0;
    sol[0]           = wrapAngle(phi + ac);
    sol[1]           = wrapAngle(phi - ac);
    if (!std::isfinite(sol[0]) || !std::isfinite(sol[1]))
        return 0;
    return (angleDiff(sol[0], sol[1]) < kAngleTol) ? 1 : 2;
}

enum class AddStatus
{
    Added,
    Duplicate,
    Rejected,
};

// Snaps a solved value within the joint-limit tolerance onto the exact bounds; rejects true violations.
bool snapJointValueToBounds(double& value, const DofInfo& dof, bool check_limits)
{
    if (!std::isfinite(value))
        return false;
    if (!check_limits || !dof.isBounded())
        return true;
    const double lower = dof.lower;
    const double upper = dof.upper;
    if (value >= lower && value <= upper)
        return true;
    if (value < lower && lower - value <= detail::kJointLimitTolerance) {
        value = lower;
        return true;
    }
    if (value > upper && value - upper <= detail::kJointLimitTolerance) {
        value = upper;
        return true;
    }
    return false;
}

// addSolution – limit check → FK verify → convert total angle to q → dedup → store
AddStatus addSolution(std::span<const DHParameter> mdh,
                      const math::Isometry3d&      target,
                      const std::array<double, 6>& q_total_raw,
                      std::span<const DofInfo>     internal_dofs,
                      const std::array<double, 6>& theta_offset,
                      bool                         check_limits,
                      std::vector<Q>&              solutions)
{
    using namespace math;

    if (!allFinite(q_total_raw))
        return AddStatus::Rejected;
    std::array<double, 6> q_total = q_total_raw;
    if (check_limits && !internal_dofs.empty()) {
        for (int i = 0; i < 6; ++i) {
            if (!detail::equivalentInRange(q_total_raw[i], internal_dofs[i], q_total[i]))
                return AddStatus::Rejected;
        }
    }
    if (!allFinite(q_total))
        return AddStatus::Rejected;

    // The solver's total angle wᵢ is θ₀ᵢ + qᵢ (the converted MDH table rotates about the aligned local +z axis).
    // Evaluate the physical chain with the row's nominal angle kept separate so a huge qᵢ cannot absorb θ₀ᵢ by
    // rounding and pass FK with a different public joint value.
    std::array<double, 6> q_real{};
    for (int i = 0; i < 6; ++i) {
        q_real[i] = q_total[i] - theta_offset[i];
        if (!std::isfinite(q_real[i]))
            return AddStatus::Rejected;
    }

    const Isometry3d T06          = fkMdhSeparated(mdh, theta_offset, q_real);
    const auto [pos_err, rot_err] = computePoseError(T06, target);
    // Fail-closed: NaN/Inf errors must reject the branch, never slip through an error > tolerance test.
    if (!std::isfinite(pos_err) || !std::isfinite(rot_err) || !(pos_err <= kPosTol) || !(rot_err <= kRotTol))
        return AddStatus::Rejected;

    for (const auto& existing : solutions) {
        bool same = true;
        for (int i = 0; i < 6; ++i)
            if (angleDiff(existing[i], q_real[i]) > kJointTol) {
                same = false;
                break;
            }
        if (same)
            return AddStatus::Duplicate;
    }

    Q sol;
    for (int i = 0; i < 6; ++i) sol.push_back(q_real[i]);
    solutions.push_back(std::move(sol));
    return AddStatus::Added;
}

/* Wrist decomposition helpers
   R_wrist = Rz(θ₄) · Rx(α₄) · Rz(θ₅) · Rx(α₅) · Rz(θ₆) */
struct WristContext {
    std::span<const DHParameter> mdh;
    const math::Isometry3d&      target;
    std::array<double, 3>        arm_q;
    std::span<const DofInfo>     dofs;
    bool                         check_limits;
    std::array<double, 6>        seed;
    math::Mat3d                  R;        // rotation matrix of R_wrist
    math::Quatd                  rotation; // R_wrist as a quaternion (used by the singular path)
    double                       ca4, sa4, ca5, sa5;
    const std::array<double, 6>& theta_offset;
};

/* Path A.1: regular non-singular */
void solveWristRegular(WristContext& ctx, double theta5, std::vector<Q>& solutions)
{
    const auto&  R  = ctx.R;
    const double s5 = std::sin(theta5), c5 = std::cos(theta5);
    const double P     = ctx.sa5 * s5;
    const double Qw    = ctx.ca4 * ctx.sa5 * c5 + ctx.sa4 * ctx.ca5;
    const double denom = P * P + Qw * Qw;
    if (!(denom > kWristRegularTol))
        return; // falls through to singular

    // [r₁₃; r₂₃] = [P, Qw; −Qw, P] · [c₄; s₄]
    const double c4     = (P * R(0, 2) - Qw * R(1, 2)) / denom;
    const double s4     = (Qw * R(0, 2) + P * R(1, 2)) / denom;
    const double theta4 = std::atan2(s4, c4);

    // θ₆ from Aᵀ · R_wrist  (A = Rz₄·Rxα₄·Rz₅·Rxα₅)
    const double c4_ = std::cos(theta4), s4_ = std::sin(theta4);
    const double A00 = c4_ * c5 - s4_ * ctx.ca4 * s5;
    const double A10 = s4_ * c5 + c4_ * ctx.ca4 * s5;
    const double A20 = ctx.sa4 * s5;
    const double M01 = -ctx.ca5 * s5;
    const double M11 = ctx.ca4 * ctx.ca5 * c5 - ctx.sa4 * ctx.sa5;
    const double M21 = ctx.sa4 * ctx.ca5 * c5 + ctx.ca4 * ctx.sa5;
    const double A01 = c4_ * M01 - s4_ * M11;
    const double A11 = s4_ * M01 + c4_ * M11;

    const double c6     = A00 * R(0, 0) + A10 * R(1, 0) + A20 * R(2, 0);
    const double s6     = A01 * R(0, 0) + A11 * R(1, 0) + M21 * R(2, 0);
    const double theta6 = std::atan2(s6, c6);

    (void)addSolution(ctx.mdh, ctx.target, { ctx.arm_q[0], ctx.arm_q[1], ctx.arm_q[2], theta4, theta5, theta6 }, ctx.dofs,
                      ctx.theta_offset, ctx.check_limits, solutions);
}

/* Path A.2: θ₅ singular (s₅ ≈ 0) — wrist folded */
void solveWristSingular(WristContext& ctx, double theta5, std::vector<Q>& solutions)
{
    using namespace math;

    // R_wrist = Rz(w₄)·N·Rz(w₆), with N = Rx(α₄)·Rz(w₅)·Rx(α₅).
    const Quatd q_N = Quatd(ctx.mdh[4].alpha, Vec3d(1.0, 0.0, 0.0)) * Quatd(theta5, Vec3d(0.0, 0.0, 1.0))
                     * Quatd(ctx.mdh[5].alpha, Vec3d(1.0, 0.0, 0.0));

    auto theta6_for = [&](double w4_arg) -> double {
        if (!std::isfinite(w4_arg))
            return std::numeric_limits<double>::quiet_NaN();
        // Rz is 2π-periodic; reduce before building the quaternion so a very large seed/angle is O(1) and does not
        // lose the fractional turn in sin/cos argument reduction.
        const double w4 = normalizeAngle(w4_arg);
        if (!std::isfinite(w4))
            return std::numeric_limits<double>::quiet_NaN();
        // N⁻¹·Rz(−w₄)·R_wrist = Rz(w₆) holds for every representable target; read the angle off the rotated x axis.
        const Quatd q_rest = q_N.conj() * Quatd(-w4, Vec3d(0.0, 0.0, 1.0)) * ctx.rotation;
        const Vec3d xr     = q_rest * Vec3d(1.0, 0.0, 0.0);
        const double angle = std::atan2(xr.y, xr.x);
        return std::isfinite(angle) ? angle : std::numeric_limits<double>::quiet_NaN();
    };

    auto add_with_bounds = [&](double w4_raw) -> AddStatus {
        if (!std::isfinite(w4_raw))
            return AddStatus::Rejected;
        double w4 = w4_raw;
        if (ctx.check_limits && ctx.dofs.size() >= 6 && !detail::equivalentInRange(w4_raw, ctx.dofs[3], w4))
            return AddStatus::Rejected;
        double w6 = theta6_for(w4);
        if (!std::isfinite(w6))
            return AddStatus::Rejected;
        if (ctx.check_limits && ctx.dofs.size() >= 6 && !detail::equivalentInRange(w6, ctx.dofs[5], w6))
            return AddStatus::Rejected;
        return addSolution(ctx.mdh, ctx.target, { ctx.arm_q[0], ctx.arm_q[1], ctx.arm_q[2], w4, theta5, w6 }, ctx.dofs,
                           ctx.theta_offset, ctx.check_limits, solutions);
    };

    auto succeeded = [](AddStatus status) { return status != AddStatus::Rejected; };

    // The third column of Rz(w₄)·N·Rz(w₆) is Rz(w₄)·N·z (Rz(w₆) leaves z fixed). When that vector has an xy
    // component, w₄ is recovered from the target; when N·z is parallel to z the wrist is genuinely folded (w₄ and w₆
    // trade off along a one-parameter family) and no single value of w₄ is observable.
    const Vec3d  w     = ctx.rotation * Vec3d(0.0, 0.0, 1.0);
    const Vec3d  v     = q_N * Vec3d(0.0, 0.0, 1.0);
    const double v_xy2 = v.x * v.x + v.y * v.y;
    const double w_xy2 = w.x * w.x + w.y * w.y;

    if (v_xy2 > kEpsGeom && w_xy2 > kEpsGeom) {
        const double theta4 = normalizeAngle(std::atan2(w.y, w.x) - std::atan2(v.y, v.x));
        (void)add_with_bounds(theta4);
        return;
    }
    if (v_xy2 > kEpsGeom || w_xy2 > kEpsGeom) {
        // N·z and R_wrist·z disagree: the target does not have the folded-wrist form.
        return;
    }

    // Folded wrist: the exact relation is w₆ ≡ s·w₄ + c (mod 2π) with s = ±1 and c = theta6_for(0). First try the
    // seed's w₄, then solve the two bounded intervals exactly as the intersection
    //     w₄ ∈ [L₄, U₄]  ∩  ⋃_m [A_lo + m·2π, A_hi + m·2π],
    // where A is the image of [L₆, U₆] under w₄ = s·(w₆ − c). Clamping w₄ directly is wrong: it changes the
    // folded relation instead of selecting a whole-turn-equivalent value, so a feasible pair can be missed.
    const AddStatus seeded = add_with_bounds(ctx.seed[3]);
    if (succeeded(seeded))
        return;

    if (!ctx.check_limits || ctx.dofs.size() < 6)
        return;

    const auto& dof4 = ctx.dofs[3];
    const auto& dof6 = ctx.dofs[5];
    const bool  b4   = dof4.isBounded();
    const bool  b6   = dof6.isBounded();

    if (!b4 && !b6) {
        // No limits: the seed's family member should already have been accepted; try zero as a finite fallback.
        (void)add_with_bounds(0.0);
        return;
    }

    const double t6_0 = theta6_for(0.0);
    const double t6_1 = theta6_for(1.0);
    if (!std::isfinite(t6_0) || !std::isfinite(t6_1))
        return;
    const double slope_delta = normalizeAngle(t6_1 - t6_0);
    const double slope       = (slope_delta >= 0.0) ? 1.0 : -1.0;

    if (b4 && !b6) {
        // w₄ is bounded and w₆ is free: any in-range w₄ is a solution. Prefer the seed's equivalent representative;
        // if none exists in the interval, the ordinary nearest projection to the interval is the best fallback.
        double w4 = ctx.seed[3];
        double equivalent = 0.0;
        if (detail::equivalentInRange(ctx.seed[3], dof4, equivalent))
            w4 = equivalent;
        else
            w4 = std::clamp(ctx.seed[3], dof4.lower, dof4.upper);
        if (succeeded(add_with_bounds(w4)))
            return;
        const double fallbacks[] = { dof4.lower, dof4.upper, 0.5 * (dof4.lower + dof4.upper) };
        for (double candidate : fallbacks) {
            if (succeeded(add_with_bounds(candidate)))
                return;
        }
        return;
    }

    if (!b4 && b6) {
        // w₆ is bounded and w₄ is free. Choose a w₆ representative in [L₆, U₆] nearest the seed's ideal w₆, then
        // map it back through w₄ = s·(w₆ − c); the free w₄ is canonicalized to the seed's nearest representative later.
        const double ideal6 = theta6_for(ctx.seed[3]);
        if (!std::isfinite(ideal6))
            return;
        double target6 = ideal6;
        double equivalent6 = 0.0;
        if (detail::equivalentInRange(ideal6, dof6, equivalent6)) {
            target6 = equivalent6;
        }
        else {
            const double dl = std::abs(normalizeAngle(dof6.lower - ideal6));
            const double du = std::abs(normalizeAngle(dof6.upper - ideal6));
            target6 = (dl <= du) ? dof6.lower : dof6.upper;
        }
        auto try_for_target6 = [&](double target) -> bool {
            if (!std::isfinite(target))
                return false;
            const double w4 = slope * (target - t6_0);
            return succeeded(add_with_bounds(w4));
        };
        if (try_for_target6(target6))
            return;
        if (try_for_target6(dof6.lower))
            return;
        if (try_for_target6(dof6.upper))
            return;
        return;
    }

    // Both w₄ and w₆ bounded. Work in long double and reduce the periodic lattice around the interval; all integer
    // indices are small relative to the bounds because the seed itself is never converted to a huge index.
    const long double period = static_cast<long double>(PI_TWO);
    const long double lo4    = static_cast<long double>(dof4.lower);
    const long double hi4    = static_cast<long double>(dof4.upper);
    const long double lo6    = static_cast<long double>(dof6.lower);
    const long double hi6    = static_cast<long double>(dof6.upper);
    const long double c      = static_cast<long double>(t6_0);
    const long double tol    = static_cast<long double>(detail::kJointLimitTolerance);

    // w₆ ≡ s·w₄ + c  ⇔  w₄ ≡ s·(w₆ - c). For s=+1 this is [L₆-c, U₆-c]; for s=-1 it is [c-U₆, c-L₆].
    const long double A_lo = (slope > 0.0) ? (lo6 - c) : (c - hi6);
    const long double A_hi = (slope > 0.0) ? (hi6 - c) : (c - lo6);
    // Expand only by the bound-snap tolerance; the candidate is clamped to [L₄, U₄] and add_with_bounds() maps w₆
    // back with equivalentInRange(), which snaps to the exact strict bound, so the emitted angles remain in range.
    const long double A_lo_eff = A_lo - tol;
    const long double A_hi_eff = A_hi + tol;
    if (!std::isfinite(A_lo_eff) || !std::isfinite(A_hi_eff) || !(A_hi_eff >= A_lo_eff))
        return;

    const long double m_min = std::ceil((lo4 - A_hi_eff) / period);
    const long double m_max = std::floor((hi4 - A_lo_eff) / period);
    if (!std::isfinite(m_min) || !std::isfinite(m_max) || m_min > m_max)
        return;

    const long double seed4 = static_cast<long double>(ctx.seed[3]);
    const long double m_seed = std::floor((seed4 - A_lo) / period);
    std::array<long double, 6> m_candidates{};
    std::size_t                m_count = 0;
    auto add_m = [&](long double m) {
        if (!std::isfinite(m))
            return;
        m = std::clamp(m, m_min, m_max);
        for (std::size_t j = 0; j < m_count; ++j)
            if (m_candidates[j] == m)
                return;
        if (m_count < m_candidates.size())
            m_candidates[m_count++] = m;
    };
    add_m(m_min);
    add_m(m_max);
    add_m(m_seed - 1.0L);
    add_m(m_seed);
    add_m(m_seed + 1.0L);
    add_m(m_seed + 2.0L);

    struct Candidate {
        long double point;
        long double distance;
    };
    std::array<Candidate, 24> candidates{};
    std::size_t               candidate_count = 0;
    auto add_candidate = [&](long double point) {
        if (!std::isfinite(point))
            return;
        point = std::clamp(point, lo4, hi4);
        for (std::size_t j = 0; j < candidate_count; ++j)
            if (candidates[j].point == point)
                return;
        if (candidate_count < candidates.size())
            candidates[candidate_count++] = { point, std::abs(point - seed4) };
    };
    for (std::size_t j = 0; j < m_count; ++j) {
        const long double base = m_candidates[j] * period;
        const long double j_lo = std::max(lo4, A_lo_eff + base);
        const long double j_hi = std::min(hi4, A_hi_eff + base);
        if (!(j_lo <= j_hi))
            continue;
        add_candidate(std::clamp(seed4, j_lo, j_hi));
        add_candidate(j_lo);
        add_candidate(j_hi);
        add_candidate(0.5L * (j_lo + j_hi));
    }
    if (candidate_count == 0)
        return;
    std::sort(candidates.begin(), candidates.begin() + static_cast<std::ptrdiff_t>(candidate_count),
              [](const Candidate& a, const Candidate& b) { return a.distance < b.distance; });
    for (std::size_t j = 0; j < candidate_count; ++j) {
        const double w4 = static_cast<double>(candidates[j].point);
        if (!std::isfinite(w4))
            continue;
        // A long-double point inside [L₄,U₄] may round by half an ulp; clamp the converted double to the exact
        // double bounds before calling add_with_bounds(), which re-checks the strict bound.
        const double w4_clamped = std::clamp(w4, dof4.lower, dof4.upper);
        if (succeeded(add_with_bounds(w4_clamped)))
            return;
    }
}

// solveWrist – dispatch
void solveWrist(const DHParameter*           mdh,
                const math::Isometry3d&      target,
                const std::array<double, 3>& arm_q,
                const math::Quatd&           q_03,
                std::span<const DofInfo>     dofs,
                const std::array<double, 6>& seed,
                const std::array<double, 6>& theta_offset,
                bool                         check_limits,
                std::vector<Q>&              solutions)
{
    using namespace math;

    // R_wrist = Rot_x(−α₃) · R₀₃ᵀ · R_target
    Quatd q_36 = q_03.conj() * target.rotation;
    Quatd q_rx_neg_a3(std::sin(-mdh[3].alpha * 0.5), 0.0, 0.0, std::cos(-mdh[3].alpha * 0.5));
    Quatd q_wrist = (q_rx_neg_a3 * q_36).normalized();

    WristContext ctx{
        .mdh          = { mdh, 6 },
        .target       = target,
        .arm_q        = arm_q,
        .dofs         = dofs,
        .check_limits = check_limits,
        .seed         = seed,
        .R            = rotate3x3(q_wrist),
        .rotation     = q_wrist,
        .ca4          = std::cos(mdh[4].alpha),
        .sa4          = std::sin(mdh[4].alpha),
        .ca5          = std::cos(mdh[5].alpha),
        .sa5          = std::sin(mdh[5].alpha),
        .theta_offset = theta_offset,
    };

    // sin α₄ and sin α₅ are non-zero for every robot accepted by the constructor, so cos θ₅
    // is always recoverable from R_wrist(2,2).
    double c5 = (ctx.ca4 * ctx.ca5 - ctx.R(2, 2)) / (ctx.sa4 * ctx.sa5);
    if (!std::isfinite(c5))
        return;
    c5 = std::clamp(c5, -1.0, 1.0);

    double theta5 = std::acos(c5);
    // Near a folded wrist (|cos θ₅| ≈ 1) R(2,2) loses sin²θ₅ in its last bits. The first two wrist-rotation entries
    // carry |sin θ₅| linearly through P² + Qw² = R(0,2)² + R(1,2)²; use that to recover the small angle when the
    // regular branch is still observable, instead of rounding it to exactly 0/π.
    if (std::abs(c5) > 1.0 - 1e-8) {
        const double denom_observed = ctx.R(0, 2) * ctx.R(0, 2) + ctx.R(1, 2) * ctx.R(1, 2);
        const double qw_at_fold    = ctx.ca4 * ctx.sa5 * c5 + ctx.sa4 * ctx.ca5;
        const double p_sq          = denom_observed - qw_at_fold * qw_at_fold;
        if (std::isfinite(p_sq) && p_sq >= 0.0) {
            const double s5_abs = std::sqrt(p_sq) / std::abs(ctx.sa5);
            if (std::isfinite(s5_abs))
                theta5 = std::atan2(std::min(s5_abs, 1.0), c5);
        }
    }

    const double t5_vals[2] = { theta5, -theta5 };
    for (int wb = 0; wb < 2; ++wb) {
        const double s5 = std::sin(t5_vals[wb]);
        const double P  = ctx.sa5 * s5;
        const double Qw = ctx.ca4 * ctx.sa5 * std::cos(t5_vals[wb]) + ctx.sa4 * ctx.ca5;
        if (P * P + Qw * Qw > kWristRegularTol)
            solveWristRegular(ctx, t5_vals[wb], solutions);
        else
            solveWristSingular(ctx, t5_vals[wb], solutions);
    }
}

/* Recomputes FK for an arm branch, verifies the wrist-centre match, then delegates the wrist solution. */
void tryArmConfiguration(const DHParameter*           mdh,
                         const math::Isometry3d&      t0_inv,
                         const math::Vec3d&           p_w_des,
                         const math::Vec3d&           p_w4,
                         const math::Isometry3d&      target,
                         std::span<const DofInfo>     dofs,
                         const std::array<double, 6>& seed,
                         const std::array<double, 6>& theta_offset,
                         bool                         check_limits,
                         double                       theta1,
                         double                       theta2,
                         double                       theta3,
                         std::vector<Q>&              solutions)
{
    using namespace math;
    if (!std::isfinite(theta1) || !std::isfinite(theta2) || !std::isfinite(theta3))
        return;
    const double     q_arm[3] = { theta1, theta2, theta3 };
    const Isometry3d T03      = fkMdh({ mdh, 3 }, q_arm);
    const Point3d    pw_pt    = t0_inv * (T03 * Point3d(p_w4.x, p_w4.y, p_w4.z));
    const Vec3d      pw_test(pw_pt.x, pw_pt.y, pw_pt.z);
    if ((pw_test - p_w_des).length2() > kPosTol * kPosTol)
        return;
    solveWrist(mdh, target, { theta1, theta2, theta3 }, T03.rotation, dofs, seed, theta_offset, check_limits, solutions);
}

} // anonymous namespace

/* PieperIKSolver::solve */

bool PieperIKSolver::solve(const math::Isometry3d& target, std::vector<Q>& solutions) const
{
    return solve(target, solutions, {});
}

bool PieperIKSolver::solve(const math::Isometry3d& target, std::vector<Q>& solutions, const Q& seed) const
{
    using namespace math;

    solutions.clear();

    // is_valid_ already covers the DOF count; the size check also guards the
    // fixed 6-element indexing done below in case a future edit breaks that link.
    if (!is_valid_ || dofs().size() != 6)
        return false;
    if (!detail::isValidPose(target))
        return false;

    // The MDH model has its own base frame and a fixed post-transform after the last joint: express the requested
    // chain pose in the model's base frame before the derivation sees it.
    const Isometry3d mdh_target = mdh_base_.inverted() * target * mdh_end_.inverted();
    if (!detail::isValidPose(mdh_target))
        return false;

    const auto&        dof_list = dofs();
    const DHParameter* mdh      = mdh_.data();

    // The solver works in the total angle wᵢ = θ₀ᵢ + qᵢ while the caller owns qᵢ. Shift the bounds and the seed
    // into that coordinate once here; addSolution() converts each solution back to qᵢ.
    std::array<DofInfo, 6> internal_dofs;
    for (int i = 0; i < 6; ++i) {
        if (!std::isfinite(theta_offset_[i]))
            return false;
        internal_dofs[i] = dof_list[i];
        if (dof_list[i].isBounded()) {
            internal_dofs[i].lower = theta_offset_[i] + dof_list[i].lower;
            internal_dofs[i].upper = theta_offset_[i] + dof_list[i].upper;
            if (!std::isfinite(internal_dofs[i].lower) || !std::isfinite(internal_dofs[i].upper))
                return false;
        }
        else {
            internal_dofs[i].lower = 0.0;
            internal_dofs[i].upper = 0.0;
        }
    }

    std::array<double, 6> seed_internal{};
    std::array<double, 6> seed_real{};
    const bool            seed_usable = seed.size() == 6;
    if (seed_usable) {
        for (int i = 0; i < 6; ++i) {
            if (!std::isfinite(seed[i]))
                return false;
        }
    }
    for (int i = 0; i < 6; ++i) {
        const double value = seed_usable ? seed[i] : 0.0;
        seed_real[i]       = value;
        seed_internal[i]   = theta_offset_[i] + value;
        if (!std::isfinite(seed_internal[i]))
            return false;
    }

    const double d3 = mdh[3].d, d6 = mdh[5].d;
    const double ca3 = std::cos(mdh[3].alpha), sa3 = std::sin(mdh[3].alpha);
    const Vec3d  p_w4(mdh[3].a, -d3 * sa3, d3 * ca3);

    const Vec3d p_target(mdh_target.translation.x, mdh_target.translation.y, mdh_target.translation.z);
    const Vec3d z_target  = mdh_target.axisZ();
    const Vec3d p_w_world = p_target - z_target * d6;

    const Isometry3d T0_fixed = mdhToTransform(mdh[0], 0.0, 0.0);
    const Isometry3d T0_inv   = T0_fixed.inverted();
    const Point3d    pw_base  = T0_inv * Point3d(p_w_world.x, p_w_world.y, p_w_world.z);
    const Vec3d      p_w_des(pw_base.x, pw_base.y, pw_base.z);

    const auto arm_model = detail::makeThreeAxisArmModel(mdh_);
    if (!arm_model || !detail::hasFullArmPositioningRank(*arm_model))
        return false;

    // At a shoulder singularity joint 1 is unobservable, so choose a representative inside its bounds nearest the
    // seed instead of hardcoding 0 (which can be outside the joint-1 range).
    double preferred_shoulder_w0 = 0.0;
    if (internal_dofs[0].isBounded()) {
        double candidate = detail::closestEquivalentInRange(seed_internal[0], seed_internal[0], internal_dofs[0]);
        if (candidate < internal_dofs[0].lower || candidate > internal_dofs[0].upper)
            candidate = std::clamp(seed_internal[0], internal_dofs[0].lower, internal_dofs[0].upper);
        preferred_shoulder_w0 = candidate;
    }
    else {
        const double principal = normalizeAngle(seed_internal[0]);
        preferred_shoulder_w0 = std::isfinite(principal) ? principal : 0.0;
    }
    const auto arm_solutions =
        detail::solveThreeAxisArm(*arm_model, p_w_des, preferred_shoulder_w0);
    for (const auto& arm : arm_solutions) {
        tryArmConfiguration(mdh, T0_inv, p_w_des, p_w4, mdh_target, std::span<const DofInfo>(internal_dofs),
                            seed_internal, theta_offset_, isCheckingJointLimits(), arm[0], arm[1], arm[2],
                            solutions);
    }

    // A solved angle has whole-turn equivalents; report the representative nearest the seed, so a joint whose
    // range spans more than one turn (or an unbounded one) comes back as the value nearest the caller's seed.
    // Converting w = q + θ_offset back to q can round by half an ulp; when limit checking is enabled a value within
    // kJointLimitTolerance of a bound is snapped to the exact bound, otherwise the branch is discarded. Every
    // returned joint is therefore strictly inside the stated [lower, upper].
    //
    // A whole-turn representative is only mathematically equivalent in real arithmetic. For an extremely large
    // finite seed (e.g. 1e300) the representative nearest the seed cannot be represented as a double without
    // losing the fractional angle: rounding it changes sin/cos by O(1). Re-check the final FK and, if a
    // canonicalized representative has lost soundness, fall back to the pre-canonicalization q that addSolution()
    // already verified (the canonicalization is a representation choice, not a change of configuration).
    auto finalFkValid = [&](const Q& candidate) -> bool {
        for (int i = 0; i < 6; ++i) {
            if (!std::isfinite(candidate[i]))
                return false;
        }
        // Verify against the actual axis/origin chain and requested target (not the folded total-angle form),
        // so a huge canonicalized whole-turn value cannot pass with a different public joint rotation.
        const Isometry3d T06          = fkAxisChain(dof_list, candidate);
        const auto [pos_err, rot_err] = computePoseError(T06, target);
        return std::isfinite(pos_err) && std::isfinite(rot_err) && pos_err <= kPosTol && rot_err <= kRotTol;
    };

    const bool check_limits = isCheckingJointLimits();
    auto       buildCandidate = [&](const Q& source, bool nearest_to_seed, Q& candidate) -> bool {
        if (source.size() != 6)
            return false;
        candidate.clear();
        candidate.reserve(6);
        for (int i = 0; i < 6; ++i) {
            const DofInfo& dof = dof_list[i];
            double         value = nearest_to_seed ? detail::closestEquivalentInRange(source[i], seed_real[i], dof)
                                                   : source[i];
            if (!std::isfinite(value) || !snapJointValueToBounds(value, dof, check_limits))
                return false;
            candidate.push_back(value);
        }
        return finalFkValid(candidate);
    };

    std::vector<Q> canonical;
    canonical.reserve(solutions.size());
    for (const Q& sol : solutions) {
        Q candidate;
        // Prefer the seed-nearest whole-turn representative; fall back to the already-verified configuration,
        // only applying the exact-bound snap required by the limit contract (never a seed-nearest shift that
        // could lose a huge angle's fractional turn).
        if (buildCandidate(sol, true, candidate) || buildCandidate(sol, false, candidate))
            canonical.push_back(std::move(candidate));
    }
    solutions = std::move(canonical);

    // Sort by angular distance from seed
    std::sort(solutions.begin(), solutions.end(), [&seed_real](const Q& a, const Q& b) {
        double da = 0.0, db = 0.0;
        for (size_t i = 0; i < a.size(); ++i) {
            da += angleDiff(a[i], seed_real[i]) * angleDiff(a[i], seed_real[i]);
            db += angleDiff(b[i], seed_real[i]) * angleDiff(b[i], seed_real[i]);
        }
        return da < db;
    });

    return !solutions.empty();
}

VN_ROBOTICS_KINEMATICS_NS_END
