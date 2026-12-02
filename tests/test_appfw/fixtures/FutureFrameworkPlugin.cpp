// 测试夹具：要求一个远高于任何宿主的框架版本，并且一旦被映射就 abort。
//
// 它钉住"最小框架版本"在**不映射模块**的发现路径上的答案：块里写着宿主满足不了的下限，
// 于是这个库必须只凭文件字节就被拒绝——实现一旦退回 dlopen，本进程会在这里 abort，用例响亮地失败。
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

class FutureFrameworkPlugin : public Plugin {
    VN_OBJECT_META_DECL;
};

VN_OBJECT_META_IMPL(FutureFrameworkPlugin, Plugin)

VN_DECLARE_PLUGIN(FutureFrameworkPlugin,
                  u8"6a1b6d0e-0000-4000-8000-0000000000e2",
                  u8"future_framework",
                  u8"Future framework fixture",
                  u8"0.1.0",
                  u8"999.0.0",
                  u8"Test fixture that requires a framework newer than any host: discovery must refuse it from its blob",
                  u8"Vine",
                  u8"",
                  u8"",
                  u8"",
                  {})

VN_APPFW_NS_END
