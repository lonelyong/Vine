// 测试夹具：插件名里带 ':'（Windows 上它是盘符/数据流分隔符，不能出现在文件名里）。
// 用来钉住 installPlugin() 的 id 规则：名字能当文件名就用名字，不能就退回模块的 stem，
// 而不是拼出一个注册目录之外的名字或拒绝这个插件。
#include <vine/appfw/Plugin.hpp>
#include <vine/appfw/plugin_export.hpp>

VN_APPFW_NS_BEGIN

class ColonNamePlugin : public Plugin {
    VN_OBJECT_META_DECL;
};

VN_OBJECT_META_IMPL(ColonNamePlugin, Plugin)

VN_DECLARE_PLUGIN(ColonNamePlugin,
                  u8"6a1b6d0e-0000-4000-8000-000000000004",
                  u8"vn:fixture:name",
                  u8"Colon-name plugin",
                  u8"0.1.0",
                  u8"1.0.0",
                  u8"Test fixture whose name cannot be used as a file name",
                  u8"Vine",
                  u8"",
                  u8"",
                  u8"",
                  {})

VN_APPFW_NS_END
