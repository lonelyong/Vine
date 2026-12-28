/**
 * @brief The frame head resolves its frame-level texture facts once per head, not once per draw packet.
 *
 * WHY THIS FILE EXISTS. `ContentPlanner::resolveTextures` runs for every draw packet of a frame, and the stand-ins,
 * their sampler and the shadow sampler are the same for every packet of one frame. Each call used to ask
 * the image cache for them again; the head now records that the facts are resolved and later packets reuse them.
 * The witness is the cache's own `stand_in_requests` / `sampler_lookups` counters (see `ContentImages::Progress`).
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <vector>

#include <volk.h>

#include <vine/graphics/ContentId.hpp>

#include <vine/backend_vk/internal/ContentCaches.hpp>
#include <vine/backend_vk/internal/ContentLock.hpp>
#include <vine/backend_vk/internal/ContentPlanner.hpp>
#include <vine/backend_vk/internal/FrameAdmissions.hpp>
#include <vine/backend_vk/internal/FrameHead.hpp>

using vn::backend_vk::ContentCaches;
using vn::backend_vk::ContentGeometry;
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

TEST(VkContentPlannerTest, FrameAdmissionsIndexesManyGeometriesAndBorrows)
{
    // A FRAME'S ADMISSIONS ARE LOOKUP TABLES AS THE SCENE GROWS: BrepStudio's chunk placements and repeated parts give
    // one frame thousands of distinct geometry identities and borrowed entries, so the memo and borrow set must probe
    // in constant time rather than walk every earlier entry. The probe totals are the deterministic witness; 4096
    // sequential identities would make a linear walk quadratic but stay near one probe per lookup here.
    constexpr std::size_t kCount = 4096U;
    FrameAdmissions       admissions(1U);
    EXPECT_EQ(admissions.session(), 1U);
    const FrameAdmissions::Numbers empty = admissions.numbers();
    EXPECT_EQ(empty.resolved_probes, 0U);
    EXPECT_EQ(empty.borrow_probes, 0U);

    std::vector<ContentGeometry::GeometryEntry> entries(kCount);
    std::vector<vn::graphics::ContentRef>      refs;
    refs.reserve(kCount);
    for (std::size_t index = 0U; index < kCount; ++index) {
        vn::graphics::ContentRef ref;
        ref.id       = vn::graphics::Handle::make(static_cast<std::uint32_t>(index + 1U), 1U, 3U);
        ref.revision = index;
        refs.push_back(ref);
        admissions.noteUsed(refs.back(), entries[index]);
    }
    std::vector<std::shared_ptr<int>>                 owners;
    std::vector<std::shared_ptr<const void>>          handles;
    owners.reserve(kCount);
    handles.reserve(kCount);
    for (std::size_t index = 0U; index < kCount; ++index) {
        owners.push_back(std::make_shared<int>(static_cast<int>(index)));
        handles.emplace_back(owners.back());
        admissions.borrow(handles.back());
    }
    for (const std::shared_ptr<int>& owner : owners) {
        EXPECT_EQ(owner.use_count(), 3L) << "a distinct borrowed entry is kept once (owner + test handle + frame share)";
    }
    const FrameAdmissions::Numbers after_insert = admissions.numbers();

    for (std::size_t index = 0U; index < kCount; ++index) {
        EXPECT_EQ(admissions.entryOf(refs[index]), &entries[index]);
    }
    for (const std::shared_ptr<const void>& handle : handles) {
        admissions.borrow(handle);
    }
    for (const std::shared_ptr<int>& owner : owners) {
        EXPECT_EQ(owner.use_count(), 3L) << "a repeated borrow stays one share";
    }
    for (std::size_t index = 0U; index < kCount; ++index) {
        admissions.borrow(handles[index]);
    }
    const FrameAdmissions::Numbers after_lookup = admissions.numbers();
    const std::uint64_t memo_probes             = after_lookup.resolved_probes - after_insert.resolved_probes;
    const std::uint64_t borrow_probes           = after_lookup.borrow_probes - after_insert.borrow_probes;
    EXPECT_GT(memo_probes, 0U);
    EXPECT_GT(borrow_probes, 0U);
    EXPECT_LE(memo_probes, kCount * 8U) << "resolved geometry lookups scanned linearly (probes " << memo_probes << ")";
    EXPECT_LE(borrow_probes, kCount * 8U) << "borrow deduplication scanned linearly (probes " << borrow_probes << ")";

    // Updating an existing identity replaces its answer rather than adding a second row.
    admissions.noteUsed(refs[kCount / 2U], entries[0]);
    EXPECT_EQ(admissions.entryOf(refs[kCount / 2U]), &entries[0]);
    vn::graphics::ContentRef unknown = refs[0];
    unknown.revision += kCount;
    EXPECT_EQ(admissions.entryOf(unknown), nullptr);

    // A detached copy is owned by the frame and answers under its identity until the frame clears.
    ContentGeometry::GeometryEntry copy;
    copy.vertex_count = 7U;
    const vn::graphics::ContentRef copy_ref = [] {
        vn::graphics::ContentRef ref;
        ref.id       = vn::graphics::Handle::make(99999U, 1U, 3U);
        ref.revision = 0U;
        return ref;
    }();
    const ContentGeometry::GeometryEntry* const stored = admissions.noteCopy(copy_ref, std::move(copy));
    ASSERT_NE(stored, nullptr);
    EXPECT_EQ(stored->vertex_count, 7U);
    EXPECT_EQ(admissions.entryOf(copy_ref), stored);

    // begin() starts a new frame, forgets the memo and drops every share, while keeping storage for reuse.
    admissions.begin(2U);
    EXPECT_EQ(admissions.session(), 2U);
    EXPECT_EQ(admissions.entryOf(refs[0]), nullptr);
    EXPECT_EQ(admissions.entryOf(copy_ref), nullptr);
    for (const std::shared_ptr<int>& owner : owners) {
        EXPECT_EQ(owner.use_count(), 2L) << "clearing a frame released a borrowed entry late (owner + test handle)";
    }
}
