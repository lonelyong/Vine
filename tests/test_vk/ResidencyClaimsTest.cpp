/**
 * @brief The shared residency state machine: one publisher per key, publish-or-withdraw, and a copy instead of a wait
 *        (see ResidencyClaims and `.ai/design/graphics-sessions.md` §2.4).
 *
 * WHY THIS FILE EXISTS. Step S4 of the sessions design is a state machine before it is a wiring: the rules it must
 * make true - exactly one driver builds a key, a second driver copies instead of waiting, a claim that leaves the
 * frame publishes or withdraws but never lingers - can all be pinned WITHOUT a GPU, by naming two "sessions" with two
 * ids. The device-level wiring lands with `createFrameDriver()` (S6); these cases are what it will lean on.
 *
 * THE WITNESSES ARE THE TABLE'S OWN BOOKS (`ResidencyClaims::numbers`), not a test-side guess about what should have
 * happened: `claims` / `published` / `withdrawn` / `copies` / `stale` say which path ran, and `uploading` says nothing
 * was left behind.
 */

#include <gtest/gtest.h>

#include <atomic>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

#include <vine/backend_vk/internal/ResidencyClaims.hpp>

namespace
{

using vn::backend_vk::FrameDriverId;
using vn::backend_vk::ResidencyClaims;

/// Two driver ids stand in for two sessions: the table only ever compares them.
constexpr FrameDriverId kFirst  = 11U;
constexpr FrameDriverId kSecond = 22U;

/**
 * @brief One key VALUE: slot 1, generation 1, at @p revision.
 *
 * @details
 * - A KEY IS AN IDENTITY, NOT AN ADDRESS (`ResidencyClaims::Key`): the cases below name one value per test, and a value
 *   is `(id, revision)` - so a test that wants "the same key" copies this, and one that wants a DIFFERENT key changes
 *   the revision.
 *
 * @param revision The revision half of the ref.
 * @return The ref the table is asked about.
 */
vn::graphics::ContentRef testKey(const std::uint64_t revision = 0U) noexcept
{
    return vn::graphics::ContentRef{ vn::graphics::Handle::make(1U, 1U, 0U), revision };
}

} // namespace

TEST(ResidencyClaimsTest, TheFirstDriverToAskOwnsTheKeyAndPublishingMakesItUsable)
{
    ResidencyClaims table;
    const auto content = testKey();

    auto first = table.admit(content, kFirst);
    EXPECT_EQ(first.kind, ResidencyClaims::Decision::Kind::Build);
    ASSERT_TRUE(static_cast<bool>(first.claim)) << "a Build decision handed out no claim";
    EXPECT_EQ(table.stateOf(content), ResidencyClaims::State::Uploading);

    EXPECT_TRUE(first.claim.publish()) << "the owner's token was refused";
    EXPECT_EQ(table.stateOf(content), ResidencyClaims::State::Resident);

    auto second = table.admit(content, kSecond);
    EXPECT_EQ(second.kind, ResidencyClaims::Decision::Kind::Use) << "a published key was not usable by the other driver";
    EXPECT_FALSE(static_cast<bool>(second.claim));

    const ResidencyClaims::Numbers numbers = table.numbers();
    EXPECT_EQ(numbers.claims, 1U);
    EXPECT_EQ(numbers.published, 1U);
    EXPECT_EQ(numbers.uploading, 0U);
    EXPECT_EQ(numbers.resident, 1U);
}

TEST(ResidencyClaimsTest, ADriverThatSeesAnUploadInFlightBuildsACopyInsteadOfWaiting)
{
    // P2: waiting is the only shape that can deadlock two drivers, so the loser is told to copy - and copying does
    // NOT reserve the key (the entry keeps its single owner).
    ResidencyClaims table;
    const auto content = testKey();

    auto owner = table.admit(content, kFirst);
    ASSERT_EQ(owner.kind, ResidencyClaims::Decision::Kind::Build);

    auto competitor = table.admit(content, kSecond);
    EXPECT_EQ(competitor.kind, ResidencyClaims::Decision::Kind::Copy);
    EXPECT_EQ(competitor.owner, kFirst) << "the copy did not name the driver filling the key";
    EXPECT_FALSE(static_cast<bool>(competitor.claim)) << "a competitor was handed a publishing token";

    // The competitor's temporary copy is its own business and leaves the table alone: the owner's token still works.
    EXPECT_TRUE(owner.claim.publish());
    EXPECT_EQ(table.stateOf(content), ResidencyClaims::State::Resident);

    auto afterwards = table.admit(content, kSecond);
    EXPECT_EQ(afterwards.kind, ResidencyClaims::Decision::Kind::Use);
    EXPECT_EQ(table.numbers().copies, 1U);
}

TEST(ResidencyClaimsTest, AnAbandonedClaimWithdrawsItselfWhenTheGuardDies)
{
    // P1: an entry stuck in Uploading makes EVERY driver miss that key forever. The guard is the prevention: an early
    // return that never reaches publish() still releases the key.
    ResidencyClaims table;
    const auto content = testKey();

    {
        auto attempt = table.admit(content, kFirst);
        ASSERT_EQ(attempt.kind, ResidencyClaims::Decision::Kind::Build);
        EXPECT_EQ(table.stateOf(content), ResidencyClaims::State::Uploading);
    } // the claim dies unresolved: it must withdraw

    EXPECT_EQ(table.stateOf(content), ResidencyClaims::State::Absent) << "the abandoned claim left the key Uploading";
    EXPECT_EQ(table.numbers().uploading, 0U);
    EXPECT_EQ(table.numbers().withdrawn, 1U);

    // And the key is buildable again by anybody - including the driver that gave up.
    auto retry = table.admit(content, kSecond);
    EXPECT_EQ(retry.kind, ResidencyClaims::Decision::Kind::Build);
}

TEST(ResidencyClaimsTest, AStaleTokenCannotPublishOverANewerClaim)
{
    // RULE 1 FROM THE OTHER SIDE: the token, not the caller's memory, decides who may publish. A key released while
    // its fill was in flight and then re-claimed leaves the first claim holding a number nobody honours.
    ResidencyClaims table;
    const auto content = testKey();

    auto first = table.admit(content, kFirst);
    ASSERT_EQ(first.kind, ResidencyClaims::Decision::Kind::Build);
    ASSERT_TRUE(table.forget(content)); // the host released the content mid-upload

    auto second = table.admit(content, kSecond);
    ASSERT_EQ(second.kind, ResidencyClaims::Decision::Kind::Build);

    EXPECT_FALSE(first.claim.publish()) << "a stale token published over a newer claim";
    EXPECT_EQ(table.stateOf(content), ResidencyClaims::State::Uploading) << "the newer claim was disturbed";
    EXPECT_TRUE(second.claim.publish());
    EXPECT_EQ(table.stateOf(content), ResidencyClaims::State::Resident);
    EXPECT_EQ(table.numbers().stale, 1U);
    EXPECT_EQ(table.numbers().claims, 2U);
    EXPECT_EQ(table.numbers().published, 1U);
}

TEST(ResidencyClaimsTest, ReleasingAKeyForgetsItAtOnceEvenMidUpload)
{
    // `forget` is what `releaseContent` does: the key leaves NOW (residency answers the question it is asked), and the
    // objects behind it are the caller's to park. A fill that finishes afterwards cannot bring the entry back.
    ResidencyClaims table;
    const auto content = testKey();

    auto owner = table.admit(content, kFirst);
    ASSERT_EQ(owner.kind, ResidencyClaims::Decision::Kind::Build);

    EXPECT_TRUE(table.forget(content));
    EXPECT_EQ(table.stateOf(content), ResidencyClaims::State::Absent);
    EXPECT_FALSE(owner.claim.publish()) << "a released key was resurrected by its in-flight fill";
    EXPECT_FALSE(table.forget(content)) << "a second release reported an entry that was already gone";
    EXPECT_EQ(table.numbers().released, 1U);
    EXPECT_EQ(table.numbers().uploading, 0U);
}

TEST(ResidencyClaimsTest, TheUploadingCountReturnsToZeroOnEveryPath)
{
    // R4: an Uploading entry must not exist between frames. Every way out of a claim is exercised here, and the count
    // is the single witness that none of them leaves one behind.
    ResidencyClaims table;
    const auto content = testKey();

    {
        auto published = table.admit(content, kFirst);
        ASSERT_EQ(published.kind, ResidencyClaims::Decision::Kind::Build);
        EXPECT_TRUE(published.claim.publish());
    }
    EXPECT_EQ(table.numbers().uploading, 0U);
    EXPECT_EQ(table.stateOf(content), ResidencyClaims::State::Resident);

    ASSERT_TRUE(table.forget(content));
    {
        auto withdrawn = table.admit(content, kFirst);
        ASSERT_EQ(withdrawn.kind, ResidencyClaims::Decision::Kind::Build);
        withdrawn.claim.withdraw();
        EXPECT_FALSE(static_cast<bool>(withdrawn.claim));
    }
    EXPECT_EQ(table.numbers().uploading, 0U);

    {
        auto abandoned = table.admit(content, kFirst);
        ASSERT_EQ(abandoned.kind, ResidencyClaims::Decision::Kind::Build);
    }
    EXPECT_EQ(table.numbers().uploading, 0U);

    {
        auto released_mid_flight = table.admit(content, kFirst);
        ASSERT_EQ(released_mid_flight.kind, ResidencyClaims::Decision::Kind::Build);
        ASSERT_TRUE(table.forget(content));
    }
    EXPECT_EQ(table.numbers().uploading, 0U);
    EXPECT_EQ(table.numbers().withdrawn, 2U)
        << "the explicit withdrawal and the abandoned claim are the two that withdrew; "
           "the already-forgotten key is not one of them";
}

TEST(ResidencyClaimsTest, ClearingTheTableMakesEveryOutstandingClaimStale)
{
    // Teardown: the table goes away with the device, and a claim that was still open must not publish into the next
    // session's table.
    ResidencyClaims table;
    const auto content = testKey();

    auto owner = table.admit(content, kFirst);
    ASSERT_EQ(owner.kind, ResidencyClaims::Decision::Kind::Build);

    table.clear();
    EXPECT_EQ(table.stateOf(content), ResidencyClaims::State::Absent);
    EXPECT_FALSE(owner.claim.publish());
    EXPECT_EQ(table.numbers().stale, 1U);
}

TEST(ResidencyClaimsTest, AdmitManyAnswersInOrderAndMatchesTheSingleKeyProtocol)
{
    ResidencyClaims table;
    const auto      first_key  = testKey(1U);
    const auto      second_key = testKey(2U);
    const auto      third_key  = testKey(3U);

    // Seed one resident key and one in-flight key so the batch answers all three kinds in one lock acquisition.
    auto seeded = table.admit(third_key, kSecond);
    ASSERT_EQ(seeded.kind, ResidencyClaims::Decision::Kind::Build);
    ASSERT_TRUE(seeded.claim.publish());
    auto in_flight = table.admit(second_key, kSecond);
    ASSERT_EQ(in_flight.kind, ResidencyClaims::Decision::Kind::Build);

    const std::vector<vn::graphics::ContentRef> keys{ first_key, second_key, third_key };
    std::vector<ResidencyClaims::Decision>      decisions;
    table.admitMany(keys, kFirst, decisions);
    ASSERT_EQ(decisions.size(), keys.size());
    EXPECT_EQ(decisions[0].kind, ResidencyClaims::Decision::Kind::Build);
    EXPECT_EQ(decisions[1].kind, ResidencyClaims::Decision::Kind::Copy);
    EXPECT_EQ(decisions[1].owner, kSecond);
    EXPECT_EQ(decisions[2].kind, ResidencyClaims::Decision::Kind::Use);
    EXPECT_TRUE(decisions[0].claim.publish());
    EXPECT_EQ(table.stateOf(first_key), ResidencyClaims::State::Resident);

    // A second call replaces the output vector; the old decisions are resolved and the new answers follow the table.
    table.admitMany(keys, kSecond, decisions);
    ASSERT_EQ(decisions.size(), keys.size());
    EXPECT_EQ(decisions[0].kind, ResidencyClaims::Decision::Kind::Use);
    EXPECT_EQ(decisions[1].kind, ResidencyClaims::Decision::Kind::Copy);
    EXPECT_EQ(decisions[2].kind, ResidencyClaims::Decision::Kind::Use);

    // One duplicate key in the same call sees the first occurrence's Uploading state as a Copy, matching admit().
    ResidencyClaims                                    duplicate_table;
    std::vector<ResidencyClaims::Decision>             duplicate_out;
    const std::vector<vn::graphics::ContentRef>        duplicate_keys{ first_key, first_key };
    duplicate_table.admitMany(duplicate_keys, kFirst, duplicate_out);
    ASSERT_EQ(duplicate_out.size(), 2U);
    EXPECT_EQ(duplicate_out[0].kind, ResidencyClaims::Decision::Kind::Build);
    EXPECT_EQ(duplicate_out[1].kind, ResidencyClaims::Decision::Kind::Copy);
    EXPECT_EQ(duplicate_table.numbers().claims, 1U);
    EXPECT_EQ(duplicate_table.numbers().copies, 1U);

    // Reusing an output vector withdraws its previous unresolved claims before writing the new answer.
    std::vector<ResidencyClaims::Decision> reusable;
    std::vector<vn::graphics::ContentRef>  one_key{ first_key };
    table.forget(first_key);
    table.admitMany(one_key, kSecond, reusable);
    ASSERT_EQ(reusable.size(), 1U);
    ASSERT_EQ(reusable[0].kind, ResidencyClaims::Decision::Kind::Build);
    EXPECT_EQ(table.stateOf(first_key), ResidencyClaims::State::Uploading);
    table.admitMany(std::span<const vn::graphics::ContentRef>{}, kSecond, reusable);
    EXPECT_TRUE(reusable.empty());
    EXPECT_EQ(table.stateOf(first_key), ResidencyClaims::State::Absent);
}

TEST(ResidencyClaimsTest, OnlyOneOfManyRacingDriversWinsTheKey)
{
    // THE COMPARE-AND-SET ITSELF. Every driver asks before anybody publishes, so the answer is deterministic in
    // OUTCOME (one Build, the rest Copy) even though the order is not.
    ResidencyClaims table;
    const auto content = testKey();

    constexpr int                                kDrivers = 8;
    std::vector<std::optional<ResidencyClaims::Decision>> decisions(kDrivers);
    std::atomic<int>                             arrived{ 0 };
    std::atomic<bool>                            published{ false };
    std::vector<std::thread>                     drivers;
    drivers.reserve(kDrivers);

    for (int index = 0; index < kDrivers; ++index) {
        drivers.emplace_back([&table, content, &decisions, &arrived, &published, index]() {
            decisions[static_cast<std::size_t>(index)].emplace(
                table.admit(content, static_cast<FrameDriverId>(index + 1U)));
            arrived.fetch_add(1);
            while (!published.load()) {
                std::this_thread::yield();
            }
        });
    }
    while (arrived.load() != kDrivers) {
        std::this_thread::yield();
    }
    published.store(true);
    for (std::thread& driver : drivers) {
        driver.join();
    }

    int builds = 0;
    int copies = 0;
    int owner  = -1;
    for (std::size_t index = 0; index < decisions.size(); ++index) {
        ASSERT_TRUE(decisions[index].has_value());
        if (decisions[index]->kind == ResidencyClaims::Decision::Kind::Build) {
            ++builds;
            owner = static_cast<int>(index);
        }
        else {
            EXPECT_EQ(decisions[index]->kind, ResidencyClaims::Decision::Kind::Copy);
            ++copies;
        }
    }
    EXPECT_EQ(builds, 1) << "more than one driver was told to build the same key";
    EXPECT_EQ(copies, kDrivers - 1);

    ASSERT_GE(owner, 0);
    EXPECT_TRUE(decisions[static_cast<std::size_t>(owner)]->claim.publish());
    EXPECT_EQ(table.stateOf(content), ResidencyClaims::State::Resident);
}
