#pragma once
#include "graphics_global.hpp"

#include <vine/Ptr.hpp>

#include "RenderDevice.hpp"
#include "RenderFrameExecutor.hpp"

VN_GRAPHICS_NS_BEGIN

class RenderTarget;

/**
 * @brief The backend a factory returns: ONE object answering the three faces a renderer is made of.
 *
 * @details
 * - WHY IT STILL EXISTS. The three questions a renderer answers are separate contracts - what a GPU has
 *   (RenderDevice), how a frame comes out (RenderFrameExecutor), and how a window is presented (WindowPresentTarget,
 *   created by the device) - and they are separate because they change for different reasons and live for different
 *   times: a device outlives every window on top of it, and a window outlives no frame it is not named by. Today one
 *   object answers the first two and PRODUCES the third: `createSurfaceTarget` creates one target per window, and the
 *   device is not one of them. This type is the aggregate a RenderBackendFactory returns, what the engine is handed
 *   (RenderEngine::setDevice), and what a test double implements. Splitting the contracts is what lets a device hand
 *   out another window, or run frames for several areas, without any of the three having to be re-spelled - the
 *   aggregate keeps compiling for a backend that does all three at once, and a backend whose frame path has no window
 *   at all (a frame that names no target is the off-screen form, see RenderFrameExecutor::executeFrame) is simply one
 *   that hands out no surface.
 * - WHAT A HOST SEES. A host talks to the faces: it asks the device what it can do (RenderDevice::capabilities), asks
 *   it for a window (RenderDevice::createSurfaceTarget - the target an area then holds, see
 *   RenderArea::bindTarget), announces what it will draw into (RenderDevice::setRenderTarget), and drives frames
 *   through the executor (RenderFrameExecutor::executeFrame) the device hands out (RenderDevice::executor).
 *   Everything those faces document applies here: the one-wire frame value, the optional window half, the borrowed
 *   arguments of a frame, what may be retained, the threading rules and the failure rules.
 * - RenderBackend is reference-counted: factories return an sptr and RenderEngine keeps its own reference,
 *   so ownership and lifetime are explicit.
 * - THREAD [HOST SERIALIZED] / [ANY-THREAD WAIT]: no verbs of its own; each base keeps its labels - device
 *   lifecycle (`RenderDevice::initialize` / `shutdown`) is the creator's serialized act, device host verbs and frame
 *   bodies are `ANY-THREAD WAIT` (or `ANY-THREAD LOCKED` for locked/parked releases), and a frame executor
 *   serializes one frame in flight per executor.
 *
 * @note
 * - THIS HEADER NAMES EXACTLY THE TWO CONTRACTS IT COMPOSES: the pass model, the frame value and the
 *   window target reach a host through their own headers (RenderPass.hpp, FrameDescription.hpp,
 *   WindowPresentTarget.hpp, each of which the base contracts already include where they use them). A host that
 *   drives a device without the pass model therefore does not have to compile it in - the same ordering caveat
 *   `graphics-architecture.md` 2.15 gives for a public fact.
 */
class VN_GRAPHICS_API RenderBackend : public RenderDevice, public RenderFrameExecutor {

  public:
    virtual ~RenderBackend() = default;
};

VN_GRAPHICS_NS_END
