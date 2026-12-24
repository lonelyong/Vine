#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <random>

#include <vine/math/Math.hpp>
#include <vine/robotics/kinematics/DofInfo.hpp>

#include "../../src/robotics/core/src/kinematics/JointLimitUtils.hpp"

using namespace vn::math;
using namespace vn::robotics::kinematics;

namespace
{

DofInfo makeRevolute(double lower, double upper)
{
    DofInfo dof;
    dof.type  = DofType::RevoluteJoint;
    dof.lower = lower;
    dof.upper = upper;
    return dof;
}

} // namespace

TEST(JointLimitUtilsTest, HeadroomAtWholeTurnBoundarySnapsToTheExactBound)
{
    const DofInfo dof = makeRevolute(-2.13141, 1.40859);
    double        out = 0.0;

    // A value one full turn plus a rounding-sized epsilon above upper still has a representative at upper.
    EXPECT_TRUE(detail::equivalentInRange(dof.upper + PI_TWO + 1e-15, dof, out));
    EXPECT_EQ(out, dof.upper);

    EXPECT_TRUE(detail::equivalentInRange(dof.upper + PI_TWO - 1e-15, dof, out));
    EXPECT_GE(out, dof.lower);
    EXPECT_LE(out, dof.upper);
    EXPECT_NEAR(out, dof.upper, 1e-14);

    EXPECT_TRUE(detail::equivalentInRange(dof.lower - PI_TWO - 1e-15, dof, out));
    EXPECT_EQ(out, dof.lower);
}

TEST(JointLimitUtilsTest, ValuesFartherThanToleranceAreRejected)
{
    const DofInfo dof = makeRevolute(-2.13141, 1.40859);
    double        out = 0.0;

    EXPECT_FALSE(detail::equivalentInRange(dof.upper + PI_TWO + 1e-5, dof, out));
    EXPECT_FALSE(detail::equivalentInRange(dof.lower - PI_TWO - 1e-5, dof, out));
}

TEST(JointLimitUtilsTest, NonFiniteInputsAreRejected)
{
    const DofInfo dof = makeRevolute(-2.13141, 1.40859);
    double        out = 0.0;
    const double  nan = std::numeric_limits<double>::quiet_NaN();
    const double  inf = std::numeric_limits<double>::infinity();

    EXPECT_FALSE(detail::equivalentInRange(nan, dof, out));
    EXPECT_FALSE(detail::equivalentInRange(inf, dof, out));
    EXPECT_FALSE(detail::equivalentInRange(-inf, dof, out));
    EXPECT_FALSE(detail::equivalentInRange(0.0, makeRevolute(nan, 1.0), out));
    EXPECT_FALSE(detail::equivalentInRange(0.0, makeRevolute(-1.0, inf), out));
    EXPECT_FALSE(detail::equivalentInRange(0.0, makeRevolute(-1.0, 1.0), out, nan));
}

TEST(JointLimitUtilsTest, RandomEquivalentRepresentativesAreAlwaysStrictlyInRange)
{
    std::mt19937_64                         rng(0x5EEDu);
    std::uniform_real_distribution<double>  center(-50.0, 50.0);
    std::uniform_real_distribution<double>  width(1e-4, 20.0);
    std::uniform_real_distribution<double>  turns(-12.0, 12.0);
    std::uniform_real_distribution<double>  perturbation(-1e-5, 1e-5);

    for (int trial = 0; trial < 20000; ++trial) {
        const double lower = center(rng);
        const DofInfo dof  = makeRevolute(lower, lower + width(rng));
        const double q     = lower + (dof.upper - lower) * 0.5 + turns(rng) * PI_TWO + perturbation(rng);

        double out = 0.0;
        if (!detail::equivalentInRange(q, dof, out))
            continue;

        EXPECT_GE(out, dof.lower);
        EXPECT_LE(out, dof.upper);
        EXPECT_NEAR(std::cos(out), std::cos(q), 1e-7) << "trial " << trial;
        EXPECT_NEAR(std::sin(out), std::sin(q), 1e-7) << "trial " << trial;
    }
}

TEST(JointLimitUtilsTest, ClosestEquivalentPicksTheInBoundsRepresentativeNearestTheReference)
{
    const DofInfo dof = makeRevolute(-10.0, 10.0);

    // q + 2π = 6.783..., which is in bounds and closer to reference 5 than q = 0.5.
    EXPECT_NEAR(detail::closestEquivalentInRange(0.5, 5.0, dof), 0.5 + PI_TWO, 1e-12);
    // q - 2π = -5.783..., closer to reference -5 than q = 0.5.
    EXPECT_NEAR(detail::closestEquivalentInRange(0.5, -5.0, dof), 0.5 - PI_TWO, 1e-12);
}

TEST(JointLimitUtilsTest, ClosestEquivalentUnboundedUsesTheNearestWholeTurnRepresentative)
{
    DofInfo dof;
    dof.type = DofType::RevoluteJoint;

    // Unbounded: any whole-turn representative is feasible, choose the one nearest the reference.
    const double expected = 10.0 + normalizeAngle(0.5 - 10.0);
    EXPECT_NEAR(detail::closestEquivalentInRange(0.5, 10.0, dof), expected, 1e-12);
}

TEST(JointLimitUtilsTest, ClosestEquivalentBoundedNeverReturnsOutsideBoundsWhenInputIsFromTheLattice)
{
    std::mt19937_64                        rng(0xB0A7u);
    std::uniform_real_distribution<double> center(-5.0, 5.0);
    std::uniform_real_distribution<double> width(0.5, 15.0);
    std::uniform_real_distribution<double> reference(-50.0, 50.0);

    for (int trial = 0; trial < 10000; ++trial) {
        const double lower  = center(rng);
        const double extent = width(rng);
        const DofInfo dof   = makeRevolute(lower, lower + extent);
        // Pick a solved value that already has an in-bounds representative.
        const double q = lower + extent * 0.5 + (static_cast<int>(rng() % 21) - 10) * PI_TWO;
        const double value = detail::closestEquivalentInRange(q, reference(rng), dof);

        EXPECT_GE(value, dof.lower) << "trial " << trial;
        EXPECT_LE(value, dof.upper) << "trial " << trial;
        EXPECT_NEAR(std::cos(value), std::cos(q), 1e-7) << "trial " << trial;
        EXPECT_NEAR(std::sin(value), std::sin(q), 1e-7) << "trial " << trial;
    }
}

TEST(JointLimitUtilsTest, PrismaticJointsAreNotWrapped)
{
    DofInfo dof;
    dof.type  = DofType::PrismaticJoint;
    dof.lower = -1.0;
    dof.upper = 1.0;
    EXPECT_DOUBLE_EQ(detail::closestEquivalentInRange(5.0, 0.0, dof), 5.0);
}

TEST(JointLimitUtilsTest, ClosestEquivalentSnapsAtWholeTurnBoundaryAndNearBound)
{
    const DofInfo dof = makeRevolute(0.0, 1.0);

    const double wrapped = detail::closestEquivalentInRange(std::nextafter(PI_TWO, 0.0), 0.0, dof);
    EXPECT_GE(wrapped, dof.lower);
    EXPECT_LE(wrapped, dof.upper);
    EXPECT_DOUBLE_EQ(wrapped, 0.0);

    const double near_upper = detail::closestEquivalentInRange(1.0000005, 1.0, dof);
    EXPECT_GE(near_upper, dof.lower);
    EXPECT_LE(near_upper, dof.upper);
    EXPECT_DOUBLE_EQ(near_upper, 1.0);
}

TEST(JointLimitUtilsTest, HugeFiniteAnglesPreserveUnitCircleEquivalence)
{
    const DofInfo dof = makeRevolute(-4.0, 4.0);
    const double q    = 1e16;

    double out = 0.0;
    ASSERT_TRUE(detail::equivalentInRange(q, dof, out));
    EXPECT_GE(out, dof.lower);
    EXPECT_LE(out, dof.upper);
    EXPECT_NEAR(std::cos(out), std::cos(q), 1e-7);
    EXPECT_NEAR(std::sin(out), std::sin(q), 1e-7);

    const double closest = detail::closestEquivalentInRange(q, 0.0, dof);
    EXPECT_GE(closest, dof.lower);
    EXPECT_LE(closest, dof.upper);
    EXPECT_NEAR(std::cos(closest), std::cos(q), 1e-7);
    EXPECT_NEAR(std::sin(closest), std::sin(q), 1e-7);
}

TEST(JointLimitUtilsTest, HugeBoundsNeverReturnAWrongWholeTurnRepresentative)
{
    const DofInfo dof = makeRevolute(0.0, 1e308);
    const double q    = 1.1e308;

    double out = 0.0;
    const bool ok = detail::equivalentInRange(q, dof, out);
    if (ok) {
        EXPECT_GE(out, dof.lower);
        EXPECT_LE(out, dof.upper);
        EXPECT_NEAR(std::cos(out), std::cos(q), 1e-7);
        EXPECT_NEAR(std::sin(out), std::sin(q), 1e-7);
    }

    const double closest = detail::closestEquivalentInRange(q, 0.0, dof);
    if (closest != q) {
        EXPECT_GE(closest, dof.lower);
        EXPECT_LE(closest, dof.upper);
        EXPECT_NEAR(std::cos(closest), std::cos(q), 1e-7);
        EXPECT_NEAR(std::sin(closest), std::sin(q), 1e-7);
    }
}

TEST(JointLimitUtilsTest, LargeAngleBoundSnapHonoursLimitTolerance)
{
    const DofInfo dof = makeRevolute(-1.0, 1.0);
    const double  q   = PI_TWO * 200000.0 + 1.0 + 5e-7;

    double out = 0.0;
    ASSERT_TRUE(detail::equivalentInRange(q, dof, out));
    EXPECT_DOUBLE_EQ(out, 1.0);

    const double closest = detail::closestEquivalentInRange(q, q, dof);
    EXPECT_GE(closest, dof.lower);
    EXPECT_LE(closest, dof.upper);
    EXPECT_DOUBLE_EQ(closest, 1.0);
}
