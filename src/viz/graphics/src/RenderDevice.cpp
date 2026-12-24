#include <vine/graphics/RenderDevice.hpp>

#include <algorithm>
#include <memory>

#include "DiagnosticsState.hpp"

VN_GRAPHICS_NS_BEGIN

sptr<ImageRef> RenderDevice::makeReadbackImage(const sptr<RenderTarget>& target, int attachment, ImageRef::Kind kind)
{
    // A DERIVATION of the image verb, not a second readback path: the short spelling names the same image a pass input
    // does, for the length of one call. An empty target stays unbound, which the backend answers as Invalid - the answer
    // a caller with no target needs either way.
    auto image = vn::make_shared<ImageRef>(String(u8"(readback)"), kind);
    if (target != nullptr) {
        image->bind(target, attachment);
    }
    return image;
}

void RenderDevice::setDiagnosticsRoute(Diagnostics& route)
{
    // A SHARED ROUTE STATE, NOT A BORROWED POINTER: a device may be driven by several engines (they borrow it, see
    // the class note), each with its own route, and every report goes to every one of them - so a second engine
    // cannot take the first one's count away. The snapshot is replaced under the lock and read as one value, so a
    // report on another thread either sees this route or does not, never a torn list; and an in-flight report holds
    // the shared state, so removing and destroying the engine's route cannot invalidate it.
    const std::shared_ptr<detail::DiagnosticsState> state = route.state_;
    if (state == nullptr) {
        return;
    }
    const std::lock_guard<std::mutex> lock(routes_mutex_);
    const std::shared_ptr<const BorrowedRoutes> current = borrowed_routes_;
    if (std::find(current->begin(), current->end(), state) != current->end()) {
        return; // the same engine re-installing its own route is not a second installation
    }
    auto next = std::make_shared<BorrowedRoutes>(*current);
    next->push_back(state);
    borrowed_routes_ = std::move(next);
}

void RenderDevice::removeDiagnosticsRoute(Diagnostics& route)
{
    const std::shared_ptr<detail::DiagnosticsState> state = route.state_;
    if (state == nullptr) {
        return;
    }
    const std::lock_guard<std::mutex> lock(routes_mutex_);
    const std::shared_ptr<const BorrowedRoutes> current = borrowed_routes_;
    auto next = std::make_shared<BorrowedRoutes>();
    next->reserve(current->size());
    for (const std::shared_ptr<detail::DiagnosticsState>& entry : *current) {
        if (entry != state) {
            next->push_back(entry);
        }
    }
    if (next->size() != current->size()) {
        borrowed_routes_ = std::move(next);
    }
}

void RenderDevice::setDiagnosticSink(DiagnosticSink sink)
{
    owned_route_.setSink(std::move(sink));
}

DiagnosticSink RenderDevice::diagnosticSink() const
{
    // The sink this device's reports actually reach: an engine that installed one speaks for the device it borrowed -
    // that is what handing the route over means - and the device's own sink is the answer when no engine did. With
    // several engines borrowing one device, the first non-empty one answers; the reports reach all of them.
    // A COPY, because a route's sink may be replaced from another thread while this reads it (see Diagnostics).
    std::shared_ptr<const BorrowedRoutes> routes;
    {
        const std::lock_guard<std::mutex> lock(routes_mutex_);
        routes = borrowed_routes_;
    }
    for (const std::shared_ptr<detail::DiagnosticsState>& borrowed : *routes) {
        DiagnosticSink sink = borrowed->sink();
        if (sink) {
            return sink;
        }
    }
    return owned_route_.sink();
}

std::size_t RenderDevice::diagnosticCount() const
{
    return static_cast<std::size_t>(owned_route_.total());
}

std::size_t RenderDevice::diagnosticCount(DiagnosticCategory category) const
{
    return static_cast<std::size_t>(owned_route_.count(category));
}

void RenderDevice::reportDiagnostic(const RenderDiagnostic& diagnostic)
{
    // Counting and forwarding are the route's business (see Diagnostics.hpp): the count is what a phase
    // gates on, and a host that never installed a sink must still be able to see that something
    // happened. Every borrowed route gets the same report, so each engine's count is complete. The snapshot is
    // copied under the lock and the routes are invoked after it is released: a sink may re-enter the device, and
    // a concurrent route removal cannot invalidate the states this call already holds.
    owned_route_.report(diagnostic);
    std::shared_ptr<const BorrowedRoutes> routes;
    {
        const std::lock_guard<std::mutex> lock(routes_mutex_);
        routes = borrowed_routes_;
    }
    for (const std::shared_ptr<detail::DiagnosticsState>& borrowed : *routes) {
        borrowed->report(diagnostic);
    }
}

void RenderDevice::reportDiagnostic(DiagnosticSeverity severity, DiagnosticCategory category, const String& message)
{
    // THE MIGRATION FORM (see the header): the caller named no finer cause than the category.
    RenderDiagnostic diagnostic;
    diagnostic.severity = severity;
    diagnostic.category = category;
    diagnostic.message  = message;
    reportDiagnostic(diagnostic);
}

VN_GRAPHICS_NS_END
