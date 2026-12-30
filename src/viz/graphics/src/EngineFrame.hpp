#pragma once
#include <cstdint>
#include <vector>

#include <vine/Ptr.hpp>

#include <vine/graphics/CameraSnapshot.hpp>
#include <vine/graphics/FrameDescription.hpp>
#include <vine/graphics/PresentTarget.hpp>
#include <vine/graphics/SceneSnapshotRef.hpp>
#include <vine/graphics/View.hpp>

#include "PixelGeometry.hpp"

VN_GRAPHICS_NS_BEGIN

class PresentTarget;

namespace detail
{

/**
 * @brief What ONE pass cost in ONE frame: the number `FrameTable::PassRow::record_micros` reports.
 *
 * @details
 * - A COST IS A FACT OF THE FRAME, NOT OF THE PASS (`G1`): it is measured once, on the frame it belongs to, and read
 *   from that frame's own answer - so the two halves never write one shared cell at two different times (design 2.12).
 * - WHAT IT COSTS: the pass' "describe + collect" interval - the content half's share (its hook, inputs, description
 *   and the binding of the view it stated) plus the engine half's expansion of the frame's draw lists.
 * - THE TOKEN IS THE ENTRY'S REGISTRATION TICKET (`PassTable::Entry::ticket`), the table's own monotonic
 *   identity for an entry - the same one a deferred take-back uses - and it is only ever COMPARED, never interpreted.
 *   AN ADDRESS IS NOT AN IDENTITY: a whole-session plan removes an entry before the replacement node is allocated, and
 *   the allocator hands the same block to the next node of the same kind (measured 2026-11-28: the replacement pass
 *   inherited the removed pass' 2251 us, and every counter read healthy). A ticket is never handed out twice, so a
 *   pass that arrived after the measured frame answers 0 instead of inheriting a neighbour's cost.
 */
struct PassCost {
    /// The pass-table entry this cost belongs to (a ticket; compared, never interpreted - see the note above).
    std::uint64_t ticket{ 0 };
    /// Microseconds of describe + collect for that pass in that frame; 0 means "it did not run then".
    std::uint64_t micros{ 0 };
};

/**
 * @brief ONE frame, as it travels from the half that builds it to the half that answers it.
 *
 * @details
 * - A frame has TWO HALVES (see `.ai/design/graphics-threading.md` 2.12): the CONTENT half runs where the content is
 *   (hooks, publication, and the description of every pass) and the ENGINE half runs where the device is (the window
 *   half of the size, the expansion of every draw, the execute/present call). This struct is what crosses between
 *   them - one value, carried whole, so the second half reads nothing the first half might still be writing.
 * - EVERY FACT THE ENGINE HALF NEEDS IS HERE, and nowhere else: which passes issued what, the surface size the frame
 *   was LAID OUT on (not the size the surface happens to have now), the target the frame resolves to, and the frame
 *   token the mirrors' per-view memos are keyed by. That is what makes "the picture is one frame behind the content"
 *   a fact of the value rather than a race: an announcement made while this frame is in flight belongs to the NEXT
 *   one.
 * - It is not part of the SDK: a host sees `FrameDescription` (what a backend consumes) and the engine's own accessor.
 *   The carrier is the engine's working state, so it can hold what a public value should not - a borrowed target, a
 *   token nobody outside this module interprets.
 *
 * @note
 * - The description is REUSED across frames (its pass entries keep their storage), which is why this object lives as
 *   long as the engine rather than being built per frame: a steady frame must not free and re-allocate its value.
 */
struct EngineFrame {
    /// What the passes described, in execution order (see FrameDescription's Pass).
    FrameDescription description;
    /// The target this frame resolves to: the area's window, or the one the device made for itself (null when the
    /// device presents nothing - a first-class state, not an error).
    rptr<PresentTarget> target = nullptr;
    /// The content-side binding token captured with `target` at the frame head (see SurfaceLedger::FrameTarget): the
    /// engine half compares target + token + extent to decide whether the window half still needs the resize.
    std::uint64_t target_generation = 0;
    /// Surface width in LOGICAL pixels, as the frame was laid out on it (see RenderArea::resize).
    int width = 0;
    /// Surface height in logical pixels, as the frame was laid out on it.
    int height = 0;
    /// The surface's pixel ratio at the moment the frame started (1.0 when there is no area): the scale between the
    /// logical size above and the device pixels a pass draws into.
    double pixel_ratio = 1.0;
    /// The frame token the per-view memos are keyed by (the same number the content's scenes were told, see
    /// Scene::setContentFrame): one frame of grace, and 0 means "no frame is open".
    std::uint64_t content_frame = 0;
    /// Whether the attached backend advertised `Features::Feature::BatchedDraws` when this frame was built.
    bool batched_draws = false;
    /// This frame's id: what a host names to `RenderEngine::waitForFrame`. Monotonic, one per frame the engine built.
    std::uint64_t number = 0;
    /// One pass the engine half has to answer: its index in the pass table (the pass_costs row) and its index in
    /// the description's pass list. The two indices differ because a pass that issued nothing still keeps its
    /// description entry (see FrameDescription::Pass) while it has nothing to expand; carrying both here keeps a
    /// later drawing pass aligned with the entry it actually described.
    struct OrderedPass {
        std::uint32_t pass_index{ 0 };        ///< Index into the pass table's entries (the pass_costs row).
        std::uint32_t description_index{ 0 }; ///< Index into description.passes (the entry this pass described).
    };
    /// The passes whose description issued something, in run order: what the engine half has to answer, and nothing
    /// else. It lives HERE rather than in the engine so the two halves share no mutable state at all - the content
    /// half fills it, the engine half walks it.
    std::vector<OrderedPass> engine_order;
    /// What each pass cost in THIS frame, one entry per registered pass in pass-table order: the content half adds its
    /// describe share while it fills the frame, the engine half adds its expansion share while it answers it, and the
    /// two numbers travel with the frame's answer (see FramePump::publishAnswer) - never into the pass table.
    std::vector<PassCost> pass_costs;
    /// The VIEW THIS frame's picture was taken with (the presenting pass' camera, area and layer mask, as values), or
    /// an empty view when nothing presents this engine's area. It is what a pointer query should aim with once the
    /// frame is answered (design N17): `RenderEngine::presentedCamera` hands its camera half to the host.
    View presented_view{};
    /// The publication THIS frame's picture is drawn from (the presenting pass' content, as the store resolved it when
    /// the frame was built), or empty when that pass draws no content. It is the snapshot half of the value a query aims
    /// with (see RenderEngine::frameResult).
    SceneSnapshotRef presented_snapshot{};
    /// What the engine's diagnostic counter read when this frame started: `FrameResult::diagnostics` is the delta at the
    /// moment the frame is answered, so the number belongs to THIS frame instead of being a running total.
    std::uint64_t diagnostics_before{ 0 };
    /// What became of this frame's PICTURE (see PresentOutcome): written by the engine half when the frame is answered,
    /// and what `RenderEngine::presentRecord` hands a host - #Lost is the one answer a host must act on (re-attach).
    PresentOutcome outcome = PresentOutcome::Skipped;

    /**
     * @brief Gets the surface's DEVICE extent: the size a render target and a viewport are stated in.
     *
     * @details
     * - ONE CONVERSION FOR EVERY READER (`G1` / `G12`): @ref width / @ref height are the LOGICAL surface this frame was
     *   laid out on, while `Target::extent`, `RenderTarget::setSize` and `Viewport` are DEVICE pixels - so "the frame's
     *   area" as a target size is this value, and nowhere converts the two by hand.
     * - IT TRUNCATES, like the host's own scaling (see PixelGeometry.hpp's toDeviceSize): the same rounding
     *   `PassChain::resize` and the HUD overlays already use, so a transient and a pane of one area cannot disagree by a
     *   texel.
     *
     * @return The device-pixel extent of the frame's area (non-positive when the surface has none).
     */
    DeviceSize deviceSize() const noexcept
    {
        return toDeviceSize(LogicalSize{ width, height }, PixelRatio{ pixel_ratio });
    }
};

} // namespace detail

VN_GRAPHICS_NS_END
