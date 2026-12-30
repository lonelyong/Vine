#pragma once

#include <meshstudio/kit/Operations.hpp>

namespace meshstudio::kit
{

/// `kit::weldVertices()` with its `WeldOptions` bound to an object.
class MESHSTUDIO_KIT_API WeldVerticesOperation final : public Operation
{
  public:
    /// Creates the operation with the default options.
    WeldVerticesOperation() = default;

    /**
     * @brief Creates the operation with @p options.
     * @param options Configuration the operation applies.
     */
    explicit WeldVerticesOperation(const WeldOptions& options) noexcept;

    /**
     * @brief Returns the stored configuration.
     * @return The stored options, by reference; borrowed, valid while the operation is alive.
     */
    const WeldOptions& options() const noexcept { return options_; }

    /**
     * @brief Replaces the configuration.
     * @param options New configuration; copied.
     */
    void setOptions(const WeldOptions& options) noexcept { options_ = options; }

    /**
     * @brief Returns the maximum merge distance.
     * @return Distance in model units.
     */
    double tolerance() const noexcept { return options_.tolerance; }

    /**
     * @brief Sets the maximum merge distance.
     * @param tolerance Distance in model units; finite and non-negative.
     */
    void setTolerance(double tolerance) noexcept { options_.tolerance = tolerance; }

    /**
     * @brief The operation's name.
     * @return `weld_vertices`.
     */
    vn::String name() const override;

    using Operation::apply;

    /**
     * @brief Applies `kit::weldVertices()` with the stored options.
     * @param model Model to transform; borrowed.
     * @param progress Progress range; ignored.
     * @return What the operation produced.
     */
    OperationResult apply(vn::models::Model& model, vn::progress::ProgressRange progress) const override;

  private:
    WeldOptions options_{};
};

} // namespace meshstudio::kit
