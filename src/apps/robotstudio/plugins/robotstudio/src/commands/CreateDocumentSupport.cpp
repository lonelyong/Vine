#include "CreateDocumentSupport.hpp"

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

vn::appfw::CommandParameterSet deviceCreationParameters()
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

vn::String deviceUntitledName(const vn::String& id)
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
    if (id == vn::String(u8"scanner")) {
        return vn::appfw::translate(u8"robotstudio", u8"Untitled scanner");
    }
    return {};
}

vn::appfw::CommandResult createAndSelect(const vn::String& type_id, const vn::appfw::CommandArguments& values)
{
    auto* app       = vn::appfw::Application::current();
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
        if (const vn::appfw::CloseResult outcome = documents->close(created.document); !outcome.isClosed()) {
            VN_LOGW("the new '{}' document could not be made current, and closing it again was refused",
                    type_id.as_std_str());
        }
        return vn::appfw::CommandResult(
          vn::appfw::CommandStatus::Failed,
          vn::appfw::translate(u8"robotstudio", u8"The new document could not be made current"));
    }
    return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace robotstudio::detail
