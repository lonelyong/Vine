#pragma once

#include <memory>

#include <vine/String.hpp>
#include <vine/appfw/gui/CommandInputForm.hpp>

namespace vn::appfw
{
class DocumentManager;
}

namespace vn::app_shell
{

/**
 * @brief The shell's input form for `create_document`: picks a document type by name and icon instead of by its id.
 *
 * @details
 * - THE CANDIDATES ARE THE REGISTRY'S CREATABLE TYPES: a type is offered when it has a create factory and
 *   `create(type_id)` can build it with no creation value (its `DocumentTypeInfo::creation` declares no required
 *   parameter). A type that only opens from a payload, or that needs a creation value, is not offered because the
 *   command would refuse it. The list is read from `DocumentManager::types()` when the form is built - the same
 *   registry the Open page reads.
 * - IT ANSWERS THE COMMAND'S OWN SPELLING: the chosen type is sent as `--type <id>`, the shape the generated
 *   `CommandParameterDialog` writes, and the one dispatcher validator decides whether the call fits, so the form adds
 *   no second grammar (`appfw-command-arguments.md` F17).
 * - A GUI user chooses instead of typing the id: the generated dialog would show `type` as a text field. The shell
 *   registers this form for `create_document` in the host's `CommandInputFormRegistry` while its window is up
 *   (`AppShellPlugin::load()`), and drops it on unload; a console host has no form table and keeps prompting for the
 *   text id.
 *
 * @note Application (GUI) thread only. The collector owns one form per read and destroys it after the answer.
 */
class CreateDocumentForm final : public vn::appfw::gui::CommandInputForm {
    VN_OBJECT_META_DECL;

  public:
    /**
     * @brief Builds the picker from the registry's current creatable types.
     *
     * @param documents Document type registry whose `types()` fills the list; borrowed, must outlive the form.
     * @param title     Window title; empty falls back to a generic caption.
     */
    CreateDocumentForm(vn::appfw::DocumentManager& documents, const vn::String& title);
    ~CreateDocumentForm() override;

  public:
    /**
     * @brief Shows the picker modelessly and answers once through @p handler.
     *
     * @details
     * - OK, a double-clicked row or an activated row answers `--type <id>` for the selected type; Cancel, Escape and
     *   the close button answer `std::nullopt`.
     * - With no creatable type the dialog states that there is nothing to create and leaves OK disabled, so the read
     *   still ends through Cancel or the close button instead of parking forever.
     *
     * @param handler Called exactly once on the application thread with the arguments to dispatch, or `std::nullopt`.
     */
    void askModeless(AnswerHandler handler) override;

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

} // namespace vn::app_shell
