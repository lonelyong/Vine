#include <vine/graphics/OutputRegistry.hpp>

#include <vine/graphics/RenderEngine.hpp>
#include <vine/graphics/RenderTarget.hpp>

VN_GRAPHICS_NS_BEGIN

OutputRegistry::OutputRegistry(wptr<RenderEngine> engine) noexcept
  : engine_(engine)
{}

bool OutputRegistry::isValid() const noexcept
{
    return !engine_.expired();
}

void OutputRegistry::publish(const String& name, sptr<RenderTarget> target)
{
    if (const sptr<RenderEngine> engine = engine_.lock()) {
        engine->publish(name, std::move(target), engine);
    }
}

rptr<RenderTarget> OutputRegistry::resolve(const String& name) const
{
    const sptr<RenderEngine> engine = engine_.lock();
    return engine != nullptr ? engine->resolve(name) : nullptr;
}

void OutputRegistry::unpublish(const String& name)
{
    if (const sptr<RenderEngine> engine = engine_.lock()) {
        engine->unpublish(name);
    }
}

rptr<RenderTarget> OutputRegistry::transientTarget(const String& identity) const
{
    const sptr<RenderEngine> engine = engine_.lock();
    return engine != nullptr ? engine->transientTarget(identity) : nullptr;
}

std::size_t OutputRegistry::transientCount() const noexcept
{
    const sptr<RenderEngine> engine = engine_.lock();
    return engine != nullptr ? engine->transientTargetCount() : 0;
}

OutputRegistry RenderEngine::outputs(const sptr<RenderEngine>& self) noexcept
{
    return OutputRegistry(wptr<RenderEngine>(self));
}

VN_GRAPHICS_NS_END
