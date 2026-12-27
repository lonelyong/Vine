// HeadlessBootTest.cpp
//
// 无头宿主（一个窗口都不建）也要报告自己的启动，而且报告的是同一份东西：启动期"在做什么、做到哪了"由框架上报，
// 呈现者是恰好谁在听——启动框、状态栏进度条、无头时的控制台（ConsoleUserIO 挂的 ConsoleProgressReporter）。
// 也就是说**启动框只是呈现方式之一，不是上报的前提**：以前上报口是在 GuiApplication 建启动框时顺手建的，
// 于是"没开启动框"和"没有窗口"这两种宿主的启动期都是一片沉默，尽管控制台呈现器一直挂在 ProgressHost 上等着。
//
// 现在上报口与插件加载都属于**启动阶段**，而且整个启动阶段跑在**循环里**（run() 先起循环，再推一个启动步）：
// 启动步走三拍——startupStart()（建上报口、上屏并等首帧）、startup()（插件在宿主的活之前加载）、
// startupEnd()（收上报口）；构造本身两样都不做 —— 这条同样是契约：从不跑启动的进程（测试、工具）不该因为
// "构造过应用"就多出一个活的前台上报口（isBusy() 会因此为真，顶层命令全被拒），也不该顺手扫一遍插件目录。
// "跑在循环里"不是风格问题：窗口系统那一半（X11 的 expose）只能由循环派发，而启动工作要能 postToMain、
// 能用 exit() 提前收场（循环没起来时 exit() 什么也不做）。用例把这几头都钉住。
//
// 宿主的启动工作由宿主自己丢到别的线程上（`vn::async::run`，见用例里的 WorkingHostApplication；框架的插件加载仍在
// 主线程：插件在 load() 里建窗口与视图）：因此这个用例还钉两条——工作不在主线程上、以及工作跑着的时候主线程**仍在
// 派发事件**（定时器一直在跳）。旧形状里工作是同步跑在主线程上的，那两秒的"消息不更新"就是它。
//
// See .ai/design/appfw-startup-phases.md（三拍与工作线程）、.ai/design/appfw-startup-splash.md、
// .ai/design/appfw-progress.md。

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QMetaObject>
#include <QStandardPaths>
#include <QTimer>

#include <vine/async/Sleep.hpp>
#include <vine/async/ThreadPoolScheduler.hpp>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/ConfigManager.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/EventBus.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/PluginManager.hpp>
#include <vine/appfw/StartupProgress.hpp>
#include <vine/appfw/UserIO.hpp>

#include <vine/Exception.hpp>

#include <vine/Signal.hpp>

#include <vine/logging/Log.hpp>
#include <vine/logging/LogSink.hpp>

namespace
{

/**
 * @brief 造一个**新的**空暂存目录：每个用例都要有自己的插件目录，不能复用。
 *
 * 插件库是进程生命期的（DynamicLibraryLoader 故意不卸载它们，见它的析构），所以一个库被加载过之后，
 * Windows 就再不许删或替换那个文件了——复用同一个路径会让下一个用例的拷贝拿到 sharing violation
 * （`The process cannot access the file because it is being used by another process`）。每次换个名字，
 * 每个目录只写一次；旧目录留在 temp 里（库还映射着，删不掉）。
 *
 * @param stem Directory name stem, suffixed with a per-call counter.
 * @return The freshly created, empty directory.
 */
std::filesystem::path freshPluginDirectory(const std::string& stem)
{
    static std::atomic<unsigned> dir_counter{ 0 };

    const std::filesystem::path dir = std::filesystem::temp_directory_path() / (stem + "_" + std::to_string(dir_counter.fetch_add(1)));

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    EXPECT_FALSE(ec) << "临时插件目录 '" << dir.string() << "' 建不出来: " << ec.message();
    return dir;
}

/**
 * @brief 把夹具插件摆进一个空目录，返回那个目录：`loadAll()` 只会扫到它。
 *
 * @return The directory holding nothing but the fixture plugin.
 */
std::filesystem::path bootPluginDirectory()
{
    const std::filesystem::path fixture = VN_HEADLESS_BOOT_PLUGIN;
    const std::filesystem::path dir     = freshPluginDirectory("vn_test_appfw_plugins");

    std::error_code ec;
    std::filesystem::copy_file(fixture, dir / ("headless_boot" + fixture.extension().string()), std::filesystem::copy_options::overwrite_existing, ec);
    EXPECT_FALSE(ec) << "夹具插件没拷进 '" << dir.string() << "': " << ec.message();
    return dir;
}

/**
 * @brief 把"构造就抛"的夹具插件摆进一个空目录，返回它：作为自带插件目录时，它是应用自己交付却起不来的插件。
 *
 * @return The directory holding nothing but the throwing fixture.
 */
std::filesystem::path failingBuiltInPluginDirectory()
{
    const std::filesystem::path fixture = VN_THROWING_PLUGIN;
    const std::filesystem::path dir     = freshPluginDirectory("vn_test_appfw_builtin_failure");

    std::error_code ec;
    std::filesystem::copy_file(fixture,
                               dir / ("i18n_throwing" + fixture.extension().string()),
                               std::filesystem::copy_options::overwrite_existing,
                               ec);
    EXPECT_FALSE(ec) << "夹具插件没拷进 '" << dir.string() << "': " << ec.message();
    return dir;
}

/**
 * @brief 自带目录：一个完好的夹具 + 一个声明了缺失依赖的夹具。
 *
 * 用来钉住"必选插件在依赖计划阶段就注定加载不了"：计划阶段即报错，同目录里完好的夹具也不实例化。
 *
 * @return The directory holding the good fixture and the orphan fixture.
 */
std::filesystem::path orphanBuiltInPluginDirectory()
{
    const std::filesystem::path dir = freshPluginDirectory("vn_test_appfw_orphan");

    std::error_code ec;
    for (const std::filesystem::path fixture :
         { std::filesystem::path(VN_HEADLESS_BOOT_PLUGIN), std::filesystem::path(VN_ORPHAN_PLUGIN) }) {
        std::filesystem::copy_file(fixture, dir / fixture.filename(), std::filesystem::copy_options::overwrite_existing, ec);
    }
    EXPECT_FALSE(ec) << "夹具插件没拷进 '" << dir.string() << "': " << ec.message();
    return dir;
}

/**
 * @brief 把两份夹具插件（**同一个 uuid**、两个名字）摆进一个空目录，返回那个目录。
 *
 * @return The directory holding the two fixtures that claim one identity.
 */
std::filesystem::path twinPluginDirectory()
{
    const std::filesystem::path dir = freshPluginDirectory("vn_test_appfw_twins");

    std::error_code ec;
    for (const char* const fixture : { VN_HEADLESS_BOOT_PLUGIN, VN_TWIN_IDENTITY_PLUGIN }) {
        const std::filesystem::path library = fixture;
        std::filesystem::copy_file(library, dir / library.filename(), std::filesystem::copy_options::overwrite_existing, ec);
    }
    EXPECT_FALSE(ec) << "夹具插件没拷进 '" << dir.string() << "': " << ec.message();
    return dir;
}

/**
 * @brief 抓住 logger 上的 warning 行。
 *
 * 行容器由 sink 的 lambda 持有（shared_ptr），所以用例结束后 sink 再被调用也不会悬垂。
 */
struct WarningCapture {
    std::shared_ptr<std::vector<std::string>> lines = std::make_shared<std::vector<std::string>>();

    /**
     * @brief Reports whether one captured warning contains @p text.
     *
     * @param text Substring to look for.
     * @return true when some captured line contains it.
     */
    bool contains(const std::string& text) const
    {
        return std::any_of(lines->begin(), lines->end(), [&text](const std::string& line) { return line.find(text) != std::string::npos; });
    }
};

/**
 * @brief Attaches a warning capture to the logger the VN_LOG* macros write to.
 *
 * @return The capture, to assert on.
 */
WarningCapture captureWarnings()
{
    WarningCapture capture;
    vn::logging::defaultLogger().addSink(vn::logging::LogSink::function([lines = capture.lines](vn::logging::LogLevel level, const std::string& line) {
        if (level == vn::logging::LogLevel::Warn) {
            lines->push_back(line);
        }
    }));
    return capture;
}

/**
 * @brief 有自己启动工作的无头宿主：第二拍先让框架把插件加载完（`co_await Application::startup()`），再把重活丢到线程池上 并等它——框架不再替宿主拥有线程（`run(work)` 那个重载已删），宿主的写法就是这一条：`vn::async::run()` 把同步的
 *   重活送到别的线程，`co_await` 它挂起这一拍，主循环因此一直是自由的。
 */
class WorkingHostApplication : public vn::appfw::Application {
  public:
    using Application::Application;

    /// 收尾是 protected（只有 `run()` 那条路径调它）：用例要能直接调，才能量"线程/时机不对会怎样"。
    using Application::shutdown;

    /**
     * @brief 第二拍：框架的插件加载照旧先来，然后是宿主的活。
     */
    vn::async::Task<void> startup() override
    {
        co_await Application::startup();
        if (work) {
            co_await vn::async::run(std::move(work));
        }
    }

    /// 宿主的启动工作：在池里的一条工作线程上跑（这里就是测试要观察的那一段）。
    std::function<void()> work;
};

/**
 * @brief A command that hops to the worker pool and needs the application thread to finish.
 *
 * @details
 * - Its last step is a posted `resumeOnMainThread()`, so a shutdown that blocks the application thread without
 *   delivering its queue strands the run: the chain cannot reach `report()` and the drain times out.
 */
class WorkerHopResumeCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    inline static std::atomic<bool> s_worker_done{ false };
    inline static std::atomic<bool> s_resumed_on_main{ false };

    vn::String name() const override
    {
        return u8"worker_hop_resume";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::LongRunning;
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override
    {
        co_await vn::async::run([] { s_worker_done.store(true, std::memory_order_release); });
        co_await vn::appfw::MainThreadDispatcher::resumeOnMainThread();
        s_resumed_on_main.store(vn::appfw::MainThreadDispatcher::isMainThread(), std::memory_order_release);
        co_return vn::appfw::CommandResult(context != nullptr && context->isCancelled()
                                              ? vn::appfw::CommandStatus::Cancelled
                                              : vn::appfw::CommandStatus::Success);
    }
};

VN_OBJECT_META_IMPL(WorkerHopResumeCommand, vn::appfw::Command)

/**
 * @brief A command that ignores its stop token and keeps the drain bound occupied.
 *
 * @details
 * - It sleeps past the bound on the timer service without observing cancellation, so a shutdown drain
 *   that keeps its bound returns false while this chain still runs; the drain's pump must not turn
 *   that bounded wait into an unbounded one.
 */
class StopIgnoringSleepCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    vn::String name() const override
    {
        return u8"stop_ignoring_sleep";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext*) override
    {
        co_await vn::async::sleepFor(std::chrono::milliseconds(600));
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }
};

VN_OBJECT_META_IMPL(StopIgnoringSleepCommand, vn::appfw::Command)

/**
 * @brief A command whose factory can be observed, proving a drain refusal happens before instantiation.
 */
class FactoryProbeCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    inline static std::atomic<int> s_constructions{ 0 };

    FactoryProbeCommand()
    {
        s_constructions.fetch_add(1, std::memory_order_relaxed);
    }

    vn::String name() const override
    {
        return u8"factory_probe";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext*) override
    {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }
};

VN_OBJECT_META_IMPL(FactoryProbeCommand, vn::appfw::Command)

/**
 * @brief A LongRunning command whose gate announcement is held open, exposing the admitted-but-not-entered window.
 */
class GateHeldLongRunningCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    inline static std::atomic<bool> s_ran{ false };

    vn::String name() const override
    {
        return u8"gate_held_long_running";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::LongRunning;
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override
    {
        s_ran.store(true, std::memory_order_release);
        co_return vn::appfw::CommandResult(context != nullptr && context->isCancelled()
                                              ? vn::appfw::CommandStatus::Cancelled
                                              : vn::appfw::CommandStatus::Success);
    }
};

VN_OBJECT_META_IMPL(GateHeldLongRunningCommand, vn::appfw::Command)

/**
 * @brief 记录第三拍与失败呈现（`startupFailed()`）的无头宿主。
 *
 * `startupFailed()` 是宿主可覆写的呈现钩子：默认什么也不做（失败已经记进日志）；`GuiApplication` 用它弹错误框。
 * 这里记下它收到的原因，钉住"失败原因确实交到了宿主手里"。
 */
class ObservingHostApplication : public vn::appfw::Application {
  public:
    using Application::Application;

    /// 第三拍（startupEnd()）是否跑过。
    bool startup_end_ran{ false };

    /// 失败呈现钩子是否被调用，以及它收到的原因。
    bool        startup_failed_called{ false };
    vn::String  failure_reason;

    /// 让 `started()` 结束主循环（成功启动的用例用它让 run() 返回）。
    bool exit_when_serving{ false };

    /// 在服务拍（shutdown 卸载插件之前）读到的自带插件装载状态。
    bool builtin_plugin_loaded{ false };

    /// 启动失败呈现时（shutdown 卸载插件之前）读到的自带插件装载状态：计划阶段就失败时它必须仍为 false。
    bool builtin_plugin_loaded_at_failure{ false };

    vn::async::Task<void> startupEnd() override
    {
        startup_end_ran = true;
        co_await Application::startupEnd();
    }

    vn::async::Task<void> started() override
    {
        builtin_plugin_loaded = pluginManager()->isLoaded(u8"headless_boot_plugin");
        if (exit_when_serving) {
            exit(0);
        }
        co_return;
    }

    void startupFailed(const vn::String& reason) override
    {
        startup_failed_called            = true;
        failure_reason                   = reason;
        builtin_plugin_loaded_at_failure = pluginManager()->isLoaded(u8"headless_boot_plugin");
    }
};

TEST(HeadlessBootTest, TheBootReportsItsProgressAndLoadsThePluginsWithoutAWindow)
{
    // 用户数据/配置位置重定向到 Qt 测试目录：用例既不读也不写开发机上的真实配置。
    QStandardPaths::setTestModeEnabled(true);

    static char  arg0[] = "test_appfw";
    static char* argv[] = { arg0, nullptr };

    vn::appfw::AppConfig config;
    config.name               = u8"test_appfw";
    config.config_persistence = vn::appfw::ConfigPersistence::None;
    config.plugins.load       = true; // 默认值，写明"加载是框架的内置动作"

    // 只有夹具插件：这个叶子不是 `createApplication()` 建的，所以构建器替宿主做的那一个副作用（把内置插件目录指过去，
    // 见 AppBuilder.cpp）要自己写，否则框架会顺手扫真正的内置插件目录（那里是 GUI 插件）。
    vn::appfw::PluginManager::setBuiltInPluginDirectory(bootPluginDirectory());

    auto app = std::make_unique<WorkingHostApplication>(config, 1, argv);
    ASSERT_NE(app, nullptr);

    // 构造即完成（见待办 1）：Qt 应用对象与 UserIO 已经在，但**还没有启动阶段**——上报口与插件加载
    // 都不属于构造。
    EXPECT_NE(QCoreApplication::instance(), nullptr);
    EXPECT_NE(app->userIO(), nullptr);
    EXPECT_EQ(vn::appfw::StartupProgress::current(), nullptr);
    EXPECT_FALSE(app->pluginManager()->isLoaded(u8"headless_boot_plugin"));
    EXPECT_FALSE(app->isBusy()); // 没在启动：命令可以跑

    bool   reported                = false; // 启动阶段里上报口在（无头宿主报得出东西）
    bool   busy                    = false; // 启动阶段里前台被启动上报占着
    bool   labeled                 = false; // 上报口能用：阶段与状态文字都写得进去
    bool   advanced                = false;
    bool   plugins_first           = false; // 宿主的活开跑之前，插件已经被框架加载完了
    bool   probe_delivered         = false; // 由下面 post 出去的回调写：只有循环派发了它才会为真
    bool   boot_in_loop            = false; // 工作里快照：跑工作的那一刻，那个回调是不是已经到过
    bool   delegated_ran           = false; // 同步委托（invokeOnMainThread）跑完了才返回
    bool   delegated_on_main       = false; // 而且是在应用线程上跑的
    qint64 delegated_ms            = 0;     // 委托那一段在被调用方身上花了多久（用来量"同步等待"）
    bool   delegated_when_returned = false; // 返回的那一刻它已经跑过了

    // 主线程身份 + 主线程上的一串定时器：宿主的活跑在别的线程上，而这串定时器在工作期间要一直在跳——
    // 这就是"启动期没把消息循环占住"的直视断言（旧形状里工作同步跑在主线程上，它一跳都不跳）。
    const std::thread::id main_thread = std::this_thread::get_id();
    std::thread::id       work_thread{};
    std::atomic<int>      ticks{ 0 };
    QTimer                ticker;
    ticker.setInterval(10);
    QObject::connect(&ticker, &QTimer::timeout, qApp, [&ticks] { ticks.fetch_add(1); });
    ticker.start();

    // 循环起来之前 post 的一帧回调：它排在 run() 推的启动步之前，只有"启动阶段真在循环里派发事件"时
    // 才会先到达（post 事件 FIFO）；旧形状（工作直接跑在 exec() 之前）里它在工作之后才被派发。
    // 注意快照必须在工作里取：循环起来之后它一定会被派发，出循环再读就永远是真的。
    QMetaObject::invokeMethod(qApp, [&] { probe_delivered = true; }, Qt::QueuedConnection);

    app->work = [&] {
        work_thread = std::this_thread::get_id();

        auto* boot    = vn::appfw::StartupProgress::current();
        reported      = boot != nullptr && vn::appfw::StartupProgress::current() == boot;
        busy          = app->isBusy();
        plugins_first = app->pluginManager()->isLoaded(u8"headless_boot_plugin");
        boot_in_loop  = probe_delivered;

        if (boot != nullptr) {
            boot->stage(u8"正在加载插件", 2);
            boot->setDone(1);
            labeled  = boot->label() == u8"正在加载插件";
            advanced = boot->fraction().has_value() && *boot->fraction() > 0.0;
        }

        // 睡够几拍定时器的时间：工作期间主线程应该一直在派发（ticks 会涨）。
        std::this_thread::sleep_for(std::chrono::milliseconds(120));

        // 工作线程上的"同步委托"：把一段只属于应用线程的初始化交给它，并**等它跑完**才继续——
        // 这就是 invokeOnMainThread()（不是 resumeOnMainThread()：那个是把整条尾巴搬过去）。
        // 委托那一段故意睡 60 ms：调用方量到的时长才能证明它真的在等（不等就一定远小于 60 ms）。
        QElapsedTimer delegated_timer;
        delegated_timer.start();
        delegated_ran           = vn::appfw::MainThreadDispatcher::invokeOnMainThread([&] {
            delegated_on_main = std::this_thread::get_id() == main_thread;
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
        });
        delegated_ms            = delegated_timer.elapsed();
        delegated_when_returned = delegated_on_main;

        // 宿主的活干完了：回主线程收尾——让框架把启动收完（startupEnd() 那一拍），再让循环退出。
        static_cast<void>(vn::appfw::MainThreadDispatcher::postToMainThread([] { QTimer::singleShot(50, qApp, [] { QCoreApplication::exit(0); }); }));
    };

    const int code = app->run();
    ticker.stop();

    EXPECT_EQ(code, 0);
    EXPECT_NE(work_thread, main_thread) << "宿主的启动工作必须跑在别的线程上（框架的插件加载仍在主线程），否则循环被占住、消息不更新";
    EXPECT_GE(ticks.load(), 5) << "工作跑着的时候主线程必须还在派发事件（消息循环没被占住）";
    EXPECT_TRUE(reported) << "无头启动阶段必须有上报口，否则无头宿主什么都报不出来";
    EXPECT_TRUE(busy);
    EXPECT_TRUE(labeled);
    EXPECT_TRUE(advanced);
    EXPECT_TRUE(plugins_first) << "插件加载是框架的内置启动动作，而且要跑在宿主自己的工作之前";
    EXPECT_TRUE(boot_in_loop) << "启动阶段必须跑在事件循环里（run() 先起循环，再推启动步），否则 post 和 exit() 都不算数";
    EXPECT_TRUE(delegated_ran) << "工作线程上的同步委托必须等应用线程跑完才返回";
    EXPECT_TRUE(delegated_on_main) << "同步委托的那段代码必须在应用线程上执行（它就是为了这个才存在）";
    EXPECT_GE(delegated_ms, 50) << "同步委托要真的等那一段跑完（只排队、不等的话返回值会立刻回来）";
    EXPECT_TRUE(delegated_when_returned) << "同步委托返回时那段代码必须已经跑过了";

    // 已经在应用线程时，同步委托是**内联执行**：排队等自己会把调用线程锁死。
    bool inline_ran = false;
    EXPECT_TRUE(app->mainThreadDispatcher()->invokeOnMainThread([&] { inline_ran = true; }));
    EXPECT_TRUE(inline_ran);

    // 启动阶段结束：上报口销毁，前台栈清空（之后的命令进度不会被启动期遮住）。
    EXPECT_EQ(vn::appfw::StartupProgress::current(), nullptr);
    EXPECT_FALSE(app->isBusy());

    // run() 的收尾是 shutdown()：插件在那里按依赖反序卸载（框架加载，也框架卸），
    // 所以循环退出后它已经不在了 —— 与构造/启动之前的"尚未加载"对称。
    EXPECT_FALSE(app->pluginManager()->isLoaded(u8"headless_boot_plugin"));
}

/**
 * @brief 宿主的启动工作拗异常：启动期异常是**致命的** —— 收起上报口，以非零码停掉主循环，run() 带着它返回。
 *
 * （已安装的第三方插件装载失败不在此列：应用照样启动，只记一条告警；自带插件失败见 ABuiltInPluginFailureFailsTheBoot。）
 */
TEST(HeadlessBootTest, AFailingStartupWorkEndsTheProcess)
{
    QStandardPaths::setTestModeEnabled(true);

    static char  arg0[] = "test_appfw";
    static char* argv[] = { arg0, nullptr };

    vn::appfw::AppConfig config;
    config.name           = u8"test_appfw";
    config.config_persistence = vn::appfw::ConfigPersistence::None;
    config.plugins.load       = false; // 这条用例只量"工作抛异常"那一头，插件不是主角
    auto app                  = std::make_unique<WorkingHostApplication>(config, 1, argv);
    ASSERT_NE(app, nullptr);

    // 宿主那一拍里的异常（这里从池上的工作重抛回来）是致命的：启动序列记日志、收上报口、以非零码停掉主循环。
    app->work = [] { throw std::runtime_error("the host's startup work failed"); };

    // 不需要额外的定时器让循环退出：启动失败自己就把它停了。
    const int code = app->run();

    EXPECT_EQ(code, 1) << "启动期的异常是致命的：进程以非零码退出";
    EXPECT_EQ(vn::appfw::StartupProgress::current(), nullptr) << "上报口照样要收掉（不该继续往一个死掉的启动里报）";
    EXPECT_FALSE(app->isBusy());
}

/**
 * @brief 自带插件（`PluginScope::BuiltIn`）装载失败是启动失败：不打开主窗口、不跑 `startupEnd()`，进程以 1 退出，
 *        并在退出前通过 `startupFailed(reason)` 把原因交给宿主呈现（GUI 弹框；CLI 已经在 stderr 记下原因）。
 */
TEST(HeadlessBootTest, ABuiltInPluginFailureFailsTheBoot)
{
    QStandardPaths::setTestModeEnabled(true);

    static char  arg0[] = "test_appfw";
    static char* argv[] = { arg0, nullptr };

    vn::appfw::AppConfig config;
    config.name               = u8"test_appfw";
    config.config_persistence = vn::appfw::ConfigPersistence::None;
    config.plugins.load       = true;

    vn::appfw::PluginManager::setBuiltInPluginDirectory(failingBuiltInPluginDirectory());

    auto app = std::make_unique<ObservingHostApplication>(config, 1, argv);
    ASSERT_NE(app, nullptr);

    const int code = app->run();

    EXPECT_EQ(code, 1) << "自带插件失败是启动失败：非零退出码";
    EXPECT_FALSE(app->startup_end_ran) << "失败的启动不走第三拍：主窗口不上屏";
    EXPECT_TRUE(app->startup_failed_called) << "宿主要在退出前拿到失败原因（呈现钩子）";
    EXPECT_NE(app->failure_reason.find(u8"i18n_throwing"), vn::String::npos) << "原因要点名失败的自带插件";
    EXPECT_NE(app->failure_reason.find(u8"the throwing fixture never finishes construction"), vn::String::npos)
        << "原因要带插件抛出的具体原因";
    EXPECT_FALSE(app->pluginManager()->requiredLoadFailure().empty()) << "管理器记下必选插件的失败";
    EXPECT_EQ(app->pluginManager()->plugin(u8"i18n_throwing"), nullptr);
    EXPECT_EQ(vn::appfw::StartupProgress::current(), nullptr) << "上报口照样要收掉";
}

/**
 * @brief 第三方（注册安装的 User 作用域）插件失败不拖垮启动：自带插件照样加载，应用正常启动，只记一条告警。
 */
TEST(HeadlessBootTest, AnInstalledPluginFailureKeepsTheBootRunning)
{
    QStandardPaths::setTestModeEnabled(true);

    static char  arg0[] = "test_appfw";
    static char* argv[] = { arg0, nullptr };

    vn::appfw::AppConfig config;
    config.name               = u8"test_appfw_user_failure";
    config.config_persistence = vn::appfw::ConfigPersistence::None;
    config.plugins.load       = true;

    vn::appfw::PluginManager::setBuiltInPluginDirectory(bootPluginDirectory());

    auto app = std::make_unique<ObservingHostApplication>(config, 1, argv);
    ASSERT_NE(app, nullptr);
    app->exit_when_serving = true; // 成功启动后由宿主结束主循环（和 CLI 的 started() 同一拍）

    // 第三方失败插件：库放在自带目录之外，注册成一个"当前用户安装"（User 作用域，不是 app 自带）。
    const std::filesystem::path fixture = VN_THROWING_PLUGIN;
    const std::filesystem::path dir     = freshPluginDirectory("vn_test_appfw_user_failure");
    const std::filesystem::path library = dir / ("i18n_throwing" + fixture.extension().string());
    std::error_code             ec;
    std::filesystem::copy_file(fixture, library, std::filesystem::copy_options::overwrite_existing, ec);
    ASSERT_FALSE(ec) << "夹具插件没拷进 '" << dir.string() << "': " << ec.message();

    const std::filesystem::path registry = app->pluginRegistrationDirectory() / "user_failure.plugin";
    std::filesystem::create_directories(registry.parent_path(), ec);
    ASSERT_FALSE(ec) << "注册目录建不出来: " << ec.message();
    {
        std::ofstream stream(registry, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(stream.good()) << "写不了注册文件 '" << registry.string() << "'";
        stream << "path = " << library.string() << "\n";
    }
    struct RemoveRegistration {
        std::filesystem::path path;

        ~RemoveRegistration()
        {
            std::error_code ec;
            std::filesystem::remove(path, ec);
        }
    } remove_registration{ registry };

    const int code = app->run();

    EXPECT_EQ(code, 0) << "第三方插件失败不拖垮启动";
    EXPECT_TRUE(app->startup_end_ran) << "启动照常走到第三拍";
    EXPECT_FALSE(app->startup_failed_called) << "不是启动失败：不向宿主要呈现";
    EXPECT_TRUE(app->pluginManager()->requiredLoadFailure().empty()) << "必选插件没有失败";
    EXPECT_TRUE(app->builtin_plugin_loaded) << "自带插件照常加载（在服务拍、卸载之前读到）";
    EXPECT_EQ(app->pluginManager()->plugin(u8"i18n_throwing"), nullptr) << "失败的第三方插件不在已加载列表里（run() 收尾已卸载全部插件）";
}

/**
 * @brief 自带插件在依赖计划阶段就注定加载不了：启动失败，且整个必选批次不实例化（fail fast）。
 *
 * 目录里有一个完好的自带插件和一个声明了缺失依赖的自带插件：失败原因点名缺失依赖，那个完好的插件在失败呈现时
 * 也还没被加载（计划阶段就停了，不会先把一半自带插件装好再报错）。
 */
TEST(HeadlessBootTest, ARequiredPluginLeftOutByThePlanFailsTheBootBeforeAnythingLoads)
{
    QStandardPaths::setTestModeEnabled(true);

    static char  arg0[] = "test_appfw";
    static char* argv[] = { arg0, nullptr };

    vn::appfw::AppConfig config;
    config.name               = u8"test_appfw_orphan";
    config.config_persistence = vn::appfw::ConfigPersistence::None;
    config.plugins.load       = true;

    vn::appfw::PluginManager::setBuiltInPluginDirectory(orphanBuiltInPluginDirectory());

    auto app = std::make_unique<ObservingHostApplication>(config, 1, argv);
    ASSERT_NE(app, nullptr);

    const int code = app->run();

    EXPECT_EQ(code, 1) << "必选插件在计划阶段失败也是启动失败";
    EXPECT_FALSE(app->startup_end_ran);
    EXPECT_TRUE(app->startup_failed_called);
    EXPECT_NE(app->failure_reason.find(u8"headless_boot_orphan"), vn::String::npos) << "原因要点名缺失依赖的必选插件";
    EXPECT_NE(app->failure_reason.find(u8"absent_dependency_plugin"), vn::String::npos) << "原因要点名缺失的依赖";
    EXPECT_FALSE(app->builtin_plugin_loaded_at_failure) << "计划阶段就失败：同目录里完好的必选插件也不实例化";
    EXPECT_FALSE(app->pluginManager()->requiredLoadFailure().empty());
    EXPECT_EQ(app->pluginManager()->plugin(u8"headless_boot_orphan"), nullptr);
}

/**
 * @brief 一趟失败的装载不会把 `requiredLoadFailure()` 留给下一趟：每趟装载开始时清零。
 */
TEST(HeadlessBootTest, AFailedRequiredLoadIsClearedByTheNextPass)
{
    QStandardPaths::setTestModeEnabled(true);

    static char  arg0[] = "test_appfw";
    static char* argv[] = { arg0, nullptr };

    vn::appfw::AppConfig config;
    config.name               = u8"test_appfw_required_cleared";
    config.config_persistence = vn::appfw::ConfigPersistence::None;
    config.plugins.load       = false; // 同步门由用例自己调，不经过启动阶段

    auto app = std::make_unique<ObservingHostApplication>(config, 1, argv);
    ASSERT_NE(app, nullptr);

    vn::appfw::PluginManager::setBuiltInPluginDirectory(orphanBuiltInPluginDirectory());
    EXPECT_FALSE(app->pluginManager()->loadAll());
    EXPECT_FALSE(app->pluginManager()->requiredLoadFailure().empty());
    EXPECT_FALSE(app->pluginManager()->isLoaded(u8"headless_boot_plugin")) << "计划阶段就失败：同目录里完好的必选插件也不实例化";

    vn::appfw::PluginManager::setBuiltInPluginDirectory(bootPluginDirectory());
    EXPECT_TRUE(app->pluginManager()->loadAll());
    EXPECT_TRUE(app->pluginManager()->requiredLoadFailure().empty()) << "上一趟的失败不留给下一趟";
    EXPECT_TRUE(app->pluginManager()->isLoaded(u8"headless_boot_plugin"));
    EXPECT_TRUE(app->pluginManager()->unloadAll());
}

/**
 * @brief A host whose second phase waits on something that observes this boot's token.
 *
 * The async library spells "the user asked to stop" as `TaskCancelledException` (see async::sleepFor()), so this is
 * the shape of a host that honours `StartupProgress::stopToken()` instead of polling it: the cancellation arrives as
 * an exception, and the boot has to treat that as a cancellation - not as a failure.
 */
class TokenWaitingHostApplication : public vn::appfw::Application {
  public:
    using Application::Application;

    /// Whether the last phase ran (read by the test).
    bool end_phase_ran = false;

    vn::async::Task<void> startup() override
    {
        co_await Application::startup();

        // The token of this boot: a plugin gets the same one through PluginLoadContext::stopToken().
        const auto* const       boot  = vn::appfw::StartupProgress::current();
        const std::stop_token   token = boot != nullptr ? boot->stopToken() : std::stop_token{};
        constexpr auto          wait  = std::chrono::seconds(5);
        co_await vn::async::sleepFor(wait, token);
    }

    vn::async::Task<void> startupEnd() override
    {
        end_phase_ran = true;
        co_await Application::startupEnd();
    }
};

/**
 * @brief A cancellation that reaches the driver as an exception is a cancellation: exit code 0, and no last phase.
 */
TEST(HeadlessBootTest, ACancelledWaitEndsTheBootWithoutCallingItAFailure)
{
    QStandardPaths::setTestModeEnabled(true);

    static char  arg0[] = "test_appfw";
    static char* argv[] = { arg0, nullptr };

    vn::appfw::AppConfig config;
    config.name           = u8"test_appfw";
    config.config_persistence = vn::appfw::ConfigPersistence::None;
    config.plugins.load       = false; // this case is about the host's own phase being cancelled

    auto app = std::make_unique<TokenWaitingHostApplication>(config, 1, argv);
    ASSERT_NE(app, nullptr);

    // Cancel from "somewhere else", which is how a host or a tool asks (the startup frame has no cancel button).
    QTimer::singleShot(20, qApp, [] {
        if (auto* boot = vn::appfw::StartupProgress::current()) {
            boot->requestCancel();
        }
    });

    // Backstop: 2 is not a code this boot may return, so a hang-based regression fails instead of passing as "0".
    QTimer::singleShot(3000, qApp, [] { QCoreApplication::exit(2); });

    const int code = app->run();

    EXPECT_EQ(code, 0) << "a cancellation delivered as an exception is not a failure (that path exits with 1)";
    EXPECT_FALSE(app->end_phase_ran) << "a cancelled boot does not run its last phase";
    EXPECT_EQ(vn::appfw::StartupProgress::current(), nullptr);
    EXPECT_FALSE(app->isBusy());
}

/**
 * @brief A host whose second phase parks on a wait the loop can end under it.
 */
class AbandonedBootApplication : public vn::appfw::Application {
  public:
    using Application::Application;

    /// Whether the second phase was entered (the loop must stop after that, not before).
    std::atomic<bool> phase_started{ false };
    /// Whether that phase's wait ran to completion (i.e. it was still parked when the loop stopped).
    std::atomic<bool> wait_finished{ false };
    /// Whether the last phase ran (read by the test).
    bool end_phase_ran = false;

    vn::async::Task<void> startup() override
    {
        co_await Application::startup();
        phase_started.store(true);
        co_await vn::async::sleepFor(std::chrono::milliseconds(150));
        wait_finished.store(true);
    }

    vn::async::Task<void> startupEnd() override
    {
        end_phase_ran = true;
        co_await Application::startupEnd();
    }
};

/**
 * @brief The loop stops while a phase is waiting: the boot is abandoned - its reporting door is closed by shutdown() and the phases still to come are skipped,
 *   so no main window goes up in an application that is being torn down.
 */
TEST(HeadlessBootTest, ALoopStopDuringAPhaseLeavesNoReportingDoorAndSkipsTheRest)
{
    QStandardPaths::setTestModeEnabled(true);

    static char  arg0[] = "test_appfw";
    static char* argv[] = { arg0, nullptr };

    vn::appfw::AppConfig config;
    config.name           = u8"test_appfw";
    config.config_persistence = vn::appfw::ConfigPersistence::None;
    config.plugins.load       = false;

    auto app = std::make_unique<AbandonedBootApplication>(config, 1, argv);
    ASSERT_NE(app, nullptr);

    // The loop is stopped from outside the boot (a plugin calling quit(), a host calling exit(), the last window
    // closing) while the second phase is still parked on its wait.
    QTimer::singleShot(10, qApp, [] { QCoreApplication::exit(0); });

    const int code = app->run();

    EXPECT_EQ(code, 0);
    ASSERT_TRUE(app->phase_started.load()) << "the boot must have reached its second phase before the loop stopped";
    ASSERT_FALSE(app->wait_finished.load()) << "this case needs the phase to still be waiting when the loop stops";

    // Closing the door is shutdown()'s job: left open, isBusy() would stay true and every top-level command would be
    // refused for the rest of the process.
    EXPECT_EQ(vn::appfw::StartupProgress::current(), nullptr) << "an abandoned boot must not leave its door open";
    EXPECT_FALSE(app->isBusy());

    // Let the phase's wait finish: the coroutine then posts its way back to the application thread, and delivering that
    // call is what shows the abandoned check working.
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    ASSERT_TRUE(app->wait_finished.load()) << "the wait should have finished by now, or the assertions below prove nothing";
    ASSERT_TRUE(app->mainThreadDispatcher()->deliverPostedCalls());

    EXPECT_FALSE(app->end_phase_ran) << "an abandoned boot skips its last phase: the window must not go up now";
    EXPECT_EQ(vn::appfw::StartupProgress::current(), nullptr) << "a late resumption must not reopen the door";
    EXPECT_FALSE(app->isBusy());
}

/**
 * @brief One Application per process: the managers and the static registries reach it through `Application::current()`, so a second one would make every one of
 *   those reads ambiguous - and the refusal has to say that, not hand out a bare code.
 */
TEST(HeadlessBootTest, ASecondApplicationInOneProcessIsRefusedWithAReadableReason)
{
    QStandardPaths::setTestModeEnabled(true);

    static char  arg0[] = "test_appfw";
    static char* argv[] = { arg0, nullptr };

    vn::appfw::AppConfig config;
    config.name           = u8"test_appfw";
    config.config_persistence = vn::appfw::ConfigPersistence::None;
    config.plugins.load       = false;

    auto first = std::make_unique<vn::appfw::Application>(config, 1, argv);
    ASSERT_NE(first, nullptr);

    bool refused = false;
    try {
        const vn::appfw::Application second(config, 1, argv);
        ADD_FAILURE() << "a second Application in one process must be refused";
    }
    catch (const vn::Exception& error) {
        refused = true;
        EXPECT_EQ(error.code(), vn::Exception::INVALID_OPERATION) << "the refusal must name the rule, not carry a bare code";
        EXPECT_NE(std::string(error.what()).find("one Application"), std::string::npos) << "the message must say what the rule is";
    }
    EXPECT_TRUE(refused);

    // The refusal must not disturb the one that is alive.
    EXPECT_EQ(vn::appfw::Application::current(), first.get());
}

/**
 * @brief `exit()` from another thread while no loop is running does nothing: a worker that finishes early must not end a boot nobody has started yet. The
 *   request is dropped and reported, not queued for the loop run() is about to start.
 */
TEST(HeadlessBootTest, AnExitFromAnotherThreadBeforeTheLoopRunsIsIgnored)
{
    QStandardPaths::setTestModeEnabled(true);

    static char  arg0[] = "test_appfw";
    static char* argv[] = { arg0, nullptr };

    vn::appfw::AppConfig config;
    config.name           = u8"test_appfw";
    config.config_persistence = vn::appfw::ConfigPersistence::None;
    config.plugins.load       = false;

    auto app = std::make_unique<WorkingHostApplication>(config, 1, argv);
    ASSERT_NE(app, nullptr);

    const WarningCapture warnings = captureWarnings();

    // Before run(): there is no loop to stop, so this must not be armed for the loop that follows.
    std::thread([&app] { app->exit(0); }).join();

    // The end of the boot comes from inside it, after the host's own work.
    bool work_ran = false;
    app->work     = [&work_ran] {
        work_ran = true;
        static_cast<void>(vn::appfw::MainThreadDispatcher::postToMainThread([] { QTimer::singleShot(20, qApp, [] { QCoreApplication::exit(0); }); }));
    };

    // Backstop: 2 is not a code this boot may return, so an early exit caused by the dropped request fails the case
    // instead of looking like a normal run.
    QTimer::singleShot(3000, qApp, [] { QCoreApplication::exit(2); });

    const int code = app->run();

    EXPECT_EQ(code, 0) << "the dropped request must not end the boot early";
    EXPECT_TRUE(work_ran) << "the boot must still have run its second phase";
    EXPECT_TRUE(warnings.contains("while no loop is running")) << "the dropped request is reported, not silently swallowed";
}

/**
 * @brief 叶子自己收场的宿主：取消的启动**不该**跑到最后一拍（那一拍是"撤掉启动的脸、把主窗端出来"）。
 */
class CancellingHostApplication : public vn::appfw::Application {
  public:
    using Application::Application;

    /// 第三拍是否跑过（由测试读）。
    bool end_phase_ran = false;

    vn::async::Task<void> startupEnd() override
    {
        end_phase_ran = true;
        co_await Application::startupEnd();
    }
};

/**
 * @brief 用户/宿主请求取消启动：**不是失败**（进程以 0 退出，不是启动失败那个 1），但也不是启动成功—— 已经装上的插件要卸掉（插件在 load() 里建的东西不能留在进程里），上报口收起，最后一拍不跑。
 */
TEST(HeadlessBootTest, ACancelledBootEndsCleanlyWithoutFinishingTheBoot)
{
    QStandardPaths::setTestModeEnabled(true);

    static char  arg0[] = "test_appfw";
    static char* argv[] = { arg0, nullptr };

    vn::appfw::AppConfig config;
    config.name           = u8"test_appfw";
    config.config_persistence = vn::appfw::ConfigPersistence::None;
    config.plugins.load       = true;

    vn::appfw::PluginManager::setBuiltInPluginDirectory(bootPluginDirectory());

    auto app = std::make_unique<CancellingHostApplication>(config, 1, argv);
    ASSERT_NE(app, nullptr);

    // 触发器是夹具插件自己：它在 load() 里往这次启动的 token 上写（就是启动框那个关闭按钮做的事，
    // 只是这里没有窗口可点）。
    app->configManager()->setBool(u8"plugins.headless_boot.cancel_in_load", true);

    // 兜底：取消这条路自己会停主循环；万一它没起作用（回归），这里让用例以失败收场而不是挂死
    // （挂死的红比失败的红难诊断得多——见 .ai/memory 的钉子规矩）。
    QTimer::singleShot(3000, qApp, [] { QCoreApplication::exit(0); });

    const int code = app->run();

    EXPECT_EQ(code, 0) << "取消不是失败：退出码是 0";
    EXPECT_FALSE(app->end_phase_ran) << "取消的启动不走最后一拍，主窗不该上屏";
    EXPECT_EQ(vn::appfw::StartupProgress::current(), nullptr) << "上报口要收掉";
    EXPECT_FALSE(app->isBusy());
    EXPECT_FALSE(app->pluginManager()->isLoaded(u8"headless_boot_plugin")) << "取消时已经装上的插件必须卸掉（插件在 load() 里建的东西不能留在进程里）";
    EXPECT_TRUE(app->configManager()->getBool(u8"plugins.headless_boot.saw_token", false))
        << "插件必须能从这个口看到这次启动的 token（PluginLoadContext::stopToken()），而不是去摸全局上报口";
    EXPECT_TRUE(app->configManager()->getBool(u8"plugins.headless_boot.saw_environment", false))
        << "框架要把启动 token 当**环境**交给钩子（async::withEnvironmentToken），钩子才可能用 currentStopToken() 读到它";
    EXPECT_TRUE(app->configManager()->getBool(u8"plugins.headless_boot.environment_sees_stop", false))
        << "环境里的令牌必须就是被取消的那一个，而不是一个碰巧存在的空令牌";
}

/**
 * @brief 叶子自己的启动拍可以异步：`co_await` 一个定时器，启动照常往前走。
 */
class AwaitingPhaseApplication : public vn::appfw::Application {
  public:
    using Application::Application;

    /// 第二拍进来时是否已经在应用线程上（由测试读）。
    std::atomic<bool> second_phase_on_main{ false };

    /**
     * @brief 第一拍：等 150 ms 再回去，模拟"叶子有自己的异步准备"（等设备、等文件、等网络）。 它**故意在定时器线程上结束、不自己回主线程**：把控制权拉回应用线程是框架的责任。
     */
    vn::async::Task<void> startupStart() override
    {
        co_await vn::async::sleepFor(std::chrono::milliseconds(150));
    }

    /**
     * @brief 第二拍：进来时应该已经在应用线程上（框架在上一拍之后垫了一次 `resumeOnMainThread()`）。
     */
    vn::async::Task<void> startup() override
    {
        second_phase_on_main.store(vn::appfw::MainThreadDispatcher::isMainThread());
        co_await Application::startup();
    }
};

/**
 * @brief 叶子等自己的东西时，主循环必须还在转：忙等的一拍会把定时器的最大间隔拉到那一拍的长度。
 *
 * 这条同时钉住两件事：①"每拍都不许占住消息循环"（比"只有工作那一段不占"更强）；②叶子可以写出自己的
 * 异步拍（不用碰延续管道）。
 */
TEST(HeadlessBootTest, ALeafPhaseCanWaitWithoutBlockingTheLoop)
{
    QStandardPaths::setTestModeEnabled(true);

    static char  arg0[] = "test_appfw";
    static char* argv[] = { arg0, nullptr };

    vn::appfw::AppConfig config;
    config.name           = u8"test_appfw";
    config.config_persistence = vn::appfw::ConfigPersistence::None;
    config.plugins.load       = false; // 这条用例量的是"叶子那一拍在等"，插件不是主角

    auto app = std::make_unique<AwaitingPhaseApplication>(config, 1, argv);
    ASSERT_NE(app, nullptr);

    // 主线程上每 10 ms 一跳：整个启动期都应该在跳，而且没有任何一段间隔长到像被占住过。
    QElapsedTimer since_start;
    since_start.start();
    qint64 last_tick = 0;
    qint64 max_gap   = 0;
    int    ticks     = 0;
    QTimer ticker;
    ticker.setInterval(10);
    QObject::connect(&ticker, &QTimer::timeout, qApp, [&] {
        const qint64 now = since_start.elapsed();
        max_gap          = std::max(max_gap, now - last_tick);
        last_tick        = now;
        ++ticks;
    });
    ticker.start();

    QTimer::singleShot(400, qApp, [] { QCoreApplication::exit(0); });
    const int code = app->run();
    ticker.stop();

    EXPECT_EQ(code, 0);
    EXPECT_GE(ticks, 20) << "启动期主线程必须一直在派发（消息循环不被任何一拍占住）";
    EXPECT_LT(max_gap, 100) << "叶子那一拍等 150 ms 时循环也必须转：忙等会把最大间隔拉到 150 ms 以上";
    EXPECT_TRUE(app->second_phase_on_main.load()) << "叶子在别的线程上结束了上一拍，框架要把下一拍拉回应用线程";
    EXPECT_EQ(vn::appfw::StartupProgress::current(), nullptr) << "叶子自己等待的那一拍跑完后，启动要照常走完（上报口收起）";
}

/**
 * @brief 同步门（`loadAll()`）里插件把重活丢到池上、再回应用线程：等的时候必须派发"回应用线程"那条投递，否则死锁。
 *
 * 这就是 `MainThreadDispatcher::runToCompletion()` 存在的理由：`.result()` 只阻塞、不派发，而钩子回来的那一步正是一条已投递的
 * 调用。用例没有循环在跑（它自己调同步门），所以这条投递只能由同步门派发；变异（把门改成只阻塞的 `Task::result()`）会挂死在这里。
 */
TEST(HeadlessBootTest, TheSynchronousDoorLoadsAPluginThatComesBackToTheApplicationThread)
{
    QStandardPaths::setTestModeEnabled(true);

    static char  arg0[] = "test_appfw";
    static char* argv[] = { arg0, nullptr };

    vn::appfw::AppConfig config;
    config.name           = u8"test_appfw";
    config.config_persistence = vn::appfw::ConfigPersistence::None;
    config.plugins.load       = false; // 同步门由用例自己调，不经过启动阶段

    vn::appfw::PluginManager::setBuiltInPluginDirectory(bootPluginDirectory());

    auto app = std::make_unique<WorkingHostApplication>(config, 1, argv);
    ASSERT_NE(app, nullptr);

    // 夹具：与界面无关的 60 ms 丢到池上，回来后 `resumeOnMainThread()` 回应用线程，并在回来后再断言一次线程。
    app->configManager()->setInt(u8"plugins.headless_boot.pool_ms", 60);

    EXPECT_TRUE(app->pluginManager()->loadAll()) << "同步门必须把一段\"跳池再回来\"的插件加载完";
    EXPECT_TRUE(app->pluginManager()->isLoaded(u8"headless_boot_plugin"));
    EXPECT_TRUE(app->pluginManager()->unloadAll());

    // 插件自己在那次加载里断言了两次线程（钩子在应用线程上、跳池回来还在应用线程上），所以加载成功就是那两条也过了。
    EXPECT_FALSE(app->pluginManager()->isLoaded(u8"headless_boot_plugin"));
}

/**
 * @brief 关停排空必须在等待时派发应用线程队列：被取消的链可能正停在 `resumeOnMainThread()` 上。
 *
 * 这就是 `CommandManager::cancelAllAndWait()` 必须用 `MainThreadDispatcher::runToCompletion()`（派发主线程投递）而不是
 * `Task::result()`（只阻塞）的原因。旧行为在循环已停的关停路径上必然耗满上界，然后带两条警告销毁管理器。
 */
TEST(HeadlessBootTest, ShutdownDrainsACommandWaitingToResumeOnTheApplicationThread)
{
    QStandardPaths::setTestModeEnabled(true);

    static char  arg0[] = "test_appfw";
    static char* argv[] = { arg0, nullptr };

    vn::appfw::AppConfig config;
    config.name               = u8"test_appfw_shutdown_hop";
    config.config_persistence = vn::appfw::ConfigPersistence::None;
    config.plugins.load       = false;

    auto app = std::make_unique<WorkingHostApplication>(config, 1, argv);
    ASSERT_NE(app, nullptr);
    auto* commands = app->commandManager();
    ASSERT_NE(commands, nullptr);
    ASSERT_TRUE(commands->registerCommand<WorkerHopResumeCommand>(u8"worker_hop_resume"));
    commands->clearHistory();
    WorkerHopResumeCommand::s_worker_done.store(false, std::memory_order_release);
    WorkerHopResumeCommand::s_resumed_on_main.store(false, std::memory_order_release);

    commands->executeDetached(u8"worker_hop_resume");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!WorkerHopResumeCommand::s_worker_done.load(std::memory_order_acquire)
           && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ASSERT_TRUE(WorkerHopResumeCommand::s_worker_done.load(std::memory_order_acquire));

    const WarningCapture warnings = captureWarnings();
    app->shutdown();

    EXPECT_TRUE(WorkerHopResumeCommand::s_resumed_on_main.load(std::memory_order_acquire))
      << "the posted resume must run on the application thread while the drain waits";
    ASSERT_EQ(commands->historyCount(), 1u);
    ASSERT_TRUE(commands->historyAt(0).has_value());
    EXPECT_EQ(commands->historyAt(0)->result.status(), vn::appfw::CommandStatus::Cancelled);

    commands->unregisterCommand(u8"worker_hop_resume");
    app.reset();

    EXPECT_FALSE(warnings.contains("did not stop within the drain bound"));
    EXPECT_FALSE(warnings.contains("still running"));
}

/**
 * @brief 关停排空期间泵会派发所有主线程投递：其中尝试启动的新顶层命令必须被拒绝，不能逃出取消快照。
 *
 * 没有这道闸时，`cancelAllAndWait()` 先对快照取消、再泵队列；泵里一个排队回调启动的新链不在快照中，
 * 排空返回后仍存活。这里把"泵运行期间拒绝新链"和"已取消链仍能收尾"钉在同一个用例里。
 */
TEST(HeadlessBootTest, ShutdownDrainRefusesATopLevelCommandStartedByAPostedCall)
{
    QStandardPaths::setTestModeEnabled(true);

    static char  arg0[] = "test_appfw";
    static char* argv[] = { arg0, nullptr };

    vn::appfw::AppConfig config;
    config.name               = u8"test_appfw_shutdown_refusal";
    config.config_persistence = vn::appfw::ConfigPersistence::None;
    config.plugins.load       = false;

    auto app = std::make_unique<WorkingHostApplication>(config, 1, argv);
    ASSERT_NE(app, nullptr);
    auto* commands = app->commandManager();
    ASSERT_NE(commands, nullptr);
    ASSERT_TRUE(commands->registerCommand<WorkerHopResumeCommand>(u8"worker_hop_resume"));
    ASSERT_TRUE(commands->registerCommand<FactoryProbeCommand>(u8"factory_probe"));
    FactoryProbeCommand::s_constructions.store(0, std::memory_order_relaxed);
    commands->clearHistory();
    WorkerHopResumeCommand::s_worker_done.store(false, std::memory_order_release);
    WorkerHopResumeCommand::s_resumed_on_main.store(false, std::memory_order_release);

    commands->executeDetached(u8"worker_hop_resume");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!WorkerHopResumeCommand::s_worker_done.load(std::memory_order_acquire)
           && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ASSERT_TRUE(WorkerHopResumeCommand::s_worker_done.load(std::memory_order_acquire));

    std::atomic<bool>                posted_ran{ false };
    vn::appfw::CommandResult         posted_result;
    vn::appfw::CommandResult         posted_probe_result;
    vn::appfw::CommandAvailability   posted_availability;
    ASSERT_TRUE(vn::appfw::MainThreadDispatcher::postToMainThread([&] {
        posted_availability  = commands->commandAvailability(u8"worker_hop_resume", vn::appfw::CommandAvailabilityContext{});
        posted_result        = commands->executeCommandAndWait(u8"worker_hop_resume");
        posted_probe_result  = commands->executeCommandAndWait(u8"factory_probe");
        posted_ran.store(true, std::memory_order_release);
    }));

    const WarningCapture warnings = captureWarnings();
    app->shutdown();

    ASSERT_TRUE(posted_ran.load(std::memory_order_acquire)) << "the posted call must run while the drain pumps";
    EXPECT_EQ(posted_availability.reason, vn::appfw::CommandAvailabilityReason::NotApplicable);
    EXPECT_EQ(posted_result.status(), vn::appfw::CommandStatus::NotApplicable);
    EXPECT_EQ(posted_probe_result.status(), vn::appfw::CommandStatus::NotApplicable);
    EXPECT_EQ(FactoryProbeCommand::s_constructions.load(std::memory_order_relaxed), 0)
      << "the drain refusal must happen before the command factory runs";
    EXPECT_NE(posted_result.message().as_std_str().find("shutting down"), std::string::npos) << posted_result.message().as_std_str();
    EXPECT_TRUE(WorkerHopResumeCommand::s_resumed_on_main.load(std::memory_order_acquire));
    EXPECT_EQ(commands->historyCount(), 1u) << "the refused run must not add a history entry";

    commands->unregisterCommand(u8"worker_hop_resume");
    commands->unregisterCommand(u8"factory_probe");
    app.reset();

    EXPECT_FALSE(warnings.contains("did not stop within the drain bound"));
    EXPECT_FALSE(warnings.contains("still running"));
}

/**
 * @brief 排空泵在等待时必须保留上界：不守取消令牌的命令仍让 `cancelAllAndWait()` 按时返回 false。
 */
TEST(HeadlessBootTest, CancelAllAndWaitStaysBoundedWhilePumpingTheApplicationThread)
{
    QStandardPaths::setTestModeEnabled(true);

    static char  arg0[] = "test_appfw";
    static char* argv[] = { arg0, nullptr };

    vn::appfw::AppConfig config;
    config.name               = u8"test_appfw_drain_bound";
    config.config_persistence = vn::appfw::ConfigPersistence::None;
    config.plugins.load       = false;

    auto app = std::make_unique<WorkingHostApplication>(config, 1, argv);
    ASSERT_NE(app, nullptr);
    auto* commands = app->commandManager();
    ASSERT_NE(commands, nullptr);
    ASSERT_TRUE(commands->registerCommand<StopIgnoringSleepCommand>(u8"stop_ignoring_sleep"));
    commands->clearHistory();

    commands->executeDetached(u8"stop_ignoring_sleep");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (commands->runningCount() == 0 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ASSERT_EQ(commands->runningCount(), 1u);

    const auto started = std::chrono::steady_clock::now();
    const bool drained = commands->cancelAllAndWait(std::chrono::milliseconds(120));
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
    EXPECT_FALSE(drained);
    EXPECT_LT(elapsed, 400) << "the pump must not extend the drain bound past its timeout";

    // The uncooperative command finishes on its own after the bound; wait for it before destroying the manager.
    while (commands->runningCount() != 0 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    EXPECT_EQ(commands->runningCount(), 0u);
    commands->unregisterCommand(u8"stop_ignoring_sleep");
    app.reset();
}

/**
 * @brief 已准入但尚未进入命令体的链不能被排空当成已完成：准入即计一次运行，排空必须等它收尾。
 *
 * The root run is counted when admission creates the chain, so a concurrent drain cannot snapshot it while
 * `liveRuns() == 0`, return true, and let the command start after the drain. The availability gate announcement is
 * held open to widen that admitted-but-not-entered window deterministically.
 */
TEST(HeadlessBootTest, DrainDoesNotConsiderAnAdmittedChainDrainedBeforeItsRootEnters)
{
    QStandardPaths::setTestModeEnabled(true);

    static char  arg0[] = "test_appfw";
    static char* argv[] = { arg0, nullptr };

    vn::appfw::AppConfig config;
    config.name               = u8"test_appfw_admitted_not_entered";
    config.config_persistence = vn::appfw::ConfigPersistence::None;
    config.plugins.load       = false;

    auto app = std::make_unique<WorkingHostApplication>(config, 1, argv);
    ASSERT_NE(app, nullptr);
    auto* commands = app->commandManager();
    ASSERT_NE(commands, nullptr);
    ASSERT_TRUE(commands->registerCommand<GateHeldLongRunningCommand>(u8"gate_held_long_running"));
    commands->clearHistory();
    GateHeldLongRunningCommand::s_ran.store(false, std::memory_order_release);

    std::atomic<bool> gate_announced{ false };
    std::atomic<bool> release_announcement{ false };
    auto              connection = commands->availability_changed.connect([&](vn::appfw::CommandManager&, vn::EventArgs&) {
        if (!gate_announced.exchange(true, std::memory_order_acq_rel)) {
            while (!release_announcement.load(std::memory_order_acquire)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
    });

    vn::appfw::CommandResult worker_result;
    std::thread              worker([&] { worker_result = commands->executeCommandAndWait(u8"gate_held_long_running"); });

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!gate_announced.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ASSERT_TRUE(gate_announced.load(std::memory_order_acquire)) << "the chain must announce its claimed slot before entering";

    const auto started = std::chrono::steady_clock::now();
    const bool drained = commands->cancelAllAndWait(std::chrono::milliseconds(120));
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
    EXPECT_FALSE(drained) << "the admitted root has not entered yet; the drain must wait for it, not report it drained";
    EXPECT_GE(elapsed, 80) << "the drain has to wait out its bound for the admitted chain";
    EXPECT_LT(elapsed, 1000) << "the drain still stays bounded";

    release_announcement.store(true, std::memory_order_release);
    worker.join();
    connection.disconnect();

    EXPECT_TRUE(GateHeldLongRunningCommand::s_ran.load(std::memory_order_acquire));
    EXPECT_EQ(worker_result.status(), vn::appfw::CommandStatus::Cancelled);
    EXPECT_EQ(commands->runningCount(), 0u);
    commands->unregisterCommand(u8"gate_held_long_running");
    app.reset();
}

/**
 * @brief 两个插件声明同一个身份（同 uuid、不同名字）：两个都照常被发现与加载，但日志点名。
 *
 * 名字不同，所以除了 uuid 没有任何检查会发现它们是同一个插件——这正是 uuid 存在的理由。
 */
TEST(HeadlessBootTest, TwoPluginsClaimingOneIdentityAreBothFoundAndReported)
{
    QStandardPaths::setTestModeEnabled(true);

    static char  arg0[] = "test_appfw";
    static char* argv[] = { arg0, nullptr };

    vn::appfw::AppConfig config;
    config.name           = u8"test_appfw";
    config.config_persistence = vn::appfw::ConfigPersistence::None;
    config.plugins.load       = false; // 同步门由用例自己调，不经过启动阶段

    vn::appfw::PluginManager::setBuiltInPluginDirectory(twinPluginDirectory());

    auto app = std::make_unique<WorkingHostApplication>(config, 1, argv);
    ASSERT_NE(app, nullptr);

    const WarningCapture warnings = captureWarnings();

    EXPECT_TRUE(app->pluginManager()->loadAll());
    EXPECT_TRUE(app->pluginManager()->isLoaded(u8"headless_boot_plugin"));
    EXPECT_TRUE(app->pluginManager()->isLoaded(u8"headless_boot_twin")) << "同一个身份的两个插件都要留下：人要看得见才能改";
    ASSERT_TRUE(warnings.contains("same identity")) << "身份冲突必须被报出来（uuid 就是为这个存在的）";
    EXPECT_TRUE(warnings.contains("headless_boot_twin")) << "告警要点名两边";

    EXPECT_TRUE(app->pluginManager()->unloadAll());
}

/**
 * @brief 注册文件里的 name/uuid 与库里的不符：身份以**库**为准 ⇒ 照常加载，日志两条警告点名注册文件。
 */
TEST(HeadlessBootTest, ARegistrationThatDisagreesWithItsLibraryIsReportedAndTheLibraryWins)
{
    QStandardPaths::setTestModeEnabled(true);

    static char  arg0[] = "test_appfw";
    static char* argv[] = { arg0, nullptr };

    vn::appfw::AppConfig config;
    config.name           = u8"test_appfw";
    config.config_persistence = vn::appfw::ConfigPersistence::None;
    config.plugins.load       = false;

    const std::filesystem::path dir = bootPluginDirectory();
    vn::appfw::PluginManager::setBuiltInPluginDirectory(dir);

    auto app = std::make_unique<WorkingHostApplication>(config, 1, argv);
    ASSERT_NE(app, nullptr);

    // 手写一份"名字与 uuid 都跟库里不符"的注册文件（安装器或人手写错就是这样）。指向库文件的注册
    // 才做这个比对：目录注册没法说清里面的每个插件是谁。
    const std::filesystem::path fixture  = VN_HEADLESS_BOOT_PLUGIN;
    const std::filesystem::path library  = dir / ("headless_boot" + fixture.extension().string());
    const std::filesystem::path registry = app->pluginRegistrationDirectory() / "mismatch.plugin";

    std::error_code ec;
    std::filesystem::create_directories(registry.parent_path(), ec);
    {
        std::ofstream stream(registry, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(stream.good()) << "写不了注册文件 '" << registry.string() << "'";
        stream << "# 用例夹具：注册文件与它指的库不一致\n";
        stream << "path = " << library.string() << "\n";
        stream << "name = not_the_real_name\n";
        stream << "uuid = 11111111-1111-4111-8111-111111111111\n";
    }

    // 注册目录是每用户共享的：用例自己收尾，免得后面跑的用例多扫到这份文件。
    struct RemoveRegistration {
        std::filesystem::path path;

        ~RemoveRegistration()
        {
            std::error_code ec;
            std::filesystem::remove(path, ec);
        }
    } remove_registration{ registry };

    const WarningCapture warnings = captureWarnings();

    EXPECT_TRUE(app->pluginManager()->loadAll());
    EXPECT_TRUE(app->pluginManager()->isLoaded(u8"headless_boot_plugin")) << "身份以库为准：照常按库里的名字加载";
    EXPECT_FALSE(app->pluginManager()->isLoaded(u8"not_the_real_name"));
    EXPECT_TRUE(warnings.contains("names plugin")) << "注册文件写的名字与库不符要报";
    EXPECT_TRUE(warnings.contains("records uuid")) << "注册文件写的 uuid 与库不符要报";
    EXPECT_TRUE(warnings.contains("mismatch")) << "要点名是哪个注册文件";

    EXPECT_TRUE(app->pluginManager()->unloadAll());
}

/**
 * @brief 收尾必须发生在应用线程上：插件正是在 `unload()` 里拆自己的窗口与图形对象。用错线程要留下一条警告 —— **只警告不拒绝**（调用者可能有自己的理由，而"拒绝收尾"比"不干净的收尾"更糟）。
 */
TEST(HeadlessBootTest, ShutdownFromAnotherThreadIsReportedAndStillRuns)
{
    QStandardPaths::setTestModeEnabled(true);

    static char  arg0[] = "test_appfw";
    static char* argv[] = { arg0, nullptr };

    vn::appfw::AppConfig config;
    config.name           = u8"test_appfw";
    config.config_persistence = vn::appfw::ConfigPersistence::None;
    config.plugins.load       = false;

    auto app = std::make_unique<WorkingHostApplication>(config, 1, argv);
    ASSERT_NE(app, nullptr);

    const WarningCapture warnings = captureWarnings();

    std::thread teardown([&app] { app->shutdown(); });
    teardown.join();

    EXPECT_TRUE(warnings.contains("not the application thread")) << "插件收尾在错的线程上必须被报出来";
    // 而且它**真的跑过**：总线已经是停的，第二次调用直接复述同一个结果（不是又等一遍）。
    EXPECT_TRUE(app->eventBus()->shutdownGracefully(std::chrono::milliseconds(10)));
}

/**
 * @brief 文档类型记下的 owner 来自**宿主的一个标签**（`Application::registrationOwner()`）：插件加载器在插件注册前后设它， 于是每个注册表不必各留一份相同的事实，管理器面板也能说清“这类文档是谁提供的”。
 */
TEST(HeadlessBootTest, ARegisteredDocumentTypeRecordsTheRegistrationOwnerTag)
{
    QStandardPaths::setTestModeEnabled(true);

    static char  arg0[] = "test_appfw";
    static char* argv[] = { arg0, nullptr };

    vn::appfw::AppConfig config;
    config.name               = u8"test_appfw_documents";
    config.config_persistence = vn::appfw::ConfigPersistence::None;
    config.plugins.load       = false; // 这里只钉“标签→注册表”这条线，不加载任何插件

    // 不扫真正的内置插件目录（那里面是 GUI 插件）：给一个空目录。
    vn::appfw::PluginManager::setBuiltInPluginDirectory(freshPluginDirectory("vn_test_appfw_documents"));

    auto app = std::make_unique<WorkingHostApplication>(config, 1, argv);
    ASSERT_NE(app, nullptr);

    auto* documents = app->documentManager();
    ASSERT_NE(documents, nullptr);

    // 没有标签时：宿主自己注册的东西，owner 是空的。
    vn::appfw::DocumentTypeRegistration host_type;
    host_type.type_id = u8"host_type";
    ASSERT_TRUE(documents->registerType(host_type));

    // 插件加载期间：加载器在插件注册前后设这个标签（这里直接设，等价于那一步）。
    app->setRegistrationOwner(u8"some_plugin");
    vn::appfw::DocumentTypeRegistration plugin_type;
    plugin_type.type_id      = u8"plugin_type";
    plugin_type.display_name = u8"插件提供的类型";
    ASSERT_TRUE(documents->registerType(plugin_type));

    const std::vector<vn::appfw::DocumentTypeInfo> types = documents->types();
    ASSERT_EQ(types.size(), 2u);
    ASSERT_EQ(types[0].type_id, u8"host_type") << "按 id 排序，与注册顺序无关";
    EXPECT_TRUE(types[0].owner.empty());
    ASSERT_EQ(types[1].type_id, u8"plugin_type");
    EXPECT_EQ(types[1].owner, u8"some_plugin") << "注册时读的是 Application 上的那一个标签";
}

/**
 * @brief A host that observes the serving beat: the boot-over notification, and where it sits among the beats.
 *
 * `startupEnd()` and `started()` are overridden only to stamp the ORDER - the notification must arrive after the
 * former (the main window is up and the startup sink is closed) and before the latter (a command-driven host serves
 * and exits inside it).
 */
class ServingProbeApplication : public vn::appfw::Application {
  public:
    using Application::Application;

    vn::async::Task<void> startupEnd() override
    {
        co_await Application::startupEnd();
        end_ran = true;
        co_return;
    }

    vn::async::Task<void> started() override
    {
        started_ran = true;
        co_await Application::started();
        co_return;
    }

    bool end_ran     = false;
    bool started_ran = false;
};

/**
 * @brief A command that only counts its runs, so "the serving beat admits a top-level execution" is one number.
 */
class BootProbeCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    vn::String name() const override
    {
        return u8"boot_probe";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext*) override
    {
        ++s_runs;
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }

    /// Number of executions since the case last reset it.
    inline static int s_runs = 0;
};

VN_OBJECT_META_IMPL(BootProbeCommand, vn::appfw::Command)

/**
 * @brief 收尾那一拍（`bootFinished()`）既能被观察、也只发一次：它落在 startupEnd() 之后、started() 之前，而那一刻
 *   序列化门已经开了，所以订阅者可以在这里起自己的第一条顶层命令。
 */
TEST(HeadlessBootTest, TheServingBeatIsAnnouncedOnceAndAdmitsATopLevelCommand)
{
    QStandardPaths::setTestModeEnabled(true);

    static char  arg0[] = "test_appfw";
    static char* argv[] = { arg0, nullptr };

    vn::appfw::AppConfig config;
    config.name               = u8"test_appfw_serving";
    config.config_persistence = vn::appfw::ConfigPersistence::None;
    config.plugins.load       = false; // 这一拍与插件无关：通知必须在没有任何插件时也发
    vn::appfw::PluginManager::setBuiltInPluginDirectory(freshPluginDirectory("vn_test_appfw_serving"));

    auto  app     = std::make_unique<ServingProbeApplication>(config, 1, argv);
    auto* manager = app->commandManager();
    ASSERT_NE(manager, nullptr);
    ASSERT_TRUE(manager->registerCommand<BootProbeCommand>(u8"boot_probe"));
    BootProbeCommand::s_runs = 0;

    int                     notifications          = 0;
    bool                    end_ran_when_announced = false;
    bool                    started_before_notice  = true;
    bool                    busy_when_announced    = true;
    vn::appfw::CommandStatus probe_status           = vn::appfw::CommandStatus::Failed;

    [[maybe_unused]] vn::Connection boot_connection = app->bootFinished().connect([&](vn::appfw::Application& started_app, vn::EventArgs&) {
        ++notifications;
        end_ran_when_announced = app->end_ran;
        started_before_notice  = app->started_ran;
        busy_when_announced    = started_app.isBusy();

        // The claim under test: a top-level command started here is ADMITTED (it would be refused inside startup()).
        const vn::appfw::CommandResult probe = started_app.commandManager()->executeCommandAndWait(u8"boot_probe");
        probe_status                         = probe.status();

        started_app.exit(0);
    });
    const int code = app->run();

    EXPECT_EQ(code, 0);
    EXPECT_EQ(notifications, 1) << "the boot is announced exactly once per successful boot";
    EXPECT_TRUE(end_ran_when_announced) << "the main window is already up (startupEnd() ran) when the announcement arrives";
    EXPECT_FALSE(started_before_notice) << "the announcement precedes the serving beat, which a command-driven host exits in";
    EXPECT_FALSE(busy_when_announced) << "the startup progress sink is closed, so the serialization gate is open";
    EXPECT_EQ(probe_status, vn::appfw::CommandStatus::Success) << "a top-level command is admitted in the handler";
    EXPECT_EQ(BootProbeCommand::s_runs, 1);

    // 画完那条顺序的另一半：started() 在通知之后照常跑到。
    EXPECT_TRUE(app->started_ran);
}

} // namespace
