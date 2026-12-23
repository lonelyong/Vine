#pragma once

#include <utility>

#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/logging/Log.hpp>

#include <robotstudio/kit/DeviceKinds.hpp>

namespace robotstudio::detail
{

/**
 * @brief The creation values the `device` type declares: which kind to build.
 *
 * @details
 * - ONE DECLARATION, TWO READERS: the type registration hands it to `DocumentManager` (which checks the values a
 *   create surface states) and `create_device` declares the same set, so the command's prompt, its usage line and
 *   the manager's check cannot disagree (`G1`).
 * - The choices are the kit's catalogue ids: a kind with no factory is not a choice, because it cannot be built.
 * - `kind` is optional with the manipulator as its default, so the generic `create_document type=device` and a
 *   one-click New entry state the same request.
 *
 * @return The declaration; the caller may copy it into a registration or a command's parameter sets.
 */
vn::appfw::CommandParameterSet deviceCreationParameters();

/**
 * @brief The document title a new device of one kind starts with.
 *
 * @param id A catalogue id (`kit::deviceKinds()`).
 * @return The translated title, or empty for an id the product has no words for.
 */
vn::String deviceUntitledName(const vn::String& id);

/**
 * @brief Creates one document of a type and makes it current, one content change at most.
 *
 * @details
 * - The document enters the open set through `DocumentManager::create(DocumentCreation)`: the type's declared creation
 *   is checked there, so this helper never restates "what a new one may be told" (`G1`, `G4`).
 * - Selecting is a separate decision the create path does not take; a document that cannot be selected must not stay
 *   open half-created, so a refused selection closes it again and reports the failure.
 * - The reason a create was refused is the manager's sentence, returned unchanged: a command presents it instead of
 *   guessing at the cause.
 *
 * @param type_id Id of a registered type.
 * @param values  The creation values the surface states.
 * @return Success, or Failed carrying the sentence that refused the create or the selection.
 */
vn::appfw::CommandResult createAndSelect(const vn::String& type_id, const vn::appfw::CommandArguments& values);

} // namespace robotstudio::detail
