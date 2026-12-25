#include <vine/graphics/ResizeParticipant.hpp>

#include <utility>

VN_GRAPHICS_NS_BEGIN

void ResizeParticipant::resize(int width, int height, double pixel_ratio)
{
    if (width <= 0 || height <= 0) {
        return; // a size that is not a size is not an announcement
    }
    width_  = width;
    height_ = height;
    if (pixel_ratio > 0.0) {
        pixel_ratio_ = pixel_ratio;
    }
}

ResizeParticipant::StepId ResizeParticipant::addStep(Step step)
{
    if (!step) {
        return 0; // an empty callback is no step, not a bad_function_call on the next resize
    }
    // One list: a logical-pixel step is the ratio-aware step that ignores the ratio, so registration order is
    // the run order whatever spelling a host used.
    return addStep(StepWithRatio([step = std::move(step)](int width, int height, double) { step(width, height); }));
}

ResizeParticipant::StepId ResizeParticipant::addStep(StepWithRatio step)
{
    if (!step) {
        return 0;
    }
    const StepId id = next_step_id_++;
    steps_.push_back(RegisteredStep{ id, std::move(step) });
    return id;
}

bool ResizeParticipant::removeStep(StepId id) noexcept
{
    if (id == 0) {
        return false;
    }
    for (auto it = steps_.begin(); it != steps_.end(); ++it) {
        if (it->id == id) {
            steps_.erase(it);
            return true;
        }
    }
    return false;
}

void ResizeParticipant::clearSteps()
{
    steps_.clear();
}

void ResizeParticipant::apply(const StepWithRatio& view_step) const
{
    applySize(width_, height_, pixel_ratio_, view_step);
}

void ResizeParticipant::applySize(int width, int height, double pixel_ratio, const StepWithRatio& view_step) const
{
    if (width <= 0 || height <= 0) {
        return; // a size that is not a size is not a resize
    }
    if (view_step) {
        view_step(width, height, pixel_ratio);
    }
    if (steps_.empty()) {
        return;
    }
    // THE EVENT RUNS THE LIST IT STARTED WITH: a step may register, remove or clear steps (a pane rebuilding its
    // layout), which would mutate the vector being walked. The copy is made before the first host callback, and
    // resize is a geometry event, not a per-frame path.
    std::vector<StepWithRatio> steps;
    steps.reserve(steps_.size());
    for (const RegisteredStep& registered : steps_) {
        steps.push_back(registered.step);
    }
    for (const StepWithRatio& step : steps) {
        step(width, height, pixel_ratio);
    }
}

VN_GRAPHICS_NS_END
