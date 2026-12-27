#pragma once

#include <meshstudio/kit/Operations.hpp>

namespace meshstudio::kit
{

/**
 * @brief `kit::generateNormals()` with its `GenerateNormalsOptions` bound to an object.
 *
 * @details
 * - Smooth mode keeps the vertex set; flat mode rebuilds each mesh as a triangle soup; see `kit::generateNormals()`.
 * - One instance may be applied to several models: an operation owns its configuration, not a run.
 */
class MESHSTUDIO_KIT_API GenerateNormalsOperation final : public Operation
{
  public:
    /**
     * @brief Creates the operation with the default options (smooth normals).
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
     * @brief Whether the normals are smooth or flat.
     * @return true for one normal per shared vertex; false for one normal per face corner.
     */
    bool isSmooth() const noexcept { return options_.smooth; }

    /**
     * @brief Chooses smooth or flat normals.
     * @param smooth true for one normal per shared vertex; false for one normal per face corner.
     */
    void setSmooth(bool smooth) noexcept { options_.smooth = smooth; }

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
