#pragma once

#include <meshstudio/kit/Operations.hpp>

namespace meshstudio::kit
{

/**
 * @brief `kit::simplify()` with its `SimplifyOptions` bound to an object.
 *
 * @details
 * - The ratio is a target, not a promise; see `SimplifyOptions` and `kit::simplify()`.
 * - One instance may be applied to several models: an operation owns its configuration, not a run.
 */
class MESHSTUDIO_KIT_API SimplifyOperation final : public Operation
{
  public:
    /**
     * @brief Creates the operation with the default options (a 0.5 target ratio).
     */
    SimplifyOperation() = default;

    /**
     * @brief Creates the operation with @p options.
     * @param options Configuration the operation applies.
     */
    explicit SimplifyOperation(const SimplifyOptions& options) noexcept;

    /**
     * @brief The configuration this operation applies.
     * @return The stored options, by reference; borrowed, valid while the operation is alive.
     */
    const SimplifyOptions& options() const noexcept { return options_; }

    /**
     * @brief Replaces the configuration.
     * @param options New configuration; copied.
     */
    void setOptions(const SimplifyOptions& options) noexcept { options_ = options; }

    /**
     * @brief The target triangle ratio.
     * @return The fraction of triangles to keep, in (0, 1].
     */
    double ratio() const noexcept { return options_.ratio; }

    /**
     * @brief Sets the target triangle ratio.
     * @param ratio Fraction of triangles to keep, in (0, 1]; `apply()` refuses a value outside the range.
     */
    void setRatio(double ratio) noexcept { options_.ratio = ratio; }

    /**
     * @brief Whether boundary vertices are free to cluster or locked in place.
     * @return Free or Preserve.
     */
    SimplifyBoundary boundary() const noexcept { return options_.boundary; }

    /**
     * @brief Chooses the boundary policy.
     * @param boundary Free or Preserve.
     */
    void setBoundary(SimplifyBoundary boundary) noexcept { options_.boundary = boundary; }

    /**
     * @brief The operation's name.
     * @return `simplify`.
     */
    vn::String name() const override;

    /// Keeps the base's convenience overload visible: this class' override would otherwise hide it (name hiding).
    using Operation::apply;

    /**
     * @brief Applies `kit::simplify()` with the stored options.
     *
     * @param model   Model to transform; borrowed for the call.
     * @param progress Progress and cancellation of this run, forwarded to `kit::simplify()`.
     * @return What the operation produced.
     */
    OperationResult apply(vn::models::Model& model, vn::progress::ProgressRange progress) const override;

  private:
    SimplifyOptions options_{};
};

} // namespace meshstudio::kit
