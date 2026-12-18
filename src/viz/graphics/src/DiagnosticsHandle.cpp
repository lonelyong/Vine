#include <vine/graphics/DiagnosticsHandle.hpp>

#include <vine/graphics/RenderEngine.hpp>

VN_GRAPHICS_NS_BEGIN

DiagnosticsHandle::DiagnosticsHandle(weak_intrusive_ptr<RenderEngine> engine) noexcept
  : engine_(engine)
{}

bool DiagnosticsHandle::isValid() const noexcept
{
    return !engine_.expired();
}

void DiagnosticsHandle::setSink(vn::graphics::DiagnosticSink sink)
{
    if (const intrusive_ptr<RenderEngine> engine = engine_.lock()) {
        engine->setDiagnosticSink(std::move(sink));
    }
}

std::size_t DiagnosticsHandle::count() const noexcept
{
    const intrusive_ptr<RenderEngine> engine = engine_.lock();
    return engine != nullptr ? engine->diagnosticCount() : 0;
}

std::size_t DiagnosticsHandle::count(vn::graphics::DiagnosticOrigin origin) const noexcept
{
    const intrusive_ptr<RenderEngine> engine = engine_.lock();
    return engine != nullptr ? engine->diagnosticCount(origin) : 0;
}

std::size_t DiagnosticsHandle::count(vn::graphics::DiagnosticCategory category) const noexcept
{
    const intrusive_ptr<RenderEngine> engine = engine_.lock();
    return engine != nullptr ? engine->diagnosticCount(category) : 0;
}

bool DiagnosticsHandle::isClean() const noexcept
{
    const intrusive_ptr<RenderEngine> engine = engine_.lock();
    return engine == nullptr || engine->diagnosticsClean();
}

void DiagnosticsHandle::report(vn::graphics::DiagnosticSeverity severity, vn::graphics::DiagnosticCategory category, const String& message)
{
    if (const intrusive_ptr<RenderEngine> engine = engine_.lock()) {
        // THE ENGINE'S FINDING, delivered through its handle (see the header): a recipe says what it could not
        // express on the engine's behalf, so the value carries the Engine origin and the engine applies its own
        // compile/episode rule to it.
        vn::graphics::RenderDiagnostic diagnostic;
        diagnostic.origin   = vn::graphics::DiagnosticOrigin::Engine;
        diagnostic.severity = severity;
        diagnostic.category = category;
        diagnostic.message  = message;
        engine->reportEngineProblem(diagnostic);
    }
}

DiagnosticsHandle RenderEngine::diagnostics() noexcept
{
    return DiagnosticsHandle(weakRef());
}

VN_GRAPHICS_NS_END
