#include <vine/appfw/OperationProgress.hpp>

#include <utility>

#include <vine/appfw/ProgressHost.hpp>

VN_APPFW_NS_BEGIN

ProgressWait::ProgressWait(rptr<ProgressHost> host) noexcept
  : host_(host)
{
    host_->beginWaiting();
}

ProgressWait::ProgressWait(ProgressWait&& other) noexcept
  : host_(std::exchange(other.host_, nullptr))
{}

ProgressWait& ProgressWait::operator=(ProgressWait&& other) noexcept
{
    if (this != &other) {
        end();
        host_ = std::exchange(other.host_, nullptr);
    }
    return *this;
}

ProgressWait::~ProgressWait()
{
    end();
}

void ProgressWait::end() noexcept
{
    if (host_ != nullptr) {
        host_->endWaiting();
        host_ = nullptr;
    }
}

progress::ProgressRange OperationProgress::range() const
{
    if (host_ == nullptr) {
        return progress::ProgressRange{};
    }
    // A stage does not reset the owner's scale: the portion it was handed is already positioned inside it, and a reset
    // here would drive the owner's bar back to zero. The cell is borrowed, so moving out of it makes the portion
    // one-shot exactly like the root range of an execution that owns its scale.
    if (portion_ != nullptr) {
        return std::move(*portion_);
    }
    return host_->range();
}

progress::ProgressScope OperationProgress::scope(const String& name, double max) const
{
    if (host_ == nullptr) {
        return progress::ProgressScope{};
    }
    if (portion_ == nullptr) {
        return host_->scope(name, max);
    }

    // The stage's line is the owner's line: a presenter draws the host's label, so the name goes there. The scope then
    // maps its local [0, max] onto the portion, whose own name is the stage's identity (`ProgressScope::name()`).
    if (!name.empty()) {
        host_->setLabel(name);
    }
    return progress::ProgressScope(std::move(*portion_), name.as_std_str(), max);
}

void OperationProgress::setLabel(const String& label) const
{
    if (host_ != nullptr) {
        host_->setLabel(label);
    }
}

ProgressWait OperationProgress::waiting() const
{
    if (host_ == nullptr) {
        return {};
    }
    return ProgressWait(host_);
}

VN_APPFW_NS_END
