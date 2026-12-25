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

PlanResult PassRegistry::apply(const Plan& plan, const void* owner, PlanScope scope)
{
    return apply(plan, owner, scope, PlanWait::Refuse);
}

PlanResult PassRegistry::apply(const Plan& plan, const void* owner, PlanScope scope, const PlanWait wait)
{
    if (const sptr<RenderEngine> engine = engine_.lock()) {
        return engine->applyPlan(plan, owner, scope, wait, engine);
    }
    PlanResult refused;
    refused.outcome = PlanResult::Outcome::Refused;
    refused.refusal = PlanRefusal::EngineGone;
    return refused;
}

sptr<RenderPass> PassRegistry::find(const String& name) const
{
    const sptr<RenderEngine> engine = engine_.lock();
    return engine != nullptr ? engine->pass(name) : sptr<RenderPass>();
}

sptr<RenderPass> PassRegistry::findFor(const String& name, const void* owner) const
{
    const sptr<RenderEngine> engine = engine_.lock();
    return engine != nullptr ? engine->passFor(name, owner) : sptr<RenderPass>();
}

std::size_t PassRegistry::count() const
{
    const sptr<RenderEngine> engine = engine_.lock();
    return engine != nullptr ? engine->passCount() : 0;
}

std::optional<int> PassRegistry::orderOf(const sptr<RenderPass>& pass) const
{
    const sptr<RenderEngine> engine = engine_.lock();
    return engine != nullptr ? engine->passOrder(pass) : std::nullopt;
}

ContentBindOutcome PassRegistry::bindContent(const sptr<RenderPass>& pass, sptr<Scene> content)
{
    if (const sptr<RenderEngine> engine = engine_.lock()) {
        return engine->bindPassContent(pass, std::move(content), engine);
    }
    // A GONE ENGINE KNOWS NO SUCH PASS: the same answer `find` / `contentOf` give (null), and the honest one - the
    // pass is not in a table this handle can reach, so nothing changed.
    return ContentBindOutcome{};
}

rptr<Scene> PassRegistry::contentOf(const sptr<RenderPass>& pass) const
{
    const sptr<RenderEngine> engine = engine_.lock();
    return engine != nullptr ? engine->contentOf(pass) : nullptr;
}

void PassRegistry::clearOwnedBy(const void* owner) noexcept
{
    if (const sptr<RenderEngine> engine = engine_.lock()) {
        engine->removePassesOwnedBy(owner, engine);
    }
}

PassRegistry RenderEngine::passes(const sptr<RenderEngine>& self) noexcept
{
    return PassRegistry(wptr<RenderEngine>(self));
}

VN_GRAPHICS_NS_END
