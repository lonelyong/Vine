#include <vine/graphics/DiagnosticsHandle.hpp>

#include <vine/graphics/RenderEngine.hpp>

VN_GRAPHICS_NS_BEGIN

DiagnosticsHandle::DiagnosticsHandle(wptr<RenderEngine> engine) noexcept
  : engine_(engine)
{}

bool DiagnosticsHandle::isValid() const noexcept
{
    return !engine_.expired();
}

void DiagnosticsHandle::setDiagnosticSink(vn::graphics::DiagnosticSink sink)
{
    if (const sptr<RenderEngine> engine = engine_.lock()) {
        engine->setDiagnosticSink(std::move(sink));
    }
}

std::size_t DiagnosticsHandle::diagnosticCount() const noexcept
{
    const sptr<RenderEngine> engine = engine_.lock();
    return engine != nullptr ? engine->diagnosticCount() : 0;
}

std::size_t DiagnosticsHandle::diagnosticCount(vn::graphics::DiagnosticOrigin origin) const noexcept
{
    const sptr<RenderEngine> engine = engine_.lock();
    return engine != nullptr ? engine->diagnosticCount(origin) : 0;
}

std::size_t DiagnosticsHandle::diagnosticCount(vn::graphics::DiagnosticCategory category) const noexcept
{
    const sptr<RenderEngine> engine = engine_.lock();
    return engine != nullptr ? engine->diagnosticCount(category) : 0;
}

bool DiagnosticsHandle::diagnosticsClean() const noexcept
{
    const sptr<RenderEngine> engine = engine_.lock();
    return engine == nullptr || engine->diagnosticsClean();
}

void DiagnosticsHandle::reportEngineProblem(vn::graphics::DiagnosticSeverity severity, vn::graphics::DiagnosticCategory category, const String& message)
{
    if (const sptr<RenderEngine> engine = engine_.lock()) {
        // THE ENGINE'S FINDING, delivered through its handle (see the header): a recipe says what it could not
        // express on the engine's behalf, so the value carries the Engine origin and the engine applies its own
        // compile/episode rule to it.
        vn::graphics::RenderDiagnostic diagnostic;
        diagnostic.origin   = vn::graphics::DiagnosticOrigin::Engine;
        diagnostic.severity = severity;
        diagnostic.category = category;
        diagnostic.message  = message;
        engine->reportDiagnostic(diagnostic);
    }
}

void DiagnosticsHandle::reportEngineProblem(const vn::graphics::RenderDiagnostic& diagnostic)
{
    if (const sptr<RenderEngine> engine = engine_.lock()) {
        vn::graphics::RenderDiagnostic forwarded = diagnostic;
        forwarded.origin                          = vn::graphics::DiagnosticOrigin::Engine;
        engine->reportDiagnostic(forwarded);
    }
}

DiagnosticsHandle RenderEngine::diagnostics(const sptr<RenderEngine>& self) noexcept
{
    return DiagnosticsHandle(wptr<RenderEngine>(self));
}

VN_GRAPHICS_NS_END
