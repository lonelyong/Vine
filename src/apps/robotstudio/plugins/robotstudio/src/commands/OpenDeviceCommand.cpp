#include "OpenDeviceCommand.hpp"

#include <filesystem>
#include <memory>
#include <utility>

#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <robotstudio/kit/Load.hpp>

#include "OpenRobotFile.hpp"
#include "DocumentPayloads.hpp"

namespace robotstudio
{

VN_OBJECT_META_IMPL(OpenDeviceCommand, vn::appfw::Command)

vn::String OpenDeviceCommand::group() const
{
    return vn::appfw::translate("robotstudio", "Device");
}

vn::String OpenDeviceCommand::description() const
{
    return vn::appfw::translate("robotstudio", "Open a device package");
}

vn::appfw::CommandFlags OpenDeviceCommand::flags() const
{
    return vn::appfw::CommandFlags::LongRunning;
}

std::vector<vn::appfw::CommandParameterSet> OpenDeviceCommand::parameterSets() const
{
    return { detail::fileInputParameterSet(description(),
                                          vn::appfw::translate("robotstudio", "Device package or loose device file"),
                                          robotstudio::kit::deviceExtensions()) };
}

vn::async::Task<vn::appfw::CommandResult> OpenDeviceCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    co_return co_await detail::openRobotFile<robotstudio::kit::DeviceReadResult>(
      context,
      detail::OpenFileWords{
        .missing_input = vn::appfw::translate("robotstudio", "open_device needs an input path"),
        .reading       = vn::appfw::translate("robotstudio", "Opening the device"),
        .unreadable    = vn::appfw::translate("robotstudio", "The device file could not be read"),
        .building      = vn::appfw::translate("robotstudio", "Building the scene"),
        .not_opened    = vn::appfw::translate("robotstudio", "The device could not be opened"),
      },
      [](const std::filesystem::path& path, vn::progress::ProgressRange progress) {
          return robotstudio::kit::readDeviceFile(path, std::move(progress));
      },
      [](robotstudio::kit::DeviceReadResult& read, const std::filesystem::path& path) -> std::unique_ptr<vn::Object> {
          if (read.device == nullptr) {
              return nullptr;
          }
          auto payload          = std::make_unique<LoadedDevicePayload>();
          payload->display_name = vn::String::fromLocal8Bit(path.filename().string().c_str());
          payload->source       = vn::appfw::fileSource(path);
          payload->device       = std::shared_ptr<vn::robotics::workcell::Device>(std::move(read.device));
          return payload;
      });
}

} // namespace robotstudio
