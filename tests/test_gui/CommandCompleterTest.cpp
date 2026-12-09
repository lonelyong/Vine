// CommandCompleterTest.cpp
//
// Parameter completion reads the same declaration dispatch validates against: the options of the
// selected parameter set from the second word on, a Choice's spellings at its value position, and
// filesystem paths for File and Directory parameters.

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <QTemporaryDir>

#include "gui/CommandCompleter.hpp"

namespace
{

using vn::String;
using vn::appfw::CommandParameter;
using vn::appfw::CommandParameterKind;
using vn::appfw::CommandParameterSet;
using vn::appfw::CommandValue;
using vn::appfw::gui::CommandCompleter;
using vn::appfw::gui::ConsoleCommandEntry;
using vn::appfw::gui::ConsoleWordCompletion;

/**
 * @brief The declaration the cases complete against: a default `size` set with a positional number and a positional Choice, a short-named Choice, a File
 *   and a Directory parameter, plus a `corners` set with positional points.
 */
ConsoleCommandEntry boxEntry()
{
    ConsoleCommandEntry entry;
    entry.name           = u8"box";
    entry.description    = u8"Box";
    entry.parameter_sets = {
        CommandParameterSet{ .name       = u8"size",
                             .is_default = true,
                             .parameters = {
                                 CommandParameter{ .name = u8"length", .kind = CommandParameterKind::Double, .position = 0, .required = true },
                                 CommandParameter{ .name     = u8"mode",
                                                   .kind     = CommandParameterKind::Choice,
                                                   .position = 1,
                                                   .choices  = { u8"fast", u8"exact" } },
                                 CommandParameter{ .name         = u8"unit",
                                                   .short_name   = u8'u',
                                                   .kind         = CommandParameterKind::Choice,
                                                   .default_value = CommandValue(u8"mm"),
                                                   .choices       = { u8"mm", u8"cm" } },
                                 CommandParameter{ .name = u8"mesh", .kind = CommandParameterKind::File },
                                 CommandParameter{ .name = u8"dir", .kind = CommandParameterKind::Directory },
                             } },
        CommandParameterSet{ .name        = u8"corners",
                             .description = u8"by two corners",
                             .parameters  = {
                                 CommandParameter{ .name = u8"first", .kind = CommandParameterKind::Point3d, .position = 0, .required = true },
                                 CommandParameter{ .name = u8"second", .kind = CommandParameterKind::Point3d, .position = 1, .required = true },
                             } },
    };
    return entry;
}

/**
 * @brief Whether the completion holds a suggestion whose text equals `text`.
 */
bool hasSuggestion(const ConsoleWordCompletion& completion, const String& text)
{
    return std::ranges::any_of(completion.suggestions, [&text](const auto& suggestion) { return suggestion.text == text; });
}

/**
 * @brief Runs one completion over an entry set holding boxEntry().
 */
ConsoleWordCompletion completeBox(const char8_t* line)
{
    CommandCompleter completer;
    completer.setEntries({ boxEntry() });
    return completer.completeWord(String(line));
}

} // namespace

TEST(CommandCompleterTest, TheFirstWordCompletesCommandNamesAndAliases)
{
    CommandCompleter   completer;
    ConsoleCommandEntry entry = boxEntry();
    entry.aliases             = { u8"cube" };
    completer.setEntries({ entry });

    ASSERT_EQ(completer.completeCommand(u8"bo").size(), 1u);
    ASSERT_EQ(completer.completeCommand(u8"CU").size(), 1u) << "别名与名字一样参与前缀匹配";
    EXPECT_TRUE(completer.completeCommand(u8"zz").empty());
}

TEST(CommandCompleterTest, OffersTheDefaultSetsOptionsFromTheSecondWordOn)
{
    const ConsoleWordCompletion completion = completeBox(u8"box ");
    EXPECT_EQ(completion.replace_begin, 4u);

    EXPECT_TRUE(hasSuggestion(completion, u8"--length"));
    EXPECT_TRUE(hasSuggestion(completion, u8"--unit"));
    EXPECT_TRUE(hasSuggestion(completion, u8"-u"));
    EXPECT_TRUE(hasSuggestion(completion, u8"--mesh"));
    EXPECT_TRUE(hasSuggestion(completion, u8"--dir"));
    EXPECT_TRUE(hasSuggestion(completion, u8"--help"));
    EXPECT_FALSE(hasSuggestion(completion, u8"--first")) << "第二个参数集的参数不属于默认集";
}

TEST(CommandCompleterTest, FiltersOptionsAndSkipsWhatTheLineAlreadyNames)
{
    const ConsoleWordCompletion prefix = completeBox(u8"box --un");
    ASSERT_EQ(prefix.suggestions.size(), 1u);
    EXPECT_TRUE(hasSuggestion(prefix, u8"--unit"));

    const ConsoleWordCompletion named = completeBox(u8"box --length 10 --");
    EXPECT_FALSE(hasSuggestion(named, u8"--length")) << "已经给出的参数不再重复建议";
    EXPECT_TRUE(hasSuggestion(named, u8"--unit"));
}

TEST(CommandCompleterTest, APositionalWordAlsoProvidesItsParameter)
{
    const ConsoleWordCompletion completion = completeBox(u8"box 10 --");

    EXPECT_FALSE(hasSuggestion(completion, u8"--length")) << "位置值 10 已经填了 length，再建议 --length 会被解析器拒绝为重复参数";
    EXPECT_TRUE(hasSuggestion(completion, u8"--unit"));
}

TEST(CommandCompleterTest, AfterTheTerminatorTheNextWordCompletesThePositionalValue)
{
    const ConsoleWordCompletion completion = completeBox(u8"box 10 -- e");

    EXPECT_TRUE(hasSuggestion(completion, u8"exact")) << "-- 之后的下一个词是位置值 mode";
    EXPECT_FALSE(hasSuggestion(completion, u8"--mode")) << "-- 之后的词不会再被读成选项";
    EXPECT_FALSE(hasSuggestion(completion, u8"--unit"));
}

TEST(CommandCompleterTest, OffersChoiceValuesAtTheirValuePosition)
{
    const ConsoleWordCompletion all = completeBox(u8"box --unit ");
    ASSERT_EQ(all.suggestions.size(), 2u) << "值位置只给值，不给选项";
    EXPECT_TRUE(hasSuggestion(all, u8"mm"));
    EXPECT_TRUE(hasSuggestion(all, u8"cm"));

    const ConsoleWordCompletion filtered = completeBox(u8"box -u c");
    ASSERT_EQ(filtered.suggestions.size(), 1u);
    EXPECT_TRUE(hasSuggestion(filtered, u8"cm"));
}

TEST(CommandCompleterTest, TheNamedSetSelectsItsOwnParameters)
{
    const ConsoleWordCompletion completion = completeBox(u8"box corners ");
    EXPECT_TRUE(hasSuggestion(completion, u8"--first"));
    EXPECT_TRUE(hasSuggestion(completion, u8"--second"));
    EXPECT_FALSE(hasSuggestion(completion, u8"--length"));
}

TEST(CommandCompleterTest, SeveralSetsWithoutADefaultCompleteTheirNames)
{
    ConsoleCommandEntry entry           = boxEntry();
    entry.parameter_sets[0].is_default = false;

    CommandCompleter completer;
    completer.setEntries({ entry });

    const ConsoleWordCompletion completion = completer.completeWord(String(u8"box "));
    EXPECT_TRUE(hasSuggestion(completion, u8"size"));
    EXPECT_TRUE(hasSuggestion(completion, u8"corners"));
}

// With a default set present, another spelling is still an accepted first argument word: completion must offer it,
// and must not offer the default set's own name (already selected; naming it changes nothing).
TEST(CommandCompleterTest, TheFirstArgumentWordAlsoCompletesTheOtherSpellings)
{
    const ConsoleWordCompletion first = completeBox(u8"box ");
    EXPECT_TRUE(hasSuggestion(first, u8"corners"));
    EXPECT_FALSE(hasSuggestion(first, u8"size")) << "the default set is already selected; naming it changes nothing";

    const ConsoleWordCompletion filtered = completeBox(u8"box cor");
    ASSERT_EQ(filtered.suggestions.size(), 1u);
    EXPECT_EQ(filtered.suggestions.front().text, u8"corners");
    EXPECT_EQ(filtered.suggestions.front().description, u8"by two corners") << "a set's description is the popup text";

    const ConsoleWordCompletion after_value = completeBox(u8"box 10 ");
    EXPECT_FALSE(hasSuggestion(after_value, u8"corners")) << "the discriminant is only the first argument word";
}

TEST(CommandCompleterTest, CompletesFileAndDirectoryPathsAndQuotesWhatNeedsQuotes)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const std::filesystem::path root(directory.path().toStdString());
    {
        std::ofstream(root / "alpha.stl") << "x";
        std::ofstream(root / "beta.obj") << "x";
        std::ofstream(root / "with space.stl") << "x";
    }
    std::filesystem::create_directory(root / "sub");

    CommandCompleter completer;
    completer.setEntries({ boxEntry() });

    // A file prefix lists the entries that continue it.
    const ConsoleWordCompletion files =
        completer.completeWord(String(u8"box --mesh ") + String(std::filesystem::path(root / "a").u8string()));
    ASSERT_TRUE(hasSuggestion(files, String(std::filesystem::path(root / "alpha.stl").u8string())));
    EXPECT_FALSE(hasSuggestion(files, String(std::filesystem::path(root / "beta.obj").u8string())));

    // A directory parameter lists directories only, with a trailing separator so the next word descends.
    const ConsoleWordCompletion directories =
        completer.completeWord(String(u8"box --dir ") + String(std::filesystem::path(root / "s").u8string()));
    ASSERT_EQ(directories.suggestions.size(), 1u);
    String expected_directory = String(std::filesystem::path(root / "sub").u8string());
    expected_directory.push_back(static_cast<char8_t>(std::filesystem::path::preferred_separator));
    EXPECT_TRUE(hasSuggestion(directories, expected_directory));

    // A name holding a separator is inserted quoted, or the tokeniser would split it.
    const ConsoleWordCompletion spaced =
        completer.completeWord(String(u8"box --mesh ") + String(std::filesystem::path(root / "w").u8string()));
    ASSERT_EQ(spaced.suggestions.size(), 1u);
    EXPECT_EQ(spaced.suggestions[0].text,
              String(u8"\"") + String(std::filesystem::path(root / "with space.stl").u8string()) + u8"\"");
}
