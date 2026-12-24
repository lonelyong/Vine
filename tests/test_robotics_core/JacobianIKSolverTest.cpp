#include <gtest/gtest.h>

#include <vine/math/Isometry3.hpp>
#include <vine/math/Math.hpp>
#include <vine/math/Point3.hpp>
#include <vine/math/Quaternion.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/robotics/kinematics/DHParameter.hpp>
#include <vine/robotics/kinematics/DHTransformConverter.hpp>
#include <vine/robotics/kinematics/DofInfo.hpp>
#include <vine/robotics/kinematics/JacobianIKSolver.hpp>

#include <array>
#include <limits>
#include <random>
#include <stdexcept>
#include <cmath>

using namespace vn;
using namespace vn::math;
using namespace vn::robotics::kinematics;

// =============================================================================
// Helper: forward kinematics (same convention as the solver)
// =============================================================================
static Isometry3d forwardKinematics(const std::vector<DofInfo>& dofs, const std::vector<double>& q)
{
    Isometry3d T;
    for (size_t i = 0; i < dofs.size(); ++i) {
        T = T * dofs[i].origin;
        if (dofs[i].type == DofType::PrismaticJoint) {
            T = T * Isometry3d(Point3d(dofs[i].axis.x * q[i], dofs[i].axis.y * q[i], dofs[i].axis.z * q[i]), Quatd{});
        }
        else {
            T = T * Isometry3d(Point3d(0, 0, 0), Quatd(q[i], dofs[i].axis));
        }
    }
    return T;
}

// =============================================================================
// Test fixture: 2‑DOF planar arm
//
// Joint 0: revolute about Z, at origin
// Joint 1: revolute about Z, 1.0 m along local X
// =============================================================================
class Jacobian2DOFTest : public ::testing::Test {
  protected:
    void SetUp() override
    {
        DofInfo j0, j1;

        j0.origin = Isometry3d();   // identity
        j0.axis   = Vec3d(0, 0, 1); // Z-axis

        j1.origin = Isometry3d(Point3d(1, 0, 0), Quatd{}); // translate 1m in X, no rotation
        j1.axis   = Vec3d(0, 0, 1);                        // Z-axis

        dofs_   = { j0, j1 };
        solver_ = std::make_unique<JacobianIKSolver>(dofs_);
    }

    std::vector<DofInfo>              dofs_;
    std::unique_ptr<JacobianIKSolver> solver_;
};

// =============================================================================
// Test fixture: 3‑DOF planar arm
// =============================================================================
class Jacobian3DOFTest : public ::testing::Test {
  protected:
    void SetUp() override
    {
        DofInfo j0, j1, j2;

        j0.origin = Isometry3d();
        j0.axis   = Vec3d(0, 0, 1);

        j1.origin = Isometry3d(Point3d(1, 0, 0), Quatd{});
        j1.axis   = Vec3d(0, 0, 1);

        j2.origin = Isometry3d(Point3d(0.8, 0, 0), Quatd{});
        j2.axis   = Vec3d(0, 0, 1);

        dofs_   = { j0, j1, j2 };
        solver_ = std::make_unique<JacobianIKSolver>(dofs_);
    }

    std::vector<DofInfo>              dofs_;
    std::unique_ptr<JacobianIKSolver> solver_;
};

// =============================================================================
// Test fixture: 2‑DOF planar arm with joint limits
// =============================================================================
class JacobianLimitsTest : public ::testing::Test {
  protected:
    void SetUp() override
    {
        DofInfo j0, j1;

        j0.origin = Isometry3d();
        j0.axis   = Vec3d(0, 0, 1);
        j0.lower  = -1.0;
        j0.upper  = 1.0;

        j1.origin = Isometry3d(Point3d(1, 0, 0), Quatd{});
        j1.axis   = Vec3d(0, 0, 1);
        j1.lower  = -1.0;
        j1.upper  = 1.0;

        dofs_   = { j0, j1 };
        solver_ = std::make_unique<JacobianIKSolver>(dofs_);
    }

    std::vector<DofInfo>              dofs_;
    std::unique_ptr<JacobianIKSolver> solver_;
};

// =============================================================================
// 2‑DOF tests
// =============================================================================

TEST_F(Jacobian2DOFTest, IdentityTarget_ReturnsSolutions)
{
    // Zero joint angles → EE at (2, 0, 0)
    Isometry3d target = forwardKinematics(dofs_, { 0.0, 0.0 });

    std::vector<Q> solutions;
    ASSERT_TRUE(solver_->solve(target, solutions));
    ASSERT_GE(solutions.size(), 1u);

    // Verify each solution by FK
    for (const auto& q : solutions) {
        Isometry3d T  = forwardKinematics(dofs_, { q[0], q[1] });
        double     dx = T.translation.x - target.translation.x;
        double     dy = T.translation.y - target.translation.y;
        EXPECT_NEAR(dx, 0.0, 1e-4);
        EXPECT_NEAR(dy, 0.0, 1e-4);
    }
}

TEST_F(Jacobian2DOFTest, BentArm_ReturnsSolutions)
{
    // Target: elbow slightly bent
    Isometry3d target = forwardKinematics(dofs_, { 0.5, 1.2 });

    std::vector<Q> solutions;
    ASSERT_TRUE(solver_->solve(target, solutions));
    ASSERT_GE(solutions.size(), 1u);

    for (const auto& q : solutions) {
        Isometry3d T  = forwardKinematics(dofs_, { q[0], q[1] });
        double     dx = T.translation.x - target.translation.x;
        double     dy = T.translation.y - target.translation.y;
        EXPECT_NEAR(dx, 0.0, 1e-4);
        EXPECT_NEAR(dy, 0.0, 1e-4);
    }
}

TEST_F(Jacobian2DOFTest, FullyExtended_ReturnsSolutions)
{
    // Maximum reach ≈ 1 m from origin
    Isometry3d target = forwardKinematics(dofs_, { 0.0, 1.5 });

    std::vector<Q> solutions;
    ASSERT_TRUE(solver_->solve(target, solutions));
    ASSERT_GE(solutions.size(), 1u);

    for (const auto& q : solutions) {
        Isometry3d T  = forwardKinematics(dofs_, { q[0], q[1] });
        double     dx = T.translation.x - target.translation.x;
        double     dy = T.translation.y - target.translation.y;
        EXPECT_NEAR(dx, 0.0, 1e-4);
        EXPECT_NEAR(dy, 0.0, 1e-4);
    }
}

TEST_F(Jacobian2DOFTest, UnreachableTarget_ReturnsFalse)
{
    // 10 m away → unreachable
    Isometry3d target(Point3d(10, 0, 0), Quatd{});

    std::vector<Q> solutions;
    EXPECT_FALSE(solver_->solve(target, solutions));
    EXPECT_TRUE(solutions.empty());
}

// =============================================================================
// 3‑DOF tests
// =============================================================================

TEST_F(Jacobian3DOFTest, RedundantArm_ReturnsSolutions)
{
    Isometry3d target = forwardKinematics(dofs_, { 0.3, 0.8, -0.5 });

    std::vector<Q> solutions;
    ASSERT_TRUE(solver_->solve(target, solutions));
    ASSERT_GE(solutions.size(), 1u);

    for (const auto& q : solutions) {
        Isometry3d T  = forwardKinematics(dofs_, { q[0], q[1], q[2] });
        double     dx = T.translation.x - target.translation.x;
        double     dy = T.translation.y - target.translation.y;
        EXPECT_NEAR(dx, 0.0, 1e-4);
        EXPECT_NEAR(dy, 0.0, 1e-4);
    }
}

// =============================================================================
// Joint limits tests
// =============================================================================

TEST_F(JacobianLimitsTest, WithinLimits_ReturnsSolutions)
{
    Isometry3d target = forwardKinematics(dofs_, { 0.5, 0.5 });

    std::vector<Q> solutions;
    ASSERT_TRUE(solver_->solve(target, solutions));
    ASSERT_GE(solutions.size(), 1u);

    for (const auto& q : solutions) {
        EXPECT_GE(q[0], dofs_[0].lower - 1e-6);
        EXPECT_LE(q[0], dofs_[0].upper + 1e-6);
        EXPECT_GE(q[1], dofs_[1].lower - 1e-6);
        EXPECT_LE(q[1], dofs_[1].upper + 1e-6);
    }
}

TEST_F(JacobianLimitsTest, BeyondLimits_ReturnsFalse)
{
    // Target requires joint 0 ≈ 1.5 rad, but limit is [-1, 1]
    Isometry3d target = forwardKinematics(dofs_, { 1.5, 0.3 });

    std::vector<Q> solutions;
    EXPECT_FALSE(solver_->solve(target, solutions));
}

// =============================================================================
// Degenerate case: 0 DOF
// =============================================================================

TEST(JacobianZeroTest, ZeroDof_ReturnsFalse)
{
    JacobianIKSolver solver({});
    std::vector<Q>   solutions;
    EXPECT_FALSE(solver.solve(Isometry3d(), solutions));
}

// =============================================================================
// Orientation tracking: 2‑DOF with orientation
// =============================================================================

TEST(JacobianOrientTest, OrientationConverges)
{
    // 2‑DOF plus a fixed orientation — use 1 joint rotating about X
    DofInfo j0;
    j0.origin = Isometry3d();
    j0.axis   = Vec3d(1, 0, 0); // rotate about X

    JacobianIKSolver solver({ j0 });

    // Target: 90° rotation about X
    Isometry3d target(Point3d(0, 0, 0), Quatd(PI_HALF, Vec3d(1, 0, 0)));

    std::vector<Q> solutions;
    ASSERT_TRUE(solver.solve(target, solutions));
    ASSERT_GE(solutions.size(), 1u);
    EXPECT_NEAR(solutions[0][0], PI_HALF, 1e-4);
}

// =============================================================================
// solver validity
// =============================================================================

TEST_F(Jacobian2DOFTest, SolverIsValid)
{
    EXPECT_TRUE(solver_->isValid());
}

TEST(JacobianZeroTest, SolverIsNotValid)
{
    JacobianIKSolver solver({});
    EXPECT_FALSE(solver.isValid());
}

// =============================================================================
// Helper: MDH to DofInfo (same as Pieper test)
// =============================================================================
static DofInfo makeRevoluteDof(double alpha, double a, double d)
{
    DofInfo dof;
    const double ca = std::cos(alpha), sa = std::sin(alpha);
    dof.axis   = Vec3d(0.0, 0.0, 1.0); // z in the dof's own input frame
    dof.origin = Isometry3d(Point3d(a, -d * sa, d * ca), Quatd(std::sin(alpha * 0.5), 0.0, 0.0, std::cos(alpha * 0.5)));
    return dof;
}

// =============================================================================
// 6‑DOF industrial manipulator (same MDH as Pieper test)
// =============================================================================
class Jacobian6DOFTest : public ::testing::Test {
  protected:
    void SetUp() override
    {
        const double params[6][3] = {
            { 0.0,      0.0,  0.0 },
            { -PI_HALF, 0.15, 0.0 },
            { 0.0,      1.0,  0.0 },
            { -PI_HALF, 0.0,  0.5 },
            { PI_HALF,  0.0,  0.0 },
            { PI_HALF,  0.0,  0.2 },
        };
        for (int i = 0; i < 6; ++i) dofs_.push_back(makeRevoluteDof(params[i][0], params[i][1], params[i][2]));
        solver_ = std::make_unique<JacobianIKSolver>(dofs_);
    }

    std::vector<DofInfo>              dofs_;
    std::unique_ptr<JacobianIKSolver> solver_;
};

TEST_F(Jacobian6DOFTest, ZeroConfig_ReturnsSolutions)
{
    std::vector<double> q0     = { 0.0, 0.0, 0.0, 0.0, 0.0, 0.0 };
    Isometry3d          target = forwardKinematics(dofs_, q0);

    std::vector<Q> solutions;
    ASSERT_TRUE(solver_->solve(target, solutions));
    ASSERT_GE(solutions.size(), 1u);

    for (const auto& sol : solutions) {
        Isometry3d T  = forwardKinematics(dofs_, { sol[0], sol[1], sol[2], sol[3], sol[4], sol[5] });
        double     dx = T.translation.x - target.translation.x;
        double     dy = T.translation.y - target.translation.y;
        double     dz = T.translation.z - target.translation.z;

        // Orientation error
        Quatd qe = target.rotation * T.rotation.conj();
        qe.normalize();
        if (qe.w < 0.0) {
            qe.x = -qe.x;
            qe.y = -qe.y;
            qe.z = -qe.z;
            qe.w = -qe.w;
        }
        double angle = 2.0 * std::acos(std::clamp(std::abs(qe.w), 0.0, 1.0));

        EXPECT_NEAR(dx, 0.0, 1e-3);
        EXPECT_NEAR(dy, 0.0, 1e-3);
        EXPECT_NEAR(dz, 0.0, 1e-3);
        EXPECT_NEAR(angle, 0.0, 1e-3);
    }
}

TEST_F(Jacobian6DOFTest, BentConfig_ReturnsSolutions)
{
    std::vector<double> q_target = { 0.3, -0.5, 1.2, -0.8, 0.4, 1.0 };
    Isometry3d          target   = forwardKinematics(dofs_, q_target);

    std::vector<Q> solutions;
    ASSERT_TRUE(solver_->solve(target, solutions));
    ASSERT_GE(solutions.size(), 1u);

    for (const auto& sol : solutions) {
        Isometry3d T     = forwardKinematics(dofs_, { sol[0], sol[1], sol[2], sol[3], sol[4], sol[5] });
        Vec3d      p_err = target.translation.asVector() - T.translation.asVector();

        Quatd qe = target.rotation * T.rotation.conj();
        qe.normalize();
        if (qe.w < 0.0) {
            qe.x = -qe.x;
            qe.y = -qe.y;
            qe.z = -qe.z;
            qe.w = -qe.w;
        }
        double a_err = 2.0 * std::acos(std::clamp(std::abs(qe.w), 0.0, 1.0));

        EXPECT_NEAR(p_err.length(), 0.0, 1e-3);
        EXPECT_NEAR(a_err, 0.0, 1e-3);
    }
}

TEST_F(Jacobian6DOFTest, UnreachableTarget_ReturnsFalse)
{
    Isometry3d target(Point3d(100, 0, 0), Quatd{});

    std::vector<Q> solutions;
    EXPECT_FALSE(solver_->solve(target, solutions));
}

TEST_F(Jacobian6DOFTest, SolverIsValid)
{
    EXPECT_TRUE(solver_->isValid());
}

TEST_F(Jacobian6DOFTest, ReachUp_ReturnsSolutions)
{
    // Configuration similar to Pieper "straight up" — elbow up, wrist neutral
    std::vector<double> q_up   = { 0.0, -PI_HALF * 0.3, PI_HALF * 0.6, PI_HALF * 0.5, 0.0, 0.0 };
    Isometry3d          target = forwardKinematics(dofs_, q_up);

    std::vector<Q> solutions;
    ASSERT_TRUE(solver_->solve(target, solutions));
    ASSERT_GE(solutions.size(), 1u);

    for (const auto& sol : solutions) {
        Isometry3d T     = forwardKinematics(dofs_, { sol[0], sol[1], sol[2], sol[3], sol[4], sol[5] });
        Vec3d      p_err = target.translation.asVector() - T.translation.asVector();

        Quatd qe = target.rotation * T.rotation.conj();
        qe.normalize();
        if (qe.w < 0.0) {
            qe.x = -qe.x;
            qe.y = -qe.y;
            qe.z = -qe.z;
            qe.w = -qe.w;
        }
        double a_err = 2.0 * std::acos(std::clamp(std::abs(qe.w), 0.0, 1.0));

        EXPECT_NEAR(p_err.length(), 0.0, 1e-3);
        EXPECT_NEAR(a_err, 0.0, 1e-3);
    }
}

TEST_F(Jacobian6DOFTest, LargeJointAngles_ReturnsSolutions)
{
    std::vector<double> q_big  = { -2.0, 1.5, -2.5, 1.0, -1.0, 0.5 };
    Isometry3d          target = forwardKinematics(dofs_, q_big);

    std::vector<Q> solutions;
    ASSERT_TRUE(solver_->solve(target, solutions));
    ASSERT_GE(solutions.size(), 1u);

    for (const auto& sol : solutions) {
        Isometry3d T     = forwardKinematics(dofs_, { sol[0], sol[1], sol[2], sol[3], sol[4], sol[5] });
        Vec3d      p_err = target.translation.asVector() - T.translation.asVector();

        Quatd qe = target.rotation * T.rotation.conj();
        qe.normalize();
        if (qe.w < 0.0) {
            qe.x = -qe.x;
            qe.y = -qe.y;
            qe.z = -qe.z;
            qe.w = -qe.w;
        }
        double a_err = 2.0 * std::acos(std::clamp(std::abs(qe.w), 0.0, 1.0));

        EXPECT_NEAR(p_err.length(), 0.0, 1e-3);
        EXPECT_NEAR(a_err, 0.0, 1e-3);
    }
}

// =============================================================================
// Tuning knobs of the iterative interface
// =============================================================================

TEST(JacobianTuningTest, DefaultsAndSetters)
{
    JacobianIKSolver solver({});

    EXPECT_NEAR(solver.maxError(), 1e-6, 1e-12);
    EXPECT_EQ(solver.maxIterations(), 150);
    EXPECT_EQ(solver.maxSeeds(), 8);
    EXPECT_TRUE(solver.isClampToBounds());
    EXPECT_TRUE(solver.isCheckingJointLimits());
    EXPECT_EQ(solver.constraintMask(), (std::array<bool, 6>{ true, true, true, true, true, true }));

    solver.setMaxError(1e-3);
    solver.setMaxIterations(5);
    solver.setMaxSeeds(1);
    solver.setClampToBounds(false);
    solver.setCheckJointLimits(false);
    solver.setConstraintMask({ false, false, false, true, true, true });

    EXPECT_NEAR(solver.maxError(), 1e-3, 1e-15);
    EXPECT_EQ(solver.maxIterations(), 5);
    EXPECT_EQ(solver.maxSeeds(), 1);
    EXPECT_FALSE(solver.isClampToBounds());
    EXPECT_FALSE(solver.isCheckingJointLimits());
    EXPECT_EQ(solver.constraintMask(), (std::array<bool, 6>{ false, false, false, true, true, true }));
}

TEST_F(JacobianLimitsTest, JointLimitChecksCanBeDisabled)
{
    // Target requires joint 0 ≈ 1.5 rad, but the limit is [-1, 1].
    Isometry3d target = forwardKinematics(dofs_, { 1.5, 0.3 });

    std::vector<Q> solutions;
    EXPECT_FALSE(solver_->solve(target, solutions));

    // Disabling both the bound check and the clamping lets the solver leave the box.
    solver_->setClampToBounds(false);
    solver_->setCheckJointLimits(false);

    solutions.clear();
    ASSERT_TRUE(solver_->solve(target, solutions));
    ASSERT_FALSE(solutions.empty());

    // The accepted configuration violates the bound but still reaches the target.
    EXPECT_GT(std::abs(solutions[0][0]), 1.0);
    const Isometry3d T = forwardKinematics(dofs_, { solutions[0][0], solutions[0][1] });
    EXPECT_NEAR((T.translation.asVector() - target.translation.asVector()).length(), 0.0, 1e-4);
}

TEST_F(Jacobian3DOFTest, PositionOnlyMaskIgnoresOrientation)
{
    // A planar 3-DOF arm reaches positions, but never an out-of-plane orientation.
    Isometry3d target = forwardKinematics(dofs_, { 0.3, 0.8, -0.5 });
    target.rotation   = Quatd(0.5, 0.0, 0.0, 0.0).normalized(); // π about X: unreachable

    std::vector<Q> solutions;
    EXPECT_FALSE(solver_->solve(target, solutions));

    // With only the position constrained the reachable part must converge.
    solver_->setConstraintMask({ true, true, true, false, false, false });

    solutions.clear();
    ASSERT_TRUE(solver_->solve(target, solutions));
    ASSERT_FALSE(solutions.empty());

    const Isometry3d T = forwardKinematics(dofs_, { solutions[0][0], solutions[0][1], solutions[0][2] });
    EXPECT_NEAR((T.translation.asVector() - target.translation.asVector()).length(), 0.0, 1e-4);
}

TEST_F(Jacobian6DOFTest, SeedAndIterationBudgetsAreHonoured)
{
    const std::vector<double> q_far  = { -2.0, 1.5, -2.5, 1.0, -1.0, 0.5 };
    const Isometry3d          target = forwardKinematics(dofs_, q_far);

    // Default budget: the restarts find a solution.
    std::vector<Q> solutions;
    ASSERT_TRUE(solver_->solve(target, solutions));

    // One iteration and one seed cannot get there.
    solver_->setMaxIterations(1);
    solver_->setMaxSeeds(1);

    solutions.clear();
    EXPECT_FALSE(solver_->solve(target, solutions));
    EXPECT_TRUE(solutions.empty());
}

TEST_F(Jacobian6DOFTest, MaxErrorIsUsedForConvergence)
{
    const std::vector<double> q_target = { 0.3, -0.5, 1.2, 0.7, -0.4, 0.6 };
    const Isometry3d          target   = forwardKinematics(dofs_, q_target);

    solver_->setMaxError(1e-3);

    std::vector<Q> solutions;
    ASSERT_TRUE(solver_->solve(target, solutions));
    ASSERT_FALSE(solutions.empty());

    const Isometry3d T     = forwardKinematics(dofs_, { solutions[0][0], solutions[0][1], solutions[0][2], solutions[0][3], solutions[0][4], solutions[0][5] });
    const Vec3d      p_err = target.translation.asVector() - T.translation.asVector();

    EXPECT_LT(std::abs(p_err.x), 1e-3);
    EXPECT_LT(std::abs(p_err.y), 1e-3);
    EXPECT_LT(std::abs(p_err.z), 1e-3);
}

// =============================================================================
// Prismatic joints: FK is a translation, never a rotation
// =============================================================================

TEST(JacobianPrismaticTest, ATargetFromAPrismaticJointKeepsTheIdentityRotation)
{
    DofInfo slider;
    slider.type = DofType::PrismaticJoint;
    slider.axis = Vec3d(1, 0, 0);
    slider.origin = Isometry3d{};

    JacobianIKSolver solver({ slider });

    const Isometry3d target(Point3d(0.3, 0, 0), Quatd{});
    std::vector<Q>   solutions;
    ASSERT_TRUE(solver.solve(target, solutions));
    ASSERT_FALSE(solutions.empty());
    EXPECT_NEAR(solutions[0][0], 0.3, 1e-6);
}

TEST(JacobianPrismaticTest, ALongPrismaticMoveConvergesWithinTheDefaultBudget)
{
    DofInfo slider;
    slider.type = DofType::PrismaticJoint;
    slider.axis = Vec3d(1, 0, 0);

    JacobianIKSolver solver({ slider });
    solver.setMaxSeeds(1); // one deterministic zero seed; the random seeds are at most pi away

    // 250 mm, the in-memory length unit. A step clamp authored in metres (0.1 here meaning 0.1 mm) would cap the whole
    // default budget of 150 iterations at 15 mm and never converge.
    const Isometry3d target(Point3d(250.0, 0, 0), Quatd{});
    std::vector<Q>   solutions;
    ASSERT_TRUE(solver.solve(target, solutions));
    ASSERT_FALSE(solutions.empty());
    EXPECT_NEAR(solutions[0][0], 250.0, 1e-5);
}

TEST(JacobianPrismaticTest, ARevoluteJointAfterAPrismaticOneTurnsAboutTheSameAxis)
{
    DofInfo slider;
    slider.type   = DofType::PrismaticJoint;
    slider.axis   = Vec3d(1, 0, 0);
    slider.origin = Isometry3d{};

    DofInfo hinge;
    hinge.type   = DofType::RevoluteJoint;
    hinge.axis   = Vec3d(0, 0, 1);
    hinge.origin = Isometry3d{};

    const std::vector<DofInfo> dofs{ slider, hinge };
    JacobianIKSolver           solver(dofs);

    const std::vector<double> q_known{ 0.2, 0.3 };
    const Isometry3d          target = forwardKinematics(dofs, q_known);

    std::vector<Q> solutions;
    ASSERT_TRUE(solver.solve(target, solutions));
    ASSERT_FALSE(solutions.empty());

    // The solution reproduces the target through a FK that treats the prismatic joint as a translation; a flipped
    // rotation at the slider (the old 180°-about-X quaternion) would leave the orientation unreachable.
    const Isometry3d got = forwardKinematics(dofs, solutions[0].toStdVector());
    EXPECT_NEAR((got.translation.asVector() - target.translation.asVector()).length(), 0.0, 1e-4);
    const Quatd qe = (got.rotation * target.rotation.conj()).normalized();
    EXPECT_NEAR(2.0 * std::acos(std::clamp(std::abs(qe.w), 0.0, 1.0)), 0.0, 1e-4);
}

// =============================================================================
// Seeded solve and maxSeeds() == 0
// =============================================================================

TEST(JacobianSeededTest, TheGuessIsTheFirstSeed)
{
    DofInfo j0;
    j0.axis = Vec3d(0, 0, 1);
    DofInfo j1;
    j1.origin = Isometry3d(Point3d(1, 0, 0), Quatd{});
    j1.axis   = Vec3d(0, 0, 1);

    const std::vector<DofInfo> dofs{ j0, j1 };
    JacobianIKSolver           solver(dofs);
    solver.setMaxSeeds(1);
    solver.setMaxIterations(1);

    const Q          seed{ 0.5, 1.0 };
    const Isometry3d target = forwardKinematics(dofs, seed.toStdVector());

    // A seed already at the target converges on iteration zero, so one iteration and one seed are enough.
    std::vector<Q> solutions;
    ASSERT_TRUE(solver.solve(target, solutions, seed));
    ASSERT_EQ(solutions.size(), 1u);
    EXPECT_EQ(solutions[0], seed);

    // The same budget from the zero configuration cannot reach it: proof that the guess, not a hidden zero seed, was used.
    std::vector<Q> from_zero;
    EXPECT_FALSE(solver.solve(target, from_zero));
    EXPECT_TRUE(from_zero.empty());
}

TEST(JacobianSeededTest, NoSeedsMeansNoAttempt)
{
    DofInfo j0;
    j0.axis = Vec3d(0, 0, 1);
    DofInfo j1;
    j1.origin = Isometry3d(Point3d(1, 0, 0), Quatd{});
    j1.axis   = Vec3d(0, 0, 1);

    const std::vector<DofInfo> dofs{ j0, j1 };
    JacobianIKSolver           solver(dofs);

    const Isometry3d target = forwardKinematics(dofs, { 0.3, 0.6 });
    solver.setMaxSeeds(0);

    std::vector<Q> solutions;
    EXPECT_FALSE(solver.solve(target, solutions));
    EXPECT_TRUE(solutions.empty());

    // A negative count has the same meaning rather than meaning "the loop never runs but seed 0 still does".
    solver.setMaxSeeds(-3);
    EXPECT_EQ(solver.maxSeeds(), 0);
    EXPECT_FALSE(solver.solve(target, solutions, Q{ 0.3, 0.6 }));
    EXPECT_TRUE(solutions.empty());
}

TEST(JacobianFullTurnTest, CrossingAFullTurnBoundaryContinuesThroughTheEquivalentAngle)
{
    DofInfo hinge;
    hinge.type  = DofType::RevoluteJoint;
    hinge.axis  = Vec3d(0, 0, 1);
    hinge.lower = -PI;
    hinge.upper = PI;

    JacobianIKSolver solver({ hinge });
    solver.setMaxSeeds(1);

    // At q = -2.9 the shortest path to 3.0 rad passes through q = -π, which is the SAME configuration as q = π.
    // Clamping at -π leaves the error stuck; wrapping the equivalent angle crosses to the other side of the range.
    const Isometry3d target(Point3d(0, 0, 0), Quatd(3.0, Vec3d(0, 0, 1)));
    std::vector<Q>   solutions;
    ASSERT_TRUE(solver.solve(target, solutions, Q{ -2.9 }));
    ASSERT_EQ(solutions.size(), 1u);
    EXPECT_NEAR(solutions[0][0], 3.0, 1e-4);
    EXPECT_GE(solutions[0][0], -PI);
    EXPECT_LE(solutions[0][0], PI);
}

TEST(JacobianZeroTest, FailedSolveClearsTheCallerVector)
{
    JacobianIKSolver solver({});
    std::vector<Q>   solutions{ Q{ 1.0 } };
    EXPECT_FALSE(solver.solve(Isometry3d(), solutions));
    EXPECT_TRUE(solutions.empty());
}

TEST(JacobianInputValidationTest, NonFiniteOrNonUnitTargetFailsClosed)
{
    DofInfo j0;
    j0.axis = Vec3d(0, 0, 1);
    DofInfo j1;
    j1.origin = Isometry3d(Point3d(1, 0, 0), Quatd{});
    j1.axis   = Vec3d(0, 0, 1);
    JacobianIKSolver solver({ j0, j1 });
    ASSERT_TRUE(solver.isValid());

    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();

    const Isometry3d bad_targets[] = {
        Isometry3d(Point3d(nan, 0.0, 0.0), Quatd{}),
        Isometry3d(Point3d(0.0, inf, 0.0), Quatd{}),
        Isometry3d(Point3d(0.0, 0.0, 0.0), Quatd(nan, 0.0, 0.0, 1.0)),
        Isometry3d(Point3d(0.0, 0.0, 0.0), Quatd(2.0, 0.0, 0.0, 0.0)),
    };
    for (const Isometry3d& target : bad_targets) {
        std::vector<Q> solutions{ Q{ 1.0, 2.0 } };
        EXPECT_FALSE(solver.solve(target, solutions));
        EXPECT_TRUE(solutions.empty());
    }
}

TEST(JacobianInputValidationTest, NonFiniteSeedFailsClosed)
{
    DofInfo j0;
    j0.axis = Vec3d(0, 0, 1);
    DofInfo j1;
    j1.origin = Isometry3d(Point3d(1, 0, 0), Quatd{});
    j1.axis   = Vec3d(0, 0, 1);
    JacobianIKSolver solver({ j0, j1 });

    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    const Isometry3d target = forwardKinematics({ j0, j1 }, { 0.3, 0.6 });

    for (double bad : { nan, inf, -inf }) {
        std::vector<Q> solutions{ Q{ 1.0, 2.0 } };
        const Q        seed{ 0.3, bad };
        EXPECT_FALSE(solver.solve(target, solutions, seed));
        EXPECT_TRUE(solutions.empty());
    }
}

TEST(JacobianInputValidationTest, InvalidDofDescriptorsMakeTheSolverInvalid)
{
    DofInfo valid;
    valid.axis = Vec3d(0, 0, 1);

    DofInfo zero_axis = valid;
    zero_axis.axis    = Vec3d(0, 0, 0);
    EXPECT_FALSE(JacobianIKSolver({ zero_axis }).isValid());

    DofInfo nan_axis = valid;
    nan_axis.axis    = Vec3d(0.0, std::numeric_limits<double>::quiet_NaN(), 1.0);
    EXPECT_FALSE(JacobianIKSolver({ nan_axis }).isValid());

    DofInfo nan_bound = valid;
    nan_bound.lower   = std::numeric_limits<double>::quiet_NaN();
    EXPECT_FALSE(JacobianIKSolver({ nan_bound }).isValid());

    DofInfo non_unit_origin = valid;
    non_unit_origin.origin.rotation = Quatd(2.0, 0.0, 0.0, 0.0);
    JacobianIKSolver bad_solver({ non_unit_origin });
    EXPECT_FALSE(bad_solver.isValid());
    std::vector<Q> solutions{ Q{ 1.0 } };
    EXPECT_FALSE(bad_solver.solve(Isometry3d{}, solutions));
    EXPECT_TRUE(solutions.empty());

    JacobianIKSolver solver({ valid });
    EXPECT_THROW(solver.setDofBounds(0, std::numeric_limits<double>::quiet_NaN(), 1.0), std::invalid_argument);
}

TEST(JacobianInputValidationTest, NonFiniteToleranceFailsClosed)
{
    DofInfo j0;
    j0.axis = Vec3d(0, 0, 1);
    JacobianIKSolver solver({ j0 });
    const Isometry3d target(Point3d(0.0, 0.0, 0.0), Quatd{});
    for (double bad : { std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(), -1.0 }) {
        solver.setMaxError(bad);
        std::vector<Q> solutions;
        EXPECT_FALSE(solver.solve(target, solutions));
        EXPECT_TRUE(solutions.empty());
    }
}

TEST(JacobianSoundnessTest, BoundSnapIsVerifiedAgainstTheTargetTolerance)
{
    DofInfo hinge;
    hinge.type  = DofType::RevoluteJoint;
    hinge.axis  = Vec3d(0, 0, 1);
    hinge.lower = -1.0;
    hinge.upper = 1.0;

    JacobianIKSolver solver({ hinge });
    solver.setMaxSeeds(1);
    solver.setMaxError(1e-8);
    solver.setClampToBounds(false);

    // The target is 5e-7 past the bound: inside the bound-snap tolerance but far outside the convergence
    // tolerance. Clamping the converged iterate to the exact bound must not turn it into an unverified success.
    const double     q_target = 1.0 + 5e-7;
    const Isometry3d target(Point3d(0, 0, 0), Quatd(q_target, Vec3d(0, 0, 1)));

    std::vector<Q> solutions;
    EXPECT_FALSE(solver.solve(target, solutions, Q{ 1.0 }));
    EXPECT_TRUE(solutions.empty());
}

TEST(JacobianSoundnessTest, RandomReachablePosesReturnStrictlyBoundedVerifiedSolutions)
{
    const double params[6][3] = {
        { 0.0,      0.0, 0.0 },
        { -PI_HALF, 0.15, 0.0 },
        { 0.0,      1.0, 0.0 },
        { -PI_HALF, 0.0, 0.5 },
        { PI_HALF,  0.0, 0.0 },
        { PI_HALF,  0.0, 0.2 },
    };
    std::vector<DofInfo> dofs;
    for (int i = 0; i < 6; ++i) {
        DofInfo dof = makeRevoluteDof(params[i][0], params[i][1], params[i][2]);
        dof.lower   = -2.6;
        dof.upper   = 2.6;
        dofs.push_back(dof);
    }

    JacobianIKSolver solver(dofs);
    ASSERT_TRUE(solver.isValid());
    solver.setMaxSeeds(32);

    std::mt19937_64                        rng(0xC0FFEEu);
    std::uniform_real_distribution<double> qdist(-1.8, 1.8);

    for (int trial = 0; trial < 25; ++trial) {
        std::vector<double> q_true(6);
        for (double& v : q_true) v = qdist(rng);
        const Isometry3d target = forwardKinematics(dofs, q_true);

        std::vector<Q> solutions;
        ASSERT_TRUE(solver.solve(target, solutions)) << "trial " << trial;
        ASSERT_FALSE(solutions.empty()) << "trial " << trial;

        for (const Q& sol : solutions) {
            ASSERT_EQ(sol.size(), 6u);
            std::vector<double> q_sol(6);
            for (int i = 0; i < 6; ++i) {
                ASSERT_TRUE(std::isfinite(sol[i]));
                q_sol[i] = sol[i];
                // The reported configuration is inside the stated [lower, upper] without a tolerance band.
                EXPECT_GE(sol[i], dofs[i].lower) << "trial " << trial << " joint " << i;
                EXPECT_LE(sol[i], dofs[i].upper) << "trial " << trial << " joint " << i;
            }
            const Isometry3d T      = forwardKinematics(dofs, q_sol);
            const double     posErr = (target.translation.asVector() - T.translation.asVector()).length();
            const Quatd      qe     = (target.rotation * T.rotation.conj()).normalized();
            const double     angErr = 2.0 * std::atan2(std::sqrt(qe.x * qe.x + qe.y * qe.y + qe.z * qe.z), std::abs(qe.w));
            EXPECT_LE(posErr, 3e-6) << "trial " << trial;
            EXPECT_LE(angErr, 3e-6) << "trial " << trial;
        }
    }
}

// =============================================================================
// Free-iterate / mask / bound contract edge cases
// =============================================================================

TEST(JacobianLimitEdgeTest, FreeIterateWrapsToTheEquivalentInBoundsRevoluteAngle)
{
    DofInfo joint;
    joint.type  = DofType::RevoluteJoint;
    joint.axis  = Vec3d(0, 0, 1);
    joint.lower = -PI;
    joint.upper = PI;

    JacobianIKSolver solver({ joint });
    solver.setMaxSeeds(1);
    solver.setClampToBounds(false);

    const Isometry3d target(Point3d(0, 0, 0), Quatd(3.0, Vec3d(0, 0, 1)));
    std::vector<Q>   solutions;
    ASSERT_TRUE(solver.solve(target, solutions, Q{ -2.9 }));
    ASSERT_FALSE(solutions.empty());
    EXPECT_GE(solutions[0][0], -PI);
    EXPECT_LE(solutions[0][0], PI);
    const Quatd qe = (Quatd(solutions[0][0], Vec3d(0, 0, 1)) * target.rotation.conj()).normalized();
    EXPECT_LT(2.0 * std::acos(std::clamp(std::abs(qe.w), 0.0, 1.0)), 1e-4);
}

TEST(JacobianLimitEdgeTest, DisablingLimitCheckingAloneAllowsAnOutsideSolution)
{
    DofInfo joint;
    joint.type  = DofType::RevoluteJoint;
    joint.axis  = Vec3d(0, 0, 1);
    joint.lower = -1.0;
    joint.upper = 1.0;

    JacobianIKSolver solver({ joint });
    solver.setMaxSeeds(1);
    solver.setCheckJointLimits(false);
    ASSERT_TRUE(solver.isClampToBounds());

    const Isometry3d target(Point3d(0, 0, 0), Quatd(1.5, Vec3d(0, 0, 1)));
    std::vector<Q>   solutions;
    ASSERT_TRUE(solver.solve(target, solutions));
    ASSERT_FALSE(solutions.empty());
    EXPECT_GT(solutions[0][0], 1.0);
    const Quatd qe = (Quatd(solutions[0][0], Vec3d(0, 0, 1)) * target.rotation.conj()).normalized();
    EXPECT_LT(2.0 * std::acos(std::clamp(std::abs(qe.w), 0.0, 1.0)), 1e-4);
}

TEST(JacobianMaskEdgeTest, AllDisabledConstraintMaskFailsClosed)
{
    DofInfo joint;
    joint.type = DofType::RevoluteJoint;
    joint.axis = Vec3d(0, 0, 1);

    JacobianIKSolver solver({ joint });
    solver.setConstraintMask({ false, false, false, false, false, false });

    const Isometry3d target(Point3d(0, 0, 0), Quatd(0.4, Vec3d(0, 0, 1)));
    std::vector<Q>   solutions{ Q{ 1.0 } };
    EXPECT_FALSE(solver.solve(target, solutions));
    EXPECT_TRUE(solutions.empty());
}
