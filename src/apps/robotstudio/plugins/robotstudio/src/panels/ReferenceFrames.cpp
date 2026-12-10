#include "ReferenceFrames.hpp"

#include <cstddef>
#include <utility>

#include <QComboBox>
#include <QSignalBlocker>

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

ReferenceFramePicker::ReferenceFramePicker(QComboBox& combo)
  : combo_(combo)
{}

void ReferenceFramePicker::setScene(const SceneSource& source)
{
    const vn::raw_ptr<const vn::robotics::kinematics::Frame> previous = current();

    const QSignalBlocker blocker(combo_);
    combo_.clear();
    frames_ = referenceFrames(source);
    for (const ReferenceFrame& entry : frames_) {
        combo_.addItem(entry.label);
    }

    int selected = 0;
    for (int index = 0; index < count(); ++index) {
        if (frames_[static_cast<std::size_t>(index)].frame == previous) {
            selected = index;
            break;
        }
    }
    if (!frames_.empty()) {
        combo_.setCurrentIndex(selected);
    }
}

vn::raw_ptr<const vn::robotics::kinematics::Frame> ReferenceFramePicker::current() const
{
    const int index = combo_.currentIndex();
    return index >= 0 && index < count() ? frames_[static_cast<std::size_t>(index)].frame : nullptr;
}

int ReferenceFramePicker::count() const
{
    return static_cast<int>(frames_.size());
}

int ReferenceFramePicker::index() const
{
    return combo_.currentIndex();
}

QString ReferenceFramePicker::label(int index) const
{
    return index >= 0 && index < count() ? frames_[static_cast<std::size_t>(index)].label : QString();
}

void ReferenceFramePicker::setCurrent(int index)
{
    if (index >= 0 && index < count()) {
        combo_.setCurrentIndex(index);
    }
}

} // namespace robotstudio
