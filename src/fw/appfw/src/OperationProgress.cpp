#include <vine/appfw/OperationProgress.hpp>

#include <vine/appfw/ProgressHost.hpp>

VN_APPFW_NS_BEGIN

progress::ProgressRange OperationProgress::range() const
{
    return host_ != nullptr ? host_->range() : progress::ProgressRange{};
}

progress::ProgressScope OperationProgress::scope(const String& name, double max) const
{
    if (host_ == nullptr) {
        return progress::ProgressScope{};
    }
    return host_->scope(name, max);
}

void OperationProgress::setLabel(const String& label) const
{
    if (host_ != nullptr) {
        host_->setLabel(label);
    }
}

VN_APPFW_NS_END
