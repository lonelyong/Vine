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
 * - `kind` is optional with the manipulator as its default, so the generic `open_document type=device` and a
 *   one-click New entry state the same request.
 *
 * @return The declaration; the caller may copy it into a registration or a command's parameter sets.
 */
inline vn::appfw::CommandParameterSet deviceCreationParameters()
{
    vn::appfw::CommandParameter kind;
    kind.name          = vn::String(u8"kind");
    kind.kind          = vn::appfw::CommandParameterKind::Choice;
    kind.default_value = vn::appfw::CommandValue(vn::String(u8"manipulator"));
    kind.description   = vn::appfw::translate(u8"robotstudio", u8"Device kind to create");
    for (const robotstudio::kit::DeviceKindInfo& row : robotstudio::kit::deviceKinds()) {
        kind.choices.push_back(row.id);
    }

    vn::appfw::CommandParameterSet set;
    set.parameters.push_back(std::move(kind));
    return set;
}

/**
 * @brief The New-entry title of one device kind.
 *
 * @details
 * - THE KIT CARRIES NO UI TEXT (it links neither Appfw nor Qt), so the surface owns the words; the switch keeps each
 *   one a literal `lupdate` extracts, and `EveryDeviceKindHasATitle` fails when a catalogue row is not covered here.
 *
 * @param id A catalogue id (`kit::deviceKinds()`).
 * @return The translated title, or empty for an id the product has no words for.
 */
inline vn::String deviceKindTitle(const vn::String& id)
{
    if (id == vn::String(u8"manipulator")) {
        return vn::appfw::translate(u8"robotstudio", u8"New Manipulator");
    }
    if (id == vn::String(u8"external_axis")) {
        return vn::appfw::translate(u8"robotstudio", u8"New External Axis");
    }
    if (id == vn::String(u8"positioner")) {
        return vn::appfw::translate(u8"robotstudio", u8"New Positioner");
    }
    return {};
}

/**
 * @brief The document title a new device of one kind starts with.
 *
 * @param id A catalogue id (`kit::deviceKinds()`).
 * @return The translated title, or empty for an id the product has no words for.
 */
inline vn::String deviceUntitledName(const vn::String& id)
{
    if (id == vn::String(u8"manipulator")) {
        return vn::appfw::translate(u8"robotstudio", u8"Untitled manipulator");
    }
    if (id == vn::String(u8"external_axis")) {
        return vn::appfw::translate(u8"robotstudio", u8"Untitled external axis");
    }
    if (id == vn::String(u8"positioner")) {
        return vn::appfw::translate(u8"robotstudio", u8"Untitled positioner");
    }
    return {};
}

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
inline vn::appfw::CommandResult createAndSelect(const vn::String& type_id, const vn::appfw::CommandArguments& values)
{
    auto* app = vn::appfw::Application::current();
    auto* documents = app != nullptr ? app->documentManager() : nullptr;
    if (documents == nullptr) {
        return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                        vn::appfw::translate(u8"robotstudio", u8"The application is not ready"));
    }

    const vn::appfw::CreationResult created = documents->create(vn::appfw::DocumentCreation{ type_id, values });
    if (created.document == nullptr) {
        return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, created.reason);
    }
    if (!documents->setCurrent(created.document)) {
        // A document nobody has touched has no sentence to add, so a refusal of this close is logged rather than
        // presented; the Failed answer already says the selection failed.
        if (const vn::appfw::CloseResult outcome = documents->close(created.document); !outcome.closed()) {
            VN_LOGW("the new '{}' document could not be made current, and closing it again was refused",
                    type_id.as_std_str());
        }
        return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                        vn::appfw::translate(u8"robotstudio", u8"The new document could not be made current"));
    }
    return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace robotstudio::detail
