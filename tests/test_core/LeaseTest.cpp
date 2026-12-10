#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <memory>
#include <thread>

#include <vine/Lease.hpp>
#include <vine/RefCounted.hpp>
#include <vine/intrusive_ptr.hpp>

using vn::intrusive_ptr;
using vn::Lease;
using vn::RefCounted;

namespace
{

/**
 * @brief A minimal owner of a lease: the pattern a lease expects (one shared cell, cleared in the destructor).
 *
 * It is reference counted so a test can show the two halves separately - "the owner is read while it lives" and "the
 * lease did not keep it alive".
 */
struct Counted : RefCounted<Counted> {
    static inline int live = 0;

    Counted()
    {
        ++live;
        cell_->announceAlive(this);
    }

    ~Counted()
    {
        --live;
        cell_->announceDead(); // every lease handed out stops referring to this object HERE
    }

    Lease<Counted> lease() noexcept
    {
        return Lease<Counted>(cell_);
    }

    std::shared_ptr<vn::detail::LeaseCell<Counted>> cell_{ std::make_shared<vn::detail::LeaseCell<Counted>>() };
};

} // namespace

/**
 * @brief A lease names its owner while the owner lives.
 */
TEST(LeaseTest, ALeaseReadsItsOwnerWhileItLives)
{
    intrusive_ptr<Counted> owner(new Counted());
    Lease<Counted>         lease = owner->lease();

    EXPECT_EQ(lease.get(), owner.get());
    EXPECT_TRUE(static_cast<bool>(lease));
}

/**
 * @brief A default lease refers to nothing: "no owner" needs no special case at the use site.
 */
TEST(LeaseTest, ADefaultLeaseIsEmpty)
{
    const Lease<Counted> empty;

    EXPECT_EQ(empty.get(), nullptr);
    EXPECT_FALSE(static_cast<bool>(empty));
}

/**
 * @brief A lease answers nothing once its owner is destroyed, and reading it is safe.
 *
 * This is the whole difference from a raw pointer: the borrow stays usable (it answers nullptr) instead of becoming a
 * pointer into freed memory.
 */
TEST(LeaseTest, ALeaseAnswersNothingAfterItsOwnerIsGone)
{
    Lease<Counted> lease;
    {
        intrusive_ptr<Counted> owner(new Counted());
        lease = owner->lease();
        ASSERT_TRUE(static_cast<bool>(lease));
    }

    EXPECT_EQ(Counted::live, 0);
    EXPECT_EQ(lease.get(), nullptr) << "the cell is shared with the holder, so it outlives the owner";
    EXPECT_FALSE(static_cast<bool>(lease));
}

/**
 * @brief Copies of one lease share the validity bit, so they go invalid together.
 *
 * A lease is copied into whatever holds it (a pipeline's member, a captured handle); every copy must see the same
 * answer as the original, or "is it still there" would depend on which copy is asked.
 */
TEST(LeaseTest, EveryCopyOfALeaseGoesInvalidWithItsOwner)
{
    Lease<Counted> first;
    Lease<Counted> second;
    {
        intrusive_ptr<Counted> owner(new Counted());
        first  = owner->lease();
        second = first;
        ASSERT_EQ(first.get(), second.get());
        ASSERT_TRUE(static_cast<bool>(second));
    }

    EXPECT_EQ(first.get(), nullptr);
    EXPECT_EQ(second.get(), nullptr);
}

/**
 * @brief A lease never extends a lifetime: dropping the owner destroys it even while a lease is held.
 *
 * This is the defect the type exists to close. Before it, a holder that had to be safe held an OWNING reference to
 * the object it borrowed, which kept that object alive from below - a "released" owner lived on for as long as
 * anything it had served still existed.
 */
TEST(LeaseTest, ALeaseDoesNotKeepItsOwnerAlive)
{
    Lease<Counted> lease;
    {
        intrusive_ptr<Counted> owner(new Counted());
        lease = owner->lease();

        EXPECT_EQ(Counted::live, 1);
        EXPECT_EQ(owner->useCount(), 1u) << "the lease itself must not touch the reference count";
    }

    EXPECT_EQ(Counted::live, 0) << "a lease is a borrow: it never decides when the owner dies";
    EXPECT_EQ(lease.get(), nullptr);
}

namespace
{

bool s_probe_saw_alive{ false };

/**
 * @brief An owner asked for its own liveness by a member's destructor: the ordering witness below.
 */
struct Ordered : RefCounted<Ordered>
{
    /**
     * @brief A member that asks the lease while IT is being destroyed.
     *
     * It is declared AFTER the cell on purpose: members are destroyed in reverse declaration order, so this one dies
     * first and the cell it reads is still there.
     */
    struct Prober
    {
        Ordered* owner;

        ~Prober()
        {
            s_probe_saw_alive = (owner->lease().get() != nullptr);
        }
    };

    Ordered()
    {
        cell_->announceAlive(this);
    }

    ~Ordered()
    {
        // THE RULE (see detail::LeaseCell::announceDead): "gone" is stated in the BODY, before any member is released.
        cell_->announceDead();
    }

    [[nodiscard]] Lease<Ordered> lease() noexcept
    {
        return Lease<Ordered>(cell_);
    }

    std::shared_ptr<vn::detail::LeaseCell<Ordered>> cell_{ std::make_shared<vn::detail::LeaseCell<Ordered>>() };
    Prober                                           prober_{ this };
};

} // namespace

/**
 * @brief Every holder of ONE cell reads the same death, and none of them extends the owner's life.
 *
 * This is the shape a cache uses: N entries hold leases of one watched value, they share one cell, and a death costs
 * one store however many hold it - no list to walk, no registration to undo, no per-holder allocation.
 */
TEST(LeaseTest, EveryHolderOfOneCellSeesTheDeathAtOnce)
{
    constexpr std::size_t                 k_holders = 4;
    std::array<Lease<Counted>, k_holders> holders{};
    {
        intrusive_ptr<Counted> owner(new Counted());
        for (Lease<Counted>& holder : holders) {
            holder = owner->lease();
            ASSERT_EQ(holder.get(), owner.get());
        }

        EXPECT_EQ(owner->useCount(), 1u) << "four holders take no reference of their own";
    }

    for (const Lease<Counted>& holder : holders) {
        EXPECT_EQ(holder.get(), nullptr) << "one death, read by every holder";
    }
    EXPECT_EQ(Counted::live, 0);
}

/**
 * @brief The owner states "gone" in its destructor body, before the members it owns are released.
 *
 * The case is the executable form of the rule (detail::LeaseCell::announceDead): a member that asks while it is being
 * destroyed must already read "gone". Stated from a base class or a later-released member instead, the answer would
 * still name an object whose members are half gone.
 */
TEST(LeaseTest, GoneIsStatedBeforeTheOwnersMembersAreDestroyed)
{
    s_probe_saw_alive = true; // sentinel: the prober overwrites it with what it actually read
    {
        intrusive_ptr<Ordered> owner(new Ordered());
        ASSERT_NE(owner->lease().get(), nullptr);
    }

    EXPECT_FALSE(s_probe_saw_alive) << "a member released after the body must already read 'gone'";
}

/**
 * @brief A holder may ask from another thread while the owner dies on its own thread.
 *
 * The witness for the release/acquire pair in detail::LeaseCell: with a plain pointer the owner's store and this
 * reader's load are a data race (ThreadSanitizer reports it), and a reader could keep a stale answer.
 */
TEST(LeaseTest, AHolderMayAskFromAnotherThreadWhileTheOwnerDies)
{
    Lease<Counted>    lease;
    std::atomic<long> asks{ 0 };
    std::atomic<bool> saw_gone{ false };

    {
        intrusive_ptr<Counted> owner(new Counted());
        lease = owner->lease();

        std::thread reader([&] {
            // BOUNDED, so a broken cell fails the case instead of hanging the suite.
            for (long round = 0; round < 100000000L && !saw_gone.load(std::memory_order_relaxed); ++round) {
                asks.store(round, std::memory_order_relaxed);
                if (lease.get() == nullptr) {
                    saw_gone.store(true, std::memory_order_relaxed);
                }
            }
        });

        while (asks.load(std::memory_order_relaxed) < 1000L) {
        }
        owner = intrusive_ptr<Counted>(); // the last release happens HERE, on this thread
        reader.join();
    }

    EXPECT_TRUE(saw_gone.load()) << "the asking thread observes the death the owner's thread stated";
    EXPECT_EQ(lease.get(), nullptr);
}
