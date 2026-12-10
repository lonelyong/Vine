#include "ReferenceFrames.hpp"

#include <cstddef>
#include <utility>

#include <vine/appfw/Translation.hpp>
#include <vine/robotics/workcell/SceneObject.hpp>

#include "ProductText.hpp"

namespace robotstudio
{

std::vector<ReferenceFrame> referenceFrames(const SceneSource& source)
{
    std::vector<ReferenceFrame> frames;
    frames.reserve(source.objects.size() + 1);

    if (source.root != nullptr) {
        frames.push_back(ReferenceFrame{ source.root, productText(vn::appfw::translate(u8"robotstudio", u8"World")) });
    }
    for (const vn::raw_ptr<const vn::robotics::workcell::SceneObject> object : source.objects) {
        frames.push_back(ReferenceFrame{ object->baseFrame(), productText(object->name()) });
    }
    return frames;
}

} // namespace robotstudio
