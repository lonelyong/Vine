#pragma once

#include <filesystem>
#include <span>

#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/async/Task.hpp>

namespace meshstudio
{

/**
 * @brief Opens the files this process was launched with, one `open_mesh` command per file, in order.
 *
 * @details
 * - The files are opened by the product's ONE open command, not by a second reading path: the boot dispatches
 *   `open_mesh` with its declared `input`, so a file launched from a file manager gets the same worker read, the same
 *   two-stage progress bar, the same cancel button, the same history entry and the same failure sentence a click in
 *   the shell's Open page gets (`G1`, `meshstudio.md` 2.17). This function is only the LOOP that turns N paths into N
 *   sequential top-level executions; the command owns what a file becomes.
 * - Sequential, in command-line order, each one awaited: the command raises the current document itself, so the last
 *   one that opened stays on screen, and two files never race for "which one is current".
 * - A failed file does not stop the rest: its answer is shown through `presentCommandResult()` - the framework's one
 *   presentation of a command outcome - and the next path is tried. A CANCELLED run does stop the rest: the person
 *   who pressed Cancel asked for this sequence to end, not for it to move to the next file.
 * - The loop is a coroutine the caller detaches; it holds no plugin state, so it is safe to run from a
 *   `bootFinished()` handler while the plugin only owns the wiring.
 *
 * @param app   The application whose command manager runs the opens; borrowed for the call.
 * @param files Paths to open, in the order they were given.
 * @return A task that completes once every file was tried, or when a run was cancelled.
 */
inline vn::async::Task<void> openLaunchedFiles(vn::appfw::Application& app, std::span<const std::filesystem::path> files)
{
    vn::appfw::CommandManager* commands = app.commandManager();

    for (const std::filesystem::path& file : files)
    {
        // The path travels as UTF-8 text, the same spelling the command reads it back with: `open_mesh` takes the
        // String's bytes as a UTF-8 path (a local-8-bit spelling would lose characters on another code page).
        const vn::String text(file.u8string());
        const vn::appfw::CommandArguments arguments =
            vn::appfw::CommandArguments::fromValues({ { vn::String(u8"input"), vn::appfw::CommandValue(text) } });

        const vn::appfw::CommandResult result =
            co_await commands->executeCommandAsync(vn::String(u8"open_mesh"), arguments, vn::appfw::CommandTarget{});

        vn::appfw::presentCommandResult(result);

        if (result.status() == vn::appfw::CommandStatus::Cancelled)
        {
            co_return;
        }
    }
    co_return;
}

} // namespace meshstudio
