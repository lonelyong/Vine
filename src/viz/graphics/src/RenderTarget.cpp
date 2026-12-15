#include <vine/graphics/RenderTarget.hpp>

#include <vine/graphics/Light.hpp>

VN_GRAPHICS_NS_BEGIN

VN_OBJECT_META_IMPL(RenderTarget, vn::Object);

RenderTarget::RenderTarget() = default;

const String& RenderTarget::name() const noexcept
{
    return name_;
}

void RenderTarget::setName(const String& name)
{
    name_ = name;
}

void RenderTarget::attachColor(ColorFormat format)
{
    color_formats_.push_back(format);
}

void RenderTarget::attachDepth(DepthFormat format)
{
    depth_format_ = format;
}

bool RenderTarget::isDepthPromoted() const
{
    return depth_promotion_;
}

void RenderTarget::setDepthPromotion(bool promote)
{
    depth_promotion_ = promote;
}

void RenderTarget::setProducerViewProjection(const Mat4d& view_projection)
{
    producer_view_projection_ = view_projection;
}

const std::optional<Mat4d>& RenderTarget::producerViewProjection() const noexcept
{
    return producer_view_projection_;
}

void RenderTarget::setShadowOf(intrusive_ptr<const Light> light)
{
    shadow_of_ = light;
}

raw_ptr<const Light> RenderTarget::shadowOf() const
{
    return shadow_of_.get();
}

raw_ptr<RenderTarget> RenderTarget::depthSource() const
{
    return depth_view_.target();
}

DepthView RenderTarget::sharedDepth() const
{
    return depth_view_;
}

void RenderTarget::shareDepth(DepthView view)
{
    depth_view_ = std::move(view);
}

int RenderTarget::width() const
{
    return width_;
}

int RenderTarget::height() const
{
    return height_;
}

void RenderTarget::setSize(int w, int h)
{
    width_  = w;
    height_ = h;
}

std::uint32_t RenderTarget::samples() const
{
    return samples_ != 0U ? samples_ : 1U;
}

void RenderTarget::setSamples(std::uint32_t samples)
{
    samples_ = samples != 0U ? samples : 1U;
}

bool RenderTarget::hasColor() const
{
    return !color_formats_.empty();
}

bool RenderTarget::hasDepth() const
{
    return depth_format_.has_value() || depth_view_.isValid();
}

int RenderTarget::colorCount() const
{
    return static_cast<int>(color_formats_.size());
}

std::optional<RenderTarget::ColorFormat> RenderTarget::colorFormat(int index) const noexcept
{
    if (index < 0 || index >= static_cast<int>(color_formats_.size())) {
        return std::nullopt;
    }
    return color_formats_[static_cast<std::size_t>(index)];
}

std::optional<RenderTarget::DepthFormat> RenderTarget::depthFormat() const noexcept
{
    return depth_format_;
}

bool RenderTarget::isValid() const
{
    return (!color_formats_.empty() || depth_format_.has_value()) && width_ > 0 && height_ > 0;
}

VN_GRAPHICS_NS_END
