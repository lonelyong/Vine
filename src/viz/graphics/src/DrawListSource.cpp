#include <vine/graphics/DrawListSource.hpp>

VN_GRAPHICS_NS_BEGIN

DrawListSource::~DrawListSource() = default;

std::shared_ptr<const DrawBatchList> DrawListSource::collectDrawBatches(const View& view) const
{
    (void)view;
    return {};
}

VN_GRAPHICS_NS_END
