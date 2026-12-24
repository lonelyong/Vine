#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <vector>

#include <vine/math/Isometry3.hpp>
#include <vine/robotics/kinematics/DofInfo.hpp>
#include <vine/robotics/kinematics/Frame.hpp>
#include <vine/robotics/kinematics/JacobianIKSolver.hpp>
#include <vine/robotics/kinematics/PieperIKSolver.hpp>
#include <vine/robotics/kinematics/Q.hpp>
#include <vine/robotics/kinematics/SerialKinematics.hpp>
#include <vine/robotics/kinematics/State.hpp>

using namespace vn::math;
using namespace vn::robotics::kinematics;

namespace
{

/**
 * @brief Frame with a configurable number of revolute dofs and bounds.
 */
class TestJoint : public Frame {
  public:
    explicit TestJoint(std::size_t dof, double lower = -3.14, double upper = 3.14)
    {
        dof_infos_.resize(dof);
        for (auto& d : dof_infos_) {
            d.type  = DofType::RevoluteJoint;
            d.axis  = Vec3d{ 0.0, 0.0, 1.0 };
            d.lower = lower;
            d.upper = upper;
        }
    }

    const std::vector<DofInfo>& dofInfos() const override
    {
        return dof_infos_;
    }

    /**
     * @brief Applies the joint values stored in the state, like a real joint frame does.
     *
     * @param state The scene state holding this joint's values.
     * @return The transform relative to the parent frame.
     */
    Isometry3d transform(const State& state) const override
    {
        Isometry3d tf = fixedTransform();
        const Q    q  = state.qstate(this).getQ(this);
        for (std::size_t i = 0; i < dof_infos_.size() && i < q.size(); ++i) {
            tf = tf * Isometry3d(Point3d(0, 0, 0), Quatd(q[i], dof_infos_[i].axis));
        }
        return tf;
    }

  private:
    std::vector<DofInfo> dof_infos_;
};

/** @brief A one-dof prismatic joint along +x that reads its value from the scene state. */
class SlidingJoint : public Frame {
  public:
    SlidingJoint()
    {
        dof_infos_.resize(1);
        dof_infos_[0].type  = DofType::PrismaticJoint;
        dof_infos_[0].axis  = Vec3d{ 1.0, 0.0, 0.0 };
        dof_infos_[0].lower = 0.0;
        dof_infos_[0].upper = 0.0;
    }

    const std::vector<DofInfo>& dofInfos() const override
    {
        return dof_infos_;
    }

    Isometry3d transform(const State& state) const override
    {
        Isometry3d tf = fixedTransform();
        const Q    q  = state.qstate(this).getQ(this);
        if (q.size() == 1 && std::isfinite(q[0]))
            tf.postTranslate(dof_infos_[0].axis * q[0]);
        return tf;
    }

  private:
    std::vector<DofInfo> dof_infos_;
};

/**
 * @brief Compares two isometries within a small tolerance.
 */
void expectNear(const Isometry3d& a, const Isometry3d& b)
{
    EXPECT_LT((a.translation - b.translation).length(), 1e-9);
    EXPECT_EQ(a.rotation, b.rotation);
}

/**
 * @brief Compares two poses within a tolerance an IK result actually meets.
 *
 * @param a First pose.
 * @param b Second pose.
 * @param tolerance Position tolerance in metres / rotation tolerance in radians.
 */
void expectPoseNear(const Isometry3d& a, const Isometry3d& b, double tolerance = 1e-4)
{
    EXPECT_LT((a.translation - b.translation).length(), tolerance);
    const Quatd qe = (a.rotation * b.rotation.conj()).normalized();
    EXPECT_LT(2.0 * std::acos(std::clamp(std::abs(qe.w), 0.0, 1.0)), tolerance);
}

} // namespace

TEST(SerialKinematicsTest, BuildsChainFromFrameTree)
{
    Frame     base;
    TestJoint j1(1);
    TestJoint j2(1);
    Frame     end;
    base.addChild(&j1);
    j1.addChild(&j2);
    j2.addChild(&end);

    SerialKinematics kin(&base, &end);

    EXPECT_EQ(kin.dof(), 2u);
    ASSERT_EQ(kin.joints().size(), 2u);
    EXPECT_EQ(kin.joints()[0], &j1);
    EXPECT_EQ(kin.joints()[1], &j2);
    ASSERT_EQ(kin.dofs().size(), 2u);
    EXPECT_EQ(kin.dofType(0), DofType::RevoluteJoint);

    ASSERT_EQ(kin.lowerBounds().size(), 2u);
    EXPECT_DOUBLE_EQ(kin.lowerBounds()[0], -3.14);
    EXPECT_DOUBLE_EQ(kin.upperBounds()[0], 3.14);
    ASSERT_EQ(kin.maxVelocityLimits().size(), 2u);
    ASSERT_EQ(kin.jointResolutions().size(), 2u);

    // A 2-dof chain defaults to the iterative (Jacobian) solver.
    EXPECT_EQ(kin.ikSolverType(), IKSolverType::Iterative);
    EXPECT_NE(kin.ikSolver(), nullptr);

    // Disabling IK clears the solver; re-enabling recreates it.
    kin.setIKSolverType(IKSolverType::None);
    EXPECT_EQ(kin.ikSolverType(), IKSolverType::None);
    EXPECT_EQ(kin.ikSolver(), nullptr);
    EXPECT_TRUE(kin.solveIK(Isometry3d{}).empty());
    kin.setIKSolverType(IKSolverType::Iterative);
    EXPECT_NE(kin.ikSolver(), nullptr);
}

TEST(SerialKinematicsTest, SolverInstanceAlwaysMatchesReportedType)
{
    // ikSolverType() is the single source of truth: the owned solver must always be of that type,
    // so a caller can never end up running a solver other than the one it asked for.
    Frame     base;
    TestJoint j1(1);
    TestJoint j2(1);
    Frame     end;
    base.addChild(&j1);
    j1.addChild(&j2);
    j2.addChild(&end);

    SerialKinematics kin(&base, &end);

    kin.setIKSolverType(IKSolverType::Pieper);
    EXPECT_EQ(kin.ikSolverType(), IKSolverType::Pieper);
    ASSERT_NE(kin.ikSolver(), nullptr);
    EXPECT_NE(dynamic_cast<PieperIKSolver*>(kin.ikSolver()), nullptr);

    kin.setIKSolverType(IKSolverType::Iterative);
    EXPECT_EQ(kin.ikSolverType(), IKSolverType::Iterative);
    ASSERT_NE(kin.ikSolver(), nullptr);
    EXPECT_NE(dynamic_cast<JacobianIKSolver*>(kin.ikSolver()), nullptr);

    kin.setIKSolverType(IKSolverType::None);
    EXPECT_EQ(kin.ikSolverType(), IKSolverType::None);
    EXPECT_EQ(kin.ikSolver(), nullptr);
}

TEST(SerialKinematicsTest, GetSetQ)
{
    Frame     base;
    TestJoint j1(1);
    TestJoint j2(1);
    base.addChild(&j1);
    j1.addChild(&j2);

    SerialKinematics kin(&base, &j2);

    State state;
    state.setup(&base);

    const Q q{ 0.5, -1.0 };
    kin.setQ(q, state);
    EXPECT_EQ(kin.getQ(state), q);

    // Out-of-bounds values are rejected.
    EXPECT_THROW(kin.setQ(Q{ 5.0, 0.0 }, state), std::invalid_argument);
    // A wrong-size vector is rejected.
    EXPECT_THROW(kin.setQ(Q{ 0.0 }, state), std::runtime_error);
}

TEST(SerialKinematicsTest, InvalidChainThrows)
{
    Frame base;
    Frame end;
    // end is not a descendant of base.
    EXPECT_THROW(SerialKinematics(&base, &end), std::runtime_error);
    EXPECT_THROW(SerialKinematics(nullptr, &end), std::invalid_argument);
    EXPECT_THROW(SerialKinematics(&base, nullptr), std::invalid_argument);
}

TEST(SerialKinematicsTest, FixedChainHasZeroDof)
{
    Frame base;
    Frame end;
    base.addChild(&end);

    SerialKinematics kin(&base, &end);
    EXPECT_EQ(kin.dof(), 0u);
    EXPECT_TRUE(kin.joints().empty());
    // The solver instance still matches the reported type; it reports itself invalid because there is nothing to solve.
    EXPECT_EQ(kin.ikSolverType(), IKSolverType::Iterative);
    ASSERT_NE(kin.ikSolver(), nullptr);
    EXPECT_FALSE(kin.ikSolver()->isValid());
    EXPECT_TRUE(kin.solveIK(Isometry3d{}).empty());

    // Re-selecting a type on a zero-dof chain keeps the pair (type, live instance) consistent as well.
    kin.setIKSolverType(IKSolverType::Pieper);
    EXPECT_EQ(kin.ikSolverType(), IKSolverType::Pieper);
    ASSERT_NE(kin.ikSolver(), nullptr);
    EXPECT_FALSE(kin.ikSolver()->isValid());
    kin.setIKSolverType(IKSolverType::None);
    EXPECT_EQ(kin.ikSolver(), nullptr);
}

TEST(SerialKinematicsTest, InterspersedFixedFrameAccumulatesIntoOrigin)
{
    Frame     base;
    TestJoint j1(1);
    Frame     fixed;
    TestJoint j2(1);
    base.addChild(&j1);
    j1.addChild(&fixed);
    fixed.addChild(&j2);

    // A fixed frame between the two motion joints, with an x-translation.
    Isometry3d fixed_tf;
    fixed_tf.translation = Point3d{ 100.0, 0.0, 0.0 };
    fixed.setFixedTransform(fixed_tf);

    SerialKinematics kin(&base, &j2);

    ASSERT_EQ(kin.dof(), 2u);
    ASSERT_EQ(kin.joints().size(), 2u);
    ASSERT_NE(kin.ikSolver(), nullptr);

    const auto& solver_dofs = kin.ikSolver()->dofs();
    ASSERT_EQ(solver_dofs.size(), 2u);

    // The first joint has no preceding fixed frame: origin unchanged.
    expectNear(solver_dofs[0].origin, Isometry3d{});
    // The second joint's origin accumulates the interspersed fixed transform.
    expectNear(solver_dofs[1].origin, fixed_tf);
    // The axis is unchanged (motion rotates in the origin's local frame).
    EXPECT_EQ(solver_dofs[1].axis, (Vec3d{ 0.0, 0.0, 1.0 }));
}

TEST(SerialKinematicsTest, AJointsOwnFixedTransformIsPartOfItsOrigin)
{
    Frame     base;
    TestJoint joint(1);
    Frame     tool;
    base.addChild(&joint);
    joint.addChild(&tool);

    // A joint's `<origin>` is its zero offset: `Joint::transform()` composes it before the dof origin, so the solver's
    // chain must carry it too. A fixture that stores its offsets here used to solve nothing at all.
    Isometry3d joint_tf;
    joint_tf.translation = Point3d{ 0.0, 0.0, 100.0 };
    joint.setFixedTransform(joint_tf);

    SerialKinematics kin(&base, &tool);
    ASSERT_EQ(kin.dof(), 1u);
    ASSERT_NE(kin.ikSolver(), nullptr);
    const auto& solver_dofs = kin.ikSolver()->dofs();
    ASSERT_EQ(solver_dofs.size(), 1u);
    expectNear(solver_dofs[0].origin, joint_tf);

    // The round trip is the proof: the solver's chain is the chain the frames pose.
    State state;
    state.setup(&base);
    const Q q_known{ 0.7 };
    kin.setQ(q_known, state);
    const Isometry3d     target    = Frame::frameInWorld(&tool, state);
    const std::vector<Q> solutions = kin.solveIK(target);
    ASSERT_FALSE(solutions.empty());
}

TEST(SerialKinematicsTest, FixedToolFrameAfterTheLastJointIsCompensated)
{
    Frame     base;
    TestJoint joint(1);
    Frame     tool;
    base.addChild(&joint);
    joint.addChild(&tool);

    Isometry3d tool_tf;
    tool_tf.translation = Point3d{ 1.0, 0.0, 0.0 };
    tool.setFixedTransform(tool_tf);

    SerialKinematics kin(&base, &tool);
    ASSERT_EQ(kin.dof(), 1u);

    State state;
    state.setup(&base);
    const Q q_known{ 0.7 };
    kin.setQ(q_known, state);
    const Isometry3d target = Frame::frameInWorld(&tool, state);

    // The target is the TOOL's pose; the solver works to the last joint, so it has to strip the fixed tool transform.
    const std::vector<Q> solutions = kin.solveIK(target);
    ASSERT_FALSE(solutions.empty());
    bool recovered = false;
    for (const Q& q : solutions) {
        ASSERT_EQ(q.size(), 1u);
        state.qstate(&base).setQ(&joint, q);
        expectPoseNear(Frame::frameInWorld(&tool, state), target);
        if (std::abs(q[0] - q_known[0]) < 1e-5) {
            recovered = true;
        }
    }
    EXPECT_TRUE(recovered);
}

TEST(SerialKinematicsTest, ExplicitFrameOverloadCompensatesTheSameWay)
{
    Frame     world;
    Frame     base;
    TestJoint joint(1);
    Frame     tool;
    world.addChild(&base);
    base.addChild(&joint);
    joint.addChild(&tool);

    Isometry3d base_tf;
    base_tf.translation = Point3d{ 0.25, 0.0, 0.0 };
    base.setFixedTransform(base_tf);
    Isometry3d tool_tf;
    tool_tf.translation = Point3d{ 1.0, 0.0, 0.0 };
    tool.setFixedTransform(tool_tf);

    SerialKinematics kin(&base, &tool);
    ASSERT_EQ(kin.dof(), 1u);

    State state;
    state.setup(&world);
    const Q q_known{ 0.7 };
    kin.setQ(q_known, state);
    const Isometry3d target_in_world = Frame::frameInWorld(&tool, state);

    // `world` is above the chain base; the overload converts the end pose into the chain base and then uses the same
    // virtual solve as the direct call.
    const std::vector<Q> solutions = kin.solveIK(target_in_world, &tool, &world, state);
    ASSERT_FALSE(solutions.empty());
    for (const Q& q : solutions) {
        state.qstate(&world).setQ(&joint, q);
        expectPoseNear(Frame::frameInWorld(&tool, state), target_in_world);
    }
}

TEST(SerialKinematicsTest, TheInitialGuessReachesTheSolver)
{
    Frame     base;
    TestJoint j0(1, 0.0, 0.0); // unbounded
    TestJoint j1(1, 0.0, 0.0);
    base.addChild(&j0);
    j0.addChild(&j1);

    SerialKinematics kin(&base, &j1);
    auto* const      solver = dynamic_cast<JacobianIKSolver*>(kin.ikSolver());
    ASSERT_NE(solver, nullptr);
    solver->setMaxSeeds(1);
    solver->setMaxIterations(1); // one attempt from the caller's guess and nothing else

    State state;
    state.setup(&base);
    const Q seed{ 0.5, 1.0 };
    kin.setQ(seed, state);
    const Isometry3d target = Frame::frameInWorld(&j1, state);

    const std::vector<Q> solutions = kin.solveIK(target, seed);
    ASSERT_EQ(solutions.size(), 1u);
    EXPECT_EQ(solutions[0], seed);
}

TEST(SerialKinematicsTest, UnboundedJointAcceptsTheIKSolution)
{
    Frame     base;
    TestJoint joint(1, 0.0, 0.0); // the default pair: unbounded by the DofInfo sentinel
    base.addChild(&joint);

    SerialKinematics kin(&base, &joint);
    EXPECT_FALSE(kin.lowerBounds()[0] < kin.upperBounds()[0]);

    State state;
    state.setup(&base);
    // Used to throw: validateQ() read the default pair as a hard [0, 0] bound while the solver treated it as free.
    const Q q_known{ 0.7 };
    kin.setQ(q_known, state);
    const Isometry3d target = Frame::frameInWorld(&joint, state);

    const std::vector<Q> solutions = kin.solveIK(target);
    ASSERT_FALSE(solutions.empty());
    EXPECT_NO_THROW(kin.setQ(solutions.front(), state));
    EXPECT_NEAR(solutions.front()[0], 0.7, 1e-5);

    // The explicit-frame overload also accepts a chain that ends at the last joint itself.
    EXPECT_FALSE(kin.solveIK(target, &joint, &base, state).empty());
}

namespace
{

/** @brief A frame with an arbitrary dof list, composing fixed * (o0 m0) * (o1 m1) * ... like Joint::transform. */
class MultiDofFrame : public Frame {
  public:
    std::vector<DofInfo> infos;

    const std::vector<DofInfo>& dofInfos() const override
    {
        return infos;
    }

    Isometry3d transform(const State& state) const override
    {
        Isometry3d tf = fixedTransform();
        const Q    q  = state.qstate(this).getQ(this);
        for (std::size_t i = 0; i < infos.size() && i < q.size(); ++i) {
            Isometry3d motion = infos[i].origin;
            Isometry3d delta;
            if (infos[i].type == DofType::PrismaticJoint) {
                delta.postTranslate(infos[i].axis * q[i]);
            }
            else {
                delta = Isometry3d(Point3d(0, 0, 0), Quatd(q[i], infos[i].axis));
            }
            tf = tf * motion * delta;
        }
        return tf;
    }
};

} // namespace

TEST(SerialKinematicsTest, MultiDofJointFoldsFixedTransformIntoFirstDofOnly)
{
    Frame        base;
    MultiDofFrame joint;
    Isometry3d    fixed_tf;
    fixed_tf.translation = Point3d(10.0, 0.0, 0.0);
    joint.setFixedTransform(fixed_tf);

    DofInfo d0;
    d0.type = DofType::RevoluteJoint;
    d0.axis = Vec3d(0.0, 0.0, 1.0);
    DofInfo d1;
    d1.type   = DofType::RevoluteJoint;
    d1.axis   = Vec3d(0.0, 0.0, 1.0);
    d1.origin = Isometry3d(Point3d(0.0, 2.0, 0.0), Quatd{});
    DofInfo d2;
    d2.type   = DofType::RevoluteJoint;
    d2.axis   = Vec3d(0.0, 0.0, 1.0);
    d2.origin = Isometry3d(Point3d(3.0, 0.0, 0.0), Quatd{});
    joint.infos = { d0, d1, d2 };
    base.addChild(&joint);

    SerialKinematics kin(&base, &joint);
    ASSERT_EQ(kin.dof(), 3u);
    ASSERT_NE(kin.ikSolver(), nullptr);

    State state;
    state.setup(&base);
    const Q q{ 0.3, 0.4, 0.5 };
    kin.setQ(q, state);

    const Isometry3d frame_pose = Frame::frameInFrame(&joint, &base, state);

    Isometry3d solver_pose;
    const auto& solver_dofs = kin.ikSolver()->dofs();
    ASSERT_EQ(solver_dofs.size(), 3u);
    for (std::size_t i = 0; i < solver_dofs.size(); ++i) {
        solver_pose = solver_pose * solver_dofs[i].origin * Isometry3d(Point3d(0, 0, 0), Quatd(q[i], solver_dofs[i].axis));
    }

    EXPECT_LT((solver_pose.translation.asVector() - frame_pose.translation.asVector()).length(), 1e-9);
    const Quatd qe = (solver_pose.rotation * frame_pose.rotation.conj()).normalized();
    EXPECT_LT(2.0 * std::acos(std::clamp(std::abs(qe.w), 0.0, 1.0)), 1e-9);
}

TEST(SerialKinematicsTest, ExplicitFrameOverloadAcceptsInnerEndAndSiblingBase)
{
    Frame     world;
    Frame     robot_base;
    TestJoint joint(1);
    Frame     tool;
    Frame     sibling;
    world.addChild(&robot_base);
    robot_base.addChild(&joint);
    joint.addChild(&tool);
    world.addChild(&sibling);

    Isometry3d tool_tf;
    tool_tf.translation = Point3d(1.0, 0.0, 0.0);
    tool.setFixedTransform(tool_tf);

    SerialKinematics kin(&robot_base, &tool);
    ASSERT_EQ(kin.dof(), 1u);

    State state;
    state.setup(&world);
    const Q q_known{ 0.7 };
    kin.setQ(q_known, state);

    // Target the JOINT frame (not the chain end) expressed in a SIBLING base frame.
    const Isometry3d     target    = Frame::frameInFrame(&joint, &sibling, state);
    const std::vector<Q> solutions = kin.solveIK(target, &joint, &sibling, state);
    ASSERT_FALSE(solutions.empty());
    for (const Q& q : solutions) {
        state.qstate(&world).setQ(&joint, q);
        expectPoseNear(Frame::frameInFrame(&joint, &sibling, state), target);
    }
}

TEST(SerialKinematicsTest, GetQReadsAnAbsentJointAsZeroWithoutShiftingTheRest)
{
    Frame     base;
    TestJoint j0(1);
    TestJoint j1(1);
    TestJoint j2(1);
    Frame     end;
    base.addChild(&j0);
    j0.addChild(&j1);
    j1.addChild(&j2);
    j2.addChild(&end);

    SerialKinematics kin(&base, &end);
    ASSERT_EQ(kin.dof(), 3u);

    // A tree that was never set up reads zero in every slot.
    const State unset_state;
    EXPECT_EQ(kin.getQ(unset_state), (Q{ 0.0, 0.0, 0.0 }));

    // A state set up on a middle frame registers only that subtree (j1 and j2 here); j0 is absent. The absent joint
    // keeps its zero and the values that did arrive stay in their own slots.
    State partial_state;
    partial_state.setup(&j1);
    partial_state.qstate(&j1).setQ(&j1, Q{ 0.4 });
    partial_state.qstate(&j1).setQ(&j2, Q{ 0.7 });
    EXPECT_EQ(kin.getQ(partial_state), (Q{ 0.0, 0.4, 0.7 }));
}

TEST(SerialKinematicsTest, BoundSettersReachTheLiveSolverAndSurviveSolverRecreation)
{
    Frame     base;
    TestJoint joint(1, -3.14, 3.14);
    base.addChild(&joint);

    SerialKinematics kin(&base, &joint);
    kin.setLowerBounds(Q{ -0.5 });
    kin.setUpperBounds(Q{ 0.5 });
    ASSERT_NE(kin.ikSolver(), nullptr);
    ASSERT_EQ(kin.ikSolver()->dofs().size(), 1u);
    EXPECT_DOUBLE_EQ(kin.ikSolver()->dofs()[0].lower, -0.5);
    EXPECT_DOUBLE_EQ(kin.ikSolver()->dofs()[0].upper, 0.5);

    const Isometry3d target(Point3d(0, 0, 0), Quatd(1.0, Vec3d(0, 0, 1)));
    EXPECT_TRUE(kin.solveIK(target).empty());

    kin.setIKSolverType(IKSolverType::None);
    kin.setIKSolverType(IKSolverType::Iterative);
    ASSERT_NE(kin.ikSolver(), nullptr);
    EXPECT_DOUBLE_EQ(kin.ikSolver()->dofs()[0].lower, -0.5);
    EXPECT_DOUBLE_EQ(kin.ikSolver()->dofs()[0].upper, 0.5);
    EXPECT_TRUE(kin.solveIK(target).empty());
}

TEST(KinematicsValidationTest, NonFiniteJointValuesAndBoundsAreRejected)
{
    Frame      base;
    TestJoint  joint(1);
    base.addChild(&joint);
    SerialKinematics kin(&base, &joint);

    State state;
    state.setup(&base);

    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();

    EXPECT_THROW(kin.validateQ(Q{ nan }), std::invalid_argument);
    EXPECT_THROW(kin.validateQ(Q{ inf }), std::invalid_argument);
    EXPECT_THROW(kin.setQ(Q{ nan }, state), std::invalid_argument);
    EXPECT_THROW(kin.setLowerBounds(Q{ nan }), std::invalid_argument);
    EXPECT_THROW(kin.setUpperBounds(Q{ inf }), std::invalid_argument);
}

TEST(SerialKinematicsTest, ExplicitFrameOverloadRejectsAMovingBaseFrame)
{
    Frame        root;
    SlidingJoint j1;
    SlidingJoint j2;
    root.addChild(&j1);
    j1.addChild(&j2);

    SerialKinematics kin(&root, &j2);
    ASSERT_EQ(kin.dof(), 2u);

    State state;
    state.setup(&root);
    kin.setQ(Q{ 100.0, 0.0 }, state);

    // Pose of j2 in moving frame j1. Without holding j1 fixed, converting through its current state pose and then
    // moving j1 while solving would return a solution whose actual j2-in-j1 pose differs from the target.
    Isometry3d target;
    target.translation = Point3d(50.0, 0.0, 0.0);
    const auto solutions = kin.solveIK(target, &j2, &j1, state);
    EXPECT_TRUE(solutions.empty());
}

TEST(KinematicsValidationTest, DirectSolverBoundsPropagateAndSurviveRecreation)
{
    Frame        base;
    TestJoint    joint(1, -1.0, 1.0);
    base.addChild(&joint);
    SerialKinematics kin(&base, &joint);
    ASSERT_NE(kin.ikSolver(), nullptr);

    kin.ikSolver()->setDofBounds(0, -2.0, 2.0);
    EXPECT_DOUBLE_EQ(kin.lowerBounds()[0], -2.0);
    EXPECT_DOUBLE_EQ(kin.upperBounds()[0], 2.0);
    EXPECT_NO_THROW(kin.validateQ(Q{ 1.5 }));

    kin.setIKSolverType(IKSolverType::Pieper);
    ASSERT_NE(kin.ikSolver(), nullptr);
    EXPECT_DOUBLE_EQ(kin.ikSolver()->dofs()[0].lower, -2.0);
    EXPECT_DOUBLE_EQ(kin.ikSolver()->dofs()[0].upper, 2.0);
}
