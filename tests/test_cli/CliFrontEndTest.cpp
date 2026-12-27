#include <gtest/gtest.h>

#include <chrono>
#include <csignal>
#include <initializer_list>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <string>
#include <vector>

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <vine/String.hpp>

#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandDeclaration.hpp>
#include <vine/appfw/cli/CliFrontEnd.hpp>
#include <vine/appfw/cli/CliOptions.hpp>

#include "cli/CliSignalSource.hpp"

namespace
{

using vn::String;
using vn::appfw::AppConfig;
using vn::appfw::CliActionContext;
using vn::appfw::CliActionResult;
using vn::appfw::CliParseResult;
using vn::appfw::CliProcessHooks;
using vn::appfw::CliProductAction;
using vn::appfw::CommandArguments;
using vn::appfw::CommandOutput;
using vn::appfw::CommandParameter;
using vn::appfw::CommandParameterKind;
using vn::appfw::CommandParameterSet;
using vn::appfw::CommandShape;
using vn::appfw::CommandStatus;
using vn::appfw::CommandValue;

struct RunOutcome
{
    int         code = 0;
    std::string out;
    std::string err;
};

class StreamCapture
{
  public:
    StreamCapture()
      : old_out_(std::cout.rdbuf(out_.rdbuf()))
      , old_err_(std::cerr.rdbuf(err_.rdbuf()))
    {}

    ~StreamCapture()
    {
        std::cout.rdbuf(old_out_);
        std::cerr.rdbuf(old_err_);
    }

    std::string out() const
    {
        return out_.str();
    }

    std::string err() const
    {
        return err_.str();
    }

  private:
    std::ostringstream out_;
    std::ostringstream err_;
    std::streambuf*    old_out_;
    std::streambuf*    old_err_;
};

AppConfig testConfig()
{
    AppConfig config;
    config.name         = u8"test";
    config.product_id   = u8"";
    config.info.name    = u8"Test CLI";
    config.info.version = u8"1.0.0";
    return config;
}

QJsonObject parseJson(const std::string& text)
{
    const QJsonDocument document = QJsonDocument::fromJson(QByteArray::fromStdString(text));
    EXPECT_TRUE(document.isObject()) << text;
    return document.object();
}

RunOutcome runFrontEnd(std::initializer_list<const char*> tokens,
                       std::span<const CliProductAction> actions = {},
                       const CliProcessHooks&            hooks   = {})
{
    std::vector<std::string> storage;
    storage.emplace_back("prog");
    for (const char* token : tokens) {
        storage.emplace_back(token);
    }
    std::vector<char*> argv;
    argv.reserve(storage.size());
    for (std::string& token : storage) {
        argv.push_back(token.data());
    }

    RunOutcome result;
    {
        StreamCapture capture;
        result.code = vn::appfw::runCliFrontEnd(testConfig(), actions,
                                                static_cast<int>(argv.size()), argv.data(), hooks);
        result.out = capture.out();
        result.err = capture.err();
    }
    return result;
}

CliProductAction emptyAction(String name, CliActionResult result)
{
    CliProductAction action;
    action.name    = std::move(name);
    action.summary = u8"Test action";
    action.run     = [result = std::move(result)](const CliActionContext&, const CommandArguments&) { return result; };
    return action;
}

CliProductAction valueAction()
{
    CliProductAction action;
    action.name    = u8"report";
    action.summary = u8"Report a value";
    action.outputs = { CommandOutput{ String(u8"value"), CommandShape::leaf(CommandParameterKind::String) } };
    action.run     = [](const CliActionContext&, const CommandArguments&) {
        CliActionResult result(CommandStatus::Success);
        result.setOutput(u8"value", CommandValue(String(u8"ok")));
        return result;
    };
    return action;
}

CliProductAction parameterizedAction()
{
    CommandParameter name;
    name.name        = u8"name";
    name.kind        = CommandParameterKind::String;
    name.position    = 0;
    name.required    = true;
    name.description = u8"Name to greet";

    CommandParameterSet set;
    set.is_default = true;
    set.parameters = { name };

    CliProductAction action;
    action.name       = u8"greet";
    action.summary    = u8"Greet a name";
    action.parameters = { set };
    action.run        = [](const CliActionContext&, const CommandArguments&) {
        return CliActionResult(CommandStatus::InvalidArguments, String(u8"value refused by handler"));
    };
    return action;
}

} // namespace

TEST(CliFrontEndTest, PreBootAnswersDoNotPrepareTheProcess)
{
    int prepare_calls = 0;
    CliProcessHooks hooks;
    hooks.prepare = [&prepare_calls](const AppConfig&, const vn::appfw::CliInvocation&) { ++prepare_calls; };

    const RunOutcome version = runFrontEnd({ "version" }, {}, hooks);
    EXPECT_EQ(version.code, 0);
    EXPECT_NE(version.out.find("Test CLI 1.0.0"), std::string::npos);

    const RunOutcome help = runFrontEnd({ "help" }, {}, hooks);
    EXPECT_EQ(help.code, 0);
    EXPECT_NE(help.out.find("Actions:"), std::string::npos);

    const CliProductAction action = valueAction();
    const CliProductAction actions[]{ action };
    const RunOutcome       action_help = runFrontEnd({ "report", "--help" }, actions, hooks);
    EXPECT_EQ(action_help.code, 0);
    EXPECT_NE(action_help.out.find("Usage: prog report"), std::string::npos);
    EXPECT_EQ(prepare_calls, 0) << "pre-boot answers and product-action help install no process service";
}

TEST(CliFrontEndTest, ProductActionRunsBeforeHost)
{
    int prepare_calls = 0;
    CliProcessHooks hooks;
    hooks.prepare = [&prepare_calls](const AppConfig&, const vn::appfw::CliInvocation&) { ++prepare_calls; };

    CliProductAction action;
    action.name    = u8"before_host";
    action.summary = u8"Inspect the pre-host condition";
    action.run     = [](const CliActionContext& context, const CommandArguments&) {
        EXPECT_EQ(QCoreApplication::instance(), nullptr);
        EXPECT_EQ(vn::appfw::Application::current(), nullptr);
        EXPECT_FALSE(context.program.empty());
        return CliActionResult(CommandStatus::Success);
    };

    const CliProductAction actions[]{ action };
    const RunOutcome       outcome = runFrontEnd({ "before_host" }, actions, hooks);
    EXPECT_EQ(outcome.code, 0) << outcome.err;
    EXPECT_EQ(prepare_calls, 1);
}

TEST(CliFrontEndTest, ActionResultRendersDeclaredOutputsAndMapsStatus)
{
    const CliProductAction report = valueAction();
    const CliProductAction actions[]{ report };

    const RunOutcome success = runFrontEnd({ "report" }, actions);
    EXPECT_EQ(success.code, 0);
    EXPECT_EQ(success.out, "value: ok\n");
    EXPECT_TRUE(success.err.empty());

    const CliProductAction failed = emptyAction(u8"fail", CliActionResult(CommandStatus::Failed, String(u8"broken")));
    const CliProductAction failure_actions[]{ failed };
    const RunOutcome failure = runFrontEnd({ "fail" }, failure_actions);
    EXPECT_EQ(failure.code, 1);
    EXPECT_TRUE(failure.out.empty());
    EXPECT_NE(failure.err.find("broken"), std::string::npos);

    const CliProductAction cancelled =
      emptyAction(u8"cancel", CliActionResult(CommandStatus::Cancelled, String(u8"stopped")));
    const CliProductAction cancelled_actions[]{ cancelled };
    const RunOutcome cancelled_run = runFrontEnd({ "cancel" }, cancelled_actions);
    EXPECT_EQ(cancelled_run.code, 130);
    EXPECT_NE(cancelled_run.err.find("stopped"), std::string::npos);

    const CliProductAction unavailable =
      emptyAction(u8"unavailable", CliActionResult(CommandStatus::NotApplicable, String(u8"no input")));
    const CliProductAction unavailable_actions[]{ unavailable };
    const RunOutcome unavailable_run = runFrontEnd({ "unavailable" }, unavailable_actions);
    EXPECT_EQ(unavailable_run.code, 3);
    EXPECT_NE(unavailable_run.err.find("no input"), std::string::npos);

    const CliProductAction silent_failed = emptyAction(u8"silent", CliActionResult(CommandStatus::Failed));
    const CliProductAction silent_actions[]{ silent_failed };
    const RunOutcome silent_run = runFrontEnd({ "silent" }, silent_actions);
    EXPECT_EQ(silent_run.code, 1);
    EXPECT_NE(silent_run.err.find("the action failed"), std::string::npos)
        << "an action failure uses action-neutral fallback wording, not command wording";
}

TEST(CliFrontEndTest, ProductActionPrintsMachineResultDocument)
{
    const CliProductAction report = valueAction();
    const CliProductAction actions[]{ report };

    const RunOutcome success = runFrontEnd({ "--result-format", "json", "report" }, actions);
    ASSERT_EQ(success.code, 0) << success.err;
    EXPECT_TRUE(success.err.empty()) << "a machine result leaves diagnostics streams empty on success";
    const QJsonObject root = parseJson(success.out);
    EXPECT_EQ(root.value("schema").toInt(), 1);
    EXPECT_EQ(root.value("status").toString(), QStringLiteral("success"));
    const QJsonArray outputs = root.value("outputs").toArray();
    ASSERT_EQ(outputs.size(), 1);
    const QJsonObject value = outputs.at(0).toObject();
    EXPECT_EQ(value.value("name").toString(), QStringLiteral("value"));
    EXPECT_EQ(value.value("kind").toString(), QStringLiteral("string"));
    EXPECT_EQ(value.value("value").toString(), QStringLiteral("ok"));

    const RunOutcome late_success = runFrontEnd({ "report", "--result-format", "json" }, actions);
    ASSERT_EQ(late_success.code, 0) << late_success.err;
    EXPECT_TRUE(late_success.err.empty());
    EXPECT_EQ(parseJson(late_success.out).value("status").toString(), QStringLiteral("success"))
        << "the machine document option keeps its run scope after the action";

    const CliProductAction failed =
      emptyAction(u8"fail", CliActionResult(CommandStatus::Failed, String(u8"broken")));
    const CliProductAction failure_actions[]{ failed };
    const RunOutcome failure = runFrontEnd({ "--result-format=json", "fail" }, failure_actions);
    EXPECT_EQ(failure.code, 1);
    EXPECT_TRUE(failure.err.empty()) << "the document IS the answer for every status";
    const QJsonObject failure_root = parseJson(failure.out);
    EXPECT_EQ(failure_root.value("status").toString(), QStringLiteral("failed"));
    EXPECT_EQ(failure_root.value("message").toString(), QStringLiteral("broken"));
}

TEST(CliFrontEndTest, ProductActionMachineRefusalCarriesUsageAndInvalidDocument)
{
    const CliProductAction action = parameterizedAction();
    const CliProductAction actions[]{ action };

    // A handler refusal is rendered as a result document with the appended usage in its message.
    const RunOutcome handler_refusal = runFrontEnd({ "--result-format", "json", "greet", "world" }, actions);
    EXPECT_EQ(handler_refusal.code, 2);
    EXPECT_TRUE(handler_refusal.err.empty());
    const QJsonObject handler_root = parseJson(handler_refusal.out);
    EXPECT_EQ(handler_root.value("status").toString(), QStringLiteral("invalid_arguments"));
    EXPECT_TRUE(handler_root.value("message").toString().contains(QStringLiteral("value refused by handler")));
    EXPECT_TRUE(handler_root.value("message").toString().contains(QStringLiteral("usage: greet <name:text>")));

    // A parse-time argument refusal keeps the parsed result format and prints the same document.
    const RunOutcome parse_refusal = runFrontEnd({ "--result-format", "json", "greet" }, actions);
    EXPECT_EQ(parse_refusal.code, 2);
    EXPECT_TRUE(parse_refusal.err.empty());
    const QJsonObject parse_root = parseJson(parse_refusal.out);
    EXPECT_EQ(parse_root.value("status").toString(), QStringLiteral("invalid_arguments"));
    EXPECT_TRUE(parse_root.value("message").toString().contains(QStringLiteral("usage: greet <name:text>")));

    const RunOutcome late_parse_refusal = runFrontEnd({ "greet", "--result-format", "json" }, actions);
    EXPECT_EQ(late_parse_refusal.code, 2);
    EXPECT_TRUE(late_parse_refusal.err.empty());
    const QJsonObject late_root = parseJson(late_parse_refusal.out);
    EXPECT_EQ(late_root.value("status").toString(), QStringLiteral("invalid_arguments"));
    EXPECT_TRUE(late_root.value("message").toString().contains(QStringLiteral("usage: greet <name:text>")))
        << "a refusal after a trailing --result-format answers the selected document";

    // Any refusal after `--result-format` was parsed keeps the one-document answer, including a process option the
    // standalone action cannot accept and a process-level token error before the action is resolved.
    const RunOutcome host_option_refusal =
      runFrontEnd({ "--result-format", "json", "--no-config", "greet", "world" }, actions);
    EXPECT_EQ(host_option_refusal.code, 2);
    EXPECT_TRUE(host_option_refusal.err.empty());
    const QJsonObject host_option_root = parseJson(host_option_refusal.out);
    EXPECT_EQ(host_option_root.value("status").toString(), QStringLiteral("invalid_arguments"));
    EXPECT_TRUE(host_option_root.value("message").toString().contains(QStringLiteral("takes no process option for the host")));

    const RunOutcome option_refusal = runFrontEnd({ "--result-format", "json", "--not-an-option" });
    EXPECT_EQ(option_refusal.code, 2);
    EXPECT_TRUE(option_refusal.err.empty());
    const QJsonObject option_root = parseJson(option_refusal.out);
    EXPECT_EQ(option_root.value("status").toString(), QStringLiteral("invalid_arguments"));
    EXPECT_TRUE(option_root.value("message").toString().contains(QStringLiteral("--not-an-option")));
}

TEST(CliFrontEndTest, ProductActionMachineHookFailureIsAFailedDocument)
{
    const CliProductAction report = valueAction();
    const CliProductAction actions[]{ report };

    CliProcessHooks hooks;
    hooks.prepare = [](const AppConfig&, const vn::appfw::CliInvocation&) { throw std::runtime_error("prepare failed"); };

    const RunOutcome outcome = runFrontEnd({ "--result-format", "json", "report" }, actions, hooks);
    EXPECT_EQ(outcome.code, 1);
    EXPECT_TRUE(outcome.err.empty()) << "a selected machine document answers the failure with the exit code";
    const QJsonObject root = parseJson(outcome.out);
    EXPECT_EQ(root.value("status").toString(), QStringLiteral("failed"));
    EXPECT_TRUE(root.value("message").toString().contains(QStringLiteral("prepare failed")));
}

TEST(CliFrontEndTest, ActionInvalidArgumentsGetsGeneratedUsage)
{
    const CliProductAction action = parameterizedAction();
    const CliProductAction actions[]{ action };

    const RunOutcome handler_refusal = runFrontEnd({ "greet", "world" }, actions);
    EXPECT_EQ(handler_refusal.code, 2);
    EXPECT_TRUE(handler_refusal.out.empty());
    EXPECT_NE(handler_refusal.err.find("value refused by handler"), std::string::npos);
    EXPECT_NE(handler_refusal.err.find("usage: greet <name:text>"), std::string::npos);

    int                   prepare_calls = 0;
    CliProcessHooks       hooks;
    hooks.prepare = [&prepare_calls](const AppConfig&, const vn::appfw::CliInvocation&) { ++prepare_calls; };
    const RunOutcome parse_refusal = runFrontEnd({ "greet" }, actions, hooks);
    EXPECT_EQ(parse_refusal.code, 2);
    EXPECT_EQ(prepare_calls, 0) << "a malformed action line stops before process services";
    EXPECT_NE(parse_refusal.err.find("usage: greet <name:text>"), std::string::npos);
}

TEST(CliFrontEndTest, InvalidActionResultIsReportedAsFailed)
{
    CliProductAction action;
    action.name    = u8"bad_result";
    action.summary = u8"Return an undeclared output";
    action.outputs = { CommandOutput{ String(u8"value"), CommandShape::leaf(CommandParameterKind::String) } };
    action.run     = [](const CliActionContext&, const CommandArguments&) {
        CliActionResult result(CommandStatus::Success);
        result.setOutput(u8"other", CommandValue(String(u8"x")));
        return result;
    };
    const CliProductAction actions[]{ action };

    const RunOutcome outcome = runFrontEnd({ "bad_result" }, actions);
    EXPECT_EQ(outcome.code, 1);
    EXPECT_TRUE(outcome.out.empty());
    EXPECT_NE(outcome.err.find("action result is invalid"), std::string::npos);
    EXPECT_NE(outcome.err.find("not declared"), std::string::npos);
}

TEST(CliFrontEndTest, ActionContextExposesStopTokenAndProgress)
{
    bool checked = false;
    CliProductAction action;
    action.name    = u8"context";
    action.summary = u8"Inspect the action context";
    action.run     = [&checked](const CliActionContext& context, const CommandArguments&) {
        EXPECT_FALSE(context.isCancelled());
        EXPECT_FALSE(context.stop_token.stop_requested());
        EXPECT_TRUE(context.progress.isObserved());
        EXPECT_EQ(context.program, String(u8"prog"));
        checked = true;
        return CliActionResult(CommandStatus::Success);
    };
    const CliProductAction actions[]{ action };

    const RunOutcome outcome = runFrontEnd({ "context" }, actions);
    EXPECT_EQ(outcome.code, 0) << outcome.err;
    EXPECT_TRUE(checked);
}

TEST(CliFrontEndTest, InvalidActionTableIsASetupFailure)
{
    CliProductAction invalid;
    invalid.name = u8"missing_summary";
    invalid.run  = [](const CliActionContext&, const CommandArguments&) { return CliActionResult{}; };
    const CliProductAction actions[]{ invalid };

    int             prepare_calls = 0;
    CliProcessHooks hooks;
    hooks.prepare = [&prepare_calls](const AppConfig&, const vn::appfw::CliInvocation&) { ++prepare_calls; };

    const RunOutcome version = runFrontEnd({ "version" }, actions, hooks);
    EXPECT_EQ(version.code, 1) << "a malformed action table is a front-end defect, not a usage error";
    EXPECT_TRUE(version.out.empty());
    EXPECT_NE(version.err.find("invalid action table"), std::string::npos);
    EXPECT_NE(version.err.find("needs a summary"), std::string::npos);
    EXPECT_EQ(prepare_calls, 0);
}

#if !defined(_WIN32)
TEST(CliFrontEndTest, SignalSourceCarriesEveryRequestThroughThePipe)
{
    vn::appfw::CliSignalSource source;
    ASSERT_TRUE(source.isInstalled());

    int signal = 0;
    EXPECT_EQ(source.takePending(signal), 0);
    EXPECT_EQ(signal, 0);

    // Two requests before the consumer drains them are two records, and the last signal is the one kept.
    std::raise(SIGINT);
    std::raise(SIGTERM);
    EXPECT_EQ(source.takePending(signal), 2);
    EXPECT_EQ(signal, SIGTERM);

    // A wakeup without a request leaves the pending count at zero.
    source.wake();
    EXPECT_EQ(source.takePending(signal), 0);
    EXPECT_EQ(signal, 0);
}

TEST(CliFrontEndTest, ProductActionObservesSigint)
{
    CliProductAction action;
    action.name    = u8"interrupt";
    action.summary = u8"Wait until stopped";
    action.run     = [](const CliActionContext& context, const CommandArguments&) {
        std::thread signaler([] {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            std::raise(SIGINT);
        });
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (!context.isCancelled() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        signaler.join();
        return context.isCancelled()
                 ? CliActionResult(CommandStatus::Cancelled, String(u8"saw the stop token"))
                 : CliActionResult(CommandStatus::Failed, String(u8"stop token was never set"));
    };
    const CliProductAction actions[]{ action };

    const RunOutcome outcome = runFrontEnd({ "interrupt" }, actions);
    EXPECT_EQ(outcome.code, 130) << outcome.err;
    EXPECT_NE(outcome.err.find("saw the stop token"), std::string::npos);
}
#endif

TEST(CliFrontEndTest, ActionProgressIsReportedOnStderr)
{
    CliProductAction action;
    action.name    = u8"progressive";
    action.summary = u8"Report progress";
    action.run     = [](const CliActionContext& context, const CommandArguments&) {
        auto scope = context.progress.scope(u8"working", 10.0);
        for (int step = 0; step < 10; ++step) {
            scope.next(1.0);
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
        }
        return CliActionResult(CommandStatus::Success);
    };
    const CliProductAction actions[]{ action };

    const RunOutcome outcome = runFrontEnd({ "progressive" }, actions);
    EXPECT_EQ(outcome.code, 0) << outcome.err;
    EXPECT_TRUE(outcome.out.empty());
    EXPECT_FALSE(outcome.err.empty()) << "the framework reports pre-host action progress on stderr";
    EXPECT_NE(outcome.err.find("Progress"), std::string::npos);

    // The process-wide log option reaches a pre-host action and mutes its progress lines.
    const RunOutcome quiet = runFrontEnd({ "--quiet", "progressive" }, actions);
    EXPECT_EQ(quiet.code, 0) << quiet.err;
    EXPECT_TRUE(quiet.out.empty());
    EXPECT_TRUE(quiet.err.empty()) << "--quiet mutes the framework's pre-host progress lines";

    // A machine result document is the run's one answer, so progress lines are suppressed like in the host's
    // document mode.
    const RunOutcome machine = runFrontEnd({ "--result-format", "json", "progressive" }, actions);
    EXPECT_EQ(machine.code, 0) << machine.err;
    EXPECT_TRUE(machine.err.empty()) << "a result document leaves stderr free of progress lines";
    EXPECT_EQ(parseJson(machine.out).value("status").toString(), QStringLiteral("success"));
}

TEST(CliFrontEndTest, ProductActionAcceptsProcessLogOptionBeforeItsName)
{
    int prepare_calls = 0;
    CliProcessHooks hooks;
    hooks.prepare = [&prepare_calls](const AppConfig&, const vn::appfw::CliInvocation&) { ++prepare_calls; };

    bool ran = false;
    CliProductAction action;
    action.name    = u8"logged";
    action.summary = u8"Run with a log option";
    action.run     = [&ran](const CliActionContext&, const CommandArguments&) {
        ran = true;
        return CliActionResult(CommandStatus::Success);
    };
    const CliProductAction actions[]{ action };

    const RunOutcome outcome = runFrontEnd({ "--verbose", "logged" }, actions, hooks);
    EXPECT_EQ(outcome.code, 0) << outcome.err;
    EXPECT_TRUE(ran);
    EXPECT_EQ(prepare_calls, 1);
}
