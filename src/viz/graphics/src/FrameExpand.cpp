#include "FrameExpand.hpp"

VN_GRAPHICS_NS_BEGIN

namespace detail
{

void bindSceneDraws(PassDraw& pass, const vn::graphics::DrawListSource* source)
{
    if (source == nullptr) {
        return;
    }
    for (DrawPacket& draw : pass.packets) {
        if (draw.kind == DrawKind::Scene && draw.content == nullptr) {
            draw.content = source;
        }
    }
}

void expandPass(PassDraw& pass, const bool prefer_batches)
{
    // A pass that does not both test and write depth for unauthored content can depend on draw order even for
    // opaque draws: TestOnly cannot let an earlier opaque draw occlude a later one, and Disabled has no depth at all.
    // Batch derivation's opaque grouping is valid only under the default TestAndWrite policy (see
    // isOpaqueOrderIndependent), so both other policies fall back to the legacy sorted list.
    const bool batches_allowed = prefer_batches && pass.state.depth == DepthPolicy::TestAndWrite;
    for (DrawPacket& draw : pass.packets) {
        if (draw.kind != DrawKind::Scene || draw.commands != nullptr || draw.batches != nullptr) {
            continue; // a full-screen packet, or a payload the producer already had: nothing to collect
        }
        if (!draw.view.present() || draw.content == nullptr) {
            continue; // no view to build, or nobody to ask: the backend records nothing for it
        }
        if (batches_allowed) {
            if (std::shared_ptr<const DrawBatchList> batches = draw.content->collectDrawBatches(draw.view)) {
                draw.batches = std::move(batches);
                continue;
            }
        }
        draw.commands = draw.content->collectDrawItems(draw.view);
    }
}

void expandFrame(FrameDescription& frame, const bool prefer_batches)
{
    for (FrameDescription::Pass& entry : frame.passes) {
        if (entry.draw.has_value()) {
            expandPass(*entry.draw, prefer_batches);
        }
    }
}

} // namespace detail

VN_GRAPHICS_NS_END
