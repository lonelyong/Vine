#pragma once

#include <vine/appfw/appfw_global.hpp>

#include <filesystem>
#include <span>
#include <vector>

#include <vine/String.hpp>

VN_APPFWGUI_NS_BEGIN

/**
 * @brief What one GUI process invocation asks the front end to show.
 *
 * @details
 * - This is the GUI front end's counterpart of `appfw::CliInvocation`: the console host parses its command line into
 *   "one command and its tokens", and the GUI host parses its own into the TWO facts a windowed invocation can carry -
 *   an empty document type to create, and the files it was asked to open. Each front end has one grammar, and neither
 *   re-parses the other's.
 * - The values are what the process was ASKED for, not what happened: whether a type exists, whether a path can be
 *   read and which command opens a file are the product's answers (a document type can only be created by its
 *   factory, and only the plugin that registered a file opener knows what a file becomes).
 * - A file is NOT checked against the filesystem here. `parseGuiInvocation()` states syntax; a reader states facts, so
 *   a path that does not exist reaches the command that opens it and fails there with its own sentence (`G1`).
 */
struct GuiInvocation
{
    /// `--open <type-id>`: a document of this type to create during the boot, empty when the flag was absent.
    String open_type_id;

    /// File arguments, in command-line order: every non-option token, and every token after a `--`.
    std::vector<std::filesystem::path> files;
};

/**
 * @brief Parses the GUI front end's arguments, excluding the program name.
 *
 * @details
 * - The grammar, in one pass: `--open` consumes the next token as @ref GuiInvocation::open_type_id and is not a file;
 *   `--` ends option parsing, so every token after it is a file even when it starts with `-`; any other token starting
 *   with `-` is an option this grammar does not know and is skipped; every remaining token is a file, in order.
 * - An unknown option is SKIPPED, not refused: a platform launcher passes options this grammar does not own (macOS'
 *   `-psn_<n>` process-serial-number argument, a shell wrapper's own flags), and refusing the launch over one would keep
 *   the product from starting at all. The cost is stated rather than hidden: the VALUE of a misspelled option looks
 *   like a path (`--opne model` tries to open `model`), so that file fails with the opener's own sentence.
 * - A leading `-` cannot be told apart from an option without the filesystem, so a path that starts with one is
 *   passed after `--` or as `./-name.stl`.
 * - The parser is the pure half on purpose: the argv overload converts and delegates, so the grammar has one
 *   implementation and a test can drive it without an application.
 *
 * @param after_program Tokens after `argv[0]`, in order.
 * @return What the invocation asks for; empty when it asks for nothing.
 */
VN_APPFW_API GuiInvocation parseGuiInvocation(std::span<const String> after_program);

/**
 * @brief Parses this process's GUI command line.
 *
 * @details
 * - The arguments come from `QCoreApplication::arguments()`, NOT from `Application::argv()`: Qt has already consumed
 *   its own options (`-platform`, `-style`, ...) by the time an application exists, and re-reading the raw vector
 *   would hand `-platform offscreen`'s value to the caller as a file.
 * - `arguments()[0]` is the program name and is dropped here, so the caller sees exactly what the pure overload takes.
 * - The GUI shape of "argv is already tokenised" (`appfw-app-hosts.md` 6.6): no token is re-split, quoted paths keep
 *   their spaces, and the parser never reads a file.
 *
 * @warning
 * - Requires a `QCoreApplication`; a caller reads it from inside a boot (a plugin hook or later), never from `main()`
 *   before the application object exists.
 *
 * @return What this process's command line asks for.
 */
VN_APPFW_API GuiInvocation parseGuiInvocation();

VN_APPFWGUI_NS_END
