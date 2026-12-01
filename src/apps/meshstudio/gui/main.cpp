#include <string>

#include <QCoreApplication>

#include <vine/logging/Log.hpp>
#include <vine/logging/LogSink.hpp>

#include <vine/String.hpp>

#include <vine/crash/CrashHandler.hpp>

#include <vine/apps/BuildProductId.hpp>
#include <vine/apps/ProductIdentity.hpp>
#include <vine/appfw/gui/GuiAppBuilder.hpp>
#include <vine/appfw/gui/GuiApplication.hpp>

namespace fw    = vn::appfw;
namespace apps  = vn::apps;
namespace guifw = fw::gui;

using vn::String;

namespace
{

/**
 * @brief The compiler this build used, as one "about" detail row.
 *
 * @return Version text of the compiler that compiled this translation unit.
 */
String compilerInfo()
{
#if defined(_MSC_VER)
    return String::fromUtf8(("MSVC " + std::to_string(_MSC_VER)).c_str());
#elif defined(__clang__)
    return String::fromUtf8(__clang_version__);
#elif defined(__GNUC__)
    return String::fromUtf8(__VERSION__);
#else
    return u8"unknown";
#endif
}

} // namespace

int main(int argc, char** argv)
{
    // Mesh Studio 是一个**独立产品**：身份、数据目录与用户偏好仍与其它前端共享（apps::productConfig），只有产品 id
    // 不同 —— 它选中 plugins/vine/<id>，共享域里的外壳与渲染后端照常加载。id 由构建给出
    // （vn_add_product(... ID meshstudio) -> apps::kProductId），前端不重复写一遍。
    // 界面、关于与崩溃身份由本翻译单元声明；启动、插件加载与命令派发仍归框架（见 appfw-app-hosts.md §2.1）。
    fw::AppConfig config = apps::productConfig(apps::ProductIdentity{
        .display_name = u8"Vine Mesh Studio",
        .product_id   = String::fromUtf8(apps::kProductId),
        .description  = u8"Vine mesh inspection and processing",
    });
    // 启动框：显示到 startupEnd() 为止，期间报告正在启动/正在加载哪个插件。
    config.splash.enabled = true;

    // “关于”只有本产品展示的内容在这里声明一次：logo 来自 app_shell 注册的资源，构建事实由本翻译单元汇总。
    config.info.logo = ":/icons/about.svg";
    config.info.build_facts = {
        { u8"Qt", String::fromUtf8(qVersion()) },
        { u8"编译器", compilerInfo() },
        { u8"构建", apps::buildKind() },
    };

    // 崩溃报告属于进程，不属于界面，所以在 createGuiApplication() 之前装好：此后无论崩在 Qt 初始化、插件加载、
    // 启动阶段还是渲染循环里，留下的都是同一份报告。文件名列产品，多个前端共用 bin/ 时不互相覆盖。
    {
        vn::crash::Config crash_config;
        crash_config.app_name = String::fromUtf8(apps::kProductId);
        crash_config.context  = { apps::crashIdentityLine(config.info) };
        vn::crash::install(crash_config);
    }

    auto app = guifw::createGuiApplication(config, argc, argv);

    // 日志落在共享数据目录下，文件名列产品：多个前端同时运行时不把彼此的日志搅在一起。
    ::vn::logging::initDefault(::vn::logging::LogConfig{
        .level = ::vn::logging::LogLevel::Info,
        .sinks = {
            ::vn::logging::LogSink::console(),
            ::vn::logging::LogSink::dailyFile(app->dataDirectory() / "logs" / "vine-meshstudio.log"),
        },
    });

    // 其余归框架：run() 把事件循环跑起来，再由队列里的启动步上屏、等首帧、加载插件，最后结束启动阶段。
    return app->run();
}
