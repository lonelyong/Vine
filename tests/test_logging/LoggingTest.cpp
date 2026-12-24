#include <gtest/gtest.h>

#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>

#include <vine/logging/Log.hpp>
#include <vine/logging/LogLevel.hpp>
#include <vine/logging/LogSink.hpp>
#include <vine/logging/Logger.hpp>

using vn::logging::defaultLogger;
using vn::logging::flushDefault;
using vn::logging::initDefault;
using vn::logging::levelName;
using vn::logging::LogConfig;
using vn::logging::Logger;
using vn::logging::LogLevel;
using vn::logging::LogSink;
using vn::logging::parseLevel;

namespace
{

TEST(LogLevelTest, LevelNameIsLowerCase)
{
    EXPECT_EQ(levelName(LogLevel::Trace), "trace");
    EXPECT_EQ(levelName(LogLevel::Debug), "debug");
    EXPECT_EQ(levelName(LogLevel::Info), "info");
    EXPECT_EQ(levelName(LogLevel::Warn), "warn");
    EXPECT_EQ(levelName(LogLevel::Error), "error");
    EXPECT_EQ(levelName(LogLevel::Critical), "critical");
    EXPECT_EQ(levelName(LogLevel::Off), "off");
}

TEST(LogLevelTest, ParseLevelIsCaseInsensitive)
{
    EXPECT_EQ(parseLevel("trace"), LogLevel::Trace);
    EXPECT_EQ(parseLevel("DEBUG"), LogLevel::Debug);
    EXPECT_EQ(parseLevel("Info"), LogLevel::Info);
    EXPECT_EQ(parseLevel("wArN"), LogLevel::Warn);
    EXPECT_EQ(parseLevel("ERROR"), LogLevel::Error);
    EXPECT_EQ(parseLevel("critical"), LogLevel::Critical);
    EXPECT_EQ(parseLevel("off"), LogLevel::Off);
}

TEST(LogLevelTest, ParseLevelUnknownMapsToInfo)
{
    EXPECT_EQ(parseLevel("verbose"), LogLevel::Info);
    EXPECT_EQ(parseLevel(""), LogLevel::Info);
}

struct Capture {
    LogLevel    level{ LogLevel::Off };
    std::string line;
};

TEST(LoggerTest, NameAndLevel)
{
    Logger logger("unit", LogLevel::Warn);
    EXPECT_EQ(logger.name(), "unit");
    EXPECT_EQ(logger.level(), LogLevel::Warn);
}

TEST(LoggerTest, SetLevelRoundTrips)
{
    Logger logger("unit");
    logger.setLevel(LogLevel::Error);
    EXPECT_EQ(logger.level(), LogLevel::Error);
}

TEST(LoggerTest, IsEnabledReflectsLevel)
{
    Logger logger("unit", LogLevel::Warn);
    EXPECT_TRUE(logger.isEnabled(LogLevel::Warn));
    EXPECT_TRUE(logger.isEnabled(LogLevel::Error));
    EXPECT_FALSE(logger.isEnabled(LogLevel::Info));
    EXPECT_FALSE(logger.isEnabled(LogLevel::Debug));
    EXPECT_FALSE(logger.isEnabled(LogLevel::Off));
}

TEST(LoggerTest, LevelIsTheMostVerboseDestinationThreshold)
{
    auto   sink_error = LogSink::function([](LogLevel, const std::string&) {});
    auto   sink_debug = LogSink::function([](LogLevel, const std::string&) {});
    Logger logger("unit", LogLevel::Info, { sink_error, sink_debug }, "%v");

    sink_error.setLevel(LogLevel::Error);
    sink_debug.setLevel(LogLevel::Debug);

    EXPECT_EQ(logger.level(), LogLevel::Debug);
    EXPECT_TRUE(logger.isEnabled(LogLevel::Debug));
    EXPECT_TRUE(logger.isEnabled(LogLevel::Error));
    EXPECT_FALSE(logger.isEnabled(LogLevel::Trace));
}

TEST(LoggerTest, EmptySinkListReportsOff)
{
    Logger logger("unit", LogLevel::Info, {}, "%v");
    EXPECT_EQ(logger.level(), LogLevel::Off);
    EXPECT_FALSE(logger.isEnabled(LogLevel::Critical));
}

TEST(LoggerTest, AddedSinkInheritsDefaultLevel)
{
    std::string seen;
    Logger      logger("unit", LogLevel::Info, {}, "%v");
    auto        sink = LogSink::function([&seen](LogLevel, const std::string& line) { seen = line; });
    logger.addSink(sink);

    EXPECT_EQ(sink.level(), LogLevel::Info);
    logger.debug(VN_HERE, "hidden");
    EXPECT_TRUE(seen.empty());
    logger.info(VN_HERE, "visible");
    EXPECT_EQ(seen, "visible");
}

TEST(LoggerTest, SetLevelResetsEveryDestination)
{
    auto   sink_error = LogSink::function([](LogLevel, const std::string&) {});
    auto   sink_debug = LogSink::function([](LogLevel, const std::string&) {});
    Logger logger("unit", LogLevel::Info, { sink_error, sink_debug }, "%v");
    sink_error.setLevel(LogLevel::Error);
    sink_debug.setLevel(LogLevel::Debug);

    logger.setLevel(LogLevel::Warn);

    EXPECT_EQ(logger.level(), LogLevel::Warn);
    EXPECT_EQ(sink_error.level(), LogLevel::Warn);
    EXPECT_EQ(sink_debug.level(), LogLevel::Warn);
}

TEST(LoggerTest, DefaultLoggerProducesNoOutput)
{
    Logger logger;
    EXPECT_EQ(logger.name(), "");
    EXPECT_NO_THROW(logger.info(VN_HERE, "hello"));
}

TEST(LoggerTest, LogSendsFormattedMessageToSink)
{
    Capture capture;
    auto    sink = LogSink::function([&capture](LogLevel level, const std::string& line) {
        capture.level = level;
        capture.line  = line;
    });
    Logger  logger("unit", LogLevel::Trace, { sink }, "%v");
    logger.error(VN_HERE, "boom {}", 42);
    EXPECT_EQ(capture.level, LogLevel::Error);
    EXPECT_EQ(capture.line, "boom 42");
}

TEST(LoggerTest, LevelFilteringSuppressesBelowThreshold)
{
    Capture capture;
    auto    sink = LogSink::function([&capture](LogLevel, const std::string& line) { capture.line = line; });
    Logger  logger("unit", LogLevel::Error, { sink }, "%v");
    logger.warn(VN_HERE, "should not appear");
    EXPECT_TRUE(capture.line.empty());
    logger.error(VN_HERE, "appears");
    EXPECT_EQ(capture.line, "appears");
}

TEST(LoggerTest, VariadicLevelMethodsForwardMessage)
{
    Capture capture;
    auto    sink = LogSink::function([&capture](LogLevel level, const std::string& line) {
        capture.level = level;
        capture.line  = line;
    });
    Logger  logger("unit", LogLevel::Trace, { sink }, "%v");

    logger.trace(VN_HERE, "t {}", 1);
    EXPECT_EQ(capture.level, LogLevel::Trace);
    EXPECT_EQ(capture.line, "t 1");

    logger.debug(VN_HERE, "d {}", 2);
    EXPECT_EQ(capture.level, LogLevel::Debug);

    logger.info(VN_HERE, "i {}", 3);
    EXPECT_EQ(capture.level, LogLevel::Info);

    logger.warn(VN_HERE, "w {}", 4);
    EXPECT_EQ(capture.level, LogLevel::Warn);

    logger.error(VN_HERE, "e {}", 5);
    EXPECT_EQ(capture.level, LogLevel::Error);

    logger.critical(VN_HERE, "c {}", 6);
    EXPECT_EQ(capture.level, LogLevel::Critical);
}

TEST(LoggerTest, LogWithExplicitLevelAndMessage)
{
    Capture capture;
    auto    sink = LogSink::function([&capture](LogLevel level, const std::string& line) {
        capture.level = level;
        capture.line  = line;
    });
    Logger  logger("unit", LogLevel::Trace, { sink }, "%v");
    logger.log(LogLevel::Warn, "raw message");
    EXPECT_EQ(capture.level, LogLevel::Warn);
    EXPECT_EQ(capture.line, "raw message");
}

TEST(LoggerTest, PatternControlsFormatting)
{
    Capture capture;
    auto    sink = LogSink::function([&capture](LogLevel, const std::string& line) { capture.line = line; });
    Logger  logger("unit", LogLevel::Info, { sink }, "[%n] %v");
    logger.info(VN_HERE, "hello");
    EXPECT_EQ(capture.line, "[unit] hello");
}

TEST(LoggerTest, SetPatternChangesOutput)
{
    Capture capture;
    auto    sink = LogSink::function([&capture](LogLevel, const std::string& line) { capture.line = line; });
    Logger  logger("unit", LogLevel::Info, { sink }, "%v");
    logger.setPattern("%n:%v");
    logger.info(VN_HERE, "msg");
    EXPECT_EQ(capture.line, "unit:msg");
}

TEST(LoggerTest, FlushDoesNotThrow)
{
    Logger logger("unit", LogLevel::Info);
    EXPECT_NO_THROW(logger.flush());
}

TEST(LogSinkTest, EmptyHandleAnswersOff)
{
    LogSink sink;
    EXPECT_EQ(sink.level(), LogLevel::Off);
    EXPECT_NO_THROW(sink.setLevel(LogLevel::Trace));
    EXPECT_EQ(sink.level(), LogLevel::Off);
}

TEST(LogSinkTest, SinkThresholdFiltersOnlyThatSink)
{
    std::string error_seen;
    std::string debug_seen;
    auto        error_sink = LogSink::function([&error_seen](LogLevel, const std::string& line) { error_seen = line; });
    auto        debug_sink = LogSink::function([&debug_seen](LogLevel, const std::string& line) { debug_seen = line; });
    Logger      logger("unit", LogLevel::Trace, { error_sink, debug_sink }, "%v");
    error_sink.setLevel(LogLevel::Error);
    debug_sink.setLevel(LogLevel::Debug);

    logger.info(VN_HERE, "info line");
    EXPECT_TRUE(error_seen.empty());
    EXPECT_EQ(debug_seen, "info line");

    logger.error(VN_HERE, "error line");
    EXPECT_EQ(error_seen, "error line");
    EXPECT_EQ(debug_seen, "error line");
}

TEST(LogSinkTest, OffSinkIsSilentWhileAnotherLogs)
{
    std::string off_seen;
    std::string info_seen;
    auto        off_sink  = LogSink::function([&off_seen](LogLevel, const std::string& line) { off_seen = line; });
    auto        info_sink = LogSink::function([&info_seen](LogLevel, const std::string& line) { info_seen = line; });
    Logger      logger("unit", LogLevel::Info, { off_sink, info_sink }, "%v");
    off_sink.setLevel(LogLevel::Off);

    logger.info(VN_HERE, "only info sink");

    EXPECT_TRUE(off_seen.empty());
    EXPECT_EQ(info_seen, "only info sink");
    EXPECT_EQ(off_sink.level(), LogLevel::Off);
    EXPECT_EQ(logger.level(), LogLevel::Info);
}

TEST(LogSinkTest, StreamSinkWritesToStream)
{
    std::ostringstream out;
    auto               sink = LogSink::stream(out);
    Logger             logger("unit", LogLevel::Info, { sink }, "%v");
    logger.info(VN_HERE, "to stream");

    // spdlog appends the platform EOL (\r\n on Windows, \n elsewhere), so
    // compare the payload ignoring the trailing line terminator.
    std::string line = out.str();
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
        line.pop_back();
    }
    EXPECT_EQ(line, "to stream");
}

TEST(LogSinkTest, FileSinkWritesToFile)
{
    const auto path = std::filesystem::temp_directory_path() / "vn_test_log.txt";
    std::filesystem::remove(path);

    // Scope the logger/sink so the file handle is released before removal;
    // Windows cannot delete a file that is still open.
    {
        auto   sink = LogSink::file(path);
        Logger logger("unit", LogLevel::Info, { sink }, "%v");
        logger.info(VN_HERE, "file line");
        logger.flush();
    }

    std::ifstream in(path);
    ASSERT_TRUE(in.good());
    std::string line;
    std::getline(in, line);
    EXPECT_EQ(line, "file line");
    in.close();

    std::filesystem::remove(path);
}

TEST(LogSinkTest, DailyFileSinkWritesToDatedFile)
{
    const auto base = std::filesystem::temp_directory_path() / "vn_test_daily.log";

    // The sink inserts the local date before the extension:
    // base "vn_test_daily.log" -> "vn_test_daily_YYYY-MM-DD.log".
    const auto         now = std::time(nullptr);
    const auto         tm  = *std::localtime(&now);
    std::ostringstream name;
    name << "vn_test_daily_" << std::put_time(&tm, "%Y-%m-%d") << ".log";
    const auto path = std::filesystem::temp_directory_path() / name.str();
    std::filesystem::remove(path);

    // Scope the logger/sink so the file handle is released before removal;
    // Windows cannot delete a file that is still open.
    {
        auto   sink = LogSink::dailyFile(base);
        Logger logger("unit", LogLevel::Info, { sink }, "%v");
        logger.info(VN_HERE, "daily line");
        logger.flush();
    }

    std::ifstream in(path);
    ASSERT_TRUE(in.good());
    std::string line;
    std::getline(in, line);
    EXPECT_EQ(line, "daily line");
    in.close();

    std::filesystem::remove(path);
}

TEST(LogTest, DefaultLoggerHasVineName)
{
    EXPECT_EQ(defaultLogger().name(), "vine");
}

TEST(LogTest, InitDefaultGuaranteesConsoleSink)
{
    initDefault(); // empty config -> a console sink is added
    EXPECT_NO_THROW(VN_LOGI("default console log"));
    EXPECT_EQ(defaultLogger().name(), "vine");
}

TEST(LogTest, InitWithFunctionSinkCapturesMacro)
{
    std::string line;
    auto        sink = LogSink::function([&line](LogLevel, const std::string& l) { line = l; });
    initDefault(LogConfig{ .level = LogLevel::Info, .pattern = "%v", .sinks = { sink } });
    VN_LOGI("hello {} from macro", 42);
    EXPECT_EQ(line, "hello 42 from macro");
}

TEST(LogTest, SetLevelControlsDefaultLogger)
{
    std::string line;
    auto        sink = LogSink::function([&line](LogLevel, const std::string& l) { line = l; });
    initDefault(LogConfig{ .level = LogLevel::Error, .pattern = "%v", .sinks = { sink } });
    VN_LOGI("suppressed");
    EXPECT_TRUE(line.empty());
    VN_LOGE("visible");
    EXPECT_EQ(line, "visible");
}

TEST(LogTest, InitWithFileSinkWritesToFile)
{
    const auto path = std::filesystem::temp_directory_path() / "vn_test_log_sink.txt";
    std::filesystem::remove(path);

    initDefault(LogConfig{ .pattern = "%v", .sinks = { LogSink::file(path) } });
    VN_LOGI("config file line");
    flushDefault();
    initDefault(); // reset default logger, releasing the file sink handle

    std::ifstream in(path);
    ASSERT_TRUE(in.good());
    std::string line;
    std::getline(in, line);
    EXPECT_EQ(line, "config file line");
    in.close();

    std::filesystem::remove(path);
}

// 日志路径的异常安全契约：宏、级别函数、log() 与 defaultLogger() 都不抛。
// 这几个 static_assert 让契约在编译期守住：一旦有人把 noexcept 去掉，这里先编译失败。
static_assert(noexcept(defaultLogger()));
static_assert(noexcept(std::declval<Logger&>().log(LogLevel::Info, std::string{})));
static_assert(noexcept(std::declval<Logger&>().info(VN_HERE, "{}", 1)));
static_assert(noexcept(std::declval<Logger&>().error(VN_HERE, "{}", 1)));
static_assert(noexcept(VN_LOGE("{}", 1)));

// The level methods require the location as an argument. A member call cannot see its caller, so an overload taking
// only a format string would record Logger.hpp instead of the call site; that overload is gone on purpose.
template <typename Log>
concept LogsWithoutLocation = requires(Log& logger) { logger.info("no location"); };

template <typename Log>
concept LogsWithLocation = requires(Log& logger, const std::source_location& loc) { logger.info(loc, "located {}", 1); };

static_assert(!LogsWithoutLocation<Logger>);
static_assert(LogsWithLocation<Logger>);

// sink 抛出非 std::exception 时 spdlog 会重新抛出（它只对 std::exception 走错误处理器）。
// 这种情况必须被日志层吞掉：否则在 catch 块/析构路径上调日志就会 terminate。
TEST(LoggerTest, SinkThrowingNonStandardExceptionDoesNotPropagate)
{
    Logger logger("throwing", LogLevel::Info, { LogSink::function([](LogLevel, const std::string&) { throw 42; }) }, "%v");

    EXPECT_NO_THROW(logger.info(VN_HERE, "a sink that throws an int"));
    EXPECT_NO_THROW(logger.log(LogLevel::Error, "a sink that throws an int"));
    EXPECT_NO_THROW(logger.warn(VN_HERE, "a sink that throws an int"));
}

// 格式化失败（参数与格式串不匹配）也不得抛。
TEST(LoggerTest, FormatMismatchDoesNotPropagate)
{
    std::string seen;
    Logger      logger("mismatch", LogLevel::Info, { LogSink::function([&seen](LogLevel, const std::string& line) { seen = line; }) }, "%v");

    EXPECT_NO_THROW(logger.info(VN_HERE, "{} {}", 1)); // 少一个参数 ⇒ std::format_error
    logger.info(VN_HERE, "ok {}", 7);
    EXPECT_EQ(seen, "ok 7");
}

// The record carries the location the caller passed. This is what VN_HERE exists for: current() evaluated inside
// Logger would name Logger.hpp, which is why the location is a parameter rather than something the call infers.
TEST(LoggerTest, RecordCarriesTheGivenLocation)
{
    std::string seen;
    auto        sink = LogSink::function([&seen](LogLevel, const std::string& line) { seen = line; });
    Logger      logger("unit", LogLevel::Info, { sink }, "%@");

    const auto here = std::source_location::current();
    logger.info(here, "located");

    EXPECT_EQ(seen, std::string(here.file_name()) + ":" + std::to_string(here.line()));
}

// The macro is what makes "the caller" true: it evaluates VN_HERE in its own expansion, so the recorded line is the
// call, not the header the call went through.
TEST(LogTest, MacroRecordsTheCallSite)
{
    std::string seen;
    initDefault(LogConfig{ .pattern = "%#", .sinks = { LogSink::function([&seen](LogLevel, const std::string& line) { seen = line; }) } });

    const int call_line = __LINE__ + 1;
    VN_LOGI("call site");

    EXPECT_EQ(seen, std::to_string(call_line));
    initDefault(); // restore the console default the other tests expect
}

} // namespace
