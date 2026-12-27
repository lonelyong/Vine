#pragma once

#include <vine/apps/CloseQuestion.hpp>

namespace vn::appfw
{

class CommandManager;
class DocumentManager;

} // namespace vn::appfw

namespace robotstudio
{

/**
 * @brief The product's answer to "this document cannot close silently; may it close now?".
 *
 * @details
 * - The policy type is the shared product-session question (`vine/apps/CloseQuestion.hpp`); this product supplies its
 *   own translated wording, its Qt dialog and its save-as flow through @ref closeQuestion().
 * - It is installed through `DocumentManager::setCloseQuestion()`, which asks it only after the document's own rule
 *   refused the close and after the close gate reported work still acting on it - the framework owns that order.
 */
using KeepChangesAnswer = vn::apps::KeepChangesAnswer;

/// The shared unsaved-changes question type, wired to RobotStudio's wording in @ref closeQuestion().
using CloseQuestion = vn::apps::CloseQuestion;

/**
 * @brief The one question this product asks, wired to its dialog and its write half.
 *
 * @details
 * - One instance for both entry points - a document's close and the application's quit - so the words, the buttons and
 *   the save-as are the same wherever the question comes from (`G6`).
 * - Built on first use and never replaced, so a `std::function` handed out from it stays valid for the process; the
 *   plugin removes that function from the manager on unload, because the code lives in its module.
 *
 * @return The question, borrowed.
 */
const CloseQuestion& closeQuestion();

/**
 * @brief The product's answer to a window close (a quit): may the application end now?
 *
 * @details
 * - The same order as a document close (`appfw-close-and-quit.md` 2.14, 2.15): work still acting on a document is
 *   answered first, then every document that cannot close silently asks the question, and the work is checked again
 *   because those questions run modals during which a chain can start.
 * - The open set is read by id for every question: the dialog may run an event loop, so a document can close while
 *   another one is being asked about. An id that stopped matching is a document that is already gone.
 *
 * @param documents The open documents to ask about.
 * @param commands  The command layer, which answers whether a chain acts on one of them.
 * @param question  The question to ask; defaults to this product's wired one.
 * @return Whether the window may close, and what to tell the user when it may not.
 */
[[nodiscard]] vn::appfw::CloseAnswer askToQuit(vn::appfw::DocumentManager& documents,
                                              vn::appfw::CommandManager& commands,
                                              const CloseQuestion&      question = closeQuestion());

} // namespace robotstudio
