#pragma once

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <system_error>
#include <utility>
#include <vector>

#include <vine/String.hpp>

#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/gui/ConsolePanel.hpp>

VN_APPFWGUI_NS_BEGIN

/**
 * @brief One candidate for the word being typed after the command name.
 */
struct ConsoleWordSuggestion {
    /// What Tab/Return inserts; already quoted when it holds a separator.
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

/**
 * @brief Case-insensitive completion over the registered commands and their declarations.
 *
 * @details
 * - The first word completes command names and aliases. From the second word on this offers the selected
 *   parameter set's `--name` / `-s` spellings, a Choice parameter's declared values and a File or Directory
 *   parameter's path entries - the same declaration dispatch validates against, so a suggestion is a
 *   spelling the parser accepts.
 * - Pure data: the panel feeds it the command entries and the text, and renders what comes back.
 */
class CommandCompleter {
  public:
    /**
     * @brief Replaces the candidate set and sorts it by name for stable order.
     *
     * @param entries Candidate commands.
     */
    void setEntries(std::vector<ConsoleCommandEntry> entries)
    {
        entries_ = std::move(entries);
        std::sort(entries_.begin(), entries_.end(), [](const ConsoleCommandEntry& a, const ConsoleCommandEntry& b) {
            if (a.source != b.source) {
                return a.source < b.source;
            }
            return a.name < b.name;
        });
    }

    /**
     * @brief Returns all entries whose name or alias starts with the prefix.
     *
     * @param prefix Text to match against the start of each name/alias.
     * @return Matching entries, sorted by name.
     */
    std::vector<ConsoleCommandEntry> complete(const String& prefix) const
    {
        std::vector<ConsoleCommandEntry> result;
        for (const auto& entry : entries_) {
            if (entry.name.startsWith(prefix, true)) {
                result.push_back(entry);
                continue;
            }
            for (const auto& alias : entry.aliases) {
                if (alias.startsWith(prefix, true)) {
                    result.push_back(entry);
                    break;
                }
            }
        }
        return result;
    }

    /**
     * @brief Completes the word at the end of one command line: an option, a choice value or a path.
     *
     * @details
     * - Only from the second word on: the first word is the command name, completed by complete().
     * - The first argument word selects a parameter set when it equals a declared discriminant; otherwise the
     *   default (or only) set applies. Several sets with no default and no discriminant yet complete the set
     *   names themselves.
     * - A word starting with `-` completes the selected set's `--name` / `-s` spellings, minus the parameters
     *   the line already names, plus the reserved `--help`.
     * - A word at a value position completes a Choice parameter's declared spellings and a File or Directory
     *   parameter's filesystem entries (a directory keeps a trailing separator so the next word descends).
     * - A suggestion is quoted when it holds a separator, so what Tab inserts survives the tokeniser.
     *
     * @param line The whole input line, as typed.
     * @return Where the word starts and what fits it; no candidates when this position completes nothing.
     */
    ConsoleWordCompletion completeWord(const String& line) const
    {
        ConsoleWordCompletion result;
        result.replace_begin = lastWordBegin(line);

        // Everything before the word being typed is the completed context; tokenising it again keeps one
        // reading of the quoting dialect (the tokenizer is the only place that splits a line).
        const std::vector<String> context = vn::appfw::tokenizeCommandLine(line.substr(0, result.replace_begin));
        if (context.empty()) {
            return result;
        }

        const ConsoleCommandEntry* entry = findEntry(context.front());
        if (entry == nullptr || entry->parameter_sets.empty()) {
            return result;
        }

        String partial = line.substr(result.replace_begin);
        bool   quoted  = !partial.empty() && partial[0] == u8'"';
        if (quoted) {
            partial = partial.substr(1);
        }

        // Parameter set: an explicit discriminant at the first argument word, else the default set, else the
        // only set - the same selection validateInvocation() makes.
        const CommandParameterSet* set            = nullptr;
        std::size_t                first_argument = 1;
        for (const CommandParameterSet& candidate : entry->parameter_sets) {
            if (!candidate.name.empty() && context.size() >= 2 && equalsIgnoreCase(context[1], candidate.name)) {
                set            = &candidate;
                first_argument = 2;
                break;
            }
        }
        if (set == nullptr) {
            for (const CommandParameterSet& candidate : entry->parameter_sets) {
                if (candidate.is_default) {
                    set = &candidate;
                    break;
                }
            }
        }
        if (set == nullptr && entry->parameter_sets.size() == 1) {
            set = &entry->parameter_sets.front();
        }
        if (set == nullptr) {
            // Several spellings and none default: the discriminant is what is missing, so suggest it.
            for (const CommandParameterSet& candidate : entry->parameter_sets) {
                if (!candidate.name.empty() && candidate.name.startsWith(partial, true)) {
                    result.suggestions.push_back(
                        ConsoleWordSuggestion{ quoteIfNeeded(candidate.name, quoted), candidate.description });
                }
            }
            return result;
        }

        const auto named = [&context, first_argument](const CommandParameter& parameter) {
            for (std::size_t index = first_argument; index < context.size(); ++index) {
                const String& token = context[index];
                if (token.startsWith(u8"--")) {
                    String            name   = token.substr(2);
                    const std::size_t equals = name.find_first_of(u8'=');
                    if (equals != String::npos) {
                        name = name.substr(0, equals);
                    }
                    if (name == parameter.name) {
                        return true;
                    }
                }
                else if (isShortOption(token) && parameter.short_name != 0 && token[1] == parameter.short_name) {
                    return true;
                }
            }
            return false;
        };

        if (!partial.empty() && partial[0] == u8'-') {
            // An option word: the parameters the line does not name yet, then the reserved help.
            for (const CommandParameter& parameter : set->parameters) {
                if (named(parameter)) {
                    continue;
                }
                const String long_form = String(u8"--") + parameter.name;
                if (long_form.startsWith(partial, true)) {
                    result.suggestions.push_back(
                        ConsoleWordSuggestion{ quoteIfNeeded(long_form, quoted), parameter.description });
                }
                if (parameter.short_name != 0) {
                    const String short_form = String(u8"-") + String(&parameter.short_name, 1);
                    if (short_form.startsWith(partial, true)) {
                        result.suggestions.push_back(ConsoleWordSuggestion{ short_form, parameter.description });
                    }
                }
            }
            if (String(u8"--help").startsWith(partial, true)) {
                result.suggestions.push_back(ConsoleWordSuggestion{ String(u8"--help"), String{} });
            }
            return result;
        }

        if (const CommandParameter* pending = valueAwaiting(*set, context, first_argument); pending != nullptr) {
            appendValueSuggestions(result.suggestions, *pending, partial, quoted);
            return result;
        }

        // A fresh word: an option may name a parameter the line has not given yet, and the next positional may
        // complete a value.
        for (const CommandParameter& parameter : set->parameters) {
            if (named(parameter)) {
                continue;
            }
            const String long_form = String(u8"--") + parameter.name;
            if (long_form.startsWith(partial, true)) {
                result.suggestions.push_back(
                    ConsoleWordSuggestion{ quoteIfNeeded(long_form, quoted), parameter.description });
            }
            if (parameter.short_name != 0) {
                const String short_form = String(u8"-") + String(&parameter.short_name, 1);
                if (short_form.startsWith(partial, true)) {
                    result.suggestions.push_back(ConsoleWordSuggestion{ short_form, parameter.description });
                }
            }
        }
        if (String(u8"--help").startsWith(partial, true)) {
            result.suggestions.push_back(ConsoleWordSuggestion{ String(u8"--help"), String{} });
        }

        const std::size_t        positional_index = completedPositionalCount(context, first_argument);
        const CommandParameter* positional        = nullptr;
        for (const CommandParameter& parameter : set->parameters) {
            if (parameter.position >= 0 && static_cast<std::size_t>(parameter.position) == positional_index) {
                positional = &parameter;
                break;
            }
        }
        if (positional != nullptr) {
            appendValueSuggestions(result.suggestions, *positional, partial, quoted);
        }
        return result;
    }

  private:
    /**
     * @brief Case-insensitive comparison of two strings, used for set discriminants and choices.
     *
     * @param left  First string.
     * @param right Second string.
     * @return true when they differ only by ASCII case.
     */
    static bool equalsIgnoreCase(const String& left, const String& right)
    {
        return left.toLower() == right.toLower();
    }

    /**
     * @brief Whether a token looks like a one-letter option (`-u`) rather than a negative value (`-1.5`).
     *
     * @param token Token to inspect.
     * @return true when the token is an option spelling.
     */
    static bool isShortOption(const String& token)
    {
        return token.size() >= 2 && token[0] == u8'-' && token[1] != u8'-' && !(token[1] >= u8'0' && token[1] <= u8'9') &&
               token[1] != u8'.';
    }

    /**
     * @brief Whether a character separates tokens; the set tokenizeCommandLine() uses.
     *
     * @param ch Character to test.
     * @return true for ASCII whitespace.
     */
    static bool isSeparator(char8_t ch)
    {
        return ch == u8' ' || ch == u8'\t' || ch == u8'\r' || ch == u8'\n';
    }

    /**
     * @brief Returns where the last word of a line starts.
     *
     * Follows the tokeniser's rules: a backslash escapes only immediately before a quote, and only whitespace
     * outside quotes separates words. A line ending in whitespace answers its length (the new word is empty).
     *
     * @param line Line to inspect.
     * @return Byte offset of the word that is being typed.
     */
    static std::size_t lastWordBegin(const String& line)
    {
        const char8_t*    data      = line.data();
        const std::size_t size      = line.size();
        std::size_t       begin     = 0;
        bool              in_quotes = false;

        for (std::size_t i = 0; i < size; ++i) {
            const char8_t ch = data[i];
            if (ch == u8'\\') {
                std::size_t backslashes = 0;
                while (i + backslashes < size && data[i + backslashes] == u8'\\') {
                    ++backslashes;
                }
                if (i + backslashes < size && data[i + backslashes] == u8'"') {
                    if (backslashes % 2 == 0) {
                        in_quotes = !in_quotes;
                    }
                    i += backslashes; // the loop's ++i steps over the quote the run escaped or toggled
                }
                else {
                    i += backslashes - 1;
                }
                continue;
            }
            if (ch == u8'"') {
                in_quotes = !in_quotes;
                continue;
            }
            if (!in_quotes && isSeparator(ch)) {
                begin = i + 1;
            }
        }
        return begin;
    }

    /**
     * @brief Quotes a suggestion when the tokeniser would otherwise split or misread it.
     *
     * @details
     * - A value holding whitespace, or one that was already being quoted, is wrapped in quotes; a run of
     *   backslashes directly before the closing quote is doubled, because the tokeniser reads `\"` as an
     *   escaped quote.
     * - An embedded quote is escaped with a backslash.
     *
     * @param text   Suggestion to insert.
     * @param quoted Whether the word being replaced already started with a quote.
     * @return The text Tab should insert.
     */
    static String quoteIfNeeded(const String& text, bool quoted)
    {
        bool needs_quotes = quoted;
        for (std::size_t i = 0; i < text.size() && !needs_quotes; ++i) {
            const char8_t ch = text.data()[i];
            needs_quotes     = isSeparator(ch) || ch == u8'"';
        }
        if (!needs_quotes) {
            return text;
        }

        String formatted{ u8"\"" };
        for (std::size_t i = 0; i < text.size(); ++i) {
            const char8_t ch = text.data()[i];
            if (ch == u8'\\') {
                std::size_t run = 1;
                while (i + run < text.size() && text.data()[i + run] == u8'\\') {
                    ++run;
                }
                const bool at_end = i + run == text.size();
                formatted.append(run * (at_end ? 2 : 1), u8'\\');
                i += run - 1;
                continue;
            }
            if (ch == u8'"') {
                formatted.push_back(u8'\\');
            }
            formatted.push_back(ch);
        }
        formatted.push_back(u8'"');
        return formatted;
    }

    /**
     * @brief Finds the entry a first word names, by canonical name or alias.
     *
     * @param name First word of the line.
     * @return The matching entry, or nullptr.
     */
    const ConsoleCommandEntry* findEntry(const String& name) const
    {
        for (const auto& entry : entries_) {
            if (entry.name == name) {
                return &entry;
            }
            for (const auto& alias : entry.aliases) {
                if (alias == name) {
                    return &entry;
                }
            }
        }
        return nullptr;
    }

    /**
     * @brief Finds a declared parameter by its `--name` spelling.
     *
     * @param set  Set to search.
     * @param name Parameter name.
     * @return The parameter, or nullptr.
     */
    static const CommandParameter* findParameter(const CommandParameterSet& set, const String& name)
    {
        for (const CommandParameter& parameter : set.parameters) {
            if (parameter.name == name) {
                return &parameter;
            }
        }
        return nullptr;
    }

    /**
     * @brief Finds a declared parameter by its one-letter spelling.
     *
     * @param set  Set to search.
     * @param name Short name.
     * @return The parameter, or nullptr.
     */
    static const CommandParameter* findParameterByShort(const CommandParameterSet& set, char8_t name)
    {
        for (const CommandParameter& parameter : set.parameters) {
            if (parameter.short_name != 0 && parameter.short_name == name) {
                return &parameter;
            }
        }
        return nullptr;
    }

    /// Returns the parameter the last completed word is waiting for a value of, if any.
    ///
    /// @param set            Selected parameter set.
    /// @param context        Completed words, command name first.
    /// @param first_argument Index of the first argument word in `context`.
    /// @return The parameter whose value is being typed, or nullptr.
    static const CommandParameter*
    valueAwaiting(const CommandParameterSet& set, const std::vector<String>& context, std::size_t first_argument)
    {
        if (context.size() <= first_argument) {
            return nullptr;
        }

        const String& previous = context.back();
        if (previous.startsWith(u8"--") && previous.find_first_of(u8'=') == String::npos) {
            return findParameter(set, previous.substr(2));
        }
        if (isShortOption(previous) && previous.size() == 2) {
            return findParameterByShort(set, previous[1]);
        }
        return nullptr;
    }

    /**
     * @brief Counts the positional values the completed words already hold.
     *
     * A value of a named option does not consume a position, and a negative number is a positional value.
     *
     * @param context        Completed words, command name first.
     * @param first_argument Index of the first argument word in `context`.
     * @return Number of positional values already given.
     */
    static std::size_t completedPositionalCount(const std::vector<String>& context, std::size_t first_argument)
    {
        std::size_t count          = 0;
        bool        awaiting_value = false;
        for (std::size_t index = first_argument; index < context.size(); ++index) {
            const String& token  = context[index];
            const bool    option = token.startsWith(u8"--") ? token.find_first_of(u8'=') == String::npos : isShortOption(token);
            if (option) {
                awaiting_value = true;
                continue;
            }
            if (awaiting_value) {
                awaiting_value = false;
                continue;
            }
            ++count;
        }
        return count;
    }

    /**
     * @brief Appends what a value position completes: a choice's spellings or a path's filesystem entries.
     *
     * @param out       Suggestions to append to.
     * @param parameter Parameter whose value is being typed.
     * @param partial   Text already typed for the value.
     * @param quoted    Whether the value is being typed inside quotes.
     */
    static void appendValueSuggestions(std::vector<ConsoleWordSuggestion>& out,
                                       const CommandParameter&            parameter,
                                       const String&                      partial,
                                       bool                               quoted)
    {
        switch (parameter.kind) {
        case CommandParameterKind::Choice:
            for (const String& choice : parameter.choices) {
                if (choice.startsWith(partial, true)) {
                    out.push_back(ConsoleWordSuggestion{ quoteIfNeeded(choice, quoted), String{} });
                }
            }
            break;
        case CommandParameterKind::File:
        case CommandParameterKind::Directory:
            appendPathSuggestions(out, partial, quoted, parameter.kind == CommandParameterKind::Directory);
            break;
        default: break;
        }
    }

    /**
     * @brief Appends the directory entries that continue a partial path.
     *
     * @param out              Suggestions to append to.
     * @param partial          Path text typed so far.
     * @param quoted           Whether the value is being typed inside quotes.
     * @param directories_only true for a Directory parameter, false for a File one.
     */
    static void appendPathSuggestions(std::vector<ConsoleWordSuggestion>& out,
                                      const String&                      partial,
                                      bool                               quoted,
                                      bool                               directories_only)
    {
        constexpr std::size_t kMaxPathSuggestions = 50;

        const std::filesystem::path input(partial.as_std_u8str());
        const std::filesystem::path parent     = input.parent_path();
        const bool                  has_parent = !parent.empty();
        const std::u8string         prefix     = input.filename().u8string();

        std::error_code                               error;
        std::vector<std::filesystem::directory_entry> entries;
        for (std::filesystem::directory_iterator it(has_parent ? parent : std::filesystem::path(u8"."), error), end;
             !error && it != end;
             it.increment(error)) {
            entries.push_back(*it);
        }
        std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
            return a.path().filename().u8string() < b.path().filename().u8string();
        });

        for (const auto& entry : entries) {
            const std::u8string name = entry.path().filename().u8string();
            if (name.compare(0, prefix.size(), prefix) != 0) {
                continue;
            }

            std::error_code kind_error;
            const bool      is_directory = entry.is_directory(kind_error);
            if (directories_only && !is_directory) {
                continue;
            }

            String text = has_parent ? String(entry.path().u8string()) : String(name);
            if (is_directory) {
                // The trailing separator makes the next word descend into the directory.
                text.push_back(static_cast<char8_t>(std::filesystem::path::preferred_separator));
            }
            out.push_back(ConsoleWordSuggestion{ quoteIfNeeded(text, quoted), is_directory ? String(u8"directory") : String{} });
            if (out.size() >= kMaxPathSuggestions) {
                break;
            }
        }
    }

  private:
    std::vector<ConsoleCommandEntry> entries_;
};

VN_APPFWGUI_NS_END
