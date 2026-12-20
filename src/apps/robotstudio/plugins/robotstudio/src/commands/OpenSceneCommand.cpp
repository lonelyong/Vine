#include "OpenSceneCommand.hpp"

#include <filesystem>
#include <memory>
#include <utility>

#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/robotics/workcell/Workcell.hpp>
#include <robotstudio/kit/Load.hpp>

#include "OpenRobotFile.hpp"
#include "DocumentPayloads.hpp"

namespace robotstudio
{

VN_OBJECT_META_IMPL(OpenSceneCommand, vn::appfw::Command)

vn::String OpenSceneCommand::group() const
{
    return vn::appfw::translate("robotstudio", "Scene");
}

vn::String OpenSceneCommand::description() const
{
    return vn::appfw::translate("robotstudio", "Open a workcell package");
}

vn::appfw::CommandFlags OpenSceneCommand::flags() const
{
    return vn::appfw::CommandFlags::LongRunning;
}

std::vector<vn::appfw::CommandParameterSet> OpenSceneCommand::parameterSets() const
{
    return { detail::fileInputParameterSet(description(),
                                          vn::appfw::translate("robotstudio", "Workcell package or loose workcell file"),
                                          robotstudio::kit::workcellExtensions()) };
}

vn::async::Task<vn::appfw::CommandResult> OpenSceneCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    co_return co_await detail::openRobotFile<robotstudio::kit::WorkcellReadResult>(
      context,
      detail::OpenFileWords{
        .missing_input = vn::appfw::translate("robotstudio", "open_scene needs an input path"),
        .reading       = vn::appfw::translate("robotstudio", "Opening the workcell"),
        .unreadable    = vn::appfw::translate("robotstudio", "The workcell file could not be read"),
        .building      = vn::appfw::translate("robotstudio", "Building the scene"),
        .not_opened    = vn::appfw::translate("robotstudio", "The workcell could not be opened"),
      },
      [](const std::filesystem::path& path, vn::progress::ProgressRange progress) {
          return robotstudio::kit::readWorkcellFile(path, std::move(progress));
      },
      [](robotstudio::kit::WorkcellReadResult& read, const std::filesystem::path& path) -> std::unique_ptr<vn::Object> {
          if (read.workcell == nullptr) {
              return nullptr;
          }
          auto payload          = std::make_unique<LoadedWorkcellPayload>();
          payload->display_name = vn::String::fromLocal8Bit(path.filename().string().c_str());
          payload->source       = vn::appfw::fileSource(path);
          payload->workcell     = std::shared_ptr<vn::robotics::workcell::Workcell>(std::move(read.workcell));
          return payload;
      });
}

} // namespace robotstudio
