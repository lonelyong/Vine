#include <vine/appfw/UserIO.hpp>

#include <system_error>

#include <vine/appfw/Translation.hpp>

#include <vine/logging/Log.hpp>

#include "CommandGrammar.hpp"
#include "QtText.hpp"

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
String extensionBody(const std::vector<String>& extensions)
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
        const auto answer = co_await io.getStringAsync(prompt);
        if (!answer) {
            co_return std::nullopt;
        }
        co_return CommandValue(*answer);
    }
    case CommandParameterKind::Integer: {
        const auto answer = co_await io.getIntAsync(prompt);
        if (!answer) {
            co_return std::nullopt;
        }
        co_return CommandValue(*answer);
    }
    case CommandParameterKind::Double: {
        const auto answer = co_await io.getDoubleAsync(prompt);
        if (!answer) {
            co_return std::nullopt;
        }
        co_return CommandValue(*answer);
    }
    case CommandParameterKind::Point3d: {
        const auto answer = co_await io.getPoint3dAsync(prompt);
        if (!answer) {
            co_return std::nullopt;
        }
        co_return CommandValue(*answer);
    }
    case CommandParameterKind::File:
    case CommandParameterKind::Directory: {
        std::optional<std::filesystem::path> answer;
        if (parameter.kind == CommandParameterKind::Directory) {
            answer = co_await io.getDirAsync(prompt);
        }
        else {
            UserIO::FileReadOptions options;
            options.require_existing = parameter.require_existing;
            options.extensions       = parameter.extensions;
            answer                   = co_await io.getFileAsync(prompt, options);
        }
        if (!answer) {
            co_return std::nullopt;
        }
        const std::u8string text = answer->u8string();
        co_return CommandValue(String(text.data(), text.size()));
    }
    }
    co_return std::nullopt;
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

void UserIO::setCommandManager(CommandManager* manager)
{
    command_manager_ = manager;
}

void UserIO::clear()
{}

raw_ptr<CommandManager> UserIO::commandManager() const
{
    return command_manager_;
}

// 默认实现不做假承诺：这一层读不出来的实现（比如将来的远端/脚本 IO）必须自己 override，
// 否则一次"读到了路径"的假象会让调用方拿一个 std::nullopt 之外的错误。两个内置实现都 override。
vn::async::Task<std::optional<std::filesystem::path>> UserIO::getFileAsync(const String&, const FileReadOptions&)
{
    VN_LOGW("getFileAsync() is not implemented by this UserIO; returning nullopt");
    co_return std::nullopt;
}

vn::async::Task<std::optional<UserIO::PathList>> UserIO::getFilesAsync(const String&, const FileReadOptions&)
{
    VN_LOGW("getFilesAsync() is not implemented by this UserIO; returning nullopt");
    co_return std::nullopt;
}

vn::async::Task<std::optional<std::filesystem::path>> UserIO::getDirAsync(const String&, const DirReadOptions&)
{
    VN_LOGW("getDirAsync() is not implemented by this UserIO; returning nullopt");
    co_return std::nullopt;
}

vn::async::Task<std::optional<UserIO::PathList>> UserIO::getDirsAsync(const String&, const DirReadOptions&)
{
    VN_LOGW("getDirsAsync() is not implemented by this UserIO; returning nullopt");
    co_return std::nullopt;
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
            const auto answer = co_await getStringAsync(prompt);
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
    return checkPath(text, /*directory=*/false, options);
}

UserIO::PathCheckResult UserIO::checkPath(const String& text, const DirReadOptions& options)
{
    FileReadOptions file_options;
    file_options.require_existing = options.require_existing;
    file_options.suggested_path   = options.suggested_path;
    return checkPath(text, /*directory=*/true, file_options);
}

UserIO::PathCheckResult UserIO::checkPath(const String& text, bool directory, const FileReadOptions& options)
{
    // 路径从前端复制过来常带一层成对的引号；空白无所谓，不剥就是"不存在"。
    String path_text = text.trimmed();
    if (path_text.size() >= 2 && path_text.startsWith(u8'"') && path_text.endsWith(u8'"')) {
        path_text = path_text.substr(1, path_text.size() - 2).trimmed();
    }
    if (path_text.empty()) {
        return PathCheckResult{ false, {}, translate("appfw", "Enter a path") };
    }

    const std::filesystem::path path(path_text.as_std_u8str());
    std::error_code             error;
    const bool                  exists = std::filesystem::exists(path, error);

    if (options.require_existing && !exists) {
        if (directory)
            return PathCheckResult{ false, {}, formatQt(translate("appfw", "Directory does not exist: %1"), path_text) };
        return PathCheckResult{ false, {}, formatQt(translate("appfw", "File does not exist: %1"), path_text) };
    }

    // 存在就核对类型："另存为"给了一个已存在的目录同样算错，而尚不存在的路径只看名字（后缀那一步）。
    if (exists && directory != std::filesystem::is_directory(path, error)) {
        if (directory)
            return PathCheckResult{ false, {}, formatQt(translate("appfw", "%1 is not a directory"), path_text) };
        return PathCheckResult{ false, {}, formatQt(translate("appfw", "%1 is not a file"), path_text) };
    }

    if (!directory && !options.extensions.empty()) {
        const String name    = String(path.filename().u8string()).toLower();
        bool         matched = false;
        for (const String& extension : options.extensions) {
            const String normalized = normalizeExtension(extension);
            if (normalized.empty()) {
                continue;
            }
            // 比尾部的 ".后缀" 而不是 extension()：多段后缀（"tar.gz"）才写得出来，且 ".stl" 这样的点文件不算命中。
            if (name.size() > normalized.size() + 1 && name.endsWith(String(u8".") + normalized)) {
                matched = true;
                break;
            }
        }
        if (!matched) {
            return PathCheckResult{ false, {}, formatQt(translate("appfw", "Unsupported extension (only %1): %2"), extensionBody(options.extensions), path_text) };
        }
    }

    return PathCheckResult{ true, path, {} };
}

UserIO::PathLineCheckResult UserIO::checkPathLine(const String& text, const FileReadOptions& options)
{
    PathLineCheckResult result;

    // split(…, false) 丢掉空段，于是尾随/重复的 ';' 无害；只剩空白的段同理（"a; ;b" 里的中间那段）。
    for (const String& entry : text.split(u8';', false)) {
        const String trimmed = entry.trimmed();
        if (trimmed.empty()) {
            continue;
        }

        const PathCheckResult one = checkPath(trimmed, options);
        if (!one.ok) {
            result.message = one.message; // 第一条不合法的就够用户改了
            return result;
        }
        result.paths.push_back(one.path);
    }

    if (result.paths.empty()) {
        result.message = translate("appfw", "Enter a path");
        return result;
    }

    result.ok = true;
    return result;
}

UserIO::PathLineCheckResult UserIO::checkPathLine(const String& text, const DirReadOptions& options)
{
    FileReadOptions file_options;
    file_options.require_existing = options.require_existing;
    file_options.suggested_path   = options.suggested_path;
    return checkPathLine(text, file_options);
}

std::vector<String> UserIO::filterPatterns(const FileReadOptions& options)
{
    std::vector<String> patterns;
    patterns.reserve(options.extensions.size());
    for (const String& extension : options.extensions) {
        const String normalized = normalizeExtension(extension);
        if (normalized.empty()) {
            continue;
        }
        patterns.push_back(String(u8"*.") + normalized);
    }
    return patterns;
}

String UserIO::requirementSummary(const std::vector<String>& extensions, bool multiple)
{
    String body = extensionBody(extensions);
    if (multiple) {
        if (!body.empty()) {
            body += u8"，";
        }
        body += translate("appfw", "Separate several with ;");
    }
    if (body.empty()) {
        return {};
    }
    return String(u8"（") + body + u8"）";
}

String UserIO::promptWithRequirements(const String& prompt, const String& summary)
{
    if (prompt.empty() || summary.empty()) {
        return prompt;
    }

    // 提示末尾若是分隔符（"网格文件: " / "输入名称> "），摘要在它**前面** —— 读起来才是
    // "网格文件（.stl .obj）: " 而不是 "网格文件: （.stl .obj）"。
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

VN_APPFW_NS_END
