#include <vine/appfw/CommandArguments.hpp>

#include <string>
#include <utility>

#include <vine/Format.hpp>

#include "CommandLineToken.hpp"

VN_APPFW_NS_BEGIN

std::vector<String> tokenizeCommandLine(const String& line)
{
    std::vector<String> tokens;
    String              token;
    bool                token_started = false;
    bool                in_quotes     = false;

    const char8_t*    data = line.data();
    const std::size_t size = line.size();

    for (std::size_t i = 0; i < size; ++i) {
        const char8_t ch = data[i];

        if (ch == u8'\\') {
            // A run of backslashes is an escape only directly before a quote, and then by
            // parity: 2n backslashes plus a quote mean n backslashes and a quote that toggles
            // quoting, while 2n+1 mean n backslashes and a literal quote. Anywhere else the
            // backslashes are ordinary characters, so `C:\dir\file` survives unchanged.
            std::size_t backslashes = 0;
            while (i + backslashes < size && data[i + backslashes] == u8'\\') {
                ++backslashes;
            }

            const bool followed_by_quote = i + backslashes < size && data[i + backslashes] == u8'"';
            if (!followed_by_quote) {
                token.append(backslashes, u8'\\');
                token_started = true;
                i += backslashes - 1;
                continue;
            }

            token.append(backslashes / 2, u8'\\');
            token_started = true;
            if (backslashes % 2 != 0) {
                token.push_back(u8'"');
            }
            else {
                in_quotes = !in_quotes;
            }
            // The loop's ++i steps over the quote the run escaped or toggled.
            i += backslashes;
            continue;
        }

        if (ch == u8'"') {
            in_quotes     = !in_quotes;
            token_started = true; // "" is an empty token, not the absence of one.
            continue;
        }

        if (!in_quotes && detail::isTokenSeparator(ch)) {
            if (token_started) {
                tokens.push_back(std::move(token));
                token         = String{};
                token_started = false;
            }
            continue;
        }

        token.push_back(ch);
        token_started = true;
    }

    if (token_started) {
        tokens.push_back(std::move(token));
    }
    return tokens;
}

CommandLineSplitResult splitCommandLine(const String& line)
{
    // The bound is read BEFORE the split (C14): the order is the rule, not the comparison, and this is the one place
    // it is expressed - for the dispatch entry and for the hosts that ask what the same line declares.
    if (line.size() > kMaxCommandLineLength) {
        CommandLineSplitResult over_long;
        over_long.status = CommandLineSplitStatus::TooLong;
        return over_long;
    }

    CommandLineSplitResult split;
    split.tokens = tokenizeCommandLine(line);
    if (!split.tokens.empty()) {
        split.status = CommandLineSplitStatus::Split;
    }
    return split;
}

CommandValue::CommandValue(String value)
  : value_(std::move(value))
{}

CommandValue::CommandValue(const char8_t* value)
  : value_(String(value))
{}

CommandValue::CommandValue(int value)
  : value_(value)
{}

CommandValue::CommandValue(double value)
  : value_(value)
{}

CommandValue::CommandValue(math::Point3d value)
  : value_(value)
{}

CommandValue::CommandValue(std::vector<CommandValue> items)
  : value_(std::move(items))
{}

CommandValue::Kind CommandValue::kind() const noexcept
{
    // The indices are the variant's alternative order; keep them in step with value_.
    switch (value_.index()) {
    case 1: return Kind::String;
    case 2: return Kind::Integer;
    case 3: return Kind::Double;
    case 4: return Kind::Point3d;
    case 5: return Kind::List;
    default: return Kind::None;
    }
}

bool CommandValue::isNull() const noexcept
{
    return std::holds_alternative<std::monostate>(value_);
}

const String* CommandValue::stringValue() const noexcept
{
    return std::get_if<String>(&value_);
}

const int* CommandValue::integerValue() const noexcept
{
    return std::get_if<int>(&value_);
}

const double* CommandValue::doubleValue() const noexcept
{
    return std::get_if<double>(&value_);
}

const math::Point3d* CommandValue::pointValue() const noexcept
{
    return std::get_if<math::Point3d>(&value_);
}

const std::vector<CommandValue>* CommandValue::listValue() const noexcept
{
    return std::get_if<std::vector<CommandValue>>(&value_);
}

String CommandValue::toString() const
{
    if (const String* text = std::get_if<String>(&value_)) {
        return *text;
    }
    if (const int* number = std::get_if<int>(&value_)) {
        return String::fromUtf8(std::to_string(*number));
    }
    if (const double* number = std::get_if<double>(&value_)) {
        // The shortest round-trip spelling: parsing this text yields the same double.
        return vn::format(u8"{}", *number);
    }
    if (const math::Point3d* point = std::get_if<math::Point3d>(&value_)) {
        return vn::format(u8"{},{},{}", point->x, point->y, point->z);
    }
    return {};
}

CommandArguments::CommandArguments(std::vector<String> tokens)
  : tokens_(std::move(tokens))
{}

CommandArguments::CommandArguments(std::vector<String> tokens, std::vector<std::pair<String, CommandValue>> values, String set_name)
  : tokens_(std::move(tokens))
  , values_(std::move(values))
  , set_name_(std::move(set_name))
{}

CommandArguments CommandArguments::fromValues(std::initializer_list<std::pair<String, CommandValue>> values)
{
    // A typed proposal names no spelling: it carries values only, and dispatch decides the set.
    return CommandArguments({}, std::vector<std::pair<String, CommandValue>>(values), String{});
}

CommandArguments CommandArguments::fromValues(std::vector<std::pair<String, CommandValue>> values)
{
    // The run-time shape of the same call: still no spelling, still values only (`G1`).
    return CommandArguments({}, std::move(values), String{});
}

std::span<const String> CommandArguments::tokens() const noexcept
{
    return tokens_;
}

std::span<const std::pair<String, CommandValue>> CommandArguments::values() const noexcept
{
    return values_;
}

const String& CommandArguments::setName() const noexcept
{
    return set_name_;
}

std::size_t CommandArguments::size() const noexcept
{
    return tokens_.size();
}

bool CommandArguments::empty() const noexcept
{
    return tokens_.empty();
}

const String& CommandArguments::operator[](std::size_t index) const
{
    return tokens_[index];
}

String CommandArguments::toString() const
{
    String text;
    for (std::size_t i = 0; i < tokens_.size(); ++i) {
        if (i != 0) {
            text.push_back(u8' ');
        }
        text.append(detail::quotedToken(tokens_[i]));
    }
    return text;
}

VN_APPFW_NS_END
