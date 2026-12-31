#include <vine/graphics/PassRegistry.hpp>

#include <vine/graphics/Plan.hpp>
#include <vine/graphics/RenderEngine.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/Scene.hpp>

VN_GRAPHICS_NS_BEGIN

PassRegistry::PassRegistry(wptr<RenderEngine> engine) noexcept
  : engine_(engine)
{}

bool PassRegistry::isValid() const noexcept
{
    return !engine_.expired();
}

PlanResult PassRegistry::applyPlan(const Plan& plan, PassScope scope, PlanScope mode)
{
    return applyPlan(plan, scope, mode, PlanWait::Refuse);
}

PlanResult PassRegistry::applyPlan(const Plan& plan, PassScope scope, PlanScope mode, const PlanWait wait)
{
    if (const sptr<RenderEngine> engine = engine_.lock()) {
        return engine->applyPlan(plan, scope, mode, wait);
    }
    return PlanResult{ PlanResult::Status::Refused, {}, PlanRefusal::EngineGone };
}

sptr<RenderPass> PassRegistry::pass(const String& name) const
{
    const sptr<RenderEngine> engine = engine_.lock();
    return engine != nullptr ? engine->pass(name) : sptr<RenderPass>();
}

sptr<RenderPass> PassRegistry::passFor(const String& name, PassScope scope) const
{
    const sptr<RenderEngine> engine = engine_.lock();
    return engine != nullptr ? engine->passFor(name, scope) : sptr<RenderPass>();
}

std::size_t PassRegistry::passCount() const
{
    const sptr<RenderEngine> engine = engine_.lock();
    return engine != nullptr ? engine->passCount() : 0;
}

std::optional<int> PassRegistry::passOrder(const sptr<RenderPass>& pass) const
{
    const sptr<RenderEngine> engine = engine_.lock();
    return engine != nullptr ? engine->passOrder(pass) : std::nullopt;
}

ContentBindOutcome PassRegistry::bindPassContent(const sptr<RenderPass>& pass, sptr<Scene> content)
{
    if (const sptr<RenderEngine> engine = engine_.lock()) {
        return engine->bindPassContent(pass, std::move(content));
    }
    // A GONE ENGINE KNOWS NO SUCH PASS: the same answer `pass` / `contentOf` give (null), and the honest one - the
    // pass is not in a table this handle can reach, so nothing changed.
    return ContentBindOutcome{ ContentBindOutcome::Status::NotRegistered };
}

rptr<Scene> PassRegistry::contentOf(const sptr<RenderPass>& pass) const
{
    const sptr<RenderEngine> engine = engine_.lock();
    return engine != nullptr ? engine->contentOf(pass) : nullptr;
}

void PassRegistry::clearOwnedBy(PassScope scope) noexcept
{
    if (const sptr<RenderEngine> engine = engine_.lock()) {
        engine->removePassesOwnedBy(scope);
    }
}

PassRegistry RenderEngine::passes(const sptr<RenderEngine>& self) noexcept
{
    return PassRegistry(wptr<RenderEngine>(self));
}

VN_GRAPHICS_NS_END
