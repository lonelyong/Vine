#include <gtest/gtest.h>

#include <vine/String.hpp>

#include <vine/appfw/PluginManager.hpp>

namespace
{

using vn::String;
using vn::appfw::PluginDomain;
using vn::appfw::PluginScope;
using vn::appfw::PluginState;

} // namespace

// The plugin model names its own facts, so the plugin listing and any other surface that names an origin read one
// vocabulary: a state, a domain and a scope each have exactly one machine spelling, independent of the UI language.
TEST(PluginVocabularyTest, APluginFactHasOneMachineName)
{
    EXPECT_EQ(vn::appfw::pluginStateName(PluginState::Loaded), String(u8"loaded"));
    EXPECT_EQ(vn::appfw::pluginStateName(PluginState::DisabledByUser), String(u8"disabled-by-user"));
    EXPECT_EQ(vn::appfw::pluginStateName(PluginState::BlockedByDependency), String(u8"blocked-by-dependency"));

    EXPECT_EQ(vn::appfw::pluginDomainName(PluginDomain::Shared), String(u8"shared"));
    EXPECT_EQ(vn::appfw::pluginDomainName(PluginDomain::Product), String(u8"product"));

    EXPECT_EQ(vn::appfw::pluginScopeName(PluginScope::BuiltIn), String(u8"builtin"))
        << "the shipped spelling; renaming it is a schema change, not a typo fix";
    EXPECT_EQ(vn::appfw::pluginScopeName(PluginScope::User), String(u8"user"));
    EXPECT_EQ(vn::appfw::pluginScopeName(PluginScope::AllUsers), String(u8"all-users"));
}
