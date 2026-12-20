// The product's command policy (AppConfig::commands): an excluded name never reaches the registry, a hidden name stays
// registered and runnable, and neither is the user's disable preference - three facts with three owners.
//
// The cases construct the process' Application with the policy under test, because the policy is a product fact read by
// the one registration funnel (`CommandManager::registerCommand`) rather than a manager setter.

#include <gtest/gtest.h>

#include <memory>
#include <vector>

#include <QStandardPaths>

#include <vine/String.hpp>
#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/async/Task.hpp>

namespace
{

/**
 * @brief A command that only counts its runs, so "did the policy let it run" is one number.
 */
class PolicyProbeCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    vn::String name() const override
    {
        return u8"policy_probe";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext*) override
    {
        ++s_runs;
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }

    /// Number of executions since the case last reset it.
    inline static int s_runs = 0;
};

VN_OBJECT_META_IMPL(PolicyProbeCommand, vn::appfw::Command)

class CommandPolicyTest : public ::testing::Test {
  protected:
    void SetUp() override
    {
        // Redirect the user data/config directories into the Qt test locations: the case must not read or write the
        // developer's real configuration.
        QStandardPaths::setTestModeEnabled(true);
        PolicyProbeCommand::s_runs = 0;
    }

    void TearDown() override
    {
        app.reset();
    }

    /**
     * @brief Builds the process' Application with the product command policy under test.
     *
     * @param policy Product command policy (AppConfig::commands).
     */
    void start(const vn::appfw::CommandPolicy& policy)
    {
        static char  arg0[] = "test_appfw";
        static char* argv[] = { arg0, nullptr };

        vn::appfw::AppConfig config;
        config.name               = u8"test_appfw_command_policy";
        config.config_persistence = vn::appfw::ConfigPersistence::None;
        config.plugins.load       = false;
        config.commands           = policy;

        app = std::make_unique<vn::appfw::Application>(config, 1, argv);
    }

    std::unique_ptr<vn::appfw::Application> app;
};

TEST_F(CommandPolicyTest, AnExcludedCommandIsNotRegistered)
{
    vn::appfw::CommandPolicy policy;
    policy.excluded = { vn::String(u8"policy_probe") };
    start(policy);

    auto* manager = app->commandManager();
    ASSERT_NE(manager, nullptr);

    // The factory must not run: the name is refused before any instance is built.
    int factory_calls = 0;
    EXPECT_FALSE(manager->registerCommand(PolicyProbeCommand::desc(), u8"policy_probe", [&factory_calls] {
        ++factory_calls;
        return std::make_unique<PolicyProbeCommand>();
    }));
    EXPECT_EQ(factory_calls, 0) << "the product excludes the name before the factory runs";
    EXPECT_FALSE(manager->isRegistered(u8"policy_probe"));

    // The name is not registered at all, so a call to it is a malformed call, not a command that ran and failed.
    const vn::appfw::CommandResult result = manager->executeCommandAndWait(u8"policy_probe");
    EXPECT_EQ(result.status(), vn::appfw::CommandStatus::InvalidArguments);
    EXPECT_FALSE(result.message().empty());
    EXPECT_EQ(PolicyProbeCommand::s_runs, 0);
}

TEST_F(CommandPolicyTest, AHiddenCommandStaysRegisteredAndRunnable)
{
    vn::appfw::CommandPolicy policy;
    policy.hidden = { vn::String(u8"policy_probe") };
    start(policy);

    auto* manager = app->commandManager();
    ASSERT_NE(manager, nullptr);
    ASSERT_TRUE(manager->registerCommand<PolicyProbeCommand>(u8"policy_probe"));

    EXPECT_FALSE(app->commandPolicy().isShown(u8"policy_probe"));
    EXPECT_TRUE(manager->isRegistered(u8"policy_probe")) << "hidden is a surface decision, not a removal";

    EXPECT_EQ(manager->executeCommandAndWait(u8"policy_probe").status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(PolicyProbeCommand::s_runs, 1);
}

TEST_F(CommandPolicyTest, AnExcludedNameCannotBecomeAnAlias)
{
    vn::appfw::CommandPolicy policy;
    policy.excluded = { vn::String(u8"policy_probe") };
    start(policy);

    auto* manager = app->commandManager();
    ASSERT_NE(manager, nullptr);

    // No second spelling reaches the name the product does not have: the alias spelling is refused, and so is an alias
    // that names it as its target.
    EXPECT_FALSE(manager->registerAlias(u8"policy_probe", u8"policy_other"));
    EXPECT_FALSE(manager->registerAlias(u8"policy_short", u8"policy_probe"));
    EXPECT_TRUE(manager->unmatchedCommandPolicyNames().empty()) << "both refusals applied the policy name";

    EXPECT_EQ(manager->executeCommandAndWait(u8"policy_probe").status(), vn::appfw::CommandStatus::InvalidArguments)
        << "the excluded name stays unknown to every entry";
    EXPECT_EQ(PolicyProbeCommand::s_runs, 0);
}

TEST_F(CommandPolicyTest, APolicyNameThatMatchesNothingIsReported)
{
    vn::appfw::CommandPolicy policy;
    policy.excluded = { vn::String(u8"policy_probe"), vn::String(u8"policy_typo") };
    policy.hidden   = { vn::String(u8"policy_hidden_typo") };
    start(policy);

    auto* manager = app->commandManager();
    ASSERT_NE(manager, nullptr);

    // Nothing has been offered yet: every name is unmatched, `excluded` first.
    const std::vector<vn::String> before = manager->unmatchedCommandPolicyNames();
    ASSERT_EQ(before.size(), 3u);
    EXPECT_EQ(before[0], vn::String(u8"policy_probe"));
    EXPECT_EQ(before[1], vn::String(u8"policy_typo"));
    EXPECT_EQ(before[2], vn::String(u8"policy_hidden_typo"));

    // The exclusion is applied by the refusal, the hidden name by a registration; the typo is what remains.
    EXPECT_FALSE(manager->registerCommand<PolicyProbeCommand>(u8"policy_probe"));
    ASSERT_TRUE(manager->registerCommand<PolicyProbeCommand>(u8"policy_hidden_typo"));

    const std::vector<vn::String> after = manager->unmatchedCommandPolicyNames();
    ASSERT_EQ(after.size(), 1u);
    EXPECT_EQ(after[0], vn::String(u8"policy_typo"));
}

TEST_F(CommandPolicyTest, ANameInBothListsIsMatchedByItsExclusion)
{
    vn::appfw::CommandPolicy policy;
    policy.excluded = { vn::String(u8"policy_both") };
    policy.hidden   = { vn::String(u8"policy_both") };
    start(policy);

    auto* manager = app->commandManager();
    ASSERT_NE(manager, nullptr);

    // The name is reported once while nothing has applied it; the refusal is what applies it - the hidden list adds no
    // second question on top of the exclusion.
    ASSERT_EQ(manager->unmatchedCommandPolicyNames().size(), 1u);
    EXPECT_FALSE(manager->registerCommand<PolicyProbeCommand>(u8"policy_both"));
    EXPECT_TRUE(manager->unmatchedCommandPolicyNames().empty());
}

TEST_F(CommandPolicyTest, ACommandCannotTakeAnAliasSpelling)
{
    start({});

    auto* manager = app->commandManager();
    ASSERT_NE(manager, nullptr);
    ASSERT_TRUE(manager->registerAlias(u8"policy_probe_alias", u8"policy_probe"));

    int factory_calls = 0;
    EXPECT_FALSE(manager->registerCommand(PolicyProbeCommand::desc(), u8"policy_probe_alias", [&factory_calls] {
        ++factory_calls;
        return std::make_unique<PolicyProbeCommand>();
    }));
    EXPECT_EQ(factory_calls, 0) << "the name is refused before the factory runs";
    EXPECT_FALSE(manager->isRegistered(u8"policy_probe_alias"));
}

TEST_F(CommandPolicyTest, AnOrdinaryCommandIsShown)
{
    start({});

    auto* manager = app->commandManager();
    ASSERT_NE(manager, nullptr);
    ASSERT_TRUE(manager->registerCommand<PolicyProbeCommand>(u8"policy_probe"));

    EXPECT_TRUE(app->commandPolicy().isShown(u8"policy_probe"));
}

TEST_F(CommandPolicyTest, ThePolicyLivesOnTheApplication)
{
    vn::appfw::CommandPolicy policy;
    policy.excluded = { vn::String(u8"excluded_probe") };
    policy.hidden   = { vn::String(u8"hidden_probe") };
    start(policy);

    const vn::appfw::CommandPolicy& applied = app->commandPolicy();
    ASSERT_EQ(applied.excluded.size(), 1u);
    ASSERT_EQ(applied.hidden.size(), 1u);
    EXPECT_FALSE(applied.isShown(u8"excluded_probe"));
    EXPECT_FALSE(applied.isShown(u8"hidden_probe"));
    EXPECT_TRUE(applied.isShown(u8"ordinary_probe"));
}

TEST_F(CommandPolicyTest, DisablingDoesNotChangeTheSurface)
{
    start({});

    auto* manager = app->commandManager();
    ASSERT_NE(manager, nullptr);
    ASSERT_TRUE(manager->registerCommand<PolicyProbeCommand>(u8"policy_probe"));

    // The user's preference and the product's surface are separate facts: disabling does not hide anything.
    ASSERT_TRUE(manager->setCommandEnabled(u8"policy_probe", false));
    EXPECT_FALSE(manager->isCommandEnabled(u8"policy_probe"));
    EXPECT_TRUE(app->commandPolicy().isShown(u8"policy_probe")) << "a user preference is not a product decision";
}

} // namespace
