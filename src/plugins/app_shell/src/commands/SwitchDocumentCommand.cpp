#include "SwitchDocumentCommand.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <vector>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/UserIO.hpp>

#include "ListSupport.hpp"

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(SwitchDocumentCommand, vn::appfw::Command)

namespace
{

/**
 * @brief Trims spaces and tabs around the answer: the console hands back the line as typed, and a leading space is not part of the name.
 *
 * @param text Answer as typed.
 * @return The answer without surrounding blanks.
 */
String trimmed(const String& text)
{
    String result = text;
    while (!result.empty() && (result.front() == u8' ' || result.front() == u8'\t')) {
        result.erase(0, 1);
    }
    while (!result.empty() && (result.back() == u8' ' || result.back() == u8'\t')) {
        result.pop_back();
    }
    return result;
}

/**
 * @brief Whether the answer is a document number: one or more decimal digits, and nothing else.
 *
 * @details
 * - Strict on purpose: `2fast` is a name, not document 2. The number and the name are two spellings of one lookup, and
 *   letting a prefix win would make a title containing digits unreachable.
 *
 * @param text Trimmed answer.
 * @return true when every character is an ASCII digit and the text is not empty.
 */
bool isNumber(const String& text)
{
    if (text.empty()) {
        return false;
    }
    for (std::size_t index = 0; index < text.size(); ++index) {
        const char8_t character = text[index];
        if (character < u8'0' || character > u8'9') {
            return false;
        }
    }
    return true;
}

/**
 * @brief Builds the "no such document" message from what IS open, so the user can copy a number or name instead of guessing again.
 *
 * @param open The open set, in open order.
 * @return One sentence naming every open document as "1. title (type id)".
 */
String availableDocuments(const std::vector<vn::appfw::Document*>& open)
{
    if (open.empty()) {
        return vn::appfw::translate("app_shell", "No document is open");
    }

    String text(vn::appfw::translate("app_shell", "Open documents: "));
    for (std::size_t index = 0; index < open.size(); ++index) {
        if (index != 0) {
            text.append(vn::appfw::translate("app_shell", ", "));
        }
        text.append(detail::documentSummary(*open[index], index));
    }
    return text;
}

/**
 * @brief Builds the ambiguity message: every match is named with its number, because the caller has to disambiguate.
 *
 * @param open    The open set, in open order (the numbering source).
 * @param matches Documents that answered to the name.
 * @return One sentence naming the numbered candidates.
 */
String ambiguousDocuments(const std::vector<vn::appfw::Document*>& open, const std::vector<vn::appfw::Document*>& matches)
{
    String text(vn::appfw::translate("app_shell", "More than one document has this name: "));
    bool   first = true;
    for (std::size_t index = 0; index < open.size(); ++index) {
        if (std::ranges::find(matches, open[index]) == matches.end()) {
            continue;
        }
        if (!first) {
            text.append(vn::appfw::translate("app_shell", ", "));
        }
        text.append(detail::documentSummary(*open[index], index));
        first = false;
    }
    text.append(vn::appfw::translate("app_shell", ". Use the number or a unique name instead."));
    return text;
}

} // namespace

std::vector<vn::appfw::CommandParameterSet> SwitchDocumentCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;

    return { CommandParameterSet{ .is_default = true,
                                  .parameters = { CommandParameter{
                                      .name        = u8"document",
                                      .short_name  = u8'd',
                                      .kind        = CommandParameterKind::String,
                                      .position    = 0,
                                      .required    = false,
                                      .description = vn::appfw::translate(
                                          "app_shell", "Document number (as listed by list_documents), title, or type id"),
                                  } } } };
}

vn::async::Task<vn::appfw::CommandResult> SwitchDocumentCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app       = context != nullptr ? context->application() : nullptr;
    auto* documents = app != nullptr ? app->documentManager() : nullptr;
    auto* io        = app != nullptr ? app->userIO() : nullptr;
    if (documents == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::appfw::translate("app_shell", "The application is not ready"));
    }

    // The declared argument wins; without one, the REPL prompts exactly as before. A supplied empty argument is the
    // same "cancel" as an empty answer.
    String query;
    if (const std::optional<String> supplied = context != nullptr ? context->arguments().value<String>(u8"document") : std::nullopt;
        supplied.has_value()) {
        query = trimmed(*supplied);
        if (query.empty()) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Cancelled);
        }
    }
    else {
        if (io == nullptr) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::appfw::translate("app_shell", "User I/O is not ready"));
        }
        const auto answer =
            co_await io->getStringAsync(vn::appfw::translate("app_shell", "Document number, title or type id (leave empty to cancel): "));
        if (!answer.has_value()) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Cancelled);
        }
        query = trimmed(*answer);
        if (query.empty()) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Cancelled);
        }
    }

    const std::vector<vn::appfw::Document*> open = documents->documents();

    vn::appfw::Document* target = nullptr;
    if (isNumber(query)) {
        bool      ok     = false;
        const int number = query.toInt(&ok);
        if (!ok || number < 1 || static_cast<std::size_t>(number) > open.size()) {
            String message(vn::appfw::translate("app_shell", "No document number "));
            message.append(query);
            message.append(vn::appfw::translate("app_shell", " is open. "));
            message.append(availableDocuments(open));
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, message);
        }
        target = open[static_cast<std::size_t>(number) - 1];
    }
    else {
        const std::vector<vn::appfw::Document*> matches = documents->findByTitleOrTypeId(query);
        if (matches.empty()) {
            String message(vn::appfw::translate("app_shell", "No document has the title or type id “"));
            message.append(query);
            message.append(vn::appfw::translate("app_shell", "”."));
            message.append(availableDocuments(open));
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, message);
        }
        if (matches.size() > 1) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, ambiguousDocuments(open, matches));
        }
        target = matches.front();
    }

    if (documents->current() == target) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }
    if (!documents->setCurrent(target)) {
        // The lookup only returns documents of this manager, so this cannot happen - refuse rather than pretend.
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "Switch failed: the document is no longer open"));
    }
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace vn::app_shell
