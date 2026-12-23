/**
 * @brief The frame head resolves its frame-level texture facts once per head, not once per draw packet.
 *
 * WHY THIS FILE EXISTS. `ContentPlanner::resolveTextures` runs for every draw packet of a frame, and the stand-ins,
 * their sampler and the shadow sampler are the same for every packet of one frame. Before review 55 each call asked
 * the image cache for them again; the head now records that the facts are resolved and later packets reuse them.
 * The witness is the cache's own `stand_in_requests` / `sampler_lookups` counters (see `ContentImages::Progress`).
 */

#include <gtest/gtest.h>

#include <cstdint>

#include <volk.h>

#include <vine/backend_vk/internal/ContentCaches.hpp>
#include <vine/backend_vk/internal/ContentLock.hpp>
#include <vine/backend_vk/internal/ContentPlanner.hpp>
#include <vine/backend_vk/internal/FrameAdmissions.hpp>
#include <vine/backend_vk/internal/FrameHead.hpp>

using vn::backend_vk::ContentCaches;
using vn::backend_vk::ContentLock;
using vn::backend_vk::ContentPlanner;
using vn::backend_vk::ContentRefusal;
using vn::backend_vk::FrameAdmissions;
using vn::backend_vk::FrameHead;

TEST(VkContentPlannerTest, FrameLevelTextureFactsAreResolvedOncePerHead)
{
    ContentCaches  caches;
    ContentPlanner planner(caches);
    FrameHead      head;
    head.beginFrame(0U);
    FrameHead::DrawPlan plan;
    ContentRefusal      refusal;
    FrameAdmissions     admissions;
    // A non-null command buffer token: the cache is not up, so ensureStandIns returns before touching it, but the
    // planner still takes the "record the stand-ins" branch and asks the cache once.
    const VkCommandBuffer commands = reinterpret_cast<VkCommandBuffer>(static_cast<std::uintptr_t>(1U));

    {
        const ContentLock::Lock held = caches.lock();
        const ContentPlanner::ResolveContext context{ held, commands, 1U, admissions, nullptr };
        planner.resolveTextures(nullptr, head, plan, refusal, context);
        planner.resolveTextures(nullptr, head, plan, refusal, context);
        EXPECT_TRUE(head.texture_facts_resolved);
    }
    const ContentCaches::Numbers first = caches.numbers();
    EXPECT_EQ(first.images.stand_in_requests, 1U) << "the second packet asked the cache for the stand-ins again";
    EXPECT_EQ(first.images.sampler_lookups, 1U) << "the second packet asked the cache for the shadow sampler again";

    // A NEW HEAD IS A NEW FRAME: its facts are resolved again.
    head.beginFrame(0U);
    {
        const ContentLock::Lock held = caches.lock();
        const ContentPlanner::ResolveContext context{ held, commands, 1U, admissions, nullptr };
        planner.resolveTextures(nullptr, head, plan, refusal, context);
    }
    const ContentCaches::Numbers second = caches.numbers();
    EXPECT_EQ(second.images.stand_in_requests, 2U);
    EXPECT_EQ(second.images.sampler_lookups, 2U);
}
