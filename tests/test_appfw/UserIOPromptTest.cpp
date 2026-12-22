// UserIOPromptTest.cpp
//
// The BASE collector, one answer at a time: UserIO::readInputAsync()'s item-by-item behaviour - the console host's
// half of the one collection seam. A scripted subclass is the whole fixture: the base reaches only the single-item
// reads, so no Application and no terminal are involved, and the prompts it would have shown are recorded instead.

#include <gtest/gtest.h>

#include <cstddef>
#include <deque>
#include <filesystem>
#include <optional>
#include <span>
#include <vector>

#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandDeclaration.hpp>
#include <vine/appfw/CommandInputRequest.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/UserIO.hpp>
#include <vine/async/Task.hpp>

namespace
{

using vn::String;
using vn::appfw::CommandArguments;
using vn::appfw::CommandParameter;
using vn::appfw::CommandParameterKind;
using vn::appfw::CommandParameterSet;

/**
 * @brief A UserIO whose single-item reads answer from a script and record the prompt they would have shown.
 *
 * @details
 * - The base collector reaches nothing but these virtuals, so this subclass is the whole seam the console half of
 *   `readInputAsync()` needs: a scripted answer per read, and one recorded prompt per question, which is what lets a
 *   case assert the declaration ORDER without asserting a translated sentence.
 * - A read with no scripted answer answers `std::nullopt`, the same event a cancelled console read produces.
 */
class ScriptedUserIO : public vn::appfw::UserIO {
    VN_OBJECT_META_DECL;

  public:
    std::deque<String>               strings;
    std::deque<int>                  ints;
    std::deque<double>               doubles;
    std::deque<vn::math::Point3d>    points;
    std::deque<std::filesystem::path> files;

    std::vector<String>                        prompts;
    vn::appfw::UserIO::FileReadOptions         last_file_options;

    void putString(const String&) override
    {}

    vn::async::Task<std::optional<String>> askStringAsync(const String& prompt) override
    {
        prompts.push_back(prompt);
        if (strings.empty()) {
            co_return std::nullopt;
        }
        String answer = std::move(strings.front());
        strings.pop_front();
        co_return answer;
    }

    vn::async::Task<std::optional<int>> askIntAsync(const String& prompt) override
    {
        prompts.push_back(prompt);
        if (ints.empty()) {
            co_return std::nullopt;
        }
        const int answer = ints.front();
        ints.pop_front();
        co_return answer;
    }

    vn::async::Task<std::optional<double>> askDoubleAsync(const String& prompt) override
    {
        prompts.push_back(prompt);
        if (doubles.empty()) {
            co_return std::nullopt;
        }
        const double answer = doubles.front();
        doubles.pop_front();
        co_return answer;
    }

    vn::async::Task<std::optional<vn::math::Point3d>> askPoint3dAsync(const String& prompt) override
    {
        prompts.push_back(prompt);
        if (points.empty()) {
            co_return std::nullopt;
        }
        const vn::math::Point3d answer = points.front();
        points.pop_front();
        co_return answer;
    }

    vn::async::Task<std::optional<std::filesystem::path>> askFileAsync(const String& prompt,
                                                                        const vn::appfw::UserIO::FileReadOptions& options) override
    {
        prompts.push_back(prompt);
        last_file_options = options;
        if (files.empty()) {
            co_return std::nullopt;
        }
        std::filesystem::path answer = std::move(files.front());
        files.pop_front();
        co_return answer;
    }

    bool hasPendingInput() const override
    {
        return false;
    }

    /**
     * @brief Exposes UserIO::requirementSummary() to a case.
     *
     * @param extensions Accepted extensions, as the base takes them.
     * @param multiple   Whether several paths may be given in one answer.
     * @return The requirement summary.
     */
    static String requirementSummary(const std::vector<String>& extensions, bool multiple)
    {
        return vn::appfw::UserIO::requirementSummary(extensions, multiple);
    }

    /**
     * @brief Exposes UserIO::promptWithRequirements() to a case.
     *
     * @param prompt  Prompt text as the caller wrote it.
     * @param summary Requirement summary from requirementSummary().
     * @return The prompt to show.
     */
    static String promptWithRequirements(const String& prompt, const String& summary)
    {
        return vn::appfw::UserIO::promptWithRequirements(prompt, summary);
    }
};

VN_OBJECT_META_IMPL(ScriptedUserIO, vn::appfw::UserIO)

/**
 * @brief A host that predates the request overload: it overrides only the three-parameter seam.
 *
 * @details
 * - This is the compatibility promise of 2.21 in executable form: a host compiled against the older header keeps
 *   answering, because the request form forwards to the seam that host already implemented.
 */
class OlderSeamUserIO : public vn::appfw::UserIO {
    VN_OBJECT_META_DECL;

  public:
    // The override below HIDES every other readInputAsync() overload for callers holding this type; the dispatcher
    // calls through UserIO*, so virtual dispatch is unaffected, and this declaration keeps the derived spelling whole.
    using vn::appfw::UserIO::readInputAsync;

    String      seen_command;
    String      seen_title;
    std::size_t seen_sets{ 0 };

    void putString(const String&) override
    {}

    vn::async::Task<std::optional<String>> askStringAsync(const String&) override
    {
        co_return std::nullopt;
    }

    vn::async::Task<std::optional<int>> askIntAsync(const String&) override
    {
        co_return std::nullopt;
    }

    vn::async::Task<std::optional<double>> askDoubleAsync(const String&) override
    {
        co_return std::nullopt;
    }

    vn::async::Task<std::optional<vn::math::Point3d>> askPoint3dAsync(const String&) override
    {
        co_return std::nullopt;
    }

    bool hasPendingInput() const override
    {
        return false;
    }

    vn::async::Task<std::optional<CommandArguments>> readInputAsync(const String& command, const String& title,
                                                                    std::span<const CommandParameterSet> sets) override
    {
        seen_command = command;
        seen_title   = title;
        seen_sets    = sets.size();
        co_return CommandArguments(std::vector<String>{ String(u8"--alpha"), String(u8"canned") });
    }
};

VN_OBJECT_META_IMPL(OlderSeamUserIO, vn::appfw::UserIO)

/**
 * @brief One declared parameter with every other field defaulted.
 *
 * @param name     Parameter name.
 * @param kind     Value kind.
 * @param required Whether a call must provide it.
 * @return The parameter.
 */
CommandParameter parameter(const char8_t* name, CommandParameterKind kind, bool required = true)
{
    CommandParameter declared;
    declared.name     = String(name);
    declared.kind     = kind;
    declared.required = required;
    return declared;
}

/**
 * @brief Asserts the answer's tokens, one by one, so a failure names the position that differs.
 *
 * @param answer   The collection's answer; must have a value.
 * @param expected Tokens the answer must carry, in order.
 */
void expectTokens(const CommandArguments& answer, const std::vector<String>& expected)
{
    ASSERT_EQ(answer.tokens().size(), expected.size()) << "answer was: " << answer.toString().as_std_str();
    for (std::size_t index = 0; index < expected.size(); ++index) {
        EXPECT_EQ(answer.tokens()[index], expected[index]) << "token " << index << " of: " << answer.toString().as_std_str();
    }
}

/**
 * @brief Pins the console half of the one collector: declaration order, name fallback, kind routing and spellings.
 */
TEST(UserIOPromptTest, TheBaseCollectorPromptsInDeclarationOrder)
{
    ScriptedUserIO io;
    io.strings = { String(u8"first") };
    io.ints    = { 3 };
    io.doubles = { 0.5 };

    CommandParameterSet set;
    set.is_default = true;
    set.parameters = {
        parameter(u8"alpha", CommandParameterKind::String),
        parameter(u8"count", CommandParameterKind::Integer),
        parameter(u8"ratio", CommandParameterKind::Double),
    };
    const std::vector<CommandParameterSet> sets{ set };

    const auto answer = io.readInputAsync(u8"probe", u8"Probe", sets).result();
    ASSERT_TRUE(answer.has_value());

    ASSERT_EQ(io.prompts.size(), 3u) << "one prompt per parameter";
    EXPECT_EQ(io.prompts[0], String(u8"--alpha: ")) << "declaration order; an empty description falls back to the name";
    EXPECT_EQ(io.prompts[1], String(u8"--count: "));
    EXPECT_EQ(io.prompts[2], String(u8"--ratio: "));

    expectTokens(*answer, { String(u8"--alpha"), String(u8"first"), String(u8"--count"), String(u8"3"), String(u8"--ratio"),
                            String(u8"0.5") });
}

/**
 * @brief Pins a Source parameter's prompt: it goes through askSourceAsync() and the canonical text is the value.
 */
TEST(UserIOPromptTest, ASourceParameterPromptsThroughAskSourceAsync)
{
    ScriptedUserIO              io;
    const std::filesystem::path path(u8"/data/cube.stl");
    io.files = { path };

    CommandParameter source = parameter(u8"input", CommandParameterKind::Source);
    source.extensions       = { String(u8"stl") };
    source.require_existing = false;

    CommandParameterSet set;
    set.is_default = true;
    set.parameters = { source };

    const auto answer = io.readInputAsync(u8"probe", u8"Probe", std::vector<CommandParameterSet>{ set }).result();
    ASSERT_TRUE(answer.has_value());

    const String canonical = vn::appfw::sourceText(vn::appfw::fileSource(path));
    expectTokens(*answer, { String(u8"--input"), canonical });
    ASSERT_EQ(io.prompts.size(), 1u);
    EXPECT_EQ(io.prompts[0], String(u8"--input: "));
    ASSERT_EQ(io.last_file_options.extensions.size(), 1u);
    EXPECT_EQ(io.last_file_options.extensions.front(), String(u8"stl"));
    EXPECT_FALSE(io.last_file_options.require_existing) << "the picker options travel with the source read";
}

/**
 * @brief Pins the set spelling in the answer: the default set is silent, a chosen named set names itself.
 */
TEST(UserIOPromptTest, TheDefaultSetIsPickedAndNotNamedWhileAChosenSetNamesItself)
{
    CommandParameterSet size;
    size.name       = String(u8"size");
    size.is_default = true;
    size.parameters = { parameter(u8"edge", CommandParameterKind::Integer) };

    CommandParameterSet corners;
    corners.name       = String(u8"corners");
    corners.parameters = { parameter(u8"corner", CommandParameterKind::Point3d) };

    {
        ScriptedUserIO io;
        io.ints = { 10 };
        const std::vector<CommandParameterSet> sets{ size, corners };

        const auto answer = io.readInputAsync(u8"probe", u8"Probe", sets).result();
        ASSERT_TRUE(answer.has_value());
        ASSERT_EQ(io.prompts.size(), 1u) << "the default set is chosen without asking which set";
        expectTokens(*answer, { String(u8"--edge"), String(u8"10") });
    }

    {
        // The dispatcher's shape: one set, already chosen by the caller's spelling, and not the default one.
        ScriptedUserIO io;
        vn::math::Point3d corner;
        corner.x = 1.0;
        corner.y = 2.0;
        corner.z = 3.0;
        io.points = { corner };
        const std::vector<CommandParameterSet> sets{ corners };

        const auto answer = io.readInputAsync(u8"probe", u8"Probe", sets).result();
        ASSERT_TRUE(answer.has_value());
        expectTokens(*answer, { String(u8"corners"), String(u8"--corner"), String(u8"1,2,3") });
    }
}

/**
 * @brief Pins that an unknown set spelling cancels instead of falling back silently.
 */
TEST(UserIOPromptTest, AnUnknownSetSpellingCancelsTheWholeCollection)
{
    CommandParameterSet size;
    size.name       = String(u8"size");
    size.parameters = { parameter(u8"edge", CommandParameterKind::Integer) };

    CommandParameterSet corners;
    corners.name       = String(u8"corners");
    corners.parameters = { parameter(u8"corner", CommandParameterKind::Point3d) };

    ScriptedUserIO io;
    io.strings = { String(u8"bogus") };
    const std::vector<CommandParameterSet> sets{ size, corners };

    const auto answer = io.readInputAsync(u8"probe", u8"Probe", sets).result();
    EXPECT_FALSE(answer.has_value()) << "an unknown spelling is a cancelled read, never a silent fallback";
    EXPECT_EQ(io.prompts.size(), 1u) << "no parameter is asked once the spelling is refused";
}

/**
 * @brief Pins that a blank optional text keeps its "absent" meaning instead of becoming an empty value.
 */
TEST(UserIOPromptTest, ABlankOptionalTextIsSentAsAbsent)
{
    ScriptedUserIO io;
    io.strings = { String(u8"") };
    io.ints    = { 2 };

    CommandParameterSet set;
    set.is_default = true;
    set.parameters = {
        parameter(u8"note", CommandParameterKind::String, /*required=*/false),
        parameter(u8"count", CommandParameterKind::Integer),
    };
    const std::vector<CommandParameterSet> sets{ set };

    const auto answer = io.readInputAsync(u8"probe", u8"Probe", sets).result();
    ASSERT_TRUE(answer.has_value());
    expectTokens(*answer, { String(u8"--count"), String(u8"2") });
}

/**
 * @brief Pins that one cancelled prompt cancels the whole collection - a partial call is never sent.
 */
TEST(UserIOPromptTest, ACancelledPromptCancelsTheWholeCollection)
{
    ScriptedUserIO io;
    io.strings = { String(u8"first") }; // the second read has no scripted answer

    CommandParameterSet set;
    set.is_default = true;
    set.parameters = {
        parameter(u8"alpha", CommandParameterKind::String),
        parameter(u8"count", CommandParameterKind::Integer),
    };
    const std::vector<CommandParameterSet> sets{ set };

    const auto answer = io.readInputAsync(u8"probe", u8"Probe", sets).result();
    EXPECT_FALSE(answer.has_value());
    EXPECT_EQ(io.prompts.size(), 2u) << "the collection stops at the prompt that was cancelled";
}

/**
 * @brief Pins the request overload's compatibility promise: a host that overrides only the older seam still answers.
 */
TEST(UserIOPromptTest, ARequestIsAnsweredThroughTheOlderSeam)
{
    OlderSeamUserIO io;

    CommandParameterSet set;
    set.is_default = true;
    set.parameters = { parameter(u8"alpha", CommandParameterKind::String) };
    const std::vector<CommandParameterSet> sets{ set };

    vn::appfw::CommandInputRequest request;
    request.command = String(u8"probe");
    request.title   = String(u8"Probe");
    request.sets    = sets;

    const auto answer = io.readInputAsync(request).result();
    ASSERT_TRUE(answer.has_value());
    expectTokens(*answer, { String(u8"--alpha"), String(u8"canned") });
    EXPECT_EQ(io.seen_command, String(u8"probe"));
    EXPECT_EQ(io.seen_title, String(u8"Probe"));
    EXPECT_EQ(io.seen_sets, 1u) << "the request reached the seam with its declaration";
}

/**
 * @brief Pins the requirement summary's SOURCE-language spelling: no catalog, no inherited Chinese punctuation.
 *
 * @details
 * - The wrapper and the list separator are translatable format strings, not hardcoded full-width punctuation: an
 *   English UI gets the ASCII source text, and `appfw_zh_CN.ts` supplies "（%1）" / "（%1，%2）" for Chinese.
 * - The case constructs no Application and installs no catalog, which is the source-language state every headless
 *   tool and test starts in.
 */
TEST(UserIOPromptTest, TheRequirementSummaryUsesTheSourceLanguagePunctuation)
{
    EXPECT_EQ(ScriptedUserIO::requirementSummary({ String(u8"stl"), String(u8"*.obj") }, false),
              String(u8"(.stl .obj)"));
    EXPECT_EQ(ScriptedUserIO::requirementSummary({}, true), String(u8"(Separate several with ;)"));
    EXPECT_EQ(ScriptedUserIO::requirementSummary({ String(u8"stl") }, true),
              String(u8"(.stl; Separate several with ;)"));
    EXPECT_EQ(ScriptedUserIO::promptWithRequirements(String(u8"Mesh file: "), String(u8"(.stl)")),
              String(u8"Mesh file(.stl): "));
}

} // namespace
