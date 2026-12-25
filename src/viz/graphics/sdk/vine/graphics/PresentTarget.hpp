#pragma once
#include "graphics_global.hpp"

VN_GRAPHICS_NS_BEGIN

/**
 * @brief What became of a frame's picture (see PresentTarget::present).
 *
 * @details
 * - THE ANSWERS ARE DIFFERENT FACTS, not degrees of failure:
 *   - #Presented: the platform accepted it - the frame reached a window (or, for a presenter that is not a window, the
 *     place it sends to). It does NOT mean "on the glass" (that needs a present-timing extension this tree does not
 *     require), only that the presentation path took it.
 *   - #Skipped: there was nothing to present into - a device that presents nothing, an engine with no area, a frame a
 *     host named no target for. A first-class state (an offline bake, a display-less run), not an error.
 *   - #Outdated: there WAS a surface, the swapchain no longer matched it (the window was resized, the surface's own
 *     extent moved), and the picture did not reach it. NOTHING IS BROKEN and nothing is lost for good: the engine
 *     forgets the size it announced, the backend rebuilds the chain from the extent the SURFACE states, and the NEXT
 *     frame draws the same content into it (see RenderEngine::runEngineHalf). There is no retry inside this frame -
 *     that would be a second recording and submission, i.e. a second frame by every count this engine reports. A host
 *     normally never needs to ACT on this answer, and owes no move if it does read it. It is separate from #Lost because the two
 *     ask a host for opposite things: this one for nothing, #Lost for a re-attach.
 *   - #Lost: there WAS a surface, and the picture did not reach it for a reason a rebuild cannot fix - the surface is
 *     gone (the window was destroyed under it), the platform refused the present, or the device is lost. The picture is
 *     lost, the frame is over, and the host's move is to re-attach (see `.ai/design/graphics-threading.md` F9).
 * - #Refused and #Failed are the engine's own answers, and they differ in what a host can do: #Refused says another
 *   frame was already being recorded (drive one frame at a time), #Failed says the engine half threw (read the
 *   diagnostic - the picture will not come back by re-attaching the surface).
 * - Why a VALUE and not a diagnostic: a lost frame is the one thing a host must ACT on (re-attach) while frames keep
 *   running, so it travels with the frame it belongs to (RenderEngine::presentRecord) instead of becoming a message a
 *   reader has to correlate with a frame number. #Outdated travels the same way for the opposite reason: it is the
 *   answer that needs NO host move, so it must not be mistaken for one that does.
 */
enum class PresentOutcome : std::uint8_t
{
    Presented, // The platform accepted the frame's picture.
    Skipped,   // There was nothing to present into (no target, or a device that presents nothing).
    Outdated,  // The surface changed under the swapchain: rebuild it and present the same picture again (no loss).
    Lost,      // There was a surface and the picture did not reach it, for a reason a rebuild cannot fix.
    Refused,   // The device did not RECORD the frame at all: the calling thread already drives one, so
               // nothing was drawn and nothing was presented.
    Failed,    // The ENGINE could not finish the frame: its engine half threw, so nothing was drawn and nothing was
               // presented. Re-attaching does not help (that is #Lost) - the diagnostic the engine reported says
               // what threw, and the frame is over.
};

/**
 * @brief A target a frame is PRESENTED through: the one contract every presenter implements.
 *
 * @details
 * - WHAT IT IS FOR. A frame's execution (see RenderFrameExecutor::executeFrame) says what a frame IS; a presenter
 *   says where the picture goes once there is somewhere to put it: it takes the announced surface size (resize) and
 *   it is what a finished frame is handed to (present). Those two verbs are what a frame's tail needs, and they are
 *   ALL this contract has - which is what lets a presenter that is not a window exist at all.
 * - A WINDOW IS ONE IMPLEMENTATION (WindowPresentTarget), and the window's own questions - its native handle, the
 *   re-announcement after a platform recreation - live THERE, because a host that owns a window is the only party
 *   that asks them. A presenter that encodes and sends a frame, or that captures it to a file, implements this
 *   contract and nothing else: the frame, the area and the engine never learn which kind they were handed.
 * - WHO DRIVES ONE. The EXECUTOR calls present() once per frame it ran (RenderFrameExecutor::executeFrame): the
 *   frame is whole when that call returns, so a host that drove a frame never presents it itself - not the engine
 *   (RenderEngine::frame()), not a host driving one pass (RenderPass::execute()). A device that presents nothing
 *   hands out no presenter at all (RenderDevice::createSurfaceTarget answers "no presentation" - see
 *   Capabilities::presentation), and a frame that names none presents nowhere: a first-class state (an offline bake,
 *   a display-less run), not an empty implementation of the two calls below waiting to be written.
 * - THREAD [HOST SERIALIZED] (default): one presenter is never called by two host threads at once. The frame's
 *   engine half calls `resize` at the frame head (only when target, binding token or extent changed) and `present`
 *   at the frame tail, inside the frame interval; a host driving a device itself serializes its own calls with
 *   frames. Lifetime follows the DEVICE's rules: a presenter outlives neither the surface it presents through nor
 *   the device that made it.
 */
class VN_GRAPHICS_API PresentTarget {
  public:
    virtual ~PresentTarget() = default;

    /** @brief Announces a change of the surface size.
     *
     * @details
     * - The surface itself owns its size, so the authority order is surface > announcement > default: a presenter
     *   whose surface belongs to a window system (an embedded host window, a swapchain) FOLLOWS THAT SURFACE and uses
     *   this call to re-derive what hangs off the size, whereas one that owns its surface (headless, or it created
     *   the window itself) applies the announcement.
     * - WHO CALLS IT: the FRAME, at its head, with the size that frame was laid out on (see design 2.12) - once per
     *   frame at most, and only when the number changed. A host announces a size to the area (RenderArea::resize),
     *   the area records it, and the next frame hands it here; nothing on the host's side waits for the device.
     * - The engine records the announced numbers either way: its frame context is what the passes that lay themselves
     *   out on the surface size read (see RenderArea::resize, which is the announcement's way in).
     *
     * @param width  Announced surface width in pixels.
     * @param height Announced surface height in pixels.
     */
    virtual void resize(int width, int height) = 0;

    /** @brief Finishes the frame the executor last ran: it becomes real work, and its image is presented.
     *
     * @details
     * - The ONE call that presents, made once per frame the executor ran (RenderFrameExecutor::executeFrame) at the
     *   frame's tail. A host that drove the frame does not call it: a second present would find no frame of its own to
     *   hand back.
     * - What it answers is @ref PresentOutcome: whether the picture reached this target, there was nothing to present
     *   into, the chain no longer matched the surface (a rebuild fixes that and needs no host move), or the surface
     *   could not take it for a reason a rebuild cannot fix. A presenter that cannot tell the last two apart answers
     *   #Lost: "the picture did not arrive and a rebuild may not help" is the safe answer for a host, and the
     *   diagnostic it reports says which one it was.
     *
     * @return What became of the frame's picture.
     */
    virtual PresentOutcome present() = 0;
};

VN_GRAPHICS_NS_END
