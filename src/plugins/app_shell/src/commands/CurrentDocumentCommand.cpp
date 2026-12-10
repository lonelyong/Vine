#include "CurrentDocumentCommand.hpp"

#include <cstddef>
#include <vector>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/UserIO.hpp>

#include "ListSupport.hpp"

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(CurrentDocumentCommand, vn::appfw::Command)

vn::async::Task<vn::appfw::CommandResult> CurrentDocumentCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app = context ? context->application() : nullptr;
    auto* dm  = app ? app->documentManager() : nullptr;
    auto* io  = app ? app->userIO() : nullptr;
    if (dm == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "The document manager is not ready"));
    }

    if (io == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "User I/O is not ready"));
    }

    const vn::appfw::Document* current = dm->current();
    if (current == nullptr) {
        io->putString(vn::appfw::translate("app_shell", "No document is current"));
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }

    // The number is the document's position in the manager's open set, which is the number `switch_document` reads.
    std::size_t index = 0;
    for (const vn::appfw::Document* document : dm->documents()) {
        if (document == current) {
            io->putString(detail::documentRow(*document, index, true));
            break;
        }
        ++index;
    }
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace vn::app_shell
