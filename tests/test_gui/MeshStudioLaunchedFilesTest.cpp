// Opening the files this GUI process was launched with: one `open_mesh` command per file, in order.
//
// The LOOP is what is under test here - the command owns what a file becomes (the opener/command cases cover that),
// so the probe stands in for `open_mesh` and records the invocations it receives. The product code the cases call is
// the same `openLaunchedFiles()` the plugin's bootFinished handler starts (LaunchedFiles.hpp, header-only for exactly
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

#include "LaunchedFiles.hpp"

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
class OpenMeshProbe : public vn::appfw::Command {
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

VN_OBJECT_META_IMPL(OpenMeshProbe, vn::appfw::Command)

/**
 * @brief Builds the expected path from UTF-8 text, the spelling `openLaunchedFiles()` hands the command.
 *
 * @param text Path text.
 * @return The path.
 */
std::filesystem::path pathOf(const char8_t* text)
{
    return std::filesystem::path(std::u8string(text));
}

} // namespace

/**
 * @brief Installs the `open_mesh` probe for one case and takes it back afterwards, whatever the case asserted.
 *
 * @details
 * - SetUp/TearDown instead of a helper each case calls at its end: a failing ASSERT returns from the test body, and a
 *   probe left registered would answer the next case with the previous case's recordings. The command manager belongs
 *   to the suite's one Application, so the probe is the only thing a case has to put back.
 */
class MeshStudioLaunchedFilesTest : public ::testing::Test {
  protected:
    void SetUp() override
    {
        auto* app = vn::appfw::Application::current();
        ASSERT_NE(app, nullptr) << "the GUI test host must provide an application";
        commands_ = app->commandManager();
        ASSERT_NE(commands_, nullptr);

        static_cast<void>(commands_->unregisterCommand(u8"open_mesh"));
        ASSERT_TRUE(commands_->registerCommand<OpenMeshProbe>(u8"open_mesh"));

        OpenMeshProbe::s_inputs.clear();
        OpenMeshProbe::s_cancel_at  = 0;
        OpenMeshProbe::s_fail_input = {};
    }

    void TearDown() override
    {
        // gtest calls this even when SetUp stopped early, so the manager may never have been reached.
        if (commands_ != nullptr) {
            static_cast<void>(commands_->unregisterCommand(u8"open_mesh"));
        }
    }

    /**
     * @brief Runs the product's loop over one list of files, the way the bootFinished handler starts it.
     *
     * @param files Paths in command-line order.
     */
    static void openFiles(const std::vector<std::filesystem::path>& files)
    {
        vn::appfw::MainThreadDispatcher::runToCompletion(
          meshstudio::openLaunchedFiles(*vn::appfw::Application::current(), files));
    }

    /// The application's command manager, which carries the probe for the duration of a case.
    vn::appfw::CommandManager* commands_{ nullptr };
};

TEST_F(MeshStudioLaunchedFilesTest, EachFileBecomesOneOpenCommandInCommandLineOrder)
{
    openFiles({ pathOf(u8"b.obj"), pathOf(u8"a.stl") });

    ASSERT_EQ(OpenMeshProbe::s_inputs.size(), 2u);
    EXPECT_EQ(OpenMeshProbe::s_inputs[0], vn::String(u8"b.obj")) << "argument order decides which document wins";
    EXPECT_EQ(OpenMeshProbe::s_inputs[1], vn::String(u8"a.stl"));
}

TEST_F(MeshStudioLaunchedFilesTest, AFailedFileDoesNotStopTheRest)
{
    OpenMeshProbe::s_fail_input = vn::String(u8"missing.stl");

    openFiles({ pathOf(u8"missing.stl"), pathOf(u8"a.stl") });

    ASSERT_EQ(OpenMeshProbe::s_inputs.size(), 2u) << "one unreadable file must not hide the others the user launched";
    EXPECT_EQ(OpenMeshProbe::s_inputs[1], vn::String(u8"a.stl"));
}

TEST_F(MeshStudioLaunchedFilesTest, ACancelledRunStopsTheRemainingFiles)
{
    OpenMeshProbe::s_cancel_at = 1;

    openFiles({ pathOf(u8"b.obj"), pathOf(u8"a.stl") });

    ASSERT_EQ(OpenMeshProbe::s_inputs.size(), 1u) << "Cancel ends the sequence; it does not move to the next file";
}
