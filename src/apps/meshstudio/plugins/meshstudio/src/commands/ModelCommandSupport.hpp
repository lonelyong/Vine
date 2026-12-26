#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CommandTarget.hpp>
#include <meshstudio/kit/Operation.hpp>

#include "ModelDocument.hpp"
#include "ModelRenderView.hpp"

namespace meshstudio
{

/**
 * @brief The execution's resolved target as a model document, or nullptr.
 *
 * @details
 * - A document command declares `document_types = { ModelDocument::kTypeId }`, so the dispatcher has already
 *   refused a context without a model document and this cast is the typed read of the same fact.
 * - nullptr therefore means the context was built by hand (a fixture) or the type registration drifted; the
 *   command answers `NotApplicable` with a diagnostic instead of dereferencing it.
 *
 * @param context Execution context; may be null in a fixture.
 * @return The model document, or nullptr.
 */
inline ModelDocument* targetModel(vn::appfw::CommandExecutionContext* context)
{
    auto* document = context != nullptr ? context->target().document : nullptr;
    return dynamic_cast<ModelDocument*>(document);
}

/**
 * @brief The execution's resolved target view as a `ModelRenderView`, or nullptr.
 *
 * @details
 * - Commands that read or restore view state (selection, framing) use this instead of each repeating the ability cast
 *   `gui::targetView(target)` plus `dynamic_cast<ModelRenderView*>`. A console host has no target view and gets
 *   nullptr, which the command maps to `NotApplicable`.
 *
 * @param context Execution context; may be null in a fixture.
 * @return The model view, or nullptr.
 */
inline ModelRenderView* targetRenderView(vn::appfw::CommandExecutionContext* context)
{
    return context != nullptr ? dynamic_cast<ModelRenderView*>(vn::appfw::gui::targetView(context->target())) : nullptr;
}

/**
 * @brief The standard refusal for a command that needs an open model document with a model.
 *
 * @return A `NotApplicable` result with the product's "No model document is open" sentence.
 */
inline vn::appfw::CommandResult noModelDocument()
{
    return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                    vn::appfw::translate("meshstudio", "No model document is open"));
}

/**
 * @brief Answers an in-place edit's outcome and announces a changed model exactly once.
 *
 * @details
 * - This is the ONE reading of `kit::OperationResult` as a command answer: not implemented is `NotApplicable`,
 *   a refusal is `Failed`, `ok` with nothing done is `Success` carrying the kit's message, and a changed model is
 *   `Success` after its one announcement (`meshstudio.md` 2.5). Four commands transform the model in place
 *   (`simplify`, `generate_normals`, `delete_triangles`, `merge`), so a copy of this mapping in each is a second
 *   answer waiting to drift (`G1`, `G5`).
 * - The announcement is the caller's, so a command that has extra work to do WITH the announced model - keep the bar
 *   below 100 % while the view rebuilds its scene, select the node a merge produced - passes its own @p announce
 *   instead of copying the mapping.
 * - A no-op announces NOTHING: `changed == false` means the document stays clean, so marking it dirty would claim an
 *   edit that did not happen (`meshstudio.md` 2.5).
 *
 * @tparam Announce Callable announcing the edit; invoked once, only when the operation changed the model.
 * @param result   What the kit operation reported.
 * @param announce How this command announces the change: the announcement IS the commit, so a custom one calls
 *                 `document.commitChange()` itself (around a progress scope, followed by a selection) and still
 *                 broadcasts exactly once (`meshstudio.md` C7).
 * @return The command's answer for @p result.
 */
template <typename Announce>
vn::appfw::CommandResult commitModelEdit(const kit::OperationResult& result, Announce announce)
{
    if (!result.implemented) {
        return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, result.message);
    }
    if (!result.ok) {
        return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, result.message);
    }
    if (!result.changed) {
        return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success, result.message);
    }

    announce();
    return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

/**
 * @brief Answers an in-place edit's outcome, announcing a changed model through `ModelDocument::commitChange()`.
 *
 * @details
 * - The document's own verb is the default announcement, so the ordinary command never says how a change is
 *   announced: `commitChange()` recounts, marks dirty and triggers `changed` once (`meshstudio.md` 2.3).
 *
 * @param document The document the operation transformed in place; notified when it changed.
 * @param result   What the kit operation reported.
 * @return The command's answer for @p result.
 */
/**
 * @brief Answers an in-place edit and commits it with an explicit topology-map policy.
 *
 * @details
 * - The announcement is still `ModelDocument::commitChange(update)`: the caller states whether the operation could
 *   preserve element spans (channel-only edits keep the map) instead of hand-writing a lambda around `commitChange`.
 *
 * @param document The document the operation transformed in place.
 * @param result   What the kit operation reported.
 * @param update   How the committed edit treats the paired topology map.
 * @return The command's answer for @p result.
 */
inline vn::appfw::CommandResult commitModelEdit(ModelDocument& document,
                                                const kit::OperationResult& result,
                                                ModelDocument::TopologyUpdate update)
{
    return commitModelEdit(result, [&document, update] { document.commitChange(update); });
}

/**
 * @brief Answers an in-place edit's outcome, announcing a changed model through `ModelDocument::commitChange()`.
 *
 * @details
 * - The document's own verb is the default announcement, so the ordinary command never says how a change is
 *   announced: `commitChange()` recounts, marks dirty and triggers `changed` once (`meshstudio.md` 2.3). The default
 *   policy invalidates the topology map; a channel-only edit names `TopologyUpdate::Preserve` explicitly.
 *
 * @param document The document the operation transformed in place; notified when it changed.
 * @param result   What the kit operation reported.
 * @return The command's answer for @p result.
 */
inline vn::appfw::CommandResult commitModelEdit(ModelDocument& document, const kit::OperationResult& result)
{
    return commitModelEdit(document, result, ModelDocument::TopologyUpdate::Invalidate);
}

} // namespace meshstudio
