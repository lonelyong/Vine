#pragma once

#include <vine/appfw/Command.hpp>
#include <robotstudio/kit/SceneEdit.hpp>

namespace robotstudio
{

class SceneRenderView;

} // namespace robotstudio

namespace robotstudio::detail
{

/**
 * @brief Maps one kit edit's answer to the command result a caller receives.
 *
 * @details
 * - ONE MAPPING FOR EVERY EDIT COMMAND: a device definition edit, a scene edit and a collision edit all answer
 *   `kit::EditResult`, and a caller must not learn a different meaning from the command it happened to dispatch. A
 *   refusal answers `Failed` with the kit's sentence; a no-op answers `Success` and keeps the sentence the kit
 *   explained it with; a change answers `Success` (`G1`, `G6`).
 * - The DOCUMENT owns what an edit means for its content (`DeviceDocument::applyDefinitionEdit()`,
 *   `WorkcellDocument::applyContentEdit()`); this function only translates the answer it already made.
 * - A command's own refusals - an argument that does not fit, a document of another type - are stated where they are
 *   decided, because those are the command's words and not the kit's.
 *
 * @param edit The kit's answer; consumed.
 * @return The command result.
 */
vn::appfw::CommandResult commandResultOf(robotstudio::kit::EditResult edit);

/**
 * @brief The product's picture for this dispatch, or null when the target carries no view of it.
 *
 * @details
 * - ONE CAST, ONE ANSWER: the framework hands a dispatch a `DocumentView*`, and only this product knows that its view
 *   is a `SceneRenderView`. Every command that states what the picture should show asks here instead of casting the
 *   target itself, so "does this dispatch have a picture" has one spelling (`G1`).
 * - Null is ordinary - a console dispatch, an action with no view, a suite that registered none - and a caller then
 *   writes no selection: a selection is view state, and an edit does not depend on one (`2.9`).
 *
 * @param context The execution context; may be null.
 * @return The picture, or null.
 */
SceneRenderView* sceneViewOf(vn::appfw::CommandExecutionContext* context);

} // namespace robotstudio::detail
