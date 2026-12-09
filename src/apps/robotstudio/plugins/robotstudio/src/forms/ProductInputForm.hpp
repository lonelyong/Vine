#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/CommandAvailability.hpp>
#include <vine/appfw/CommandInputRequest.hpp>
#include <vine/appfw/gui/CommandParameterDialog.hpp>

namespace robotstudio
{

/**
 * @brief The product's presentation of a command's input: the framework's declaration form, plus the open document's names.
 *
 * @details
 * - THE DECLARATION IS THE FORM: this class states no row, no token and no refusal. A row exists for every parameter
 *   the request names, drawn by its kind, and the answer spells `--name value` the one way the framework spells it, so
 *   a command whose declaration grows a field gets that field without a line here (`G1`, `G6`, `G9`).
 * - IT ADDS THE ONE FACT A DECLARATION CANNOT CARRY: the names of the OPEN document's objects. A declaration is
 *   cached at registration and may not describe an open document (`D16`), so the candidates reach the form through the
 *   dispatch target - which is why the scene's creates and `add_link` register a form at all (`2.43`).
 * - A SCENE OFFERS ITS OBJECTS, A DEFINITION ITS LINKS, in the order the product's own lists show them; a target that
 *   is neither (a console entry, a closed document) names none, and a `names_object` row is then a text field - the
 *   same answer the console gives the same declaration (`G4`).
 * - It is a PRESENTATION and nothing more: it reads no package and no mesh, creates nothing and dispatches nothing. A
 *   blank optional value is sent as ABSENT, so "empty keeps the package's name", "empty asks for the file's stem" and
 *   "an empty parent is the world frame" stay the commands' rules; a blank required field is the framework's one
 *   refusal (`C38`).
 *
 * The request borrows its declaration and its target, and the collector destroys the form when the read ends: the
 * declaration is copied, and the names are read once while the constructor builds the rows.
 *
 * @note Application (GUI) thread only. The collector creates and destroys one form per read.
 */
class ProductInputForm final : public vn::appfw::gui::CommandParameterDialog {
    VN_OBJECT_META_DECL;

  public:
    /**
     * @brief Fills the form from the request: its title, the parameters to ask, and the target the names come from.
     *
     * @param request The ask; its sets and target are copied, and every layer of the target may be null.
     */
    explicit ProductInputForm(const vn::appfw::CommandInputRequest& request);

    ~ProductInputForm() override;

  protected:
    /**
     * @brief The names the open document offers, in the order its own surfaces show them.
     *
     * @return The scene's objects, or the definition's links in chain order; empty when the target names neither.
     */
    [[nodiscard]] std::vector<vn::String> objectNames() const override;

  private:
    /// What the request resolved; borrowed, and read while the constructor builds the rows.
    vn::appfw::CommandTarget target_;
};

} // namespace robotstudio
