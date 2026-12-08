#pragma once

#include <vine/appfw/Command.hpp>
#include <robotstudio/kit/SceneEdit.hpp>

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

} // namespace robotstudio::detail
