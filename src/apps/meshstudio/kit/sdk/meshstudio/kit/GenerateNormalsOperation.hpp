#pragma once

#include <meshstudio/kit/Operations.hpp>

namespace meshstudio::kit
{

/**
 * @brief `kit::generateNormals()` with its `GenerateNormalsOptions` bound to an object.
 *
 * @details
 * - Smooth keeps the vertex set; auto splits vertices only across edges sharper than the crease angle; flat rebuilds
 *   each mesh as a triangle soup; see `kit::generateNormals()`.
 * - One instance may be applied to several models: an operation owns its configuration, not a run.
 */
class MESHSTUDIO_KIT_API GenerateNormalsOperation final : public Operation
{
  public:
    /**
     * @brief Creates the operation with the default options (area-weighted smooth normals).
     */
    GenerateNormalsOperation() = default;

    /**
     * @brief Creates the operation with @p options.
     * @param options Configuration the operation applies.
     */
    explicit GenerateNormalsOperation(const GenerateNormalsOptions& options) noexcept;

    /**
     * @brief The configuration this operation applies.
     * @return The stored options, by reference; borrowed, valid while the operation is alive.
     */
    const GenerateNormalsOptions& options() const noexcept { return options_; }

    /**
     * @brief Replaces the configuration.
     * @param options New configuration; copied.
     */
    void setOptions(const GenerateNormalsOptions& options) noexcept { options_ = options; }

    /**
     * @brief The shading mode this operation applies.
     * @return Smooth, Auto or Flat.
     */
    NormalShading shading() const noexcept { return options_.shading; }

    /**
     * @brief Chooses the shading mode.
     * @param shading Smooth, Auto or Flat.
     */
    void setShading(NormalShading shading) noexcept { options_.shading = shading; }

    /**
     * @brief Whether the operation currently asks for fully smooth normals.
     * @return true when the shading mode is `NormalShading::Smooth`.
     */
    bool isSmooth() const noexcept { return options_.shading == NormalShading::Smooth; }

    /**
     * @brief Chooses smooth or flat normals.
     * @param smooth true for one normal per shared vertex; false for one normal per face corner.
     */
    void setSmooth(bool smooth) noexcept { options_.shading = smooth ? NormalShading::Smooth : NormalShading::Flat; }

    /**
     * @brief The auto-smooth crease angle in degrees.
     * @return Maximum angle between connected face normals that still shades smoothly.
     */
    double creaseAngleDegrees() const noexcept { return options_.crease_angle_degrees; }

    /**
     * @brief Sets the auto-smooth crease angle.
     * @param degrees Angle in [0, 180]; `apply()` refuses a value outside the range.
     */
    void setCreaseAngleDegrees(double degrees) noexcept { options_.crease_angle_degrees = degrees; }

    /**
     * @brief How a face contributes to a smooth or auto normal.
     * @return Area, Angle or Uniform.
     */
    NormalWeighting weighting() const noexcept { return options_.weighting; }

    /**
     * @brief Chooses the smooth-normal weighting.
     * @param weighting Area, Angle or Uniform.
     */
    void setWeighting(NormalWeighting weighting) noexcept { options_.weighting = weighting; }

    /**
     * @brief The operation's name.
     * @return `generate_normals`.
     */
    vn::String name() const override;

    /// Keeps the base's convenience overload visible: this class' override would otherwise hide it (name hiding).
    using Operation::apply;

    /**
     * @brief Applies `kit::generateNormals()` with the stored options.
     *
     * @param model   Model to transform; borrowed for the call.
     * @param progress Progress and cancellation of this run, forwarded to `kit::generateNormals()`.
     * @return What the operation produced.
     */
    OperationResult apply(vn::models::Model& model, vn::progress::ProgressRange progress) const override;

  private:
    GenerateNormalsOptions options_{};
};

} // namespace meshstudio::kit
