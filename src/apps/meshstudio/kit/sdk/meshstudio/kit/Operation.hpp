#pragma once

#include "kit_global.hpp"

#include <functional>
#include <stop_token>

#include <vine/String.hpp>

namespace vn::models
{
class Model;
} // namespace vn::models

namespace meshstudio::kit
{

/**
 * @brief What one in-memory operation produced.
 *
 * @details
 * - `implemented` is false for an operation this build DECLARES but has not built yet: the command layer
 *   answers `NotApplicable` with `message` instead of pretending the request failed, so the skeleton is
 *   visible in `--list-commands` and the GUI without lying about a working feature.
 * - `changed` says whether the model is different: a successful operation that found nothing to do (a model
 *   already at the requested ratio) reports `ok` with `changed == false`, and the caller then leaves the
 *   document alone instead of marking it dirty for a no-op.
 * - `message` is a diagnostic (English, never translated): the CLI prints it and the GUI shows it.
 */
struct OperationResult {
    bool       ok{ false };
    bool       implemented{ true };
    bool       changed{ true };
    vn::String message;
};

/**
 * @brief Progress and cancellation of ONE run of an operation.
 *
 * @details
 * - This is the kit's whole knowledge of "how the run is going": a completion fraction the operation reports and a
 *   stop token it polls. It carries only the standard library's vocabulary because the kit links neither appfw nor
 *   graphics (`C8`) - the caller that owns a progress bar or a cancel button bridges its own types to this one
 *   (`simplify`, the first consumer, hands in one `ProgressScope` and the ambient host's token).
 * - A context is a fact of the RUN, not of the operation's configuration, so it is a parameter of `apply()` and never
 *   a field of an options struct (`G14`): one configured operation may be applied to several models, and each run has
 *   its own progress and its own cancellation.
 * - Everything is optional. A caller with no host passes a default-constructed context: `report()` does nothing and
 *   `isCancelled()` is always false, so the algorithm still runs.
 *
 * @note `progress` is called from the thread that runs the operation - which may be a worker - with fractions in
 *       [0, 1] that never go backwards. It is best effort: an operation that cannot divide its work finely may
 *       report only its end.
 */
struct OperationContext {
    /// Reports how much of the run is done, in [0, 1], monotonic; empty when the caller does not observe progress.
    std::function<void(double)> progress;

    /// Cancellation of this run, polled between work items; the operation never requests it. Empty = never cancelled.
    std::stop_token cancel;

    /**
     * @brief Whether the caller asked this run to stop.
     *
     * @return true when a stop was requested through the token.
     */
    bool isCancelled() const noexcept
    {
        return cancel.stop_requested();
    }

    /**
     * @brief Reports the run's completion so far.
     *
     * @param fraction Completion in [0, 1]; a value below the previous one is the caller's mistake, not clamped here,
     *                 because silently fixing it would hide the defect in the operation that reported it.
     */
    void report(double fraction) const
    {
        if (progress) {
            progress(fraction);
        }
    }
};

/**
 * @brief One configured mesh operation, applicable to a model in place.
 *
 * @details
 * - An operation owns its configuration and nothing else: no model, no document and no per-run state, so one
 *   instance may be applied to several models, and each `apply()` over a given model is a fresh run.
 * - The built-in operations are one class per header (`SimplifyOperation.hpp`, `GenerateNormalsOperation.hpp`,
 *   `DeleteTrianglesOperation.hpp`, `MergeOperation.hpp`); each binds one of the free functions in
 *   `Operations.hpp` to its options, and a consumer that needs another algorithm implements this interface and
 *   keeps the free-function contract (`G1`).
 * - `runOperations()` applies a list of them in order and stops at the first refusal.
 *
 * @note
 * - Copying is disabled on purpose: an operation is configured where it is built and used through a reference or
 *   an owning pointer, so a copy through the base type cannot slice it.
 */
class MESHSTUDIO_KIT_API Operation
{
  public:
    /**
     * @brief Creates an unconfigured operation; the concrete classes state their own defaults.
     */
    Operation() = default;

    /**
     * @brief Destroys the operation.
     */
    virtual ~Operation();

    Operation(const Operation&) = delete;
    Operation& operator=(const Operation&) = delete;
    Operation(Operation&&) = delete;
    Operation& operator=(Operation&&) = delete;

    /**
     * @brief The name this operation is reported by.
     *
     * @details
     * - English and untranslated: it prefixes a diagnostic when `runOperations()` stops at this step.
     *
     * @return The operation's name (`simplify`, `generate_normals`, ...).
     */
    virtual vn::String name() const = 0;

    /**
     * @brief Applies this operation to @p model in place, reporting into @p context.
     *
     * @details
     * - This is the one overridable. An operation that only transforms geometry ignores the context and behaves
     *   exactly as it did before the seam existed.
     * - An operation that polls the token must leave the model in its pre-run state when it stops: a cancelled run is
     *   "nothing happened", not "half the model was rewritten".
     *
     * @param model   Model to transform; borrowed for the call.
     * @param context Progress and cancellation of this run (see `OperationContext`).
     * @return What the operation produced (see `OperationResult`).
     */
    virtual OperationResult apply(vn::models::Model& model, const OperationContext& context) const = 0;

    /**
     * @brief Applies this operation with no progress reporting and no cancellation.
     *
     * The convenience shape for a caller with nothing to observe; it forwards to the context-taking overload with a
     * default context.
     *
     * @param model Model to transform; borrowed for the call.
     * @return What the operation produced.
     */
    OperationResult apply(vn::models::Model& model) const
    {
        return apply(model, OperationContext{});
    }
};

} // namespace meshstudio::kit
