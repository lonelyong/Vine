#include "SurfaceLedger.hpp"

#include <vine/graphics/PresentTarget.hpp>
#include <vine/graphics/RenderArea.hpp>
#include <vine/graphics/RenderBackend.hpp>
#include <vine/graphics/RenderEngine.hpp>
#include <vine/graphics/WindowPresentTarget.hpp>

#include "EngineDiagnostics.hpp"

VN_GRAPHICS_NS_BEGIN

namespace detail
{

SurfaceLedger::SurfaceLedger(Diagnostics& diagnostics) noexcept
  : diagnostics_(diagnostics)
{}

SurfaceLedger::~SurfaceLedger() = default;

sptr<RenderArea> SurfaceLedger::createArea(const sptr<RenderEngine>& engine)
{
    // ONE engine drives ONE area, and the ledger owns it (see the class note): the relation has an owner instead of a
    // paragraph of documentation, so "the area must die first" and "a second area is refused" stop being conventions.
    // A second area is refused rather than silently taking over - the first one would keep declaring its picture into
    // a frame that no longer resolves it, and its own size would stop being the one the passes lay out on, both
    // silent.
    if (area_ != nullptr) {
        if (area_refused_.shouldReport()) {
            diagnostics_.report(engineProblem(u8"engine.area.second_refused",
                                              DiagnosticCategory::UnsupportedRequest,
                                              u8"RenderEngine::createArea: this engine already drives one render area, so a "
                                              u8"second one was refused - an engine drives one area, and a second window wants "
                                              u8"its own engine (one device may serve several engines)"));
        }
        return nullptr;
    }
    auto area = vn::make_shared<RenderArea>(engine);
    area_     = area;
    return area;
}

void SurfaceLedger::attach(RenderBackend& device)
{
    // A device that brings up a window of its OWN (the host named none) is asked for that target here, once: the
    // frame path has to have something to present through, and the device is the party that knows whether it
    // presents at all (see RenderDevice::createSurfaceTarget). A device that presents nothing answers
    // `NoPresentation` with no target and NO report - a display-less device is a first-class state, and the frame
    // path then presents nowhere. An AREA that holds one keeps it (a host that bound a target is never overridden);
    // an engine with no area at all keeps the answer here, because its frames still have to name a target when the
    // device presents through a window of its own.
    if (area_ != nullptr) {
        if (!area_->hasTarget()) {
            const SurfaceTargetResult own = device.createSurfaceTarget({});
            if (own.ok()) {
                area_->bindTarget(own.target);
            }
        }
    }
    else if (own_target_ == nullptr) {
        own_target_ = device.createSurfaceTarget({}).target;
    }
}

void SurfaceLedger::detach()
{
    // The target is one of the device's objects, so nothing may be left naming it: the creator may destroy it right
    // after this call (see RenderEngine::shutdown).
    if (area_ != nullptr) {
        area_->bindTarget(nullptr);
    }
    own_target_         = nullptr;
    applied_target_     = nullptr;
    applied_generation_ = 0;
    applied_width_      = 0;
    applied_height_     = 0;
}

rptr<RenderArea> SurfaceLedger::area() const noexcept
{
    return area_.get();
}

bool SurfaceLedger::hasArea() const noexcept
{
    return area_ != nullptr;
}

SurfaceLedger::FrameTarget SurfaceLedger::frameTarget() const noexcept
{
    // THE CONTENT SIDE'S BINDING, READ ONCE AT THE FRAME HEAD: the area owns the target and its token, while the
    // engine half receives the captured value; no host binding ever writes the applied cache below.
    FrameTarget binding;
    if (area_ != nullptr && area_->target_ != nullptr) {
        binding.target     = area_->target_;
        binding.generation = area_->target_generation_;
        return binding;
    }
    binding.target = own_target_;
    return binding;
}

void SurfaceLedger::applyFrameSize(const FrameTarget& binding, int width, int height)
{
    // THE WINDOW HALF OF THE SIZE FOLLOWS THE FRAME (design 2.12): the size is the FRAME's (taken when it started, see
    // EngineFrame), so a host resizing while this frame is answered costs the NEXT frame its resize and leaves this
    // one whole. The swapchain is told here, at the frame's head, once per changed size - it is the one place a frame
    // waits on the device, and a host resizing twice between two frames costs one resize instead of two.
    if (binding.target == nullptr || width <= 0 || height <= 0) {
        return;
    }
    if (binding.target == applied_target_ && binding.generation == applied_generation_ && width == applied_width_ &&
        height == applied_height_) {
        return;
    }
    binding.target->resize(width, height);
    applied_target_     = binding.target;
    applied_generation_ = binding.generation;
    applied_width_      = width;
    applied_height_     = height;
}

void SurfaceLedger::forgetFrameSize() noexcept
{
    applied_target_     = nullptr;
    applied_generation_ = 0;
    applied_width_      = 0;
    applied_height_     = 0;
}

int SurfaceLedger::width() const noexcept
{
    // The AREA owns the announcement (RenderArea::resize): one fact, one home. Read it from there rather than keep
    // a second copy the two could drift on.
    return area_ != nullptr ? area_->width_ : 0;
}

int SurfaceLedger::height() const noexcept
{
    return area_ != nullptr ? area_->height_ : 0;
}

double SurfaceLedger::pixelRatio() const noexcept
{
    // The area owns the announcement (RenderArea::resize); this asks it rather than keeping a second copy, so a
    // working area and the value the frame context reports cannot disagree.
    return area_ != nullptr ? area_->pixelRatio() : 1.0;
}

} // namespace detail

VN_GRAPHICS_NS_END
