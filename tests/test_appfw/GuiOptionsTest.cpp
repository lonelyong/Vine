// The GUI front end's command line, parsed once: `--open <type-id>` and the positional file arguments.
//
// One grammar owns it (appfw-app-hosts.md 2.18), which is why the shell no longer scans argv itself and a product
// asks the same function for the files it was launched with. The cases drive the pure overload: no application, no
// Qt command line to fake.

#include <gtest/gtest.h>

#include <filesystem>
#include <initializer_list>
#include <span>
#include <string>
#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/gui/GuiOptions.hpp>

namespace
{

/**
 * @brief Returns the tokens of one case as framework strings.
 *
 * @param values Tokens after the program name.
 * @return The same tokens, in order.
 */
std::vector<vn::String> tokens(std::initializer_list<const char8_t*> values)
{
    std::vector<vn::String> result;
    result.reserve(values.size());
    for (const char8_t* value : values) {
        result.emplace_back(value);
    }
    return result;
}

/**
 * @brief Parses one case through the pure overload.
 *
 * @param values Tokens after the program name.
 * @return What the invocation asks for.
 */
vn::appfw::gui::GuiInvocation parse(std::initializer_list<const char8_t*> values)
{
    const std::vector<vn::String> arguments = tokens(values);
    return vn::appfw::gui::parseGuiInvocation(std::span<const vn::String>(arguments));
}

/**
 * @brief Builds the expected path from UTF-8 text, the spelling the parser produces.
 *
 * @param text Path text.
 * @return The path.
 */
std::filesystem::path pathOf(const char8_t* text)
{
    return std::filesystem::path(std::u8string(text));
}

} // namespace

TEST(GuiOptionsTest, TheOpenValueNamesATypeAndIsNotAFile)
{
    const vn::appfw::gui::GuiInvocation invocation = parse({ u8"--open", u8"model", u8"scene.stl" });

    EXPECT_EQ(invocation.open_type_id, u8"model");
    ASSERT_EQ(invocation.files.size(), 1u);
    EXPECT_EQ(invocation.files[0], pathOf(u8"scene.stl")) << "the type id is an option value, never a path";
}

TEST(GuiOptionsTest, FilesKeepTheirCommandLineOrder)
{
    const vn::appfw::gui::GuiInvocation invocation = parse({ u8"b.obj", u8"a.stl" });

    ASSERT_EQ(invocation.files.size(), 2u);
    EXPECT_EQ(invocation.files[0], pathOf(u8"b.obj"));
    EXPECT_EQ(invocation.files[1], pathOf(u8"a.stl")) << "the order decides which document ends up current";
}

TEST(GuiOptionsTest, EverythingAfterTheDoubleDashIsAFile)
{
    const vn::appfw::gui::GuiInvocation invocation = parse({ u8"--", u8"--open", u8"-x.stl" });

    EXPECT_TRUE(invocation.open_type_id.empty()) << "-- after the double dash is an ordinary path, not the flag";
    ASSERT_EQ(invocation.files.size(), 2u);
    EXPECT_EQ(invocation.files[0], pathOf(u8"--open"));
    EXPECT_EQ(invocation.files[1], pathOf(u8"-x.stl"));
}

TEST(GuiOptionsTest, AnUnknownOptionIsNotAFile)
{
    const vn::appfw::gui::GuiInvocation invocation = parse({ u8"-q", u8"scene.stl" });

    ASSERT_EQ(invocation.files.size(), 1u);
    EXPECT_EQ(invocation.files[0], pathOf(u8"scene.stl"));
}

TEST(GuiOptionsTest, AnOpenFlagWithoutAValueNamesNoTypeAndNoFile)
{
    const vn::appfw::gui::GuiInvocation invocation = parse({ u8"--open" });

    EXPECT_TRUE(invocation.open_type_id.empty());
    EXPECT_TRUE(invocation.files.empty()) << "a missing value is a malformed invocation, not a path";
}

TEST(GuiOptionsTest, ANonAsciiPathSurvivesTheUtf8RoundTrip)
{
    const vn::appfw::gui::GuiInvocation invocation = parse({ u8"模型.stl" });

    ASSERT_EQ(invocation.files.size(), 1u);
    EXPECT_EQ(invocation.files[0].u8string(), std::u8string(u8"模型.stl"));
}
