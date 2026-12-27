#include "CloseQuestion.hpp"

#include <vine/appfw/Translation.hpp>

namespace robotstudio
{

namespace
{

/**
 * @brief Returns RobotStudio's translated close/quit wording.
 *
 * @return The wording filled from this product's translation catalog; built once.
 */
const vn::apps::CloseQuestionTexts& closeTexts()
{
    static const vn::apps::CloseQuestionTexts texts = [] {
        using vn::appfw::translate;
        vn::apps::CloseQuestionTexts value;
        value.save_failed        = translate(u8"robotstudio", u8"\"%1\" could not be saved, so it stays open.");
        value.cannot_save        = translate(u8"robotstudio", u8"This document cannot be saved to a file.");
        value.no_writable_format = translate(u8"robotstudio", u8"No writable format for the chosen file name (writable: ");
        value.save_dialog_title  = translate(u8"robotstudio", u8"Save the document as");
        value.unsaved_title      = translate(u8"robotstudio", u8"Unsaved changes");
        value.unsaved_text       = translate(u8"robotstudio", u8"\"%1\" has unsaved changes.");
        value.save_prompt        = translate(u8"robotstudio", u8"Do you want to save them before closing?");
        value.save_label         = translate(u8"robotstudio", u8"Save");
        value.discard_label      = translate(u8"robotstudio", u8"Discard");
        value.cancel_label       = translate(u8"robotstudio", u8"Cancel");
        value.busy_no_command    = translate(u8"robotstudio", u8"A command is still running; wait for it to finish before quitting.");
        value.busy_command       = translate(u8"robotstudio", u8"\"%1\" is still running; wait for it to finish before quitting.");
        return value;
    }();
    return texts;
}

} // namespace

const CloseQuestion& closeQuestion()
{
    static const CloseQuestion question = vn::apps::makeCloseQuestion(closeTexts());
    return question;
}

vn::appfw::CloseAnswer askToQuit(vn::appfw::DocumentManager& documents, vn::appfw::CommandManager& commands,
                                 const CloseQuestion& question)
{
    return vn::apps::askToQuit(documents, commands, question, closeTexts());
}

} // namespace robotstudio
