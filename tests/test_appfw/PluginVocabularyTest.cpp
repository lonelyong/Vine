#include <gtest/gtest.h>

#include <memory>
#include <type_traits>

#include <QStandardPaths>

#include <vine/Object.hpp>
#include <vine/String.hpp>

#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/Plugin.hpp>
#include <vine/appfw/PluginManager.hpp>

namespace
{

using vn::String;
using vn::appfw::PluginDomain;
using vn::appfw::PluginScope;
using vn::appfw::PluginState;

static_assert(!std::is_base_of_v<vn::Object, vn::appfw::Plugin>,
              "Plugin is a plain polymorphic base, not a vn::Object: nothing queries a plugin's runtime type");

/**
 * @brief Puts the process-wide product id back when a case leaves by any path.
 */
struct ProductIdRestore {
    String saved = vn::appfw::PluginManager::productId();
    ~ProductIdRestore() { vn::appfw::PluginManager::setProductId(saved); }
};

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

// One process-wide fact, one home: the plugin manager owns the product id, and Application::productId() answers that
// same value instead of a copy that a later setProductId() could leave behind.
TEST(PluginVocabularyTest, TheApplicationAndThePluginManagerAnswerOneProductId)
{
    QStandardPaths::setTestModeEnabled(true);
    const ProductIdRestore restore;

    static char  arg0[] = "test_appfw";
    static char* argv[] = { arg0, nullptr };

    vn::appfw::AppConfig config;
    config.name               = u8"test_appfw";
    config.config_persistence = vn::appfw::ConfigPersistence::None;
    config.plugins.load       = false;
    config.product_id         = u8"vntest";

    auto app = std::make_unique<vn::appfw::Application>(config, 1, argv);
    ASSERT_NE(app, nullptr);
    EXPECT_EQ(app->productId(), String(u8"vntest"));
    EXPECT_EQ(app->productId(), vn::appfw::PluginManager::productId());

    // A later set (an embedder, a test scope) is the fact both answers report; there is no second copy to go stale.
    vn::appfw::PluginManager::setProductId(u8"meshstudio");
    EXPECT_EQ(app->productId(), String(u8"meshstudio"));
    EXPECT_EQ(app->productId(), vn::appfw::PluginManager::productId());
}
