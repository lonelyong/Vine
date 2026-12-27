#pragma once

#include "kit_global.hpp"

#include <vine/String.hpp>
#include <vine/progress/ProgressRange.hpp>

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
 * - `ok` says whether the request ran; it is false for a refused input or a real failure.
 * - `changed` says whether the model is different: a successful operation that found nothing to do (a model
 *   already at the requested ratio, or already carrying the requested normals) reports `ok` with
 *   `changed == false`, and the caller then leaves the document alone instead of marking it dirty for a no-op.
 * - A cancelled in-place operation is not a failure: it reports `ok == true`, `changed == false` and a
 *   cancellation message, and leaves the model exactly as it was.
 * - `message` is a diagnostic (English, never translated): the CLI prints it and the GUI shows it.
 */
struct OperationResult {
    bool       ok{ false };
    bool       changed{ false };
    vn::String message;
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
     * @brief Applies this operation to @p model in place, reporting into @p progress.
     *
     * @details
     * - This is the one overridable. An operation that only transforms geometry ignores the range and behaves
     *   exactly as it did before the seam existed.
     * - The range is CONSUMED: the operation opens its own `ProgressScope` from it and decides how its work divides
     *   the portion, so the caller only states how much of its own scale this call owns (`G1`, `G4`). An empty range
     *   means "not observed" and every report is a no-op, which keeps one code path.
     * - An operation that polls the range must leave the model in its pre-run state when it stops: a cancelled run is
     *   "nothing happened", not "half the model was rewritten".
     *
     * @param model    Model to transform; borrowed for the call.
     * @param progress Portion of the caller's scale this run reports into, consumed; empty = unobserved.
     * @return What the operation produced (see `OperationResult`).
     */
    virtual OperationResult apply(vn::models::Model& model, vn::progress::ProgressRange progress) const = 0;

    /**
     * @brief Applies this operation with no progress reporting and no cancellation.
     *
     * The convenience shape for a caller with nothing to observe; it forwards to the range-taking overload with an
     * empty range.
     *
     * @param model Model to transform; borrowed for the call.
     * @return What the operation produced.
     */
    OperationResult apply(vn::models::Model& model) const
    {
        return apply(model, vn::progress::ProgressRange{});
    }
};

} // namespace meshstudio::kit
