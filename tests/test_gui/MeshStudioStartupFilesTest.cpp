// Opening the files a GUI process was launched with: one `open_mesh` command per file, in order.
//
// The LOOP is what is under test here - the command owns what a file becomes (the opener/command cases cover that),
// so the probe stands in for `open_mesh` and records the invocations it receives. The product code the cases call is
// the same `openStartupFiles()` the plugin's bootFinished handler starts (StartupFiles.hpp, header-only for exactly
// that reason).

#include <gtest/gtest.h>

#include <filesystem>
#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/async/Task.hpp>

#include "StartupFiles.hpp"

namespace
{

/**
 * @brief Stands in for `open_mesh`: declares the same `input`, records every invocation, and answers on request.
 *
 * @details
 * - It declares the parameter because dispatch validates a typed call against the command's declaration; without one
 *   the call is refused as "this command takes no parameters" before the probe runs.
 * - `s_cancel_at` cancels the run with that 1-based ordinal; `s_fail_input` fails the run whose `input` equals it.
 */
class StartupOpenProbe : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    vn::String name() const override
    {
        return u8"open_mesh";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    std::vector<vn::appfw::CommandParameterSet> parameterSets() const override
    {
        vn::appfw::CommandParameter input;
        input.name     = u8"input";
        input.kind     = vn::appfw::CommandParameterKind::File;
        input.required = true;

        vn::appfw::CommandParameterSet set;
        set.parameters = { input };
        return { set };
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override
    {
        const vn::String input = context->arguments().value<vn::String>(u8"input").value_or(vn::String{});
        s_inputs.push_back(input);

        if (s_cancel_at != 0 && s_inputs.size() == s_cancel_at) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Cancelled);
        }
        if (!s_fail_input.empty() && input == s_fail_input) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::String(u8"cannot read ") + input);
        }
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }

    /// The `input` of every run, in order.
    inline static std::vector<vn::String> s_inputs;

    /// 1-based ordinal of the run that answers Cancelled; 0 for none.
    inline static std::size_t s_cancel_at = 0;

    /// The `input` whose run answers Failed; empty for none.
    inline static vn::String s_fail_input;
};

VN_OBJECT_META_IMPL(StartupOpenProbe, vn::appfw::Command)

/**
 * @brief Builds the expected path from UTF-8 text, the spelling `openStartupFiles()` hands the command.
 *
 * @param text Path text.
 * @return The path.
 */
std::filesystem::path pathOf(const char8_t* text)
{
    return std::filesystem::path(std::u8string(text));
}

/**
 * @brief Registers the probe under the product command's name for one case.
 *
 * @return The application's command manager, or null when the case has no application.
 */
vn::appfw::CommandManager* installProbe()
{
    vn::appfw::Application* app = vn::appfw::Application::current();
    if (app == nullptr) {
        return nullptr;
    }
    auto* commands = app->commandManager();
    if (commands == nullptr) {
        return nullptr;
    }
    static_cast<void>(commands->unregisterCommand(u8"open_mesh"));
    if (!commands->registerCommand<StartupOpenProbe>(u8"open_mesh")) {
        return nullptr;
    }

    StartupOpenProbe::s_inputs.clear();
    StartupOpenProbe::s_cancel_at   = 0;
    StartupOpenProbe::s_fail_input  = {};
    return commands;
}

} // namespace

TEST(MeshStudioStartupFilesTest, EachFileBecomesOneOpenCommandInCommandLineOrder)
{
    ASSERT_NE(installProbe(), nullptr) << "the GUI test host must provide an application and a command manager";

    const std::vector<std::filesystem::path> files{ pathOf(u8"b.obj"), pathOf(u8"a.stl") };
    vn::appfw::MainThreadDispatcher::runToCompletion(meshstudio::openStartupFiles(*vn::appfw::Application::current(), files));

    ASSERT_EQ(StartupOpenProbe::s_inputs.size(), 2u);
    EXPECT_EQ(StartupOpenProbe::s_inputs[0], vn::String(u8"b.obj")) << "argument order decides which document wins";
    EXPECT_EQ(StartupOpenProbe::s_inputs[1], vn::String(u8"a.stl"));

    static_cast<void>(vn::appfw::Application::current()->commandManager()->unregisterCommand(u8"open_mesh"));
}

TEST(MeshStudioStartupFilesTest, AFailedFileDoesNotStopTheRest)
{
    ASSERT_NE(installProbe(), nullptr);

    StartupOpenProbe::s_fail_input = vn::String(u8"missing.stl");

    const std::vector<std::filesystem::path> files{ pathOf(u8"missing.stl"), pathOf(u8"a.stl") };
    vn::appfw::MainThreadDispatcher::runToCompletion(meshstudio::openStartupFiles(*vn::appfw::Application::current(), files));

    ASSERT_EQ(StartupOpenProbe::s_inputs.size(), 2u) << "one unreadable file must not hide the others the user launched";
    EXPECT_EQ(StartupOpenProbe::s_inputs[1], vn::String(u8"a.stl"));

    static_cast<void>(vn::appfw::Application::current()->commandManager()->unregisterCommand(u8"open_mesh"));
}

TEST(MeshStudioStartupFilesTest, ACancelledRunStopsTheRemainingFiles)
{
    ASSERT_NE(installProbe(), nullptr);

    StartupOpenProbe::s_cancel_at = 1;

    const std::vector<std::filesystem::path> files{ pathOf(u8"b.obj"), pathOf(u8"a.stl") };
    vn::appfw::MainThreadDispatcher::runToCompletion(meshstudio::openStartupFiles(*vn::appfw::Application::current(), files));

    ASSERT_EQ(StartupOpenProbe::s_inputs.size(), 1u) << "Cancel ends the sequence; it does not move to the next file";

    static_cast<void>(vn::appfw::Application::current()->commandManager()->unregisterCommand(u8"open_mesh"));
}
