#include "EditSupport.hpp"

#include <utility>

namespace robotstudio::detail
{

vn::appfw::CommandResult commandResultOf(robotstudio::kit::EditResult edit)
{
    if (!edit.ok) {
        return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, std::move(edit.reason));
    }
    if (!edit.changed && !edit.reason.empty()) {
        return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success, std::move(edit.reason));
    }
    return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace robotstudio::detail
