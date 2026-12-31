#include <vine/graphics/RenderBackend.hpp>

VN_GRAPHICS_NS_BEGIN

FrameDescription singlePassFrame(rptr<const RenderPass> pass, int order, std::vector<ImageSource> inputs, std::optional<PassDraw> draw)
{
    // The ONE place a single-pass frame value is assembled outside the engine's compile, so a caller that drives one
    // pass cannot build a shape of its own - there is one value in this SDK (see RenderFrameExecutor::executeFrame).
    FrameDescription       frame;
    FrameDescription::Pass entry;
    entry.pass   = pass;
    entry.order  = order;
    entry.inputs = std::move(inputs);
    entry.draw   = std::move(draw);
    frame.passes.push_back(std::move(entry));
    return frame;
}

VN_GRAPHICS_NS_END
