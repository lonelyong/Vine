// 测试夹具：没有元数据块（元数据在运行期声明）、且要求一个远高于任何宿主的框架版本。
//
// 它钉住同一条规则的另一个读者：没有块的模块要被加载才能问出元数据，宿主回答完 ABI 握手之后，
// 必须按声明的最小框架版本拒绝它——而且是在创建实例之前拒绝。
#include <vine/appfw/Plugin.hpp>
#include <vine/appfw/plugin_export.hpp>

VN_APPFW_NS_BEGIN

class FutureFrameworkDynamicPlugin : public Plugin {
    VN_OBJECT_META_DECL;
};

VN_OBJECT_META_IMPL(FutureFrameworkDynamicPlugin, Plugin)

VN_DECLARE_PLUGIN_DYNAMIC(FutureFrameworkDynamicPlugin,
                          u8"6a1b6d0e-0000-4000-8000-0000000000e3",
                          u8"future_framework_dynamic",
                          u8"Future framework (dynamic) fixture",
                          u8"0.1.0",
                          u8"999.0.0",
                          u8"Test fixture without a metadata blob that requires a newer framework",
                          u8"Vine",
                          u8"",
                          u8"",
                          u8"",
                          {})

VN_APPFW_NS_END
