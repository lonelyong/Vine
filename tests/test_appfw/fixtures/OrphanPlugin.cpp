// 测试夹具：一个声明了缺失依赖的插件。
//
// 用例把它摆进程序自带插件目录，钉住"必选插件在扫描/依赖计划阶段就注定加载不了"的失败路径：
// 计划阶段即判失败（不需要走到实例化），同目录里完好的自带插件也不实例化（fail fast），
// 且一次失败的装载不会把失败留给下一趟（requiredLoadFailure() 每趟开始时清零）。
#include <vine/appfw/Plugin.hpp>
#include <vine/appfw/plugin_export.hpp>

VN_APPFW_NS_BEGIN

class OrphanPlugin : public Plugin {};

VN_DECLARE_PLUGIN(OrphanPlugin,
                  u8"6a1b6d0e-0000-4000-8000-0000000000f3",
                  u8"headless_boot_orphan",
                  u8"Headless boot orphan",
                  u8"0.1.0",
                  u8"1.0.0",
                  u8"Test fixture declaring a dependency no plugin provides",
                  u8"Vine",
                  u8"",
                  u8"",
                  u8"",
                  { u8"absent_dependency_plugin" })

VN_APPFW_NS_END
