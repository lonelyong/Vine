#include <vine/graphics/OutputRegistry.hpp>

#include <vine/graphics/RenderEngine.hpp>
#include <vine/graphics/RenderTarget.hpp>

VN_GRAPHICS_NS_BEGIN

OutputRegistry::OutputRegistry(weak_intrusive_ptr<RenderEngine> engine) noexcept
  : engine_(engine)
{}

bool OutputRegistry::isValid() const noexcept
{
    return !engine_.expired();
}

void OutputRegistry::publish(const String& name, intrusive_ptr<RenderTarget> target)
{
    if (const intrusive_ptr<RenderEngine> engine = engine_.lock()) {
        engine->publish(name, std::move(target));
    }
}

raw_ptr<RenderTarget> OutputRegistry::resolve(const String& name) const
{
    const intrusive_ptr<RenderEngine> engine = engine_.lock();
    return engine != nullptr ? engine->resolve(name) : nullptr;
}

void OutputRegistry::unpublish(const String& name)
{
    if (const intrusive_ptr<RenderEngine> engine = engine_.lock()) {
        engine->unpublish(name);
    }
}

raw_ptr<RenderTarget> OutputRegistry::transientTarget(const String& identity) const
{
    const intrusive_ptr<RenderEngine> engine = engine_.lock();
    return engine != nullptr ? engine->transientTarget(identity) : nullptr;
}

std::size_t OutputRegistry::transientCount() const noexcept
{
    const intrusive_ptr<RenderEngine> engine = engine_.lock();
    return engine != nullptr ? engine->transientTargetCount() : 0;
}

OutputRegistry RenderEngine::outputs() noexcept
{
    return OutputRegistry(weakRef());
}

VN_GRAPHICS_NS_END
