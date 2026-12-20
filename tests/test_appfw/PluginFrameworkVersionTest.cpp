// 最小框架版本的语法与优先级（SemVer 2.0）的用例。
//
// "框架版本"是 VN_APPFW_VERSION 那条发行版本轴：插件声明下限，宿主拿自己的版本比较。解析器同时被
// VN_DECLARE_PLUGIN 的 static_assert 使用，所以这里钉住的是"什么算一个版本、谁比谁新"。
#include <vine/appfw/Plugin.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <iterator>

namespace
{

using vn::appfw::detail::compareFrameworkVersions;
using vn::appfw::detail::parseFrameworkVersion;

/**
 * @brief 比较两个版本文本：-1 / 0 / 1，解析失败时返回 99（用例不该走到这里）。
 */
int order(const char8_t* lhs, const char8_t* rhs)
{
    const auto left  = parseFrameworkVersion(lhs);
    const auto right = parseFrameworkVersion(rhs);
    if (!left.has_value() || !right.has_value()) {
        return 99;
    }
    const auto result = compareFrameworkVersions(*left, *right);
    return result < 0 ? -1 : (result > 0 ? 1 : 0);
}

} // namespace

/**
 * @brief 合法的版本形态都被接受。
 */
TEST(PluginFrameworkVersionTest, AcceptsTheDeclaredForms)
{
    EXPECT_TRUE(parseFrameworkVersion(u8"0.0.0").has_value());
    EXPECT_TRUE(parseFrameworkVersion(u8"1.2.3").has_value());
    EXPECT_TRUE(parseFrameworkVersion(u8"10.20.30").has_value());
    EXPECT_TRUE(parseFrameworkVersion(u8"1.0.0-rc.1").has_value());
    EXPECT_TRUE(parseFrameworkVersion(u8"1.0.0-alpha-beta.9").has_value());
    EXPECT_TRUE(parseFrameworkVersion(u8"1.0.0-0").has_value());
    EXPECT_TRUE(parseFrameworkVersion(u8"1.0.0+build.5").has_value());
    EXPECT_TRUE(parseFrameworkVersion(u8"1.0.0-rc.1+build.5").has_value());
}

/**
 * @brief 不是版本文本的一律拒绝——包括空串（插件必须声明下限，而不是声明"没有下限"）。
 */
TEST(PluginFrameworkVersionTest, RejectsWhatIsNotAVersion)
{
    for (const char8_t* text : { u8"",
                                 u8"1",
                                 u8"1.2",
                                 u8"1.2.x",
                                 u8"v1.2.3",
                                 u8" 1.2.3",
                                 u8"1.2.3 ",
                                 u8"01.2.3",
                                 u8"1.02.3",
                                 u8"1.2.3-",
                                 u8"1.2.3-.",
                                 u8"1.2.3-a..b",
                                 u8"1.2.3-01",
                                 u8"1.2.3+",
                                 u8"1.2.3+a..b",
                                 u8"1.2.3-rc+",
                                 u8"1.2.3-rc+build+more" }) {
        EXPECT_FALSE(parseFrameworkVersion(text).has_value()) << "不应被当成版本";
    }
}

/**
 * @brief 核心三段按数字比较，而不是按文本。
 */
TEST(PluginFrameworkVersionTest, ComparesTheCoreNumerically)
{
    EXPECT_EQ(order(u8"1.0.0", u8"1.0.0"), 0);
    EXPECT_EQ(order(u8"1.0.0", u8"1.0.1"), -1);
    EXPECT_EQ(order(u8"1.9.0", u8"1.10.0"), -1);
    EXPECT_EQ(order(u8"2.0.0", u8"1.99.99"), 1);
    EXPECT_EQ(order(u8"0.0.1", u8"0.0.0"), 1);
}

/**
 * @brief SemVer 2.0 §11 的完整优先级链：预发布排在发行版之前，数字标识符按数字、字母标识符按文本。
 */
TEST(PluginFrameworkVersionTest, KeepsTheSemverPrecedenceChain)
{
    const char8_t* chain[] = { u8"1.0.0-alpha", u8"1.0.0-alpha.1", u8"1.0.0-alpha.beta", u8"1.0.0-beta",
                               u8"1.0.0-beta.2", u8"1.0.0-beta.11", u8"1.0.0-rc.1", u8"1.0.0" };
    for (std::size_t index = 0; index + 1 < std::size(chain); ++index) {
        EXPECT_EQ(order(chain[index], chain[index + 1]), -1) << "链上的下一项必须更新";
    }
}

/**
 * @brief 构建元数据不参与优先级。
 */
TEST(PluginFrameworkVersionTest, IgnoresBuildMetadata)
{
    EXPECT_EQ(order(u8"1.0.0+build.1", u8"1.0.0+build.2"), 0);
    EXPECT_EQ(order(u8"1.0.0-rc.1+build.1", u8"1.0.0-rc.1"), 0);
}

/**
 * @brief 编译期检查与运行期解析器是同一个答案。
 */
TEST(PluginFrameworkVersionTest, TheCompileTimeCheckMatchesTheParser)
{
    EXPECT_TRUE(vn::appfw::detail::isFrameworkVersion(u8"1.0.0"));
    EXPECT_FALSE(vn::appfw::detail::isFrameworkVersion(u8"1.0"));
}
