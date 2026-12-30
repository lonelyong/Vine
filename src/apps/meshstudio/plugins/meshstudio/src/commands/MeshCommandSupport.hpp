#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CommandTarget.hpp>
#include <meshstudio/kit/Operation.hpp>

#include "MeshDocument.hpp"
#include "MeshRenderView.hpp"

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
 * @brief Reads a resolved command target's presentation as a `MeshRenderView`, or nullptr.
 *
 * @details
 * - The availability override (`Command::availability()`) receives the target without an execution context; this
 *   overload lets a command ask the same question before the click that its body asks at dispatch.
 *
 * @param target Resolved command target; borrowed.
 * @return The mesh view, or nullptr when the target has no view or another kind of view.
 */
inline MeshRenderView* targetMeshView(const vn::appfw::CommandTarget& target)
{
    return dynamic_cast<MeshRenderView*>(vn::appfw::gui::targetView(target));
}

/**
 * @brief The execution's resolved target view as a `MeshRenderView`, or nullptr.
 *
 * @details
 * - Commands that read or restore view state (selection, framing) use this instead of each repeating the ability cast
 *   `gui::targetView(target)` plus `dynamic_cast<MeshRenderView*>`. A console host has no target view and gets
 *   nullptr, which the command maps to `NotApplicable`.
 *
 * @param context Execution context; may be null in a fixture.
 * @return The mesh view, or nullptr.
 */
inline MeshRenderView* targetMeshView(vn::appfw::CommandExecutionContext* context)
{
    return context != nullptr ? targetMeshView(context->target()) : nullptr;
}

/**
 * @brief The standard refusal for a command that needs an open mesh document with a model.
 *
 * @return A `NotApplicable` result with the product's "No mesh document is open" sentence.
 */
inline vn::appfw::CommandResult noMeshDocument()
{
    return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                    vn::appfw::translate("meshstudio", "No mesh document is open"));
}

/**
 * @brief The refusal for an edit whose working copy was superseded before it could be committed.
 *
 * @return A `Failed` result naming the stale edit.
 */
inline vn::appfw::CommandResult staleMeshEditRefusal()
{
    return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                    vn::appfw::translate("meshstudio", "The document changed while the edit was running"));
}

/**
 * @brief Answers an in-place edit's outcome and installs a changed working copy through the document's commit door.
 *
 * @details
 * - This is the ONE reading of `kit::OperationResult` as a command answer: a refusal is `Failed`, `ok` with nothing
 *   done is `Success` carrying the kit's message, and a changed model is `Success` after
 *   `MeshDocument::commitEdit()` installs the working copy against its revision, pushes the prior snapshot and
 *   announces `changed` exactly once (`meshstudio.md` 2.5). A stale working copy answers `Failed` and leaves the
 *   document untouched.
 * - Every editing command applies its kit operation to the isolated working copy from
 *   `MeshDocument::beginEdit()`; while the copy is being prepared, the document is not mutated. A cancelled, refused
 *   or no-op operation simply drops it.
 * - A no-op announces NOTHING: `changed == false` means the document stays clean, so marking it dirty would claim an
 *   edit that did not happen.
 *
 * @tparam After Optional post-commit action (for example selecting the node a merge produced); invoked once, only
 *               when a changed working copy was committed.
 * @param document The document that owns the content, revision and history.
 * @param request  The edit request whose working copy the operation transformed.
 * @param result   What the kit operation reported.
 * @param after    Callable run after a successful commit; defaults to none.
 * @return The command's answer for @p result.
 */
template <typename After>
vn::appfw::CommandResult commitMeshEdit(MeshDocument& document, const MeshDocument::EditRequest& request,
                                        const kit::OperationResult& result, After after)
{
    if (!result.ok) {
        return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, result.message);
    }
    if (!result.changed) {
        return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success, result.message);
    }
    if (!document.commitEdit(request, request.model)) {
        return staleMeshEditRefusal();
    }
    after();
    return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

/**
 * @brief Answers an in-place edit's outcome and installs a changed working copy through the document's commit door.
 *
 * @param document The document that owns the content, revision and history.
 * @param request  The edit request whose working copy the operation transformed.
 * @param result   What the kit operation reported.
 * @return The command's answer for @p result.
 */
inline vn::appfw::CommandResult commitMeshEdit(MeshDocument& document, const MeshDocument::EditRequest& request,
                                               const kit::OperationResult& result)
{
    return commitMeshEdit(document, request, result, [] {});
}

} // namespace meshstudio
