#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/appfw_global.hpp>
#include <vine/appfw/gui/ConsolePanel.hpp>

class QAction;

VN_APPFWGUI_NS_BEGIN

class ConsoleInputLine;

/**
 * @brief The picker a console read offers inside the input line: a trailing button, its dialog and the picked paths.
 *
 * @details
 * - A read that wants a path can also be answered by picking it: setAction() installs a small button inside the input
 *   line, and what it picks is written into that line as text - so the picker only ever saves typing, and whatever the
 *   user finally submits goes through the same signal and the same validation as a typed line.
 * - The offer is not part of the panel's own state machine: whoever waits for the answer (a UserIO implementation) sets
 *   it when the read starts and clears it when the read ends, so a button can never outlive its prompt.
 * - The dialog runs a nested event loop, and calls posted from other threads keep running inside it: the read may be
 *   over by now, so a picked answer whose kind is no longer the one the dialog was opened for is dropped.
 */
class ConsoleInputPicker {
  public:
    /// Appends an advisory message to the console (a picked path that cannot be written on the line).
    using ReportFn = std::function<void(ConsoleMessageType, const String&)>;

    /**
     * @brief Builds a picker bound to one input line.
     *
     * @param input  Input line the button lives in and picked paths are written to.
     * @param report Callback that appends an advisory message on the console.
     */
    ConsoleInputPicker(ConsoleInputLine* input, ReportFn report);

  public:
    /**
     * @brief Installs the picker button the action names, or removes the button when kind == None.
     *
     * @param action Picker to offer; an action with kind == None removes the button and the keyboard shortcut.
     */
    void setAction(const ConsoleInputAction& action);

    /**
     * @brief Opens the dialog the current action asks for and writes what was picked into the input line.
     */
    void open();

  private:
    /**
     * @brief Writes picked paths into the input line: replacing it for a single answer, appending with ';' for several.
     *
     * @param paths  Paths picked, in the order the dialog reported them.
     * @param append True to append with ';' (a multiple read); false to replace the line.
     */
    void insertPaths(const std::vector<String>& paths, bool append);

    ConsoleInputLine*  input_{ nullptr };
    ReportFn           report_;
    ConsoleInputAction action_{};
    QAction*           button_{ nullptr };
    /// Every setAction() bumps it, so a dialog still open when the action changes drops what was picked.
    std::uint64_t      action_generation_{ 0 };
};

VN_APPFWGUI_NS_END
