#include <gtest/gtest.h>

#include <vine/appfw/CommandProgress.hpp>
#include <vine/appfw/OperationProgress.hpp>
#include <vine/appfw/ProgressHost.hpp>

TEST(CommandProgressTest, AnUnobservedExecutionKeepsEveryStageInert)
{
    const vn::appfw::OperationProgress progress;

    auto root = vn::appfw::beginOperationProgress(progress, u8"Unobserved");
    EXPECT_FALSE(root.isActive());

    auto worker = vn::appfw::workerStage(root);
    EXPECT_FALSE(worker.isActive());

    auto install = vn::appfw::installStage(progress, root, u8"Unobserved install");
    EXPECT_FALSE(install.isActive());
}

TEST(CommandProgressTest, TheWorkerStageIsTheFirstShareAndTheInstallStageFinishesTheScale)
{
    vn::appfw::ProgressHost       host;
    const vn::appfw::OperationProgress progress(&host);

    auto root = vn::appfw::beginOperationProgress(progress, u8"Working");
    ASSERT_TRUE(root.isActive());

    const auto after_root = vn::appfw::ProgressHost::activeSnapshots();
    ASSERT_EQ(1u, after_root.size());
    EXPECT_EQ(0.0, after_root.front().position);

    auto worker = vn::appfw::workerStage(root);
    ASSERT_TRUE(worker.isActive());
    worker.complete();

    const auto after_worker = vn::appfw::ProgressHost::activeSnapshots();
    ASSERT_EQ(1u, after_worker.size());
    EXPECT_NEAR(vn::appfw::kWorkerStageShare, after_worker.front().position, 1e-9);

    {
        auto install = vn::appfw::installStage(progress, root, u8"Installing");
        EXPECT_TRUE(install.isActive());

        const auto during_install = vn::appfw::ProgressHost::activeSnapshots();
        ASSERT_EQ(1u, during_install.size());
        EXPECT_TRUE(vn::String(u8"Installing") == during_install.front().label);
    }

    // The install scope completed at the end of its block, so the one scale reached its end with the install half.
    const auto after_install = vn::appfw::ProgressHost::activeSnapshots();
    ASSERT_EQ(1u, after_install.size());
    EXPECT_NEAR(1.0, after_install.front().position, 1e-9);
}