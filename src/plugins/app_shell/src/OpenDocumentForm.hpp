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
 * @brief The shell's input form for `open_document`: the file picker itself, offering every registered readable format
 *        and answering `--input file:<path>`.
 *
 * @details
 * - FILE-FIRST: the user picks a file, and the suffix names the format and its document type - registration refuses a
 *   suffix another type claims, so one suffix names one format in the application (`DocumentFileFlow::openFilters()`
 *   over the app-wide format registry). No type is chosen before the file.
 * - IT ANSWERS THE COMMAND'S OWN SPELLING: the chosen file is sent as `--input file:<path>` (the canonical source
 *   text), the shape the generated `CommandParameterDialog` writes; the one dispatcher validator decides whether the
 *   call fits (`appfw-command-arguments.md` F17), and the command resolves the suffix and reports an unknown one.
 * - The shell registers this form for `open_document` in the host's `CommandInputFormRegistry` while its window is up
 *   (`AppShellPlugin::load()`), and drops it on unload. A console host has no form table and prompts for the source
 *   through `UserIO::askSourceAsync()`; a source that is not a file and has no suffix is opened by naming the type
 *   and the format (`open_document --type <id> --format <name> --input <source>`), never through this picker.
 *
 * @note Application (GUI) thread only. The collector owns one form per read and destroys it after the answer.
 */
class OpenDocumentForm final : public vn::appfw::gui::CommandInputForm {
    VN_OBJECT_META_DECL;

  public:
    /**
     * @brief Builds the file picker over the registry's current readable formats.
     *
     * @param documents Document type registry whose `openFilters()` fills the picker's named types; borrowed, must
     *                  outlive the form.
     * @param title     Window title; empty falls back to a generic caption.
     */
    OpenDocumentForm(vn::appfw::DocumentManager& documents, const vn::String& title);
    ~OpenDocumentForm() override;

  public:
    /**
     * @brief Shows the picker modelessly and answers once through @p handler.
     *
     * @details
     * - Accepting a chosen file answers `--input file:<path>` for it; Cancel, Escape and the close button answer
     *   `std::nullopt`.
     *
     * @param handler Called exactly once on the application thread with the arguments to dispatch, or `std::nullopt`.
     */
    void askModeless(AnswerHandler handler) override;

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

} // namespace vn::app_shell
