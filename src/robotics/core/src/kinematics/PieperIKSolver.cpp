#include <vine/robotics/kinematics/PieperIKSolver.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <span>

#include <vine/math/Math.hpp>
#include <vine/math/Transform3.hpp>
#include <vine/robotics/kinematics/DHParameter.hpp>
#include <vine/robotics/kinematics/DHTransformConverter.hpp>

#include "JointLimitUtils.hpp"
#include "MdhChainConverter.hpp"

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

} // namespace

PieperIKSolver::PieperIKSolver(const std::vector<DofInfo>& dofs)
  : ClosedFormIKSolver(dofs)
{
    // Assume "unsupported" until every structural precondition below has passed.
    is_valid_ = false;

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

    // ---- Pieper structural preconditions (MDH convention) ----

    // Spherical wrist: the three wrist axes meet at one point ⇔ mdh_[4].a = mdh_[5].a = 0 and mdh_[4].d = 0
    // (mdh_[3].a only shifts that point along the arm's x axis and is carried by the arm derivation as wc_x).
    if (std::abs(mdh_[4].a) > kEpsGeom || std::abs(mdh_[5].a) > kEpsGeom || std::abs(mdh_[4].d) > kEpsGeom)
        return;

    // Arm geometry (required by solveArm):
    //   |sin(mdh_[1].alpha)| = 1   – joint 2 axis perpendicular to joint 1
    //   sin(mdh_[2].alpha) = 0     – joint 3 axis parallel to joint 2 (α = 0 or π)
    //   mdh_[2].a ≠ 0              – non-zero elbow link length
    //   sin(mdh_[3].alpha) ≠ 0     – joint 4 not parallel to joint 3
    //   mdh_[3].d ≠ 0              – joint 3 must observably move the wrist centre
    if (std::abs(std::abs(std::sin(mdh_[1].alpha)) - 1.0) > kEpsSin) // |sin(mdh_[1].alpha)| ≠ 1
        return;
    if (std::abs(std::sin(mdh_[2].alpha)) > kEpsSin) // sin(mdh_[2].alpha) ≠ 0
        return;
    if (std::abs(mdh_[2].a) <= kEpsGeom) // mdh_[2].a ≈ 0
        return;
    if (std::abs(std::sin(mdh_[3].alpha)) <= kEpsSin) // sin(mdh_[3].alpha) ≈ 0
        return;
    if (std::abs(mdh_[3].d) <= kEpsGeom) // mdh_[3].d ≈ 0
        return;

    // Wrist twists: parallel or anti-parallel consecutive wrist axes (sin α = 0) leave the
    // wrist with only two effective degrees of freedom, so the robot is not a 6-DOF spherical
    // wrist and the analytic solution would be under-determined.
    if (std::abs(std::sin(mdh_[4].alpha)) <= kEpsSin || std::abs(std::sin(mdh_[5].alpha)) <= kEpsSin)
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

    const Quatd  q = (T.rotation * target.rotation.conj()).normalized();
    const double w = std::clamp(std::abs(q.w), 0.0, 1.0);
    return { std::sqrt(dx * dx + dy * dy + dz * dz), 2.0 * std::acos(w) };
}

/* MDH forward kinematics */
math::Isometry3d fkMdh(std::span<const DHParameter> dh, std::span<const double> q)
{
    math::Isometry3d T;
    for (size_t i = 0; i < dh.size(); ++i) T = T * mdhToTransform(dh[i], 0.0, q[i]);
    return T;
}

/* A·cos(x) + B·sin(x) = C */
int solveTrig(double A, double B, double C, double sol[2])
{
    const double norm = std::sqrt(A * A + B * B);
    if (norm < kEpsAbs)
        return 0;
    double rhs = C / norm;
    if (rhs > 1.0 + kEpsAbs || rhs < -1.0 - kEpsAbs)
        return 0;
    rhs              = std::clamp(rhs, -1.0, 1.0);
    const double phi = std::atan2(B, A);
    const double ac  = std::acos(rhs);
    sol[0]           = wrapAngle(phi + ac);
    sol[1]           = wrapAngle(phi - ac);
    return (angleDiff(sol[0], sol[1]) < kAngleTol) ? 1 : 2;
}

// addSolution – limit check → FK verify → convert total angle to q → dedup → store
void addSolution(std::span<const DHParameter> mdh,
                 const math::Isometry3d&      target,
                 const std::array<double, 6>& q_total_raw,
                 std::span<const DofInfo>     internal_dofs,
                 const std::array<double, 6>& theta_offset,
                 bool                         check_limits,
                 std::vector<Q>&              solutions)
{
    using namespace math;

    std::array<double, 6> q_total = q_total_raw;
    if (check_limits && !internal_dofs.empty()) {
        for (int i = 0; i < 6; ++i) {
            if (!detail::equivalentInRange(q_total_raw[i], internal_dofs[i], q_total[i]))
                return;
        }
    }

    const Isometry3d T06          = fkMdh(mdh, q_total);
    const auto [pos_err, rot_err] = computePoseError(T06, target);
    if (pos_err > kPosTol || rot_err > kRotTol)
        return;

    // The solver's total angle wᵢ is θ₀ᵢ + qᵢ (the converted MDH table rotates about the aligned local +z axis).
    std::array<double, 6> q_real{};
    for (int i = 0; i < 6; ++i) q_real[i] = q_total[i] - theta_offset[i];

    for (const auto& existing : solutions) {
        bool same = true;
        for (int i = 0; i < 6; ++i)
            if (angleDiff(existing[i], q_real[i]) > kJointTol) {
                same = false;
                break;
            }
        if (same)
            return;
    }

    Q sol;
    for (int i = 0; i < 6; ++i) sol.push_back(q_real[i]);
    solutions.push_back(std::move(sol));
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
    if (denom < kEpsGeom)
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

    addSolution(ctx.mdh, ctx.target, { ctx.arm_q[0], ctx.arm_q[1], ctx.arm_q[2], theta4, theta5, theta6 }, ctx.dofs, ctx.theta_offset, ctx.check_limits, solutions);
}

/* Path A.2: θ₅ singular (s₅ ≈ 0) — wrist folded */
void solveWristSingular(WristContext& ctx, double theta5, std::vector<Q>& solutions)
{
    using namespace math;

    // R_wrist = Rz(w₄)·N·Rz(w₆), with N = Rx(α₄)·Rz(w₅)·Rx(α₅).
    const Quatd q_N = Quatd(ctx.mdh[4].alpha, Vec3d(1.0, 0.0, 0.0)) * Quatd(theta5, Vec3d(0.0, 0.0, 1.0))
                     * Quatd(ctx.mdh[5].alpha, Vec3d(1.0, 0.0, 0.0));

    auto theta6_for = [&](double w4) {
        // N⁻¹·Rz(−w₄)·R_wrist = Rz(w₆) holds for every representable target; read the angle off the rotated x axis.
        const Quatd q_rest = q_N.conj() * Quatd(-w4, Vec3d(0.0, 0.0, 1.0)) * ctx.rotation;
        const Vec3d xr     = q_rest * Vec3d(1.0, 0.0, 0.0);
        return std::atan2(xr.y, xr.x);
    };

    auto add_with_bounds = [&](double w4_raw) -> bool {
        double w4 = w4_raw;
        if (ctx.check_limits && ctx.dofs.size() >= 6 && !detail::equivalentInRange(w4_raw, ctx.dofs[3], w4))
            return false;
        double w6 = theta6_for(w4);
        if (ctx.check_limits && ctx.dofs.size() >= 6 && !detail::equivalentInRange(w6, ctx.dofs[5], w6))
            return false;
        addSolution(ctx.mdh, ctx.target, { ctx.arm_q[0], ctx.arm_q[1], ctx.arm_q[2], w4, theta5, w6 }, ctx.dofs, ctx.theta_offset, ctx.check_limits, solutions);
        return true;
    };

    // The third column of Rz(w₄)·N·Rz(w₆) is Rz(w₄)·N·z (Rz(w₆) leaves z fixed). When that vector has an xy
    // component, w₄ is recovered from the target; when N·z is parallel to z the wrist is genuinely folded (w₄ and w₆
    // trade off along a one-parameter family) and no single value of w₄ is observable.
    const Vec3d  w     = ctx.rotation * Vec3d(0.0, 0.0, 1.0);
    const Vec3d  v     = q_N * Vec3d(0.0, 0.0, 1.0);
    const double v_xy2 = v.x * v.x + v.y * v.y;
    const double w_xy2 = w.x * w.x + w.y * w.y;

    if (v_xy2 > kEpsGeom && w_xy2 > kEpsGeom) {
        const double theta4 = wrapAngle(std::atan2(w.y, w.x) - std::atan2(v.y, v.x));
        add_with_bounds(theta4);
        return;
    }
    if (v_xy2 > kEpsGeom || w_xy2 > kEpsGeom) {
        // N·z and R_wrist·z disagree: the target does not have the folded-wrist form.
        return;
    }

    // Folded wrist: pick the seed (clamped into the bounds) first; if its partner w₆ falls outside the limits, move
    // along the family (w₆ = ±w₄ + c) to where both joints fit, because the individual seed value is arbitrary.
    if (add_with_bounds(ctx.seed[3]))
        return;

    if (!ctx.check_limits || ctx.dofs.size() < 6)
        return;

    const double t6_0   = theta6_for(0.0);
    const double t6_1   = theta6_for(1.0);
    const double slope  = (normalizeAngle(t6_1 - t6_0) >= 0.0) ? 1.0 : -1.0;
    const auto&  dof4   = ctx.dofs[3];
    const auto&  dof6   = ctx.dofs[5];

    auto try_for_theta6 = [&](double target6) -> bool {
        double theta4 = slope * (target6 - t6_0);
        if (dof4.isBounded()) {
            theta4 = std::clamp(theta4, dof4.lower, dof4.upper);
        }
        return add_with_bounds(theta4);
    };

    if (dof6.isBounded()) {
        if (try_for_theta6(dof6.lower) || try_for_theta6(dof6.upper))
            return;
    }
    if (dof4.isBounded()) {
        if (add_with_bounds(dof4.lower) || add_with_bounds(dof4.upper))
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
    c5        = std::clamp(c5, -1.0, 1.0);

    const double t5_vals[2] = { std::acos(c5), -std::acos(c5) };
    for (int wb = 0; wb < 2; ++wb) {
        const double s5 = std::sin(t5_vals[wb]);
        const double P  = ctx.sa5 * s5;
        const double Qw = ctx.ca4 * ctx.sa5 * std::cos(t5_vals[wb]) + ctx.sa4 * ctx.ca5;
        if (P * P + Qw * Qw > kEpsGeom)
            solveWristRegular(ctx, t5_vals[wb], solutions);
        else
            solveWristSingular(ctx, t5_vals[wb], solutions);
    }
}
// solveArm – position IK: θ₁, θ₂, θ₃
void solveArm(const DHParameter*           mdh,
              const math::Isometry3d&      t0_inv,
              const math::Vec3d&           p_w_des,
              const math::Vec3d&           p_w4,
              const math::Isometry3d&      target,
              std::span<const DofInfo>     dofs,
              const std::array<double, 6>& seed,
              const std::array<double, 6>& theta_offset,
              bool                         check_limits,
              std::vector<Q>&              solutions)
{
    using namespace math;

    const double a1 = mdh[1].a;
    const double a2 = mdh[2].a, d2 = mdh[1].d, d3 = mdh[2].d;
    const double d4  = mdh[3].d;
    const double sa1 = std::sin(mdh[1].alpha);
    const double ca3 = std::cos(mdh[3].alpha), sa3 = std::sin(mdh[3].alpha);
    // α₂ ∈ {0, π} (sin α₂ = 0 guaranteed by the constructor): +1 parallel, −1 anti-parallel.
    const double ca2 = std::cos(mdh[2].alpha);

    const double r2_des = p_w_des.x * p_w_des.x + p_w_des.y * p_w_des.y;
    const double z_des  = p_w_des.z;

    // a₁ branch selection (|sin α₁|≈1 guaranteed by constructor)
    const bool a1_nonzero = (std::abs(a1) > kEpsAbs);

    const double sig1  = (sa1 > 0.0) ? 1.0 : -1.0;
    const double arm_v = z_des * sig1; // = sin α₁ · v_z : planar reach coordinate of the wrist centre

    // Wrist centre components in frame 2 (constant because sin α₂ = 0)
    const double wc_x = mdh[3].a;        // a₃
    const double wc_y = -d4 * sa3;       // −d₄·sinα₃
    const double wc_z = d4 * ca3 + d3;   // d₄·cosα₃ + d₃
    const double wp_z = d2 + ca2 * wc_z; // signed wrist-centre offset along z

    if (a1_nonzero) {
        // ---- |w'|² quadratic in branch ±
        const double p_w4_sq = wc_x * wc_x + d4 * d4;
        const double Kc      = p_w4_sq + d3 * d3 + 2.0 * d3 * d4 * ca3 + a2 * a2 + d2 * d2 + 2.0 * ca2 * d2 * (d4 * ca3 + d3);
        const double S       = r2_des + arm_v * arm_v - a1 * a1;
        const double abs_a1  = std::abs(a1);

        for (int branch = 0; branch < 2; ++branch) {
            const double sign  = (branch == 0) ? 1.0 : -1.0;
            const double Delta = S - wp_z * wp_z - arm_v * arm_v + a1 * a1;
            if (Delta < -kEpsAbs)
                continue;
            const double sqrtDelta = std::sqrt(std::max(0.0, Delta));
            const double wp_sq     = S + 2.0 * a1 * a1 + sign * 2.0 * abs_a1 * sqrtDelta;
            const double rhs       = (wp_sq - Kc) / (2.0 * a2);

            double    th3_sol[2];
            const int n3 = solveTrig(wc_x, -wc_y, rhs, th3_sol);
            for (int i3 = 0; i3 < n3; ++i3) {
                const double theta3 = th3_sol[i3];
                const double c3 = std::cos(theta3), s3 = std::sin(theta3);
                const double wx     = a2 + wc_x * c3 - wc_y * s3;
                const double wy     = ca2 * (wc_x * s3 + wc_y * c3); // sign flips when α₂ = π
                const double denom2 = wx * wx + wy * wy;
                if (denom2 < kEpsAbs)
                    continue;

                const double U      = (r2_des - a1 * a1 - denom2 - (wp_z * wp_z - arm_v * arm_v)) / (2.0 * a1);
                const double c2     = (wx * U + wy * arm_v) / denom2;
                const double s2     = (wx * arm_v - wy * U) / denom2;
                const double r2     = std::sqrt(c2 * c2 + s2 * s2);
                const double theta2 = (r2 > kEpsAbs) ? std::atan2(s2 / r2, c2 / r2) : 0.0;
                const double vx = a1 + U, vy = -sig1 * wp_z;
                const double theta1 = wrapAngle(std::atan2(p_w_des.y, p_w_des.x) - std::atan2(vy, vx));

                const double     q_arm[3] = { theta1, theta2, theta3 };
                const Isometry3d T03      = fkMdh({ mdh, 3 }, q_arm);
                const Point3d    pw_pt    = t0_inv * (T03 * Point3d(p_w4.x, p_w4.y, p_w4.z));
                const Vec3d      pw_test(pw_pt.x, pw_pt.y, pw_pt.z);
                if ((pw_test - p_w_des).length2() > kPosTol * kPosTol)
                    continue;
                solveWrist(mdh, target, { theta1, theta2, theta3 }, T03.rotation, dofs, seed, theta_offset, check_limits, solutions);
            }
        }
    }
    else {
        // ---- a₁ = 0: explicit ±U
        const double Kc_xy = a2 * a2 + wc_x * wc_x + d4 * d4 * sa3 * sa3;
        const double wx2y2 = r2_des - (wp_z * wp_z - arm_v * arm_v);
        const double rhs   = (wx2y2 - Kc_xy) / (2.0 * a2);

        double    th3_sol[2];
        const int n3 = solveTrig(wc_x, -wc_y, rhs, th3_sol);
        for (int i3 = 0; i3 < n3; ++i3) {
            const double theta3 = th3_sol[i3];
            const double c3 = std::cos(theta3), s3 = std::sin(theta3);
            const double wx     = a2 + wc_x * c3 - wc_y * s3;
            const double wy     = ca2 * (wc_x * s3 + wc_y * c3); // sign flips when α₂ = π
            const double denom2 = wx * wx + wy * wy;
            if (denom2 < kEpsAbs)
                continue;
            const double U2 = denom2 - arm_v * arm_v;
            if (U2 < -kEpsAbs)
                continue;
            const double U_val = std::sqrt(std::max(0.0, U2));
            for (int sign = -1; sign <= 1; sign += 2) {
                const double U      = sign * U_val;
                const double c2     = (wx * U + wy * arm_v) / denom2;
                const double s2     = (wx * arm_v - wy * U) / denom2;
                const double r2     = std::sqrt(c2 * c2 + s2 * s2);
                const double theta2 = (r2 > kEpsAbs) ? std::atan2(s2 / r2, c2 / r2) : 0.0;
                const double vx = U, vy = -sig1 * wp_z;
                const double theta1 = wrapAngle(std::atan2(p_w_des.y, p_w_des.x) - std::atan2(vy, vx));

                const double     q_arm[3] = { theta1, theta2, theta3 };
                const Isometry3d T03      = fkMdh({ mdh, 3 }, q_arm);
                const Point3d    pw_pt    = t0_inv * (T03 * Point3d(p_w4.x, p_w4.y, p_w4.z));
                const Vec3d      pw_test(pw_pt.x, pw_pt.y, pw_pt.z);
                if ((pw_test - p_w_des).length2() > kPosTol * kPosTol)
                    continue;
                solveWrist(mdh, target, { theta1, theta2, theta3 }, T03.rotation, dofs, seed, theta_offset, check_limits, solutions);
            }
        }
    }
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

    // The MDH model has its own base frame and a fixed post-transform after the last joint: express the requested
    // chain pose in the model's base frame before the derivation sees it.
    const Isometry3d mdh_target = mdh_base_.inverted() * target * mdh_end_.inverted();

    const auto&        dof_list = dofs();
    const DHParameter* mdh      = mdh_.data();

    // The solver works in the total angle wᵢ = θ₀ᵢ + qᵢ while the caller owns qᵢ. Shift the bounds and the seed
    // into that coordinate once here; addSolution() converts each solution back to qᵢ.
    std::array<DofInfo, 6> internal_dofs;
    for (int i = 0; i < 6; ++i) {
        internal_dofs[i] = dof_list[i];
        if (dof_list[i].isBounded()) {
            internal_dofs[i].lower = theta_offset_[i] + dof_list[i].lower;
            internal_dofs[i].upper = theta_offset_[i] + dof_list[i].upper;
        }
        else {
            internal_dofs[i].lower = 0.0;
            internal_dofs[i].upper = 0.0;
        }
    }

    std::array<double, 6> seed_internal{};
    std::array<double, 6> seed_real{};
    const bool            seed_usable = seed.size() == 6;
    for (int i = 0; i < 6; ++i) {
        const double value = seed_usable ? seed[i] : 0.0;
        seed_real[i]       = value;
        seed_internal[i]   = theta_offset_[i] + value;
    }

    const double d4 = mdh[3].d, d6 = mdh[5].d;
    const double ca3 = std::cos(mdh[3].alpha), sa3 = std::sin(mdh[3].alpha);
    const Vec3d  p_w4(mdh[3].a, -d4 * sa3, d4 * ca3);

    const Vec3d p_target(mdh_target.translation.x, mdh_target.translation.y, mdh_target.translation.z);
    const Vec3d z_target  = mdh_target.axisZ();
    const Vec3d p_w_world = p_target - z_target * d6;

    const Isometry3d T0_fixed = mdhToTransform(mdh[0], 0.0, 0.0);
    const Isometry3d T0_inv   = T0_fixed.inverted();
    const Point3d    pw_base  = T0_inv * Point3d(p_w_world.x, p_w_world.y, p_w_world.z);
    const Vec3d      p_w_des(pw_base.x, pw_base.y, pw_base.z);

    solveArm(mdh, T0_inv, p_w_des, p_w4, mdh_target, std::span<const DofInfo>(internal_dofs), seed_internal, theta_offset_, isCheckingJointLimits(), solutions);

    // A solved angle has whole-turn equivalents; report the representative nearest the seed, so a joint whose
    // range spans more than one turn (or an unbounded one) comes back as the value nearest the caller's seed.
    for (Q& sol : solutions) {
        for (int i = 0; i < 6; ++i) {
            sol[i] = detail::closestEquivalentInRange(sol[i], seed_real[i], dof_list[i]);
        }
    }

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
