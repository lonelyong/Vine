#include <vine/appfw/UserIO.hpp>

#include <cmath>
#include <span>
#include <system_error>

#include <vine/appfw/Translation.hpp>

#include <vine/logging/Log.hpp>

#include "CommandGrammar.hpp"
#include "TextConversion.hpp"

VN_APPFW_NS_BEGIN

namespace
{

/**
 * @brief "stl" / ".stl" / "*.stl" ⇒ "stl": one spelling to match with, and one to build patterns from.
 */
String normalizeExtension(const String& text)
{
    String value = text.trimmed().toLower();
    while (value.startsWith(u8'*')) {
        value = value.substr(1);
    }
    while (value.startsWith(u8'.')) {
        value = value.substr(1);
    }
    return value;
}

/**
 * @brief The accepted extensions as ".stl .obj" (whitespace separated, empties dropped); empty when there are none.
 */
String extensionBody(std::span<const String> extensions)
{
    String body;
    for (const String& extension : extensions) {
        const String normalized = normalizeExtension(extension);
        if (normalized.empty()) {
            continue;
        }
        if (!body.empty()) {
            body += u8" ";
        }
        body += String(u8".") + normalized;
    }
    return body;
}

/**
 * @brief Asks for one declared parameter's value through the single-item reads.
 *
 * The prompt is the declaration's description (falling back to the name), with the admitted set beside it when the kind
 * is not the whole rule - a Choice's spellings, or a declared constraint. Both come from the one expectation phrase the
 * usage and every refusal read, so the prompt cannot name the same rule a second way. This is the console behaviour of
 * readInputAsync(); the visual host overrides the whole collection with a dialog, so this runs only where "one answer at
 * a time" is the medium.
 *
 * @param io        User IO the answer is read through.
 * @param parameter Parameter to ask for.
 * @return The answer, or std::nullopt when the read was cancelled.
 */
vn::async::Task<std::optional<CommandValue>> promptParameter(UserIO& io, const CommandParameter& parameter)
{
    String prompt = parameter.description;
    if (prompt.empty()) {
        prompt = String(u8"--") + parameter.name;
    }
    // The prompt states what the KIND does not: a choice's spellings or a declared constraint. A bare text, number or
    // path admits everything its kind does, so the description stays the whole prompt (`N5` of
    // `appfw-command-constraints.md`).
    const String expectation = detail::parameterExpectation(parameter);
    if (expectation != detail::parameterTypeLabel(parameter)) {
        prompt += String(u8" (") + expectation + u8")";
    }
    prompt += u8": ";

    switch (parameter.kind) {
    case CommandParameterKind::String:
    case CommandParameterKind::Choice: {
        const auto answer = co_await io.askStringAsync(prompt);
        if (!answer) {
            co_return std::nullopt;
        }
        co_return CommandValue(*answer);
    }
    case CommandParameterKind::Integer: {
        const auto answer = co_await io.askIntAsync(prompt);
        if (!answer) {
            co_return std::nullopt;
        }
        co_return CommandValue(*answer);
    }
    case CommandParameterKind::Double: {
        const auto answer = co_await io.askDoubleAsync(prompt);
        if (!answer) {
            co_return std::nullopt;
        }
        co_return CommandValue(*answer);
    }
    case CommandParameterKind::Point3d: {
        const auto answer = co_await io.askPoint3dAsync(prompt);
        if (!answer) {
            co_return std::nullopt;
        }
        co_return CommandValue(*answer);
    }
    case CommandParameterKind::File:
    case CommandParameterKind::Directory: {
        std::optional<std::filesystem::path> answer;
        if (parameter.kind == CommandParameterKind::Directory) {
            answer = co_await io.askDirectoryAsync(prompt);
        }
        else {
            UserIO::FileReadOptions options;
            options.require_existing = parameter.require_existing;
            options.extensions       = parameter.extensions;
            answer                   = co_await io.askFileAsync(prompt, options);
        }
        if (!answer) {
            co_return std::nullopt;
        }
        const std::u8string text = answer->u8string();
        co_return CommandValue(String(text.data(), text.size()));
    }
    case CommandParameterKind::Source: {
        UserIO::SourceReadOptions options;
        options.require_existing = parameter.require_existing;
        options.extensions       = parameter.extensions;
        const auto answer = co_await io.askSourceAsync(prompt, options);
        if (!answer) {
            co_return std::nullopt;
        }
        co_return CommandValue(sourceText(*answer));
    }
    }
    co_return std::nullopt;
}

/**
 * @brief The rule one path check applies: what kind of path is wanted and what it must satisfy.
 *
 * Both options types and both single/list checks map to this one rule, so a directory list is validated with the
 * directory rule instead of being converted into a file read's options on the way.
 */
struct PathRule {
    bool                    directory{ false };       ///< True when the answer must name a directory.
    bool                    require_existing{ true }; ///< False is the "save as / create here" case.
    std::span<const String> extensions{};             ///< Accepted extensions; ignored for a directory.
};

/// Outcome of checking one text as a single path, free of the protected SDK result type.
struct CheckedPath {
    std::optional<std::filesystem::path> path;    ///< Accepted path; std::nullopt when refused.
    String                               message; ///< Refusal reason; empty when accepted.
};

/// Outcome of checking one text as a ';'-separated list of paths.
struct CheckedPathLine {
    std::optional<UserIO::PathList> paths;   ///< Accepted paths; std::nullopt when refused.
    String                          message; ///< Refusal reason; empty when accepted.
};

/**
 * @brief Checks one text against one path rule.
 *
 * @param text Text to check.
 * @param rule Kind of path wanted and what it must satisfy.
 * @return The path and an empty message, or a reason the user is shown.
 */
CheckedPath checkOnePath(const String& text, const PathRule& rule)
{
    // A path copied from a front end often carries one pair of quotes; surrounding whitespace does not matter, but an
    // unpeeled pair would read as "does not exist".
    String path_text = text.trimmed();
    if (path_text.size() >= 2 && path_text.startsWith(u8'"') && path_text.endsWith(u8'"')) {
        path_text = path_text.substr(1, path_text.size() - 2).trimmed();
    }
    if (path_text.empty()) {
        return { std::nullopt, translate("appfw", "Enter a path") };
    }

    const std::filesystem::path path(path_text.as_std_u8str());
    std::error_code             error;
    const bool                  exists = std::filesystem::exists(path, error);

    if (rule.require_existing && !exists) {
        if (rule.directory)
            return { std::nullopt, formatQt(translate("appfw", "Directory does not exist: %1"), path_text) };
        return { std::nullopt, formatQt(translate("appfw", "File does not exist: %1"), path_text) };
    }

    // When it exists, check its type too: a "save as" naming an existing directory is equally wrong, while a path that
    // does not exist yet is judged by its name alone (the extension step below).
    if (exists && rule.directory != std::filesystem::is_directory(path, error)) {
        if (rule.directory)
            return { std::nullopt, formatQt(translate("appfw", "%1 is not a directory"), path_text) };
        return { std::nullopt, formatQt(translate("appfw", "%1 is not a file"), path_text) };
    }

    if (!rule.directory && !rule.extensions.empty()) {
        const String name    = String(path.filename().u8string()).toLower();
        bool         matched = false;
        for (const String& extension : rule.extensions) {
            const String normalized = normalizeExtension(extension);
            if (normalized.empty()) {
                continue;
            }
            // Compare the trailing ".suffix" rather than extension(): only that spelling expresses a multi-part
            // suffix ("tar.gz"), and a dot file such as ".stl" does not count as a match.
            if (name.size() > normalized.size() + 1 && name.endsWith(String(u8".") + normalized)) {
                matched = true;
                break;
            }
        }
        if (!matched) {
            return { std::nullopt,
                     formatQt(translate("appfw", "Unsupported extension (only %1): %2"), extensionBody(rule.extensions), path_text) };
        }
    }

    return { path, {} };
}

/**
 * @brief Checks one text as one or more paths against one path rule.
 *
 * @param text Text to check.
 * @param rule Kind of path wanted and what it must satisfy; applied to every entry.
 * @return The paths in order and an empty message, or a reason the user is shown.
 */
CheckedPathLine checkPathList(const String& text, const PathRule& rule)
{
    UserIO::PathList paths;

    // split(..., false) drops empty segments, so a trailing or repeated ';' is harmless; a whitespace-only segment is
    // the same case (the middle one in "a; ;b").
    for (const String& entry : text.split(u8';', false)) {
        const String trimmed = entry.trimmed();
        if (trimmed.empty()) {
            continue;
        }

        const CheckedPath one = checkOnePath(trimmed, rule);
        if (!one.path) {
            return { std::nullopt, one.message }; // The first invalid entry is enough to correct
        }
        paths.push_back(*one.path);
    }

    if (paths.empty()) {
        return { std::nullopt, translate("appfw", "Enter a path") };
    }
    return { std::move(paths), {} };
}

} // namespace

VN_OBJECT_META_IMPL(UserIO, Object);

UserIO::UserIO()
{}

void UserIO::cancelPendingInput()
{
    // Nothing to do by default: only an implementation that parks the read on
    // something it can signal (an event a UI thread sets) can unblock it.
}

void UserIO::setCommandManager(rptr<CommandManager> manager)
{
    command_manager_ = manager;
}

void UserIO::clear()
{}

rptr<CommandManager> UserIO::commandManager() const
{
    return command_manager_;
}

// The default implementation makes no false promise: an implementation that cannot read at this layer (a future
// remote or script I/O) has to override it, or a fake "path was read" would hand the caller an error other than
// std::nullopt. Both built-in implementations override it.
vn::async::Task<std::optional<std::filesystem::path>> UserIO::askFileAsync(const String&, const FileReadOptions&)
{
    VN_LOGW("askFileAsync() is not implemented by this UserIO; returning nullopt");
    co_return std::nullopt;
}

vn::async::Task<std::optional<UserIO::PathList>> UserIO::askFilesAsync(const String&, const FileReadOptions&)
{
    VN_LOGW("askFilesAsync() is not implemented by this UserIO; returning nullopt");
    co_return std::nullopt;
}

vn::async::Task<std::optional<std::filesystem::path>> UserIO::askDirectoryAsync(const String&, const DirectoryReadOptions&)
{
    VN_LOGW("askDirectoryAsync() is not implemented by this UserIO; returning nullopt");
    co_return std::nullopt;
}

vn::async::Task<std::optional<UserIO::PathList>> UserIO::askDirectoriesAsync(const String&, const DirectoryReadOptions&)
{
    VN_LOGW("askDirectoriesAsync() is not implemented by this UserIO; returning nullopt");
    co_return std::nullopt;
}

vn::async::Task<std::optional<DocumentSource>> UserIO::askSourceAsync(const String& prompt, const SourceReadOptions& options)
{
    FileReadOptions file_options;
    file_options.extensions       = options.extensions;
    file_options.filters          = options.filters;
    file_options.require_existing = options.require_existing;
    const std::optional<std::filesystem::path> chosen = co_await askFileAsync(prompt, file_options);
    if (!chosen.has_value()) {
        co_return std::nullopt;
    }
    co_return fileSource(*chosen);
}

vn::async::Task<std::optional<CommandArguments>>
UserIO::readInputAsync(const String& command, const String& title, std::span<const CommandParameterSet> sets)
{
    // The console behaviour of the one "collect the parameters" seam: ask what the caller asked about, one item at a
    // time. A visual host overrides this with a dialog built from the same declaration.
    static_cast<void>(command);
    static_cast<void>(title);

    if (sets.empty()) {
        co_return CommandArguments{};
    }

    const CommandParameterSet* set = nullptr;
    if (sets.size() == 1) {
        set = &sets.front();
    }
    else {
        for (const CommandParameterSet& candidate : sets) {
            if (candidate.is_default) {
                set = &candidate;
                break;
            }
        }
        if (set == nullptr) {
            String prompt = translate("appfw", "Parameter set");
            String names;
            for (const CommandParameterSet& candidate : sets) {
                if (!names.empty()) {
                    names += u8", ";
                }
                names += candidate.name;
            }
            if (!names.empty()) {
                prompt += String(u8" (") + names + u8")";
            }
            prompt += u8": ";
            const auto answer = co_await askStringAsync(prompt);
            if (!answer) {
                co_return std::nullopt;
            }
            for (const CommandParameterSet& candidate : sets) {
                if (candidate.name.toLower() == answer->trimmed().toLower()) {
                    set = &candidate;
                    break;
                }
            }
            if (set == nullptr) {
                co_return std::nullopt; // An unknown set spelling is a cancelled read, not a silent fallback.
            }
        }
    }

    std::vector<String> tokens;
    if (!set->is_default && !set->name.empty()) {
        tokens.push_back(set->name);
    }

    for (const CommandParameter& parameter : set->parameters) {
        const std::optional<CommandValue> answer = co_await promptParameter(*this, parameter);
        if (!answer) {
            co_return std::nullopt;
        }
        // An optional text left blank keeps its "absent" meaning instead of becoming an empty string.
        if (!parameter.required && answer->stringValue() != nullptr && answer->stringValue()->empty()) {
            continue;
        }
        tokens.push_back(String(u8"--") + parameter.name);
        tokens.push_back(answer->toString());
    }

    co_return CommandArguments(std::move(tokens));
}

vn::async::Task<std::optional<CommandArguments>> UserIO::readInputAsync(const CommandInputRequest& request)
{
    // The request form is the three-parameter seam plus the dispatch target. An implementation that predates it (or a
    // headless one that needs no target) answers through its own `(command, title, sets)` override, which the virtual
    // dispatch below reaches - so a host compiled against the older header keeps working.
    co_return co_await readInputAsync(request.command, request.title, request.sets);
}

UserIO::PathCheckResult UserIO::checkPath(const String& text, const FileReadOptions& options)
{
    const std::vector<String> extensions = acceptedExtensions(options.filters, options.extensions);
    const CheckedPath         check      = checkOnePath(text, PathRule{ /*directory=*/false, options.require_existing, extensions });
    return PathCheckResult{ check.path, check.message };
}

UserIO::PathCheckResult UserIO::checkPath(const String& text, const DirectoryReadOptions& options)
{
    const CheckedPath check = checkOnePath(text, PathRule{ /*directory=*/true, options.require_existing, {} });
    return PathCheckResult{ check.path, check.message };
}

UserIO::PathLineCheckResult UserIO::checkPathLine(const String& text, const FileReadOptions& options)
{
    const std::vector<String> extensions = acceptedExtensions(options.filters, options.extensions);
    const CheckedPathLine     check      = checkPathList(text, PathRule{ /*directory=*/false, options.require_existing, extensions });
    return PathLineCheckResult{ check.paths, check.message };
}

UserIO::PathLineCheckResult UserIO::checkPathLine(const String& text, const DirectoryReadOptions& options)
{
    const CheckedPathLine check = checkPathList(text, PathRule{ /*directory=*/true, options.require_existing, {} });
    return PathLineCheckResult{ check.paths, check.message };
}

std::vector<String> UserIO::acceptedExtensions(const std::vector<FileFilter>& filters, const std::vector<String>& extensions)
{
    if (filters.empty()) {
        return extensions;
    }

    std::vector<String> accepted;
    for (const FileFilter& filter : filters) {
        accepted.insert(accepted.end(), filter.extensions.begin(), filter.extensions.end());
    }
    return accepted;
}

std::vector<String> UserIO::filterPatterns(const FileReadOptions& options)
{
    const std::vector<String> extensions = acceptedExtensions(options.filters, options.extensions);
    std::vector<String>       patterns;
    patterns.reserve(extensions.size());
    for (const String& extension : extensions) {
        const String normalized = normalizeExtension(extension);
        if (normalized.empty()) {
            continue;
        }
        patterns.push_back(String(u8"*.") + normalized);
    }
    return patterns;
}

String UserIO::filterGroupText(const FileFilter& filter)
{
    String patterns;
    for (const String& extension : filter.extensions) {
        const String normalized = normalizeExtension(extension);
        if (normalized.empty()) {
            continue;
        }
        if (!patterns.empty()) {
            patterns += u8" ";
        }
        patterns += String(u8"*.") + normalized;
    }
    if (patterns.empty()) {
        return {};
    }
    if (filter.label.empty()) {
        return patterns;
    }
    return filter.label + String(u8" (") + patterns + u8")";
}

String UserIO::requirementSummary(const std::vector<String>& extensions, bool multiple)
{
    // The wrapper and the list separator are translatable, not hardcoded punctuation: the English source states ASCII
    // ("(.stl .obj; separate several with ;)"), and a catalog can restore the full-width spelling its language uses.
    const String note = translate("appfw", "Separate several with ;");
    const String body = extensionBody(extensions);
    if (multiple) {
        return body.empty() ? formatQt(translate("appfw", "(%1)"), note)
                            : formatQt(translate("appfw", "(%1; %2)"), body, note);
    }
    if (body.empty()) {
        return {};
    }
    return formatQt(translate("appfw", "(%1)"), body);
}

String UserIO::promptWithRequirements(const String& prompt, const String& summary)
{
    if (prompt.empty() || summary.empty()) {
        return prompt;
    }

    // When the prompt ends in a separator ("Mesh file: " / "Name> "), the summary goes BEFORE it: that reads as
    // "Mesh file(.stl .obj): ", not "Mesh file: (.stl .obj)".
    for (const char8_t* tail : { u8": ", u8"：", u8":", u8"> ", u8">" }) {
        const String separator(tail);
        if (prompt.endsWith(separator)) {
            return prompt.substr(0, prompt.size() - separator.size()) + summary + separator;
        }
    }
    return prompt + String(u8" ") + summary;
}

bool UserIO::parseInt(const String& text, int& value)
{
    // toInt() is the single implementation of the "has to fit int" rule (it reports an
    // out-of-range text as a failure instead of wrapping it); the extra contract this helper
    // adds is that value stays untouched when parsing fails.
    bool      ok     = false;
    const int parsed = text.toInt(&ok);
    if (!ok) {
        return false;
    }

    value = parsed;
    return true;
}

bool UserIO::parseDouble(const String& text, double& value)
{
    bool         ok     = false;
    const double parsed = text.trimmed().toDouble(&ok);
    if (!ok || !std::isfinite(parsed)) {
        return false;
    }

    value = parsed;
    return true;
}

bool UserIO::parsePoint3d(const String& text, math::Point3d& value)
{
    const auto parts = text.split(u8',');
    if (parts.size() != 3) {
        return false;
    }

    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
    if (!parseDouble(parts[0], x) || !parseDouble(parts[1], y) || !parseDouble(parts[2], z)) {
        return false;
    }

    value.x = x;
    value.y = y;
    value.z = z;
    return true;
}

VN_APPFW_NS_END
