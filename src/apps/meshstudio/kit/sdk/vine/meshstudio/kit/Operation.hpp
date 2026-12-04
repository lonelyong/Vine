#pragma once

#include "meshstudiokit_global.hpp"

#include <vine/String.hpp>

namespace vn::models
{
class Model;
} // namespace vn::models

namespace vn::meshstudio::kit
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
class VN_MESHSTUDIOKIT_API Operation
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
     * @brief Applies this operation to @p model in place.
     *
     * @param model Model to transform; borrowed for the call.
     * @return What the operation produced (see `OperationResult`).
     */
    virtual OperationResult apply(vn::models::Model& model) const = 0;
};

} // namespace vn::meshstudio::kit
