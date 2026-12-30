/**
 * @brief The per-frame target claims: one driver at a time, every claim released by the destructor (see TargetTable).
 *
 * WHY THIS FILE EXISTS. Step S5 of the sessions design is the rule "one target, one driver, one frame" - and it is a
 * claim table before it is a wiring: the answers can all be pinned WITHOUT a GPU by naming two drivers with two ids. The
 * frame-level half (a lost claim skips exactly that pass and says so once) is `TargetClaimFrameTest`.
 *
 * THE WITNESSES ARE THE TABLE'S OWN BOOKS (`TargetTable::claimNumbers`): `claimed` / `refused` / `released` say which
 * path ran, and `live` says nothing was left behind. The claims are NOT a third table: the same object owns the map a
 * target is built into, so teardown clears both with one call (the last case here).
 */

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <future>
#include <memory>
#include <thread>
#include <utility>

#include <vine/String.hpp>
#include <vine/backend_vk/internal/MemoryAllocator.hpp>
#include <vine/backend_vk/internal/TargetTable.hpp>
#include <vine/backend_vk/internal/DeviceFacts.hpp>
#include <vine/graphics/RenderTarget.hpp>

namespace
{

using vn::backend_vk::FrameDriverId;
using vn::backend_vk::TargetTable;

constexpr FrameDriverId kFirst  = 11U;
constexpr FrameDriverId kSecond = 22U;

} // namespace

TEST(TargetTableTest, TheFirstDriverToClaimASharedTargetKeepsItForItsFrame)
{
    TargetTable table;
    int         target = 0;

    auto claims = table.claim(kFirst);
    EXPECT_TRUE(claims.claim(&target));
    EXPECT_EQ(claims.size(), 1U);
    EXPECT_EQ(table.holderOf(&target), kFirst);

    const TargetTable::Numbers numbers = table.claimNumbers();
    EXPECT_EQ(numbers.claimed, 1U);
    EXPECT_EQ(numbers.live, 1U);
    EXPECT_EQ(numbers.refused, 0U);
}

TEST(TargetTableTest, ASecondDriverIsRefusedAndSkipsOnlyItsOwnPass)
{
    // C5/T5: the refusal is a LOCAL answer, not a lock: the winner keeps its claim and the loser learns it must skip
    // that one pass. Nothing waits and nothing is destroyed.
    TargetTable table;
    int         target = 0;

    auto first  = table.claim(kFirst);
    auto second = table.claim(kSecond);
    ASSERT_TRUE(first.claim(&target));

    EXPECT_FALSE(second.claim(&target)) << "two drivers claimed one target at the same time";
    EXPECT_EQ(second.size(), 0U) << "a refused claim was recorded as held";
    EXPECT_EQ(table.holderOf(&target), kFirst) << "the loser displaced the holder";

    EXPECT_EQ(table.claimNumbers().claimed, 1U);
    EXPECT_EQ(table.claimNumbers().refused, 1U);
    EXPECT_EQ(table.claimNumbers().live, 1U);
}

TEST(TargetTableTest, TheClaimSetGivesEveryTargetBackWhenItDies)
{
    // P3: a frame's early returns all end at the claim set's destructor. Losing that release would hold the target until
    // the process exits, with every other driver skipping its pass.
    TargetTable table;
    int         first_target  = 0;
    int         second_target = 0;

    {
        auto claims = table.claim(kFirst);
        ASSERT_TRUE(claims.claim(&first_target));
        ASSERT_TRUE(claims.claim(&second_target));
        ASSERT_EQ(claims.size(), 2U);
    }
    EXPECT_FALSE(table.holderOf(&first_target).has_value()) << "the dead claim set kept a target";
    EXPECT_FALSE(table.holderOf(&second_target).has_value());
    EXPECT_EQ(table.claimNumbers().released, 2U);
    EXPECT_EQ(table.claimNumbers().live, 0U);

    // And the free targets are claimable by the other driver at once.
    auto other = table.claim(kSecond);
    EXPECT_TRUE(other.claim(&first_target));
}

TEST(TargetTableTest, ReleasingOneTargetEarlyLeavesTheOther)
{
    TargetTable table;
    int         early = 0;
    int         held  = 0;

    auto claims = table.claim(kFirst);
    ASSERT_TRUE(claims.claim(&early));
    ASSERT_TRUE(claims.claim(&held));

    claims.release(&early);
    EXPECT_EQ(claims.size(), 1U);
    EXPECT_FALSE(table.holderOf(&early).has_value());
    EXPECT_EQ(table.holderOf(&held), kFirst);

    auto other = table.claim(kSecond);
    EXPECT_TRUE(other.claim(&early)) << "the early release did not free the target";
    EXPECT_FALSE(other.claim(&held)) << "the target still held was handed to a second driver";
}

TEST(TargetTableTest, TheHolderAskingAgainIsNotANewClaim)
{
    // One driver, one claim set (see the class note); a repeat is the SAME claim, not a second one that could be
    // released twice.
    TargetTable table;
    int         target = 0;

    auto claims = table.claim(kFirst);
    ASSERT_TRUE(claims.claim(&target));
    EXPECT_TRUE(claims.claim(&target));
    EXPECT_EQ(claims.size(), 1U);
    EXPECT_EQ(table.claimNumbers().claimed, 1U) << "a repeat by the holder was counted as a new claim";
}

TEST(TargetTableTest, MovingAClaimSetMovesItsObligations)
{
    TargetTable table;
    int         target = 0;

    auto original = table.claim(kFirst);
    ASSERT_TRUE(original.claim(&target));

    TargetTable::Claims moved = std::move(original);
    EXPECT_EQ(original.size(), 0U) << "the moved-from set still reports its claim";
    EXPECT_EQ(moved.size(), 1U);
    EXPECT_EQ(table.holderOf(&target), kFirst);

    moved = TargetTable::Claims{};
    EXPECT_FALSE(table.holderOf(&target).has_value()) << "assigning over a claim set leaked its claim";
}

TEST(TargetTableTest, ReusingAClaimSetKeepsNoObligationFromThePreviousFrame)
{
    // G10: a frame driver keeps one claim set and reopens it each frame, so the held-target storage keeps its
    // capacity. Every frame boundary still gives back its claims, and reopening over a leaked set releases it too.
    TargetTable table;
    int         first_target  = 0;
    int         second_target = 0;

    TargetTable::Claims claims;
    claims.open(table, kFirst);
    ASSERT_TRUE(claims.claim(&first_target));
    EXPECT_EQ(table.holderOf(&first_target), kFirst);

    claims.releaseAll();
    EXPECT_EQ(claims.size(), 0U);
    EXPECT_FALSE(table.holderOf(&first_target).has_value()) << "the frame end kept its target claimed";
    EXPECT_EQ(table.claimNumbers().released, 1U);

    claims.open(table, kSecond);
    ASSERT_TRUE(claims.claim(&second_target));
    EXPECT_EQ(table.holderOf(&second_target), kSecond);

    // Reopening a set that was not explicitly released still gives the previous frame's claims back.
    claims.open(table, kFirst);
    EXPECT_FALSE(table.holderOf(&second_target).has_value()) << "reopening left the previous frame's claim held";
    EXPECT_EQ(table.claimNumbers().released, 2U);
    EXPECT_EQ(table.claimNumbers().live, 0U);
}

TEST(TargetTableTest, ClearingTheDeviceMakesLiveClaimSetsHarmless)
{
    // Teardown: the table goes with the device, and a claim set still alive must not resurrect or free anything it no
    // longer owns.
    TargetTable table;
    int         target = 0;

    auto claims = table.claim(kFirst);
    ASSERT_TRUE(claims.claim(&target));

    table.close();
    EXPECT_FALSE(table.holderOf(&target).has_value());
    EXPECT_EQ(table.claimNumbers().live, 0U);

    auto other = table.claim(kSecond);
    EXPECT_TRUE(other.claim(&target));
    EXPECT_TRUE(table.holderOf(&target).has_value());

    // A stale claim set re-claiming the target is refused and drops its obsolete row; releasing must not free the NEW
    // owner's claim.
    EXPECT_FALSE(claims.claim(&target)) << "a stale claim set claimed a target another driver now owns";
    EXPECT_EQ(claims.size(), 0U) << "a refused stale claim stayed in the claim set";
    claims.release(&target);
    EXPECT_EQ(table.holderOf(&target), kSecond) << "a stale claim set released another driver's claim";
}

TEST(TargetTableTest, TakingTheTablesRecordsAwayAlsoFreesTheirClaims)
{
    // ONE TABLE, ONE TEARDOWN (see TargetTable): `drain()` is the session ending, so it takes the records AND the
    // claims. A teardown that emptied the map but left the books saying "live" would make the next session's first
    // claim a conflict with a driver that no longer exists.
    TargetTable table;
    int         target = 0;

    auto claims = table.claim(kFirst);
    ASSERT_TRUE(claims.claim(&target));

    (void)table.drain();
    EXPECT_EQ(table.claimNumbers().live, 0U) << "drain left a claim behind";
    EXPECT_EQ(table.claimNumbers().released, 0U) << "teardown counted as a release";

    // The stale claim set dies harmlessly: its target is no longer held, so nothing is given back a second time.
    claims = TargetTable::Claims{};
    EXPECT_EQ(table.claimNumbers().released, 0U);

    // And the table is usable again (a new session opens on it): the target is free.
    auto next = table.claim(kSecond);
    EXPECT_TRUE(next.claim(&target));
}

TEST(TargetTableTest, APeekAnswersAnUnbuiltTargetAndInsertsNothing)
{
    // THE VALUE HALF OF THE TABLE (see TargetTable::Peek): a reader that must not wait for frames asks what the table
    // has for a target and gets a COPY. Over a target the table never saw, that copy has to say "nothing is built"
    // and must not create an entry - a peek is a question, and a question that inserts would make the next
    // `readColorImage` see a target nobody asked to build.
    TargetTable table;
    int         target = 0;

    const TargetTable::Peek peek = table.peek(&target);
    EXPECT_FALSE(peek.built);
    EXPECT_TRUE(peek.fresh) << "an unbuilt target answered as drawn into";
    EXPECT_TRUE(peek.shape.color_formats.empty());
    EXPECT_FALSE(peek.shape.depth_format.has_value());

    EXPECT_TRUE(table.drain().empty()) << "a peek inserted an entry into the target map";
}

TEST(TargetTableTest, EnsureWithoutASessionAnswersNoRecord)
{
    // ONE SPELLING FOR BOTH ANSWERS (`G4`): `ensure` answers the record it built, so "this table cannot build it" is
    // a NULL record rather than a second fact (a boolean) a caller has to carry beside it. A table that was never
    // opened has no device to build against, and says exactly that.
    TargetTable                                         table;
    const vn::sptr<vn::graphics::RenderTarget> target = vn::make_shared<vn::graphics::RenderTarget>();
    target->setName(vn::String(u8"no_session"));
    target->attachColor(vn::graphics::RenderTarget::ColorFormat::RGBA8);
    target->setSize(8, 8);

    EXPECT_EQ(table.ensure(*target), nullptr) << "a table with no session answered a record";
    EXPECT_EQ(table.lookup(target.get()), nullptr) << "a refused build inserted an entry";
}

TEST(TargetTableTest, AReportSinkMayReadTheTableWithoutDeadlocking)
{
    // THE TABLE'S REPORT RUNS AFTER THE MAP LOCK IS RELEASED (see TargetTable::ensure): a host diagnostic route can
    // call back into the device - `peek` and `release` both take the map's own lock - and a sink called while the build
    // still holds that lock would deadlock the callback against itself. The deadline makes a regression FAIL instead
    // of hanging the suite; the table is leaked only on that timeout.
    auto target = vn::make_shared<vn::graphics::RenderTarget>();
    target->setName(vn::String(u8"no_extent"));
    target->setSize(0, 0);

    auto table = std::make_shared<TargetTable>();

    struct Observation {
        std::atomic<bool> ran{ false };
        std::atomic<bool> returned_null{ false };
        bool              code_named{ false };
        bool              peek_built{ true };
        bool              release_removed{ true };
    };
    auto observation = std::make_shared<Observation>();

    VolkDeviceTable                 device_table_placeholder{};
    vn::backend_vk::MemoryAllocator allocator_placeholder;
    int                             device_placeholder = 0;
    // THE TABLE COPIES THE FACTS AT OPEN, so a temporary snapshot is safe beyond this call.
    table->open(TargetTable::Device{ reinterpret_cast<VkDevice>(&device_placeholder), &device_table_placeholder, &allocator_placeholder },
                vn::backend_vk::DeviceFacts{},
                [raw = table.get(), target, observation](const vn::graphics::RenderDiagnostic& diagnostic) {
                    observation->ran.store(true, std::memory_order_release);
                    observation->code_named = diagnostic.code == vn::String(u8"vk.target.size_unknown");
                    // THE RE-ENTRY: a host callback asking the table about the same target and trying to release it.
                    observation->peek_built      = raw->peek(target.get()).built;
                    observation->release_removed = raw->release(target.get());
                },
                {});

    auto                    finished = std::make_shared<std::promise<void>>();
    const std::future<void> future   = finished->get_future();
    std::thread             worker([table, target, observation, finished] {
        const std::shared_ptr<vn::backend_vk::TargetObjects> record = table->ensure(*target);
        observation->returned_null.store(record == nullptr, std::memory_order_release);
        finished->set_value();
    });

    const std::future_status status = future.wait_for(std::chrono::seconds(2));
    if (status != std::future_status::ready) {
        worker.detach(); // the map lock is held forever by the old shape; do not hang the suite on it
        FAIL() << "the target report deadlocked when it read the table that was reporting";
        return;
    }
    worker.join();
    EXPECT_TRUE(observation->ran.load());
    EXPECT_TRUE(observation->returned_null.load());
    EXPECT_TRUE(observation->code_named);
    EXPECT_FALSE(observation->peek_built);
    // The release call took the same map lock and returned: whether the refused request had inserted an entry is the
    // table's business; deadlocking in the sink is not (the deadline caught the old shape).

    table->close();
}

TEST(TargetTableTest, ARefusedZeroExtentTargetLeavesNoRecord)
{
    // A repair changes no GPU object: a refused zero-extent target must not insert an empty row, or lookup would find
    // an unbuilt record and release would claim it had something to free.
    TargetTable table;
    const auto* fake_table = reinterpret_cast<const VolkDeviceTable*>(static_cast<std::uintptr_t>(1));
    auto*       fake_pool  = reinterpret_cast<vn::backend_vk::MemoryAllocator*>(static_cast<std::uintptr_t>(1));
    table.open(TargetTable::Device{ reinterpret_cast<VkDevice>(static_cast<std::uintptr_t>(1)), fake_table, fake_pool, nullptr },
               vn::backend_vk::DeviceFacts{},
               TargetTable::Report{},
               TargetTable::Park{});

    vn::graphics::RenderTarget target;
    target.setSize(0, 0);

    EXPECT_EQ(table.ensure(target), nullptr);
    EXPECT_EQ(table.lookup(&target), nullptr) << "a refused repair left an empty target record in the map";
    EXPECT_FALSE(table.release(&target)) << "release claimed a target the table never built";
    EXPECT_FALSE(table.peek(&target).built);
}

TEST(TargetTableTest, TheTableKeepsTheFactsItWasOpenedWith)
{
    // OWNERSHIP: a session's facts are a value snapshot, not a borrowed pointer. Opening with a temporary facts value
    // must still answer a later request against those limits (ASan catches the old stack-use-after-scope).
    TargetTable table;
    const auto* fake_table = reinterpret_cast<const VolkDeviceTable*>(static_cast<std::uintptr_t>(1));
    auto*       fake_pool  = reinterpret_cast<vn::backend_vk::MemoryAllocator*>(static_cast<std::uintptr_t>(1));
    {
        vn::backend_vk::DeviceFacts facts;
        facts.max_target_extent       = 8U;
        facts.supported_sample_counts = VK_SAMPLE_COUNT_1_BIT;
        facts.buildable_color_formats = ~0U;
        facts.max_color_attachments   = 4U;
        table.open(TargetTable::Device{ reinterpret_cast<VkDevice>(static_cast<std::uintptr_t>(1)), fake_table, fake_pool, nullptr },
                   facts,
                   TargetTable::Report{},
                   TargetTable::Park{});
    }

    vn::graphics::RenderTarget target;
    target.setName(vn::String(u8"above_the_limit"));
    target.attachColor(vn::graphics::RenderTarget::ColorFormat::RGBA8);
    target.setSize(16, 16);

    EXPECT_EQ(table.ensure(target), nullptr) << "the table did not keep the extent limit it was opened with";
    EXPECT_FALSE(table.peek(&target).built);
}
