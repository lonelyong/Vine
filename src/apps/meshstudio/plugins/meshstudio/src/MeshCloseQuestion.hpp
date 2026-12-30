#pragma once

#include <vine/apps/CloseQuestion.hpp>

namespace vn::appfw
{

class CommandManager;
class DocumentManager;

} // namespace vn::appfw

namespace meshstudio
{

/**
 * @brief The product's answer to "this document cannot close silently; may it close now?".
 *
 * @details
 * - The policy type is the shared product-session question (`vine/apps/CloseQuestion.hpp`); this product supplies
 *   its own translated wording, its Qt dialog and its save-as flow through @ref closeQuestion().
 * - Installed through `DocumentManager::setCloseQuestion()`; a dirty `MeshDocument` is refused by the base
 *   `Document::canClose()` rule, and this question turns that refusal into save / discard / cancel.
 */
using KeepChangesAnswer = vn::apps::KeepChangesAnswer;

/// The shared unsaved-changes question type, wired to MeshStudio's wording in @ref closeQuestion().
using CloseQuestion = vn::apps::CloseQuestion;

/**
 * @brief The one question this product asks, wired to its dialog and its write half.
 *
 * @details
 * - One instance for both entry points - a document's close and the application's quit - so wording, buttons and
 *   save-as are the same wherever the question comes from (`G6`).
 * - Built on first use and never replaced; the plugin clears the manager callback and window gate on unload because
 *   both name code in this module.
 *
 * @return The question, borrowed.
 */
const CloseQuestion& closeQuestion();

/**
 * @brief The product's answer to a window close (a quit): may the application end now?
 *
 * @details
 * - Work still acting on a document is answered first, then every document that cannot close silently asks the
 *   question, and work is checked again because the questions run modals during which a chain can start.
 *
 * @param documents The open documents to ask about.
 * @param commands  The command layer, which answers whether a chain acts on one of them.
 * @param question  The question to ask; defaults to this product's wired one.
 * @return Whether the window may close, and what to tell the user when it may not.
 */
[[nodiscard]] vn::appfw::CloseAnswer askToQuit(vn::appfw::DocumentManager& documents,
                                              vn::appfw::CommandManager& commands,
                                              const CloseQuestion&      question = closeQuestion());

} // namespace meshstudio
