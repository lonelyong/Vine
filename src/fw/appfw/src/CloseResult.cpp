#include <vine/appfw/CloseResult.hpp>

#include <utility>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/CloseAnswer.hpp>
#include <vine/appfw/UserIO.hpp>

VN_APPFW_NS_BEGIN

CloseResult::CloseResult(CloseRefusal refusal, String reason)
  : refusal_(refusal)
  , reason_(std::move(reason))
{}

bool CloseResult::isClosed() const noexcept
{
    return refusal_ == CloseRefusal::None;
}

CloseRefusal CloseResult::refusal() const noexcept
{
    return refusal_;
}

const String& CloseResult::reason() const noexcept
{
    return reason_;
}

namespace
{

/**
 * @brief Writes one sentence through the current application's text channel, when there is one to write to.
 *
 * @param sentence The sentence to present; an empty one writes nothing.
 */
void presentSentence(const String& sentence)
{
    if (sentence.empty()) {
        return;
    }
    Application* const app = Application::current();
    if (app == nullptr) {
        return;
    }
    if (UserIO* const io = app->userIO(); io != nullptr) {
        io->putString(sentence);
    }
}

} // namespace

void presentCloseRefusal(const CloseResult& result)
{
    if (result.isClosed()) {
        return;
    }
    presentSentence(result.reason());
}

void presentCloseRefusal(const CloseAnswer& answer)
{
    if (answer.allowed) {
        return;
    }
    presentSentence(answer.reason);
}

VN_APPFW_NS_END
