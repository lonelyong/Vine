#pragma once

#include <meshstudio/kit/Operations.hpp>

namespace meshstudio::kit
{

/**
 * @brief `kit::mergeNodes()` with its roots and `MergeOptions` bound to an object.
 *
 * @details
 * - The roots are copied, so a caller may drop the selection it took them from.
 * - `apply()` reports only the `OperationResult`: the merged node's index is a view concern a chain has no target
 *   for, so a caller that needs it calls `mergeNodes()` directly.
 */
class MESHSTUDIO_KIT_API MergeOperation final : public Operation
{
  public:
    /**
     * @brief Creates the operation with the default options and no explicit root (the model root).
     */
    MergeOperation() = default;

    /**
     * @brief Creates the operation with @p options and no explicit root.
     * @param options Scope choice.
     */
    explicit MergeOperation(const MergeOptions& options) noexcept;

    /**
     * @brief The configuration this operation applies.
     * @return The stored options, by reference; borrowed, valid while the operation is alive.
     */
    const MergeOptions& options() const noexcept { return options_; }

    /**
     * @brief Replaces the configuration.
     * @param options New configuration; copied.
     */
    void setOptions(const MergeOptions& options) noexcept { options_ = options; }

    /**
     * @brief Which scope the merge flattens.
     * @return The stored scope.
     */
    MergeScope scope() const noexcept { return options_.scope; }

    /**
     * @brief Sets which scope the merge flattens.
     * @param scope Scope choice; `Selection` reads the roots this operation carries.
     */
    void setScope(MergeScope scope) noexcept { options_.scope = scope; }

    /**
     * @brief The node indices this operation flattens.
     * @return The stored roots, by reference; empty means the model root.
     */
    const std::vector<std::uint32_t>& roots() const noexcept { return roots_; }

    /**
     * @brief Replaces the node indices this operation flattens.
     * @param roots Node indices; copied. Empty means the model root.
     */
    void setRoots(std::span<const std::uint32_t> roots);

    /**
     * @brief The operation's name.
     * @return `merge`.
     */
    vn::String name() const override;

    /// Keeps the base's convenience overload visible: this class' override would otherwise hide it (name hiding).
    using Operation::apply;

    /**
     * @brief Applies `kit::mergeNodes()` with the stored roots and options.
     *
     * @param model   Model to transform; borrowed for the call.
     * @param progress Progress and cancellation of this run; the merge has no long pass to report, so it observes only
     *                the token the caller will read back, and the work any function does with it.
     * @return What the operation produced; the merged node's index is not reported.
     */
    OperationResult apply(vn::models::Model& model, vn::progress::ProgressRange progress) const override;

  private:
    MergeOptions               options_{};
    std::vector<std::uint32_t> roots_;
};

} // namespace meshstudio::kit
