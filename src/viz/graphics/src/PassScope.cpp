#include <vine/graphics/PassScope.hpp>

#include <atomic>

VN_GRAPHICS_NS_BEGIN

PassScope PassScope::create() noexcept
{
    // ONE COUNTER FOR THE PROCESS: the function is exported from the module, so every caller (the SDK, appfw and a
    // host) shares the same sequence; an inline function-local counter would give each shared object its own number
    // space and let two contributors mint the same token.
    static std::atomic<std::uint64_t> s_next{ 1 };
    return PassScope(s_next.fetch_add(1, std::memory_order_relaxed));
}

VN_GRAPHICS_NS_END
