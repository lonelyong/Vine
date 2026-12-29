#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include <vine/backend_vk/internal/ContentLock.hpp>
#include <vine/backend_vk/internal/ContentUploadBatches.hpp>

using vn::backend_vk::ContentBatchHandle;
using vn::backend_vk::ContentBatchId;
using vn::backend_vk::ContentLock;
using vn::backend_vk::ContentUploadBatches;

TEST(VkContentUploadBatchesTest, AHandleClosesItsBatchOnceAndSurvivesAnEarlierDestroyedCoordinator)
{
    ContentLock lock;
    std::uint32_t closes = 0U;
    ContentBatchId closed_id = 0U;

    ContentBatchHandle live;
    {
        auto owner = std::make_shared<ContentUploadBatches>(lock);
        owner->setParticipants(ContentUploadBatches::Participants{
          .close = [&](const ContentBatchId batch, const ContentLock::Lock&) {
              ++closes;
              closed_id = batch;
          },
        });

        live = owner->open();
        ASSERT_TRUE(live.valid());
        const ContentBatchId first_id = live.id();
        EXPECT_EQ(first_id, 1U) << "the coordinator is the sole batch-id mint; ids start at 1";
        ASSERT_NE(first_id, 0U);

        ContentBatchHandle moved = std::move(live);
        EXPECT_FALSE(live.valid()) << "a moved-from handle is empty";
        EXPECT_EQ(moved.id(), first_id);

        const ContentBatchId second_id = owner->open().id();
        ASSERT_NE(second_id, 0U);
        EXPECT_NE(second_id, first_id);
        EXPECT_EQ(closes, 1U) << "the temporary handle closed its own batch on destruction";
        EXPECT_EQ(closed_id, second_id);

        moved = ContentBatchHandle{};
        EXPECT_EQ(closes, 2U) << "the moved handle closed the first batch once";
        EXPECT_EQ(closed_id, first_id);

        live = owner->open();
        ASSERT_TRUE(live.valid());
    }

    EXPECT_FALSE(live.valid()) << "the handle turns empty when its coordinator is gone";
    EXPECT_EQ(live.id(), 0U);
    EXPECT_EQ(closes, 2U) << "coordinator teardown clears its open set without reviving a dead handle";
    live = ContentBatchHandle{};

    // An open batch whose coordinator dies first is cleared by the coordinator's fallback destructor; destroying the
    // surviving handle afterwards must touch no freed coordinator or lock.
    ContentBatchHandle dangling;
    {
        auto owner = std::make_shared<ContentUploadBatches>(lock);
        dangling = owner->open();
        ASSERT_TRUE(dangling.valid());
    }
    EXPECT_FALSE(dangling.valid());
    dangling = ContentBatchHandle{};
}

TEST(VkContentUploadBatchesTest, DestroyUnderTheLockClosesOpenBatchesBeforeQuarantine)
{
    ContentLock                  lock;
    std::vector<ContentBatchId>  closed;
    std::vector<int>             events;
    ContentUploadBatches         owner(lock);
    owner.setParticipants(ContentUploadBatches::Participants{
      .close = [&](const ContentBatchId batch, const ContentLock::Lock&) {
          closed.push_back(batch);
          events.push_back(1);
      },
    });

    ContentBatchHandle first  = owner.open();
    ContentBatchHandle second = owner.open();
    ASSERT_TRUE(first.valid());
    ASSERT_TRUE(second.valid());
    const ContentBatchId first_id  = first.id();
    const ContentBatchId second_id = second.id();
    owner.quarantine([&events] { events.push_back(2); });

    {
        const ContentLock::Lock held = lock.lock();
        owner.destroy(held);
    }

    ASSERT_EQ(closed.size(), 2U) << "destroy(held) did not close every open batch";
    EXPECT_TRUE((closed[0] == first_id && closed[1] == second_id) ||
                (closed[0] == second_id && closed[1] == first_id));
    ASSERT_EQ(events.size(), 3U);
    EXPECT_EQ(events[0], 1) << "destroy(held) released quarantine before closing the open batches";
    EXPECT_EQ(events[1], 1);
    EXPECT_EQ(events[2], 2);

    first  = ContentBatchHandle{};
    second = ContentBatchHandle{};
    EXPECT_EQ(closed.size(), 2U) << "a handle closed a batch the coordinator already closed";
}
