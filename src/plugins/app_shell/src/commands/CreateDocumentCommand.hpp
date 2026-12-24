#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::app_shell
{

/**
 * @brief Creates a document of a registered type and makes it current.
 *
 * @details
 * - This is the console shape of the GUI's `--open <type-id>`: the type's own create factory decides whether a
 *   document can start from nothing, and a type that only has openers is refused with that reason instead of being
 *   silently skipped.
 * - Naming the type as a declared parameter means the REPL prompts for it when it is missing, and a one-shot run
 *   refuses it as InvalidArguments instead of asking a terminal nobody watches.
 * - Selecting the new document is the host policy every "open" action in this product applies (`--open`, `open_demo`):
 *   creating and selecting are two DocumentManager calls, and this command is the place that makes both.
 */
class CreateDocumentCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(CreateDocumentCommand, u8"create_document")

  public:
    String group() const override
    {
        return vn::appfw::translate("app_shell", "Document");
    }

    String description() const override
    {
        return vn::appfw::translate("app_shell", "Create a document of the given type and make it current");
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    /**
     * @brief Declares the document type to create.
     *
     * @return One default parameter set with the required `type` parameter.
     */
    std::vector<vn::appfw::CommandParameterSet> parameterSets() const override;

    /**
     * @brief Creates the document through DocumentManager::create() and selects it.
     *
     * @details
     * - The type's creation declaration is checked by the manager, and a refusal travels as the manager's sentence
     *   (a required creation value is missing, the factory produced no document, ...); the command invents none of
     *   its own.
     *
     * @param context Execution context; its arguments carry the type id, its application the document manager.
     * @return Success when the document was created and is current; Failed when the type is unknown, cannot be
     *         created from nothing, refused by its creation declaration or factory, or could not be selected.
     */
    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace vn::app_shell
