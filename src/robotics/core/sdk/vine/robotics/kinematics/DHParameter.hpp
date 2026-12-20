#pragma once

#include <vine/robotics/robot_core_global.hpp>

VN_ROBOTICS_KINEMATICS_NS_BEGIN

struct DHParameter {
    /*
     * SDH
     * - The frame of link i is fixed at the FAR end of the link.
     * - The order is θ -> d -> α -> a (or d -> θ -> a -> α).
     * - For tree-structured or closed-chain robots the link frames SDH builds are ambiguous.
     */

    /*
     * MDH
     * - The frame of link i is fixed at the NEAR end of the link.
     * - The order is α -> a -> θ -> d.
     */

    /**
     * @brief Common normal length between zᵢ₋₁ and zᵢ.
     *
     * @details
     * - MDH translates along xᵢ₋₁ by aᵢ₋₁.
     * - SDH translates along xᵢ by aᵢ.
     */
    double a{ 0. };

    /**
     * @brief Rotation that aligns the Z axes (from the old z axis to the new z axis).
     *
     * @details
     * - MDH rotates about xᵢ₋₁ by αᵢ₋₁, i.e. zᵢ₋₁ -> zᵢ about xᵢ₋₁.
     * - SDH rotates about xᵢ by αᵢ.
     */
    double alpha{ 0. };

    /**
     * @brief Offset along the z direction.
     *
     * @details
     * - MDH translates along zᵢ by dᵢ.
     * - SDH translates along zᵢ₋₁ by dᵢ.
     */
    double d{ 0. };

    /**
     * @brief Rotation that aligns the X axes (from the old x axis to the new x axis).
     *
     * @details
     * - MDH rotates about zᵢ by θᵢ.
     * - SDH rotates about zᵢ₋₁ by θᵢ.
     */
    double theta{ 0. };
};

VN_ROBOTICS_KINEMATICS_NS_END