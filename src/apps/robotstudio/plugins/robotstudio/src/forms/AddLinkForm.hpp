#pragma once

#include <memory>

#include <vine/appfw/CommandInputRequest.hpp>
#include <vine/appfw/gui/CommandInputForm.hpp>

namespace robotstudio
{

/**
 * @brief `add_link`'s own input form: the parent is chosen from the links of the definition that is open right now.
 *
 * @details
 * - The generated form cannot express `add_link`'s parent: the candidates are a fact of the OPEN document (its links),
 *   not of the declaration (`CommandInfo::parameter_sets` is cached at registration and immutable). This form reads the
 *   dispatch target the request carries and lists that definition's links in chain order.
 * - It is a PRESENTATION and nothing more: it sends `--name`, an OPTIONAL `--parent` (omitted while the initial row is
 *   chosen, so the command's own "selected link, else the base" rule runs) and `--joint`. It does not re-derive that
 *   rule, does not edit the definition and does not dispatch - the `add_link` body and `kit::addLink` stay its owners.
 * - It presents WHAT THE REQUEST ASKS, not the whole declaration: the GUI entry asks for every parameter, while the
 *   console dispatcher asks only for the ones a typed call still lacks. A row exists only for a parameter the request
 *   names and only a shown row's token is sent, so a call that already carries `--name` is never asked for it again.
 * - The joint choices and its initial value come from the declaration, so this form never becomes a second grammar.
 *
 * @note Application (GUI) thread only. The collector creates and destroys one form per read.
 */
class AddLinkForm final : public vn::appfw::gui::CommandInputForm {
    VN_OBJECT_META_DECL;

  public:
    /**
     * @brief Builds the form from the request: the target's device names the parent candidates, the declaration the joint.
     *
     * @param request The ask; its target's document is read as a `DeviceDocument`, and every layer may be null.
     */
    explicit AddLinkForm(const vn::appfw::CommandInputRequest& request);

    ~AddLinkForm() override;

    /**
     * @brief Shows the form modelessly and answers once: the call's arguments, or nothing on cancel or close.
     *
     * @details A request that names none of the parameters this form presents answers an empty `CommandArguments`
     *          immediately, without showing anything - the same answer the generated form gives an empty declaration.
     *
     * @param handler Called exactly once, on the application thread.
     */
    void askModeless(AnswerHandler handler) override;

  private:
    /**
     * @brief Builds the answer from the rows that were asked for and accepts; keeps the form open on a blank name.
     *
     * @details Only a parameter whose row exists contributes a token, and an omitted one stays absent so the
     *          declaration's default or the command's own rule supplies it.
     */
    void confirm();

    /**
     * @brief The single finish path: OK, Cancel and the close button all come through here, so the handler runs once.
     *
     * @param result The dialog's result code; anything but Accepted answers nothing.
     */
    void onFinished(int result);

    struct Impl;
    std::unique_ptr<Impl> d;
};

} // namespace robotstudio
