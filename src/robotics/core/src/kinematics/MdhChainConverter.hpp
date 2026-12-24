#pragma once

#include <array>
#include <cmath>
#include <optional>
#include <span>

#include <vine/math/Isometry3.hpp>
#include <vine/math/Math.hpp>
#include <vine/math/Point3.hpp>
#include <vine/math/Quaternion.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/robotics/kinematics/DHParameter.hpp>
#include <vine/robotics/kinematics/DHTransformConverter.hpp>
#include <vine/robotics/kinematics/DofInfo.hpp>

VN_ROBOTICS_KINEMATICS_NS_BEGIN

namespace detail
{

/**
 * @brief Equivalent modified-DH model of a six-joint revolute chain given in axis/origin form.
 *
 * @details
 * - `base` maps the chain base into the MDH model's base (the aligned first joint frame); `end` maps the MDH
 *   model's last joint output to the chain end. The physical chain is `base · fk_mdh(q) · end`.
 * - A joint chain is described by its physical axes, not by one MDH-form origin per joint: any consecutive
 *   pair of non-coaxial axes has a common normal, so the whole chain has an equivalent MDH parameterization even
 *   when its stored origins are plain translations and its axes point along x/y (the URDF / robot-product
 *   representation).
 */
struct MdhChainModel {
    std::array<DHParameter, 6> mdh;
    /// Transform from the chain base to the MDH model's base frame.
    math::Isometry3d base;
    /// Transform from the MDH model's last joint output to the chain end.
    math::Isometry3d end;
};

/**
 * @brief Converts a six-joint revolute chain in axis/origin form into an equivalent MDH model.
 *
 * @details
 * - Every joint axis is first re-expressed as the local +z axis (`Rot(axis_i, q) = R_i·Rot_z(q)·R_i⁻¹`), which
 *   leaves the joint variable q unchanged.
 * - Each link frame is then given a z-screw gauge `S_i = Rz(φ_i)·Tz(δ_i)` so that `S_{i-1}⁻¹·O'_i·S_i` is an MDH
 *   transform: φ selects the common normal direction (the x axis perpendicular to the next joint axis) and δ
 *   places the frame along the joint axis (zeroing the MDH translation residual).
 * - Parallel axes have no unique common normal; the lateral offset direction is used instead. Two consecutive
 *   axes on the same line leave the chain with a redundant degree of freedom and are rejected.
 *
 * @param dofs Joint descriptors in base-to-tool order, in the chain's own axis/origin form.
 * @return The equivalent MDH model, or std::nullopt when the chain is not six revolute joints, has a zero axis,
 *         or is degenerate (coaxial consecutive joints).
 */
inline std::optional<MdhChainModel> mdhChainFromDofs(std::span<const DofInfo> dofs)
{
    using namespace math;

    constexpr std::size_t kCount       = 6;
    constexpr double      kParallelTol = 1e-9;
    constexpr double      kMdhTol      = 1e-8;

    if (dofs.size() != kCount) {
        return std::nullopt;
    }

    // Re-express every joint as a rotation about its input frame's +z axis: Rot(axisᵢ, q) = Rᵢ·Rot_z(q)·Rᵢ⁻¹ with
    // Rᵢ·e_z = axisᵢ, so the joint variable is unchanged. The aligned chain is
    // O'₀·Rz(q₀)·O'₁·Rz(q₁)·…·O'₅·Rz(q₅)·E with O'₀ = O₀·R₀, O'ᵢ = Rᵢ₋₁⁻¹·Oᵢ·Rᵢ and E = R₅⁻¹.
    std::array<Quatd, kCount> align{};
    for (std::size_t i = 0; i < kCount; ++i) {
        const double axis_len = dofs[i].axis.length();
        if (dofs[i].type != DofType::RevoluteJoint
            || !dofs[i].axis.isFinite()
            || !math::isFinite(axis_len)
            || !(axis_len > 0.0)) {
            return std::nullopt;
        }
        // Every origin is an isometry: its rotation must be a unit quaternion, including dofs[0].origin which
        // becomes model.base (and is never passed through tryMdhFromTransform). A scaled quaternion would make
        // Isometry3d::inverted() and rotation composition inconsistent with the physical chain.
        if (!dofs[i].origin.isFinite() || !dofs[i].origin.rotation.isUnit(kMdhTol))
            return std::nullopt;
        const Vec3d axis = dofs[i].axis.normalized();
        const Vec3d cross = Vec3d::unitZ().cross(axis);
        const double sine = cross.length();
        if (sine <= 1e-15) {
            // Parallel to ±z: identity for +z, a half turn about x for −z.
            align[i] = axis.z >= 0.0 ? Quatd{} : Quatd(PI, Vec3d(1.0, 0.0, 0.0));
        }
        else {
            align[i] = Quatd(std::atan2(sine, axis.z), cross / sine);
        }
    }

    std::array<Isometry3d, kCount> linked{};
    const auto                     rotation_only = [](const Quatd& q) { return Isometry3d(Point3d(0.0, 0.0, 0.0), q); };
    linked[0]                                    = dofs[0].origin * rotation_only(align[0]);
    for (std::size_t i = 1; i < kCount; ++i) {
        linked[i] = rotation_only(align[i - 1].conj()) * dofs[i].origin * rotation_only(align[i]);
    }

    // A z-screw gauge Sᵢ = Rz(φᵢ)·Tz(δᵢ) on each link frame makes Sᵢ₋₁⁻¹·O'ᵢ·Sᵢ an MDH transform: φ selects the
    // common-normal x axis perpendicular to the next joint axis and δ positions the frame along that axis.
    std::array<double, kCount> phi{};
    std::array<double, kCount> delta{};
    for (std::size_t i = 1; i < kCount; ++i) {
        const Isometry3d& o      = linked[i];
        const Vec3d       z_dir  = o.rotation * Vec3d::unitZ();
        const Point3d&    t      = o.translation;
        const double      radius = std::hypot(z_dir.x, z_dir.y);
        if (radius > kParallelTol) {
            // Make the previous frame's x axis perpendicular to the next joint axis: the common-normal direction.
            phi[i - 1]        = std::atan2(-z_dir.x, z_dir.y);
            const double c    = std::cos(phi[i - 1]);
            const double s    = std::sin(phi[i - 1]);
            const double q_y  = -s * t.x + c * t.y;        // y component of Rz(-φ)·t
            const double q_z  = t.z;
            const double zp_y = -s * z_dir.x + c * z_dir.y; // y component of Rz(-φ)·z_dir (= radius)
            const double zp_z = z_dir.z;
            if (std::abs(zp_y) <= kParallelTol) {
                return std::nullopt;
            }
            // Zero the translation component perpendicular to the MDH (a, d) span in the yz plane.
            delta[i - 1] = (q_z * zp_y - q_y * zp_z) / zp_y;
        }
        else {
            // Parallel axes: the common normal is not unique, so the lateral offset direction is the preferred
            // gauge. A near-parallel pair still has a well-defined common normal; use it when the parallel
            // approximation leaves a translation/rotation residual larger than the MDH extraction tolerance
            // (for example a tiny twist combined with a large axial offset).
            const double lateral = std::hypot(t.x, t.y);
            if (lateral <= kParallelTol) {
                // Coaxial consecutive joints: the chain has only five effective degrees of freedom.
                return std::nullopt;
            }
            const double      phi_parallel = std::atan2(t.y, t.x);
            const Isometry3d  parallel_gauge(Point3d(0.0, 0.0, 0.0), Quatd(phi_parallel, Vec3d::unitZ()));
            if (isMdhRepresentable(parallel_gauge.inverted() * linked[i], kMdhTol)) {
                phi[i - 1] = phi_parallel;
                continue;
            }
            if (!(radius > 0.0)) {
                return std::nullopt;
            }
            const double phi_common = std::atan2(-z_dir.x, z_dir.y);
            const double c          = std::cos(phi_common);
            const double sn         = std::sin(phi_common);
            const double q_y        = -sn * t.x + c * t.y;
            const double q_z        = t.z;
            const double zp_y       = -sn * z_dir.x + c * z_dir.y;
            const double zp_z       = z_dir.z;
            if (!(std::abs(zp_y) > 0.0)) {
                return std::nullopt;
            }
            const double delta_common = (q_z * zp_y - q_y * zp_z) / zp_y;
            if (!std::isfinite(delta_common)) {
                return std::nullopt;
            }
            const Isometry3d common_gauge(Point3d(0.0, 0.0, delta_common), Quatd(phi_common, Vec3d::unitZ()));
            if (!isMdhRepresentable(common_gauge.inverted() * linked[i], kMdhTol)) {
                return std::nullopt;
            }
            phi[i - 1]   = phi_common;
            delta[i - 1] = delta_common;
        }
    }

    std::array<Isometry3d, kCount> gauge{};
    for (std::size_t i = 0; i < kCount; ++i) {
        gauge[i] = Isometry3d(Point3d(0.0, 0.0, delta[i]), Quatd(phi[i], Vec3d::unitZ()));
    }

    MdhChainModel model;
    // M₀(0) = S₀: alpha = a = 0, with theta = φ₀ and d = δ₀.
    model.mdh[0].a     = 0.0;
    model.mdh[0].alpha = 0.0;
    model.mdh[0].d     = delta[0];
    model.mdh[0].theta = phi[0];

    for (std::size_t i = 1; i < kCount; ++i) {
        const Isometry3d m  = gauge[i - 1].inverted() * linked[i] * gauge[i];
        auto             dh = tryMdhFromTransform(m, kMdhTol);
        if (!dh) {
            return std::nullopt;
        }
        model.mdh[i] = *dh;
    }

    model.base = linked[0];
    // The physical end is followed by the last frame's gauge and the axis-alignment rotation inverse.
    model.end = gauge[kCount - 1].inverted() * rotation_only(align[kCount - 1].conj());
    return model;
}

} // namespace detail

VN_ROBOTICS_KINEMATICS_NS_END
