#pragma once

#include <cstddef>
#include <vector>

#include <vine/String.hpp>

#include <vine/appfw/appfw_global.hpp>
#include <vine/appfw/gui/ConsolePanel.hpp>

VN_APPFWGUI_NS_BEGIN

/**
 * @brief One candidate for the word being typed after the command name.
 */
struct ConsoleWordSuggestion {
    /// What Tab inserts (and a click accepts); already quoted when it holds a separator.
    String text;

    /// Extra text the popup shows beside the candidate; may be empty.
    String description;
};

/**
 * @brief The word a line's completion applies to and the candidates found for it.
 */
struct ConsoleWordCompletion {
    /// Byte offset where the word starts; inserting replaces everything from this offset to the end of the line.
    std::size_t replace_begin = 0;

    /// Candidates, in declaration order; empty when this position completes nothing.
    std::vector<ConsoleWordSuggestion> suggestions;
};

// Framework mechanism, not SDK surface: the header lives under src/ so the public SDK does not carry it. The module's
// tests include it directly and link the DLL, which is why the class carries VN_APPFW_API and
// scripts/check_export_annotations.py lists this header in APPFW_TEST_HEADERS.

/**
 * @brief Case-insensitive completion over the registered commands and their declarations.
 *
 * @details
 * - The first word completes command names and aliases. From the second word on this offers the selected
 *   parameter set's `--name` / `-s` spellings, a Choice parameter's declared values and a File or Directory
 *   parameter's path entries - the same declaration dispatch validates against, so a suggestion is a
 *   spelling the parser accepts.
 * - A command that declares several spellings completes the spellings themselves at its first argument word:
 *   every named set except the default one, because that set is already selected and naming it changes nothing.
 *   A set's description is the popup text shown beside its discriminant.
 * - Which set a word selects, and what the completed words already provide, are answered by
 *   `selectParameterSet()` and `CommandArgumentReading` - the declaration's rules dispatch validates with
 *   (`appfw-command-arguments.md` 2.17, 2.18) - so completion reads the grammar instead of mirroring it.
 * - Pure data: the panel feeds it the command entries and the text, and renders what comes back.
 */
class VN_APPFW_API CommandCompleter {
  public:
    /**
     * @brief Replaces the candidate set and sorts it by source, then name, for a stable order.
     *
     * @param entries Candidate commands.
     */
    void setEntries(std::vector<ConsoleCommandEntry> entries);

    /**
     * @brief Returns the entries whose name or alias starts with the prefix.
     *
     * @details
     * - The pointers borrow the entry set and stay valid until the next setEntries(): completing identifies a
     *   candidate, it does not copy a declaration table (`G10`).
     *
     * @param prefix Text to match against the start of each name/alias.
     * @return Borrowed matching entries, in the set's order (source, then name).
     */
    std::vector<const ConsoleCommandEntry*> completeCommand(const String& prefix) const;

    /**
     * @brief Completes the word at the end of one command line: an option, a choice value or a path.
     *
     * @details
     * - Only from the second word on: the first word is the command name, completed by completeCommand().
     * - The first argument word selects a parameter set when it equals a declared discriminant; otherwise the
     *   default (or only) set applies. Several sets with no default and no discriminant yet complete the set
     *   names themselves.
     * - A word starting with `-` completes the selected set's `--name` / `-s` spellings, minus the parameters
     *   the line already provides, plus the reserved `--help`; after `--` no option is suggested, because the
     *   parser reads every later word as a value.
     * - A word at a value position completes a Choice parameter's declared spellings and a File or Directory
     *   parameter's filesystem entries (a directory keeps a trailing separator so the next word descends).
     * - A suggestion is quoted when it holds a separator, so what Tab inserts survives the tokeniser.
     *
     * @param line The whole input line, as typed.
     * @return Where the word starts and what fits it; no candidates when this position completes nothing.
     */
    ConsoleWordCompletion completeWord(const String& line) const;

  private:
    std::vector<ConsoleCommandEntry> entries_;
};

VN_APPFWGUI_NS_END
