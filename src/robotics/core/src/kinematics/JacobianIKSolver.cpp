#include <vine/robotics/kinematics/JacobianIKSolver.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>
#include <span>

#include <vine/math/Point3.hpp>
#include <vine/math/Quaternion.hpp>
#include <vine/math/Vector3.hpp>

#include "JointLimitUtils.hpp"
#include "PoseValidation.hpp"

VN_ROBOTICS_KINEMATICS_NS_BEGIN

namespace
{

constexpr double kPosWeight      = 1.0;  // task weight: position error
constexpr double kRotWeight      = 1.0;  // task weight: orientation error
constexpr double kMinLambda      = 1e-4; // min DLS damping
constexpr double kInitLambda     = 0.1;  // initial DLS damping
constexpr double kMaxAngularStep = 0.5;  // max revolute step per iteration  (rad)
constexpr double kMaxLinearStep  = 100.0; // max prismatic step per iteration (mm - the in-memory length unit)
constexpr double kMaxLambda      = 10.0; // damping ceiling
constexpr double kJointLimitTol  = detail::kJointLimitTolerance; // joint-bound check tolerance (rad / mm)

/*
 * Orientation error — exact SO(3) logarithmic map.
 *
 *   q_err = q_target * q_current⁻¹     (shortest arc)
 *   rot_err = θ · n                     (axis-angle representation)
 *
 *   θ = 2 · atan2(|v|, w)              (rotation angle)
 *   n = v / |v|                        (rotation axis)
 *
 * The shortest arc is enforced by  q_err.w < 0 ⇒ −q_err.
 * Near-zero rotation (|v| ≈ 0) returns the zero vector.
 */
inline math::Vec3d orientationError(const math::Quatd& current, const math::Quatd& target)
{
    math::Quatd qe = target * current.conj();
    qe.normalize();
    if (qe.w < 0.0) {
        qe.x = -qe.x;
        qe.y = -qe.y;
        qe.z = -qe.z;
        qe.w = -qe.w;
    }
    const double v_norm = std::sqrt(qe.x * qe.x + qe.y * qe.y + qe.z * qe.z);
    if (v_norm < 1e-15)
        return { 0.0, 0.0, 0.0 };
    const double theta = 2.0 * std::atan2(v_norm, qe.w);
    const double s     = theta / v_norm;
    return { s * qe.x, s * qe.y, s * qe.z };
}

/*
 * 6×6 linear system solver — Gaussian elimination with partial pivoting.
 *
 * (J·Jᵀ + λ²I) is SPD, so Cholesky would be ~2× faster.  However, at
 * small λ near convergence the normal matrix may become ill-conditioned
 * (JJᵀ nearly rank-deficient), and partial-pivot GE handles that regime
 * more robustly than unpivoted Cholesky.  For a 6×6 system the absolute
 * cost difference is negligible (~200 flops), so robustness wins.
 */
bool solve6x6(double A[6][6], double b[6], double x[6])
{
    constexpr int N = 6;
    for (int i = 0; i < N; ++i) {
        if (!std::isfinite(b[i]))
            return false;
        for (int j = 0; j < N; ++j)
            if (!std::isfinite(A[i][j]))
                return false;
    }
    for (int i = 0; i < N; ++i) {
        int    piv = i;
        double pv  = std::abs(A[i][i]);
        for (int r = i + 1; r < N; ++r)
            if (std::abs(A[r][i]) > pv) {
                pv  = std::abs(A[r][i]);
                piv = r;
            }
        if (pv < 1e-15)
            return false;
        if (piv != i) {
            for (int c = i; c < N; ++c) std::swap(A[i][c], A[piv][c]);
            std::swap(b[i], b[piv]);
        }
        const double inv = 1.0 / A[i][i];
        for (int r = i + 1; r < N; ++r) {
            const double f = A[r][i] * inv;
            for (int c = i; c < N; ++c) A[r][c] -= f * A[i][c];
            b[r] -= f * b[i];
        }
    }
    for (int i = N - 1; i >= 0; --i) {
        double s = b[i];
        for (int j = i + 1; j < N; ++j) s -= A[i][j] * x[j];
        x[i] = s / A[i][i];
        if (!std::isfinite(x[i]))
            return false;
    }
    return true;
}

// Enough attempts to sweep lambda from kMinLambda to kMaxLambda by doubling (log2(kMaxLambda/kMinLambda) < 17).
constexpr int kMaxDampingTrials = 32;

struct PoseEvaluation {
    math::Isometry3d T_ee;
    math::Vec3d      pos_err;
    math::Vec3d      rot_err;
    double           cost{ 0.0 };
    bool             converged{ false };
};

enum class SnapStatus
{
    Ok,
    OutOfBounds,
    NonFinite,
};

// Evaluates the chain at q, writing the joint frames and world-frame axes used by the geometric Jacobian.
bool evaluateChain(std::span<const DofInfo>    dofs,
                   std::span<const double>     q,
                   std::span<math::Isometry3d> T_chain,
                   std::span<math::Vec3d>      p_world,
                   std::span<math::Vec3d>      z_world,
                   math::Isometry3d&           T_ee)
{
    math::Isometry3d T;
    for (size_t i = 0; i < dofs.size(); ++i) {
        if (!std::isfinite(q[i]))
            return false;
        T          = T * dofs[i].origin;        // joint input frame
        p_world[i] = T.translation.asVector();  //   → position p_i
        z_world[i] = T.rotation * dofs[i].axis; //   → axis     z_i

        if (dofs[i].type == DofType::PrismaticJoint) {
            const double d = q[i];
            // A prismatic joint only translates: its rotation is the identity quaternion (0, 0, 0, 1).
            T = T * math::Isometry3d(math::Point3d(dofs[i].axis.x * d, dofs[i].axis.y * d, dofs[i].axis.z * d), math::Quatd{});
        }
        else {
            T = T * math::Isometry3d(math::Point3d(0, 0, 0), math::Quatd(q[i], dofs[i].axis));
        }
        if (!T.isFinite())
            return false;
        T_chain[i] = T; // joint output frame
    }
    T_ee = T_chain[dofs.size() - 1];
    return true;
}

bool evaluatePose(std::span<const DofInfo>    dofs,
                  std::span<const double>     q,
                  std::span<math::Isometry3d> T_chain,
                  std::span<math::Vec3d>      p_world,
                  std::span<math::Vec3d>      z_world,
                  const math::Isometry3d&     target,
                  const IterativeIKSolver&    settings,
                  PoseEvaluation&             out)
{
    math::Isometry3d T_ee;
    if (!evaluateChain(dofs, q, T_chain, p_world, z_world, T_ee))
        return false;

    const math::Vec3d pos_err = target.translation.asVector() - T_ee.translation.asVector();
    const math::Vec3d rot_err = orientationError(T_ee.rotation, target.rotation);
    const double      pos_c[3] = { pos_err.x, pos_err.y, pos_err.z };
    const double      rot_c[3] = { rot_err.x, rot_err.y, rot_err.z };

    // Fail-closed comparisons: NaN comparisons are false, so an ordinary "error > tolerance" test would let a
    // non-finite error report convergence. Every component is checked for finiteness first, and a component is
    // only converged when |e| <= tolerance is explicitly true.
    const auto&    enabled     = settings.constraintMask();
    const double   tolerance   = settings.maxError();
    bool           converged   = true;
    bool           any_enabled = false;
    double         cost        = 0.0;
    for (int c = 0; c < 3; ++c) {
        if (!std::isfinite(pos_c[c]) || !std::isfinite(rot_c[c]))
            return false;
        if (enabled[c]) {
            any_enabled = true;
            cost += kPosWeight * kPosWeight * pos_c[c] * pos_c[c];
            if (!(std::abs(pos_c[c]) <= tolerance))
                converged = false;
        }
        if (enabled[c + 3]) {
            any_enabled = true;
            cost += kRotWeight * kRotWeight * rot_c[c] * rot_c[c];
            if (!(std::abs(rot_c[c]) <= tolerance))
                converged = false;
        }
    }
    if (!std::isfinite(cost))
        return false;

    out.T_ee      = T_ee;
    out.pos_err   = pos_err;
    out.rot_err   = rot_err;
    out.cost      = cost;
    out.converged = converged && any_enabled;
    return true;
}

// Snaps a configuration within the joint-limit tolerance onto the exact bounds. Every returned bearing is
// inside [lower, upper] when limit checking is enabled; outside the tolerance the candidate is rejected.
SnapStatus snapToJointLimits(std::span<const DofInfo> dofs,
                             std::span<double>        q,
                             bool                     check_limits,
                             bool&                    changed)
{
    changed = false;
    for (size_t i = 0; i < dofs.size(); ++i) {
        if (!std::isfinite(q[i]))
            return SnapStatus::NonFinite;
        if (!check_limits || !dofs[i].isBounded())
            continue;
        if (dofs[i].type == DofType::RevoluteJoint) {
            // A free iterate may cross a full-turn boundary outside the raw interval; map it to the equivalent
            // in-bounds representative before enforcing the bounds (clamping only the raw value would reject a
            // physically identical in-range angle).
            const double wrapped = detail::closestEquivalentInRange(q[i], q[i], dofs[i]);
            if (wrapped != q[i]) {
                if (!std::isfinite(wrapped))
                    return SnapStatus::NonFinite;
                q[i]    = wrapped;
                changed = true;
            }
        }
        const double lower = dofs[i].lower;
        const double upper = dofs[i].upper;
        if (q[i] >= lower && q[i] <= upper)
            continue;
        if (!(q[i] >= lower - kJointLimitTol && q[i] <= upper + kJointLimitTol))
            return SnapStatus::OutOfBounds;
        const double clamped = std::clamp(q[i], lower, upper);
        if (clamped != q[i]) {
            q[i]    = clamped;
            changed = true;
        }
    }
    return SnapStatus::Ok;
}

void buildJacobian(std::span<const DofInfo>    dofs,
                   const PoseEvaluation&       current,
                   std::span<const math::Vec3d> p_world,
                   std::span<const math::Vec3d> z_world,
                   const std::array<bool, 6>&  enabled,
                   std::span<double>           Jc)
{
    const math::Vec3d p_ee = current.T_ee.translation.asVector();
    for (size_t i = 0; i < dofs.size(); ++i) {
        math::Vec3d Jv, Jw;
        if (dofs[i].type == DofType::PrismaticJoint) {
            Jv = z_world[i];
            Jw = { 0, 0, 0 };
        }
        else {
            Jv = z_world[i].cross(p_ee - p_world[i]);
            Jw = z_world[i];
        }
        double* col = &Jc[i * 6];
        col[0]      = enabled[0] ? kPosWeight * Jv.x : 0.0;
        col[1]      = enabled[1] ? kPosWeight * Jv.y : 0.0;
        col[2]      = enabled[2] ? kPosWeight * Jv.z : 0.0;
        col[3]      = enabled[3] ? kRotWeight * Jw.x : 0.0;
        col[4]      = enabled[4] ? kRotWeight * Jw.y : 0.0;
        col[5]      = enabled[5] ? kRotWeight * Jw.z : 0.0;
    }
}

std::array<double, 6> weightedError(const PoseEvaluation& pose, const std::array<bool, 6>& enabled)
{
    const double pos[3] = { pose.pos_err.x, pose.pos_err.y, pose.pos_err.z };
    const double rot[3] = { pose.rot_err.x, pose.rot_err.y, pose.rot_err.z };
    std::array<double, 6> e{};
    for (int c = 0; c < 3; ++c) {
        e[c]     = enabled[c] ? kPosWeight * pos[c] : 0.0;
        e[c + 3] = enabled[c + 3] ? kRotWeight * rot[c] : 0.0;
    }
    return e;
}

void emitSolution(std::span<const double> q, std::vector<Q>& solutions)
{
    Q sol;
    sol.reserve(q.size());
    for (double value : q)
        sol.push_back(value);
    solutions.push_back(std::move(sol));
}

/*
 * Single-seed Levenberg-Marquardt IK iteration.
 *
 * Joint-frame convention
 * ----------------------
 * The FK chain is  T_{i-1}  →  (× origin_i)  →  joint input frame
 * →  (× joint_i(q_i))  →  joint output frame  →  next link.
 *
 * We extract (p_i, z_i) at the joint input frame — before joint_i(q_i)
 * is applied.  For revolute joints the origin position is unchanged by
 * the subsequent rotation, and for prismatic joints the axis direction
 * is unchanged by the subsequent translation, so whether (p_i, z_i) are
 * sampled before or after the joint motion is mathematically equivalent.
 * We sample before to match the textbook geometric-Jacobian convention.
 *
 * DLS for general DOF counts
 * ---------------------------
 *   n < 6 : under-actuated — DLS yields the best-effort least-squares
 *           step.  Unreachable target components are handled gracefully.
 *   n = 6 : standard square-Jacobian DLS.
 *   n > 6 : redundant robot — Δq = Jᵀ·y is the damped minimum-norm
 *           solution among all Δq satisfying J·Δq ≈ e.
 * Secondary objectives (joint-limit avoidance, posture optimisation)
 * would require null-space projection  (I − J⁺J)·q_null  on top of the
 * minimum-norm solution.  This is left as a future extension.
 *
 * Levenberg-Marquardt acceptance
 * ------------------------------
 * Each trial solves (J·Jᵀ + λ²I)·y = e, Δq = Jᵀ·y, applies the per-joint
 * step clamp and bound projection, then evaluates FK at the candidate.
 * The candidate is accepted only if the enabled weighted residual cost
 * strictly decreased (or the candidate itself satisfies the convergence
 * criterion).  A rejected trial increases λ and retries the same iterate;
 * an accepted trial decreases λ.  This makes cost monotone across
 * accepted iterates and rejects steps whose linearisation overshoots,
 * unlike an unconditional heuristic update.
 *
 * `q` holds the seed on entry and is modified in-place during iteration.
 * All other buffers are caller-allocated and reused — zero heap traffic
 * in the hot loop.
 */
bool solveFromSeed(std::span<const DofInfo>    dofs,
                   const math::Isometry3d&     target,
                   const IterativeIKSolver&    settings,
                   std::vector<Q>&             solutions,
                   std::span<math::Isometry3d> T_chain,
                   std::span<math::Vec3d>      p_world,
                   std::span<math::Vec3d>      z_world,
                   std::span<double>           Jc,
                   std::span<double>           q,
                   std::span<double>           q_trial,
                   std::span<double>           dq)
{
    const size_t n = dofs.size();
    if (n == 0)
        return false;

    const std::array<bool, 6>& enabled   = settings.constraintMask();
    const double               tolerance = settings.maxError();
    if (!std::isfinite(tolerance) || tolerance < 0.0)
        return false;

    double         lambda        = kInitLambda;
    bool           current_valid = false;
    PoseEvaluation current;

    for (int iter = 0; iter < settings.maxIterations(); ++iter) {
        // ---- forward kinematics + residual at the current iterate (cached from an accepted trial) ----
        if (!current_valid) {
            if (!evaluatePose(dofs, q, T_chain, p_world, z_world, target, settings, current))
                return false;
        }
        current_valid = false;

        if (current.converged) {
            // A converged q outside the bounds is not a solution. A value within the round-off tolerance is
            // snapped to the exact bound, then FK is re-checked at the snapped configuration: clamping must
            // never turn a converged iterate into an unverified (or now-unconverged) reported solution.
            bool       changed = false;
            const SnapStatus status = snapToJointLimits(dofs, q, settings.isCheckingJointLimits(), changed);
            if (status != SnapStatus::Ok)
                return false;
            if (!changed) {
                emitSolution(q, solutions);
                return true;
            }
            if (!evaluatePose(dofs, q, T_chain, p_world, z_world, target, settings, current))
                return false;
            if (current.converged) {
                emitSolution(q, solutions);
                return true;
            }
            // Snapping moved the pose out of tolerance: continue iterating from the snapped configuration.
        }

        buildJacobian(dofs, current, p_world, z_world, enabled, Jc);
        const auto e_vec = weightedError(current, enabled);

        // ---- accumulate J·Jᵀ (6×6) once per accepted iterate ----
        double JJt[6][6] = {};
        for (size_t i = 0; i < n; ++i) {
            const double* col = &Jc[i * 6];
            for (int r = 0; r < 6; ++r)
                for (int c = 0; c < 6; ++c)
                    JJt[r][c] += col[r] * col[c];
        }
        for (int r = 0; r < 6; ++r)
            for (int c = 0; c < 6; ++c)
                if (!std::isfinite(JJt[r][c]))
                    return false;

        auto increaseDamping = [&]() -> bool {
            if (lambda >= kMaxLambda)
                return false;
            lambda = std::min(lambda * 2.0, kMaxLambda);
            return true;
        };

        bool accepted = false;
        auto accept     = [&](std::span<const double> q_new, const PoseEvaluation& evaluation) {
            std::copy(q_new.begin(), q_new.end(), q.begin());
            current       = evaluation;
            current_valid = true;
            lambda        = std::max(kMinLambda, lambda * 0.7);
            accepted      = true;
        };

        for (int attempt = 0; attempt < kMaxDampingTrials; ++attempt) {
            // ---- solve (J·Jᵀ + λ²I)·y = e, then Δq = Jᵀ·y ----
            double A[6][6], b[6], y[6];
            for (int i = 0; i < 6; ++i) {
                b[i] = e_vec[i];
                for (int j = 0; j < 6; ++j)
                    A[i][j] = JJt[i][j];
                A[i][i] += lambda * lambda;
            }
            if (!solve6x6(A, b, y)) {
                if (!increaseDamping())
                    break;
                continue;
            }

            bool trial_finite = true;
            for (size_t i = 0; i < n; ++i) {
                const double* col = &Jc[i * 6];
                dq[i] = col[0] * y[0] + col[1] * y[1] + col[2] * y[2] + col[3] * y[3] + col[4] * y[4]
                        + col[5] * y[5];
                if (!std::isfinite(dq[i])) {
                    trial_finite = false;
                    break;
                }
            }
            if (!trial_finite) {
                if (!increaseDamping())
                    break;
                continue;
            }

            // ---- per-joint-type step clamp, then bound projection ----
            double step = 1.0;
            for (size_t i = 0; i < n; ++i) {
                const double limit =
                    (dofs[i].type == DofType::PrismaticJoint) ? kMaxLinearStep : kMaxAngularStep;
                if (std::abs(dq[i]) > limit)
                    step = std::min(step, limit / std::abs(dq[i]));
            }
            for (size_t i = 0; i < n; ++i) {
                double next = q[i] + step * dq[i];
                if (!std::isfinite(next)) {
                    trial_finite = false;
                    break;
                }
                if (settings.isClampToBounds() && settings.isCheckingJointLimits() && dofs[i].isBounded()) {
                    next = detail::clampIntoRange(next, dofs[i], kJointLimitTol);
                    if (!std::isfinite(next)) {
                        trial_finite = false;
                        break;
                    }
                }
                q_trial[i] = next;
            }
            if (!trial_finite) {
                if (!increaseDamping())
                    break;
                continue;
            }

            PoseEvaluation trial;
            if (!evaluatePose(dofs, q_trial, T_chain, p_world, z_world, target, settings, trial)) {
                if (!increaseDamping())
                    break;
                continue;
            }

            if (trial.converged) {
                bool       changed = false;
                const SnapStatus status =
                    snapToJointLimits(dofs, q_trial, settings.isCheckingJointLimits(), changed);
                if (status == SnapStatus::Ok) {
                    if (!changed) {
                        emitSolution(q_trial, solutions);
                        return true;
                    }
                    PoseEvaluation snapped;
                    if (evaluatePose(dofs, q_trial, T_chain, p_world, z_world, target, settings, snapped)) {
                        if (snapped.converged) {
                            emitSolution(q_trial, solutions);
                            return true;
                        }
                        if (snapped.cost < current.cost) {
                            accept(q_trial, snapped);
                            break;
                        }
                    }
                }
                // A converged candidate outside the bounds or whose bound-snap leaves the target tolerance is
                // rejected; increasing damping shrinks the step inside the feasible region.
            }
            else if (trial.cost < current.cost) {
                accept(q_trial, trial);
                break;
            }

            if (!increaseDamping())
                break;
        }

        if (!accepted)
            return false;
    }

    return false;
}

} // anonymous namespace

/*
 * Public entry points.
 *
 * Tries up to maxSeeds() configurations, the first of which is `seed` (the clamped zero configuration when the caller
 * did not give one), and returns as soon as the first valid IK solution is found - the preferred behaviour for
 * real-time control loops where a single feasible configuration is sufficient. The `solutions` vector receives at most
 * one entry.
 *
 * All working buffers are allocated once here and reused across seeds and iterations.
 */
bool JacobianIKSolver::solve(const math::Isometry3d& target, std::vector<Q>& solutions) const
{
    return solve(target, solutions, Q{});
}

bool JacobianIKSolver::solve(const math::Isometry3d& target, std::vector<Q>& solutions, const Q& seed) const
{
    solutions.clear();

    const size_t n = dofs_.size();
    if (!is_valid_ || n == 0 || maxSeeds() <= 0)
        return false;
    if (!detail::isValidPose(target))
        return false;
    const auto& enabled = constraintMask();
    if (!std::any_of(enabled.begin(), enabled.end(), [](bool value) { return value; }))
        return false;

    // A wrong-size seed is ignored (fallback to zero), matching the public contract; a same-size seed with a
    // non-finite entry is invalid input and fails closed rather than propagating NaN into the iteration.
    const bool seed_usable = seed.size() == n;
    if (seed_usable) {
        for (size_t i = 0; i < n; ++i)
            if (!std::isfinite(seed[i]))
                return false;
    }

    // -------- pre-allocated buffers (reused across all seeds) --------
    std::vector<math::Isometry3d> T_chain(n);
    std::vector<math::Vec3d>      p_world(n);
    std::vector<math::Vec3d>      z_world(n);
    std::vector<double>           Jc(n * 6); // Jacobian columns, 6 doubles/joint
    std::vector<double>           q(n);       // working joint vector
    std::vector<double>           q_trial(n); // LM trial iterate
    std::vector<double>           dq(n);      // joint update

    std::mt19937                           rng(42);
    std::uniform_real_distribution<double> dist(-math::PI, math::PI);

    // -------- Seed 0: the caller's configuration, or zero when none was given; clamped to the bounds --------
    for (size_t i = 0; i < n; ++i) {
        const double value = seed_usable ? seed[i] : 0.0;
        q[i]               = dofs_[i].isBounded() ? std::clamp(value, dofs_[i].lower, dofs_[i].upper) : value;
    }
    if (solveFromSeed(dofs_, target, *this, solutions, T_chain, p_world, z_world, Jc, q, q_trial, dq))
        return true;

    // -------- Seeds 1..maxSeeds()-1: uniform random within limits --------
    for (int seed_index = 1; seed_index < maxSeeds(); ++seed_index) {
        for (size_t i = 0; i < n; ++i) {
            if (dofs_[i].isBounded()) {
                const double lo = dofs_[i].lower, hi = dofs_[i].upper;
                std::uniform_real_distribution<double> jdist(lo, hi);
                q[i] = jdist(rng);
            }
            else if (dofs_[i].type == DofType::PrismaticJoint) {
                // A prismatic variable is a length in the in-memory unit (mm), not an angle: draw a seed in the
                // range the solver can actually traverse rather than [-π, π] (which is ±3 mm in millimetres).
                std::uniform_real_distribution<double> jdist(-kMaxLinearStep, kMaxLinearStep);
                q[i] = jdist(rng);
            }
            else {
                q[i] = dist(rng);
            }
        }
        if (solveFromSeed(dofs_, target, *this, solutions, T_chain, p_world, z_world, Jc, q, q_trial, dq))
            return true;
    }

    return false;
}

VN_ROBOTICS_KINEMATICS_NS_END