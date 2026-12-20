#include "EditSupport.hpp"

#include <utility>

#include "SceneRenderView.hpp"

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

SceneRenderView* sceneViewOf(vn::appfw::CommandExecutionContext* context)
{
    return context != nullptr ? dynamic_cast<SceneRenderView*>(context->target().view) : nullptr;
}

} // namespace robotstudio::detail
