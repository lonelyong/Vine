#include <vine/progress/ProgressScope.hpp>

#include <vine/progress/ProgressIndicator.hpp>
#include <vine/progress/ProgressRange.hpp>

VN_PROGRESS_NS_BEGIN

namespace
{

/// Smallest local length a scope accepts: a zero-length scope cannot map a step and would complete instantly.
constexpr double kMinLength = 1e-6;

} // namespace

ProgressScope::ProgressScope()
  : global_length_(0.0)
  , local_length_(0.0)
{}

ProgressScope::ProgressScope(ProgressIndicator* indicator)
  : indicator_(indicator)
  , active_(indicator != nullptr)
{}

ProgressScope::ProgressScope(ProgressRange&& range, const std::string& name, double max)
  : indicator_(range.parent_scope_ != nullptr ? range.parent_scope_->indicator_ : nullptr)
  , parent_(range.parent_scope_)
  , name_(name)
  , start_(range.start_)
  , global_length_(range.delta_)
  , local_length_(max > kMinLength ? max : kMinLength)
  , active_(indicator_ != nullptr)
{
    // The scope owns the reporting obligation from here on: the range must not report the same portion when it
    // is destroyed, so it is left empty.
    range.clear();
}

ProgressScope::~ProgressScope()
{
    complete();
}

ProgressRange ProgressScope::next(double step)
{
    if (!active_ || step <= 0.0) {
        return ProgressRange();
    }

    // A step is bounded by what the stage still owns. A loop that reports more units than the stage declared - a count
    // that grew, a total that was an estimate - would otherwise map past global_length_ and spend a later stage's
    // share, which is how a bar reaches 100 % while work is still running. The overrun is inert: the stage's share is
    // spent, and further steps report nothing.
    const double remaining = local_length_ - local_pos_;
    if (remaining <= kMinLength) {
        return ProgressRange();
    }

    const double applied = step < remaining ? step : remaining;

    const double current = localToGlobal(local_pos_);
    local_pos_ += applied;
    const double next = localToGlobal(local_pos_);

    const double delta = next - current;
    if (delta <= 0.0) {
        return ProgressRange();
    }

    return ProgressRange(*this, start_ + current, delta);
}

bool ProgressScope::isCancelled() const
{
    return indicator_ != nullptr && indicator_->isCancelled();
}

bool ProgressScope::isActive() const
{
    return active_;
}

double ProgressScope::localPos() const
{
    if (!active_) {
        // An inert scope is inside no stage: 0 is the honest answer, while local_length_ would read as "complete".
        return 0.0;
    }

    const double global = indicator_->position() - start_;
    if (global <= 0.0) {
        return 0.0;
    }

    const double distance = global_length_ - global;
    if (distance <= kMinLength) {
        return local_length_;
    }

    return local_length_ * global / global_length_;
}

double ProgressScope::localLength() const
{
    return local_length_;
}

double ProgressScope::globalLength() const
{
    return global_length_;
}

const std::string& ProgressScope::name() const
{
    return name_;
}

const ProgressScope* ProgressScope::parent() const
{
    return parent_;
}

ProgressIndicator* ProgressScope::indicator() const
{
    return indicator_;
}

void ProgressScope::complete()
{
    if (!active_) {
        return;
    }

    const double current = localToGlobal(local_pos_);
    local_pos_           = local_length_;

    const double delta = global_length_ - current;
    if (delta > 0.0) {
        indicator_->increment(delta);
    }

    active_ = false;
}

double ProgressScope::localToGlobal(double value) const
{
    if (value <= 0.0) {
        return 0.0;
    }

    if (local_length_ - value <= kMinLength) {
        return global_length_;
    }

    return global_length_ * value / local_length_;
}

VN_PROGRESS_NS_END
