#include <vine/graphics/PassRegistry.hpp>

#include <vine/graphics/Plan.hpp>
#include <vine/graphics/RenderEngine.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/Scene.hpp>

VN_GRAPHICS_NS_BEGIN

PassRegistry::PassRegistry(weak_intrusive_ptr<RenderEngine> engine) noexcept
  : engine_(engine)
{}

bool PassRegistry::isValid() const noexcept
{
    return !engine_.expired();
}

PlanResult PassRegistry::apply(const Plan& plan, const void* owner, PlanScope scope)
{
    if (const intrusive_ptr<RenderEngine> engine = engine_.lock()) {
        return engine->applyPlan(plan, owner, scope);
    }
    PlanResult refused;
    refused.outcome = PlanResult::Outcome::Refused;
    refused.refusal = PlanRefusal::EngineGone;
    return refused;
}

raw_ptr<RenderPass> PassRegistry::find(const String& name) const
{
    const intrusive_ptr<RenderEngine> engine = engine_.lock();
    return engine != nullptr ? engine->pass(name) : nullptr;
}

raw_ptr<RenderPass> PassRegistry::findFor(const String& name, const void* owner) const
{
    const intrusive_ptr<RenderEngine> engine = engine_.lock();
    return engine != nullptr ? engine->passFor(name, owner) : nullptr;
}

std::size_t PassRegistry::count() const
{
    const intrusive_ptr<RenderEngine> engine = engine_.lock();
    return engine != nullptr ? engine->passCount() : 0;
}

std::optional<int> PassRegistry::orderOf(raw_ptr<RenderPass> pass) const
{
    const intrusive_ptr<RenderEngine> engine = engine_.lock();
    return engine != nullptr ? engine->passOrder(pass) : std::nullopt;
}

ContentBindOutcome PassRegistry::bindContent(raw_ptr<RenderPass> pass, intrusive_ptr<Scene> content)
{
    if (const intrusive_ptr<RenderEngine> engine = engine_.lock()) {
        return engine->bindPassContent(pass, std::move(content));
    }
    // A GONE ENGINE KNOWS NO SUCH PASS: the same answer `find` / `contentOf` give (null), and the honest one - the
    // pass is not in a table this handle can reach, so nothing changed.
    return ContentBindOutcome{};
}

raw_ptr<Scene> PassRegistry::contentOf(raw_ptr<RenderPass> pass) const
{
    const intrusive_ptr<RenderEngine> engine = engine_.lock();
    return engine != nullptr ? engine->contentOf(pass) : nullptr;
}

void PassRegistry::clearOwnedBy(const void* owner) noexcept
{
    if (const intrusive_ptr<RenderEngine> engine = engine_.lock()) {
        engine->removePassesOwnedBy(owner);
    }
}

PassRegistry RenderEngine::passes() noexcept
{
    return PassRegistry(weakRef());
}

VN_GRAPHICS_NS_END
