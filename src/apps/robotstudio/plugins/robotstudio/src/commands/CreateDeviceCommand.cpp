#include "CreateDeviceCommand.hpp"

#include <utility>

#include <vine/appfw/Translation.hpp>

#include "CreateDocumentSupport.hpp"
#include "DeviceDocument.hpp"

namespace robotstudio
{

VN_OBJECT_META_IMPL(CreateDeviceCommand, vn::appfw::Command)

vn::String CreateDeviceCommand::group() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Document");
}

vn::String CreateDeviceCommand::description() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Create a new device definition of one kind");
}

std::vector<vn::appfw::CommandParameterSet> CreateDeviceCommand::parameterSets() const
{
    return { detail::deviceCreationParameters() };
}

vn::async::Task<vn::appfw::CommandResult> CreateDeviceCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    vn::appfw::CommandArguments values;
    if (context != nullptr) {
        values = context->arguments();
    }
    co_return detail::createAndSelect(vn::String(DeviceDocument::kTypeId), values);
}

} // namespace robotstudio
