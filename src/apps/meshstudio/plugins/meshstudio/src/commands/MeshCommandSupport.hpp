#pragma once

#include <optional>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>

#include "MeshDocument.hpp"

namespace meshstudio
{

/**
 * @brief The execution's resolved target as a mesh document, or nullptr.
 *
 * @details
 * - A document command declares `document_types = { MeshDocument::kTypeId }`, so the dispatcher has already
 *   refused a context without a mesh document and this cast is the typed read of the same fact.
 * - nullptr therefore means the context was built by hand (a fixture) or the type registration drifted; the
 *   command answers `NotApplicable` with a diagnostic instead of dereferencing it.
 *
 * @param context Execution context; may be null in a fixture.
 * @return The mesh document, or nullptr.
 */
inline MeshDocument* targetMeshDocument(vn::appfw::CommandExecutionContext* context)
{
    auto* document = context != nullptr ? context->target().document : nullptr;
    return dynamic_cast<MeshDocument*>(document);
}

/**
 * @brief The declared requirements every MeshStudio command starts from.
 *
 * @details
 * - Every command of this product acts on the `mesh` document; a command that reads the view's selection or framing
 *   passes true for @p needs_view. One builder keeps the type id and the two requirement fields stated in one place
 *   across the command family.
 *
 * @param needs_view true when dispatch must resolve a view beside the document.
 * @return The command requirements with the mesh document type and the view requirement.
 */
inline vn::appfw::CommandRequirements meshDocumentRequirements(const bool needs_view = false)
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(MeshDocument::kTypeId) };
    requirements.needs_view     = needs_view;
    return requirements;
}

/**
 * @brief The product sentence for a command that needs an open mesh document.
 *
 * @return The translated "No mesh document is open" sentence.
 */
inline vn::String noMeshDocumentText()
{
    return vn::appfw::translate("meshstudio", "No mesh document is open");
}

/**
 * @brief The standard refusal for a command that needs an open mesh document with a model.
 *
 * @return A `NotApplicable` result with the product's "No mesh document is open" sentence.
 */
inline vn::appfw::CommandResult noMeshDocument()
{
    return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, noMeshDocumentText());
}

/**
 * @brief Evaluates a command's requirements and lets a caller add one document-state refusal.
 *
 * @details
 * - The requirements check runs once, then @p refusal receives the resolved mesh document (or nullptr when a fixture
 *   built the target by hand). Availability overrides and command bodies share their refusal function, so the greyed
 *   item's reason and the dispatch refusal can never drift.
 *
 * @tparam Refusal Callable `(const MeshDocument*) -> std::optional<vn::String>` returning the refusal detail, or no
 *                 value when the document state is accepted.
 * @param context      Availability facts of the candidate click.
 * @param requirements The command's declared requirements.
 * @param refusal      Additional document-state check.
 * @return Available when the requirements pass and @p refusal answers no detail; otherwise the first refusal.
 */
template <typename Refusal>
vn::appfw::CommandAvailability meshDocumentAvailability(const vn::appfw::CommandAvailabilityContext& context,
                                                        const vn::appfw::CommandRequirements&        requirements,
                                                        Refusal&&                                    refusal)
{
    vn::appfw::CommandAvailability answer = requirements.evaluate(context);
    if (!answer.isAvailable()) {
        return answer;
    }
    const auto* document = dynamic_cast<const MeshDocument*>(context.target.document);
    if (const auto detail = refusal(document)) {
        answer.reason = vn::appfw::CommandAvailabilityReason::NotApplicable;
        answer.detail = *detail;
    }
    return answer;
}

/**
 * @brief Evaluates a command's requirements and refuses a model with no faces.
 *
 * @details
 * - Face-scaling algorithms (simplify, normals, weld, compact, flip) have nothing to act on in a point cloud or an
 *   empty document. Greying their entries with the same reason the body would give is the operator `poll()` of this
 *   product: the user sees why before the click instead of launching a worker for a guaranteed no-op.
 * - `MeshDocument::triangleCount()` is maintained on every content change, so the check is O(1) and safe to call
 *   from the ribbon's repeated availability refresh.
 *
 * @param context      Availability facts of the candidate click.
 * @param requirements The command's declared requirements.
 * @return Available when the document is a mesh document with at least one face; otherwise the first refusal.
 */
inline vn::appfw::CommandAvailability requireMeshFaces(const vn::appfw::CommandAvailabilityContext& context,
                                                       const vn::appfw::CommandRequirements&        requirements)
{
    return meshDocumentAvailability(context, requirements, [](const MeshDocument* document) -> std::optional<vn::String> {
        if (document == nullptr) {
            return noMeshDocumentText();
        }
        if (document->triangleCount() == 0u) {
            return vn::appfw::translate("meshstudio", "The model has no faces");
        }
        return std::nullopt;
    });
}

} // namespace meshstudio
