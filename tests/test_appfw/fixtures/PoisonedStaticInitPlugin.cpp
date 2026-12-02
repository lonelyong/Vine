// 测试夹具：静态初始化直接 abort 的插件。
//
// 它存在的唯一目的是钉住"发现不执行插件的静态初始化"：宿主只读模块文件里的元数据块，就不该把这个模块映射进来。
// 一旦实现退回 dlopen，本进程会在这里 abort——用例失败得很响，而不是悄悄降级。
#include <vine/appfw/Plugin.hpp>
#include <vine/appfw/plugin_export.hpp>

#include <cstdlib>

namespace
{

/**
 * @brief 一个只有"被加载就炸"这一条行为的全局对象。
 */
struct PoisonPill {
    PoisonPill() { std::abort(); }
};

const PoisonPill s_poison_pill;

} // namespace

VN_APPFW_NS_BEGIN

class PoisonedStaticInitPlugin : public Plugin {
    VN_OBJECT_META_DECL;
};

VN_OBJECT_META_IMPL(PoisonedStaticInitPlugin, Plugin)

VN_DECLARE_PLUGIN(PoisonedStaticInitPlugin,
                  u8"6a1b6d0e-0000-4000-8000-0000000000e1",
                  u8"poisoned_static_init",
                  u8"Poisoned static initializer",
                  u8"0.1.0",
                  u8"1.0.0",
                  u8"Test fixture whose static initializer aborts: discovery must read its metadata blob instead",
                  u8"Vine",
                  u8"",
                  u8"",
                  u8"",
                  {})

VN_APPFW_NS_END
