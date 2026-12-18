#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>

#include <vine/RefCounted.hpp>
#include <vine/intrusive_ptr.hpp>

using vn::intrusive_ptr;
using vn::RefCounted;
using vn::weak_intrusive_ptr;

namespace
{

/**
 * @brief A reference-counted object used by the protocol and lifetime tests.
 */
struct Counted : RefCounted<Counted> {
    static inline std::atomic<int> live{ 0 };

    std::uint64_t value{ 0 };

    Counted() noexcept
    {
        ++live;
    }

    explicit Counted(std::uint64_t v) noexcept
        : value(v)
    {
        ++live;
    }

    ~Counted() noexcept
    {
        --live;
    }
};

/**
 * @brief One object that reports what its own destructor body sees through a weak handle.
 */
struct DestructorProbe : RefCounted<DestructorProbe> {
    static inline std::atomic<bool> lock_was_empty{ false };

    ~DestructorProbe() noexcept
    {
        lock_was_empty = !weakRef().lock();
    }
};

/**
 * @brief A thrower used to verify the allocation is freed when a constructor throws.
 */
struct Throwing : RefCounted<Throwing> {
    static inline std::atomic<int> constructed{ 0 };

    explicit Throwing(bool should_throw)
    {
        ++constructed;
        if (should_throw) {
            throw 42;
        }
    }
};

/**
 * @brief An over-aligned payload: its header displacement must preserve the 64-byte alignment.
 */
struct alignas(64) OverAligned : RefCounted<OverAligned> {
    std::uint64_t payload{ 7 };
};

/** @brief Plain payload with the same members as `WithMixin`, for the empty-base size check. */
struct Plain {
    std::uint64_t a{ 0 };
    void*         b{ nullptr };
};

/** @brief The same payload with the mixin; the empty base must add no bytes. */
struct WithMixin : RefCounted<WithMixin> {
    std::uint64_t a{ 0 };
    void*         b{ nullptr };
};

/**
 * @brief A polymorphic base that names the mixin, plus a further-derived type.
 *
 * The mixin's compile-time header displacement is chosen by `PolyBase`; the complete object is a `PolyDerived`, so
 * both the hidden ADL friends and the allocation function must agree on that displacement.
 */
struct PolyBase : RefCounted<PolyBase> {
    virtual ~PolyBase() = default;

    std::uint64_t value{ 0 };
};

struct PolyDerived final : PolyBase {
    std::uint64_t extra{ 0xABCDEF12U };
};

/**
 * @brief A second non-empty base placed before the mixin.
 *
 * `RefCounted<MixedBase>` is a secondary base here: the ADL friend receives the mixin subobject and must recover the
 * complete object before subtracting the monitor header.
 */
struct LeadingBase {
    virtual ~LeadingBase() = default;

    std::uint64_t marker{ 0xFEEDU };
};

struct MixedBase final : LeadingBase, RefCounted<MixedBase> {
    std::uint64_t value{ 9U };
};

} // namespace

/**
 * @brief A live weak handle's `lock()` returns the same object and keeps it alive; after death it answers null.
 */
TEST(WeakReferenceTest, LockAcquiresWhileAliveAndAnswersNullAfterDeath)
{
    weak_intrusive_ptr<Counted> weak;
    {
        auto owner = vn::make_intrusive<Counted>(11U);

        weak = owner->weakRef();
        ASSERT_FALSE(weak.expired());
        const auto locked = weak.lock();
        ASSERT_NE(locked, nullptr);
        EXPECT_EQ(locked.get(), owner.get());
        EXPECT_EQ(locked->value, 11U);
        EXPECT_EQ(owner->useCount(), 2U) << "the temporary lock owns one more strong reference";

        owner.reset();
        EXPECT_FALSE(weak.expired()) << "locked keeps the payload alive";
        EXPECT_EQ(Counted::live.load(), 1);
    }
    EXPECT_TRUE(weak.expired());
    EXPECT_EQ(weak.lock(), nullptr);
    EXPECT_EQ(Counted::live.load(), 0);
}

/**
 * @brief A default or nullptr handle is empty and expired with no monitor block of its own.
 */
TEST(WeakReferenceTest, ADefaultWeakHandleIsEmpty)
{
    const weak_intrusive_ptr<Counted> empty;
    const weak_intrusive_ptr<Counted> from_null(nullptr);

    EXPECT_TRUE(empty.expired());
    EXPECT_EQ(empty.lock(), nullptr);
    EXPECT_TRUE(from_null.expired());
    EXPECT_EQ(from_null.lock(), nullptr);
}

/**
 * @brief The last strong release racing a `lock()` never yields a dangling or resurrected object.
 */
TEST(WeakReferenceTest, LockRacesWithTheLastReleaseAndNeverYieldsZombie)
{
    constexpr int k_rounds = 2000;
    std::atomic<int> failures{ 0 };

    for (int round = 0; round < k_rounds; ++round) {
        auto                         owner = vn::make_intrusive<Counted>(0xCAFEBABEU);
        weak_intrusive_ptr<Counted> weak  = owner->weakRef();
        std::atomic<bool>            start{ false };
        std::atomic<int>             acquired{ 0 };
        std::atomic<int>             empty{ 0 };

        std::thread reader([&] {
            while (!start.load(std::memory_order_acquire)) {
            }
            for (int i = 0; i < 4; ++i) {
                const auto locked = weak.lock();
                if (!locked) {
                    ++empty;
                    continue;
                }
                if (locked->value != 0xCAFEBABEU) {
                    ++failures;
                }
                ++acquired;
            }
        });

        start.store(true, std::memory_order_release);
        owner.reset();
        reader.join();

        EXPECT_EQ(acquired.load() + empty.load(), 4);
        EXPECT_GE(empty.load() + acquired.load(), 1);
    }

    EXPECT_EQ(failures.load(), 0);
}

/**
 * @brief Once zero is observed, no later lock can succeed; zero is absorbing.
 */
TEST(WeakReferenceTest, DeadIsAbsorbing)
{
    weak_intrusive_ptr<Counted> weak;
    {
        auto owner = vn::make_intrusive<Counted>();
        weak = owner->weakRef();
    }

    ASSERT_TRUE(weak.expired());
    for (int i = 0; i < 32; ++i) {
        EXPECT_EQ(weak.lock(), nullptr);
        EXPECT_TRUE(weak.expired());
    }
}

/**
 * @brief The payload destructor runs at the last strong release, before the last weak handle is dropped.
 */
TEST(WeakReferenceTest, TheDestructorRunsBeforeWeakHandlesAreDropped)
{
    Counted::live.store(0);
    weak_intrusive_ptr<Counted> weak;
    {
        auto owner = vn::make_intrusive<Counted>();
        weak = owner->weakRef();
        EXPECT_EQ(Counted::live.load(), 1);
    }
    EXPECT_EQ(Counted::live.load(), 0) << "the weak handle must not keep the payload alive";
    EXPECT_TRUE(weak.expired());
}

/**
 * @brief A weak handle may outlive its payload; the allocation is released with the last weak drop.
 */
TEST(WeakReferenceTest, TheAllocationIsFreedAtTheLastWeakDrop)
{
    Counted::live.store(0);
    weak_intrusive_ptr<Counted> weak;
    {
        auto owner = vn::make_intrusive<Counted>();
        weak = owner->weakRef();
    }
    EXPECT_EQ(Counted::live.load(), 0);
    EXPECT_TRUE(weak.expired());
    weak.reset();
    EXPECT_TRUE(weak.expired());
    EXPECT_EQ(Counted::live.load(), 0);
}

/**
 * @brief Copies of one handle and independently copied handles may be used on different threads.
 */
TEST(WeakReferenceTest, SeparateHandlesAreSafeAcrossThreads)
{
    Counted::live.store(0);
    auto                         owner = vn::make_intrusive<Counted>(5U);
    weak_intrusive_ptr<Counted> weak  = owner->weakRef();
    std::vector<std::thread>     workers;
    std::atomic<int>             acquired{ 0 };
    std::atomic<int>             wrong_value{ 0 };

    for (int t = 0; t < 8; ++t) {
        workers.emplace_back([&, t] {
            weak_intrusive_ptr<Counted> copy = weak;
            for (int i = 0; i < 200; ++i) {
                if (const auto locked = copy.lock()) {
                    if (locked->value != 5U) {
                        ++wrong_value;
                    }
                    ++acquired;
                }
            }
            if (t == 0) {
                owner.reset();
            }
        });
    }
    for (std::thread& worker : workers) {
        worker.join();
    }

    EXPECT_EQ(wrong_value.load(), 0);
    EXPECT_GT(acquired.load(), 0);
    EXPECT_TRUE(weak.expired());
    EXPECT_EQ(Counted::live.load(), 0);
}

/**
 * @brief Over-aligned allocation, aligned deletion and constructor-throw cleanup use the matching allocation path.
 */
TEST(WeakReferenceTest, OverAlignedAndThrowingConstructionFreeCorrectly)
{
    auto aligned = vn::make_intrusive<OverAligned>();
    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(aligned.get()) % alignof(OverAligned), 0U);
    EXPECT_EQ(aligned->payload, 7U);
    aligned.reset();

    Throwing::constructed.store(0);
    EXPECT_THROW((void)vn::make_intrusive<Throwing>(true), int);
    EXPECT_EQ(Throwing::constructed.load(), 1);
    auto good = vn::make_intrusive<Throwing>(false);
    EXPECT_NE(good, nullptr);
}

/**
 * @brief The empty mixin adds no bytes to the payload and `useCount()` reports the strong count.
 */
TEST(WeakReferenceTest, TheMixinAddsNoObjectBytes)
{
    static_assert(sizeof(WithMixin) == sizeof(Plain), "RefCounted must be an empty base");
    static_assert(alignof(WithMixin) == alignof(Plain), "RefCounted must not change payload alignment");
    static_assert(std::is_empty_v<RefCounted<WithMixin>>, "RefCounted must carry no data");

    auto owner = vn::make_intrusive<Counted>();
    EXPECT_EQ(owner->useCount(), 1U);
    {
        auto copy = owner;
        EXPECT_EQ(owner->useCount(), 2U);
    }
    EXPECT_EQ(owner->useCount(), 1U);
}

/**
 * @brief A class further derived from a RefCounted base shares the base's monitor header and is destroyed virtually.
 */
TEST(WeakReferenceTest, ADerivedClassSharesTheBaseMixinHeader)
{
    auto owner = vn::make_intrusive<PolyDerived>();
    owner->value = 77U;
    ASSERT_EQ(owner->useCount(), 1U);

    weak_intrusive_ptr<PolyBase> weak = owner->weakRef();
    ASSERT_FALSE(weak.expired());
    {
        const auto locked = weak.lock();
        ASSERT_NE(locked, nullptr);
        EXPECT_EQ(locked->value, 77U);
        const auto derived = vn::dynamic_pointer_cast<PolyDerived>(locked);
        ASSERT_NE(derived, nullptr);
        EXPECT_EQ(derived->extra, 0xABCDEF12U);
        EXPECT_EQ(owner->useCount(), 3U);
    }
    EXPECT_EQ(owner->useCount(), 1U);

    owner.reset();
    EXPECT_TRUE(weak.expired());
    EXPECT_EQ(weak.lock(), nullptr);
}

/**
 * @brief A mixin subobject after another base still recovers the complete object before reading its header.
 */
TEST(WeakReferenceTest, ASecondaryRefCountedBaseFindsTheHeaderThroughTheMixin)
{
    auto owner = vn::make_intrusive<MixedBase>();
    ASSERT_EQ(owner->useCount(), 1U);

    weak_intrusive_ptr<MixedBase> weak = owner->weakRef();
    ASSERT_FALSE(weak.expired());
    {
        const auto locked = weak.lock();
        ASSERT_NE(locked, nullptr);
        EXPECT_EQ(locked->value, 9U);
        EXPECT_EQ(locked->marker, 0xFEEDU);
    }
    owner.reset();
    EXPECT_TRUE(weak.expired());
}

/**
 * @brief A successful lock sees the writes published before the release that kept the object alive.
 */
TEST(WeakReferenceTest, ALockedObjectSeesWritesPublishedBeforeTheRelease)
{
    for (int i = 0; i < 1000; ++i) {
        auto owner  = vn::make_intrusive<Counted>(0U);
        auto keeper = owner;
        weak_intrusive_ptr<Counted> weak = owner->weakRef();
        owner->value = 0x12345678U;
        owner.reset(); // one strong release, while keeper keeps the payload alive

        const auto locked = weak.lock();
        ASSERT_NE(locked, nullptr);
        EXPECT_EQ(locked->value, 0x12345678U);
    }
}

/**
 * @brief A weak handle minted inside the destructor body already observes the payload as gone.
 */
TEST(WeakReferenceTest, WeakFromDestructorAnswersEmpty)
{
    DestructorProbe::lock_was_empty.store(false);
    {
        auto owner = vn::make_intrusive<DestructorProbe>();
    }
    EXPECT_TRUE(DestructorProbe::lock_was_empty.load());
}

/**
 * @brief Dropping every handle and owner leaves no live payload behind.
 */
TEST(WeakReferenceTest, NoAllocationSurvivesTheLastWeakDrop)
{
    Counted::live.store(0);
    for (int i = 0; i < 100; ++i) {
        auto owner = vn::make_intrusive<Counted>();
        weak_intrusive_ptr<Counted> weak = owner->weakRef();
        owner.reset();
        EXPECT_TRUE(weak.expired());
        weak.reset();
    }
    EXPECT_EQ(Counted::live.load(), 0);
}
