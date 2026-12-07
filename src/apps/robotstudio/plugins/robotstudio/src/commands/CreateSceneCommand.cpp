#include "CreateSceneCommand.hpp"

#include <vine/appfw/Translation.hpp>

#include "CreateDocumentSupport.hpp"
#include "WorkcellDocument.hpp"

namespace robotstudio
{

VN_OBJECT_META_IMPL(CreateSceneCommand, vn::appfw::Command)

vn::String CreateSceneCommand::group() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Document");
}

vn::String CreateSceneCommand::description() const
{
    return vn::appfw::translate(u8"robotstudio", u8"Create a new, empty scene");
}

vn::async::Task<vn::appfw::CommandResult> CreateSceneCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    static_cast<void>(context); // A scene's creation states nothing; the type's factory is the whole answer.
    co_return detail::createAndSelect(vn::String(WorkcellDocument::kTypeId), {});
}

} // namespace robotstudio
