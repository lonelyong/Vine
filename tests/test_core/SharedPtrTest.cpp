#include <gtest/gtest.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include <vine/RefCounted.hpp>
#include <vine/intrusive_ptr.hpp>
#include <vine/ptr.hpp>

using vn::sptr;
using vn::wptr;

namespace
{

struct LayoutReference {
    std::uint64_t a{ 0 };
    void*         b{ nullptr };
};

struct LayoutPayload {
    std::uint64_t a{ 0 };
    void*         b{ nullptr };
};

struct AllocationProbe {
    static inline int class_allocations{ 0 };

    int value{ 0 };

    static void* operator new(std::size_t size)
    {
        ++class_allocations;
        return ::operator new(size);
    }

    static void operator delete(void* pointer) noexcept
    {
        ::operator delete(pointer);
    }
};

struct Tracked {
    static inline int live{ 0 };

    int value{ 0 };

    Tracked()
    {
        ++live;
    }

    explicit Tracked(int v)
      : value(v)
    {
        ++live;
    }

    ~Tracked()
    {
        --live;
    }
};

struct RacePayload {
    std::uint64_t value{ 0 };

    explicit RacePayload(std::uint64_t v)
      : value(v)
    {}
};

struct LeadingProbe {
    static inline int live{ 0 };

    int marker{ 0x11 };

    LeadingProbe()
    {
        ++live;
    }

    ~LeadingProbe()
    {
        --live;
    }
};

struct PlainBaseProbe {
    static inline int live{ 0 };

    int base_value{ 0x22 };

    PlainBaseProbe()
    {
        ++live;
    }

    ~PlainBaseProbe()
    {
        --live;
    }
};

struct DerivedProbe : PlainBaseProbe {
    static inline int live{ 0 };

    int derived_value{ 0x33 };

    DerivedProbe()
    {
        ++live;
    }

    ~DerivedProbe()
    {
        --live;
    }
};

struct MixedProbe : LeadingProbe, PlainBaseProbe {
    static inline int live{ 0 };

    int mixed_value{ 0x44 };

    MixedProbe()
    {
        ++live;
    }

    ~MixedProbe()
    {
        --live;
    }
};

struct PolyBase {
    static inline int live_base{ 0 };

    PolyBase()
    {
        ++live_base;
    }

    virtual ~PolyBase()
    {
        --live_base;
    }
};

struct PolyDerived : PolyBase {
    static inline int live_derived{ 0 };

    int extra{ 7 };

    PolyDerived()
    {
        ++live_derived;
    }

    ~PolyDerived() override
    {
        --live_derived;
    }
};

struct PolyOther : PolyBase {
    static inline int live_other{ 0 };

    PolyOther()
    {
        ++live_other;
    }

    ~PolyOther() override
    {
        --live_other;
    }
};

struct FreeValue {
    int value{ 0 };
};

struct ThrowingPayload {
    static inline int constructed{ 0 };
    static inline int destroyed{ 0 };

    explicit ThrowingPayload(bool should_throw)
    {
        ++constructed;
        if (should_throw) {
            throw 42;
        }
    }

    ~ThrowingPayload()
    {
        ++destroyed;
    }
};

struct alignas(64) OverAlignedPayload {
    std::uint64_t value{ 7 };
};

struct IncompletePayload;

struct SelfAware {
    static inline int live{ 0 };

    int  value{ 0 };
    bool unbound_in_constructor{ false };

    explicit SelfAware(int v)
      : value(v)
    {
        unbound_in_constructor = vn::weakThis(this).expired();
        ++live;
    }

    ~SelfAware()
    {
        --live;
    }

    wptr<SelfAware> weak() noexcept
    {
        return vn::weakThis(this);
    }

    wptr<const SelfAware> weak() const noexcept
    {
        return vn::weakThis(this);
    }
};

struct LifetimeProbe {
    static inline int live{ 0 };

    LifetimeProbe()
    {
        ++live;
    }

    ~LifetimeProbe()
    {
        --live;
    }
};

struct DestructorWeakProbe {
    static inline int  live{ 0 };
    static inline bool lock_was_empty{ false };

    wptr<DestructorWeakProbe> member_weak;

    DestructorWeakProbe()
    {
        ++live;
    }

    ~DestructorWeakProbe()
    {
        auto       guard      = member_weak;
        auto       self_guard = vn::weakThis(this);
        const auto emptied    = guard.expired() && !guard.lock() && self_guard.expired() && !self_guard.lock();
        guard.reset();
        self_guard.reset();
        member_weak.reset();
        lock_was_empty = emptied;
        --live;
    }
};

struct LegacyRef : vn::RefCounted<LegacyRef> {
    int value{ 0 };
};

static_assert(sizeof(LayoutPayload) == sizeof(LayoutReference), "ownership must not change the payload layout");
static_assert(alignof(LayoutPayload) == alignof(LayoutReference), "ownership must not change the payload alignment");
static_assert(sizeof(sptr<LayoutPayload>) == 2U * sizeof(void*), "sptr stores a block pointer and a payload pointer");
static_assert(sizeof(wptr<LayoutPayload>) == 2U * sizeof(void*), "wptr stores a block pointer and a payload pointer");
static_assert(sizeof(vn::detail::ControlBlock) == 2U * sizeof(void*) + 2U * sizeof(std::uint32_t), "ControlBlock layout budget");
static_assert(vn::detail::blockPayloadOffset<LayoutPayload>() % alignof(LayoutPayload) == 0U, "payload must be aligned");
static_assert(vn::detail::blockPayloadOffset<LayoutPayload>() % alignof(vn::detail::ControlBlock) == 0U, "block must be aligned");
static_assert(!std::is_constructible_v<sptr<FreeValue>, FreeValue*>, "raw pointer adoption is forbidden");
static_assert(!std::is_convertible_v<FreeValue*, sptr<FreeValue>>, "raw pointer conversion is forbidden");
static_assert(!std::is_constructible_v<sptr<FreeValue>, FreeValue&>, "object adoption is forbidden");
static_assert(!std::is_convertible_v<FreeValue*, wptr<FreeValue>>, "raw pointer conversion to weak is forbidden");
static_assert(!std::is_constructible_v<wptr<FreeValue>, FreeValue*>, "raw pointer adoption by weak is forbidden");
static_assert(!std::is_constructible_v<sptr<FreeValue>, std::shared_ptr<FreeValue>>, "std shared ownership does not convert");
static_assert(!std::is_convertible_v<std::shared_ptr<FreeValue>, sptr<FreeValue>>, "std shared ownership does not convert");
static_assert(!std::is_constructible_v<sptr<FreeValue>, std::unique_ptr<FreeValue>>, "unique ownership does not convert");
static_assert(std::is_copy_constructible_v<sptr<FreeValue>>, "copying a handle is allowed");
static_assert(std::is_move_constructible_v<sptr<FreeValue>>, "moving a handle is allowed");
static_assert(std::is_constructible_v<wptr<FreeValue>, const sptr<FreeValue>&>, "weak construction from strong is allowed");
static_assert(std::is_convertible_v<sptr<FreeValue>, wptr<FreeValue>>, "strong to weak conversion is allowed");
static_assert(!std::is_convertible_v<wptr<FreeValue>, FreeValue*>, "weak handles expose no raw pointer");
static_assert(!std::is_convertible_v<wptr<FreeValue>, sptr<FreeValue>>, "weak handles upgrade only through lock()");
static_assert(std::is_constructible_v<sptr<FreeValue>, std::nullptr_t>, "nullptr constructs an empty handle");
static_assert(!std::is_convertible_v<vn::sptr<LegacyRef>, vn::intrusive_ptr<LegacyRef>>, "no conversion to legacy intrusive");
static_assert(!std::is_convertible_v<vn::intrusive_ptr<LegacyRef>, sptr<LegacyRef>>, "no conversion from legacy intrusive");
static_assert(!std::is_constructible_v<sptr<LegacyRef>, const vn::intrusive_ptr<LegacyRef>&>, "no construction from legacy intrusive");
static_assert(!std::is_constructible_v<vn::intrusive_ptr<LegacyRef>, const sptr<LegacyRef>&>, "no construction to legacy intrusive");
static_assert(!std::is_convertible_v<vn::weak_intrusive_ptr<LegacyRef>, wptr<LegacyRef>>, "no conversion from legacy weak");
static_assert(!std::is_constructible_v<wptr<LegacyRef>, const vn::weak_intrusive_ptr<LegacyRef>&>, "no weak construction from legacy");
static_assert(noexcept(std::declval<sptr<LayoutPayload>&>().reset()), "reset is noexcept");
static_assert(noexcept(std::declval<sptr<LayoutPayload>&>().swap(std::declval<sptr<LayoutPayload>&>())), "swap is noexcept");
static_assert(noexcept(std::declval<const sptr<LayoutPayload>&>().useCount()), "useCount is noexcept");
static_assert(noexcept(std::declval<const wptr<LayoutPayload>&>().lock()), "lock is noexcept");
static_assert(noexcept(std::declval<const wptr<LayoutPayload>&>().expired()), "expired is noexcept");

} // namespace

/**
 * @brief The factory uses one contiguous block-plus-payload layout and leaves T's size unchanged.
 */
TEST(SharedPtrTest, SingleAllocationAndLayout)
{
    static_assert(sizeof(LayoutPayload) == sizeof(LayoutReference));
    static_assert(vn::detail::blockPayloadOffset<LayoutPayload>() >= sizeof(vn::detail::ControlBlock));
    static_assert(vn::detail::blockPayloadAlignment<OverAlignedPayload>() == alignof(OverAlignedPayload));

    AllocationProbe::class_allocations = 0;
    auto owner                         = vn::make_shared<AllocationProbe>();
    ASSERT_TRUE(owner);
    owner->value = 42;
    EXPECT_EQ(owner->value, 42);
    EXPECT_EQ(AllocationProbe::class_allocations, 0) << "make_shared must not call the payload's class allocation function";
    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(owner.get()) % alignof(AllocationProbe), 0U);
    owner.reset();
    EXPECT_EQ(AllocationProbe::class_allocations, 0);
}

/**
 * @brief Strong handles copy, move, swap, reset and destroy the payload on the last release.
 */
TEST(SharedPtrTest, StrongHandleLifecycle)
{
    Tracked::live = 0;
    {
        sptr<Tracked> empty;
        EXPECT_FALSE(empty);
        EXPECT_FALSE(empty.hasValue());
        EXPECT_EQ(empty.get(), nullptr);
        EXPECT_EQ(empty.useCount(), 0U);

        sptr<Tracked> from_null(nullptr);
        EXPECT_FALSE(from_null);

        auto owner = vn::make_shared<Tracked>(7);
        ASSERT_TRUE(owner);
        EXPECT_TRUE(owner.hasValue());
        EXPECT_EQ(owner->value, 7);
        EXPECT_EQ((*owner).value, 7);
        EXPECT_EQ(owner.useCount(), 1U);
        EXPECT_EQ(Tracked::live, 1);

        sptr<Tracked> copy(owner);
        EXPECT_EQ(copy.get(), owner.get());
        EXPECT_EQ(owner.useCount(), 2U);

        sptr<Tracked> moved(std::move(copy));
        EXPECT_FALSE(copy);
        EXPECT_EQ(copy.useCount(), 0U);
        EXPECT_EQ(moved.get(), owner.get());
        EXPECT_EQ(owner.useCount(), 2U);

        sptr<Tracked> assigned;
        assigned = owner;
        EXPECT_EQ(owner.useCount(), 3U);
        assigned.reset();
        EXPECT_FALSE(assigned);
        EXPECT_EQ(owner.useCount(), 2U);

        owner.reset();
        EXPECT_EQ(Tracked::live, 1) << "moved still owns the object";
        EXPECT_EQ(moved.useCount(), 1U);
        moved.reset();
        EXPECT_EQ(Tracked::live, 0);

        auto first  = vn::make_shared<Tracked>(1);
        auto second = vn::make_shared<Tracked>(2);
        Tracked* const first_pointer  = first.get();
        Tracked* const second_pointer = second.get();
        first.swap(second);
        EXPECT_EQ(first.get(), second_pointer);
        EXPECT_EQ(second.get(), first_pointer);
        EXPECT_EQ(first->value, 2);
        EXPECT_EQ(second->value, 1);
        EXPECT_EQ(first.useCount(), 1U);
        EXPECT_EQ(second.useCount(), 1U);
    }
    EXPECT_EQ(Tracked::live, 0);
}

/**
 * @brief A weak handle locks while alive and expires permanently after the last strong release.
 */
TEST(SharedPtrTest, WeakLockAndExpiry)
{
    Tracked::live = 0;
    wptr<Tracked> empty;
    EXPECT_TRUE(empty.expired());
    EXPECT_FALSE(empty.lock());
    EXPECT_FALSE(empty.lock());

    wptr<Tracked> weak;
    {
        auto owner = vn::make_shared<Tracked>(11);
        weak       = owner;
        EXPECT_FALSE(weak.expired());

        auto locked = weak.lock();
        ASSERT_TRUE(locked);
        EXPECT_EQ(locked.get(), owner.get());
        EXPECT_EQ(owner.useCount(), 2U);

        owner.reset();
        EXPECT_FALSE(weak.expired()) << "locked keeps the payload alive";
        EXPECT_EQ(Tracked::live, 1);
        locked.reset();
        EXPECT_TRUE(weak.expired());
        EXPECT_EQ(Tracked::live, 0);
    }

    EXPECT_TRUE(weak.expired());
    for (int i = 0; i < 32; ++i) {
        EXPECT_FALSE(weak.lock());
        EXPECT_TRUE(weak.expired());
    }

    wptr<Tracked> copy(weak);
    EXPECT_TRUE(copy.expired());
    EXPECT_FALSE(copy.lock());
    copy.reset();
    EXPECT_TRUE(copy.expired());

    auto first  = vn::make_shared<Tracked>(1);
    auto second = vn::make_shared<Tracked>(2);
    wptr<Tracked> weak_first(first);
    wptr<Tracked> weak_second(second);
    weak_first.swap(weak_second);
    EXPECT_TRUE(weak_first.expired() == false);
    EXPECT_TRUE(weak_second.expired() == false);
    EXPECT_EQ(weak_first.lock()->value, 2);
    EXPECT_EQ(weak_second.lock()->value, 1);
}

/**
 * @brief A last strong release racing a lock() never yields a dangling or resurrected object.
 */
TEST(SharedPtrTest, LockRacesWithLastRelease)
{
    constexpr int k_rounds = 1000;
    std::atomic<int> failures{ 0 };

    for (int round = 0; round < k_rounds; ++round) {
        auto                   owner = vn::make_shared<RacePayload>(0xCAFEBABEU);
        wptr<RacePayload>      weak(owner);
        std::atomic<bool>      start{ false };
        std::atomic<int>       acquired{ 0 };
        std::atomic<int>       empty{ 0 };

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
        EXPECT_GE(acquired.load() + empty.load(), 1);
        EXPECT_TRUE(weak.expired());
        EXPECT_FALSE(weak.lock());
    }

    EXPECT_EQ(failures.load(), 0);
}

/**
 * @brief Base conversions preserve the block, and the exact factory-created type is destroyed through a base handle.
 */
TEST(SharedPtrTest, BaseConversionAndExactDestruction)
{
    PlainBaseProbe::live = 0;
    DerivedProbe::live   = 0;
    {
        auto derived = vn::make_shared<DerivedProbe>();
        sptr<PlainBaseProbe> base(derived);
        EXPECT_EQ(base.get(), static_cast<PlainBaseProbe*>(derived.get()));
        EXPECT_EQ(base.useCount(), 2U);

        auto down = vn::static_pointer_cast<DerivedProbe>(base);
        ASSERT_TRUE(down);
        EXPECT_EQ(down.get(), derived.get());
        EXPECT_EQ(base.useCount(), 3U);
        down.reset();

        derived.reset();
        EXPECT_EQ(DerivedProbe::live, 1) << "the base handle keeps the complete object alive";
        EXPECT_EQ(PlainBaseProbe::live, 1);
        EXPECT_EQ(base.useCount(), 1U);
        base.reset();
        EXPECT_EQ(DerivedProbe::live, 0);
        EXPECT_EQ(PlainBaseProbe::live, 0);
    }

    LeadingProbe::live   = 0;
    PlainBaseProbe::live = 0;
    MixedProbe::live     = 0;
    {
        auto mixed = vn::make_shared<MixedProbe>();
        sptr<PlainBaseProbe> base(mixed);
        EXPECT_NE(static_cast<void*>(base.get()), static_cast<void*>(mixed.get()));

        wptr<PlainBaseProbe> weak_base(base);
        auto locked = weak_base.lock();
        ASSERT_TRUE(locked);
        EXPECT_EQ(locked.get(), base.get());
        EXPECT_EQ(locked.useCount(), 3U);
        EXPECT_EQ(MixedProbe::live, 1);
        locked.reset();

        mixed.reset();
        EXPECT_EQ(MixedProbe::live, 1);
        EXPECT_EQ(LeadingProbe::live, 1);
        EXPECT_EQ(PlainBaseProbe::live, 1);
        base.reset();
        EXPECT_EQ(MixedProbe::live, 0);
        EXPECT_EQ(LeadingProbe::live, 0);
        EXPECT_EQ(PlainBaseProbe::live, 0);
        EXPECT_TRUE(weak_base.expired());
        EXPECT_FALSE(weak_base.lock());
    }

    PolyBase::live_base       = 0;
    PolyDerived::live_derived = 0;
    PolyOther::live_other     = 0;
    {
        auto derived = vn::make_shared<PolyDerived>();
        sptr<PolyBase> base(derived);

        auto back = vn::dynamic_pointer_cast<PolyDerived>(base);
        ASSERT_TRUE(back);
        EXPECT_EQ(back.get(), derived.get());
        EXPECT_EQ(base.useCount(), 3U);

        auto failed = vn::dynamic_pointer_cast<PolyOther>(base);
        EXPECT_FALSE(failed);
        EXPECT_EQ(base.useCount(), 3U) << "a failed cast leaves the source untouched";
        EXPECT_EQ(PolyDerived::live_derived, 1);

        sptr<const PolyDerived> const_handle = back;
        auto mutable_handle                  = vn::const_pointer_cast<PolyDerived>(const_handle);
        ASSERT_TRUE(mutable_handle);
        EXPECT_EQ(mutable_handle.get(), back.get());

        back.reset();
        const_handle.reset();
        mutable_handle.reset();
        EXPECT_EQ(base.useCount(), 2U);
        base.reset();
        derived.reset();
        EXPECT_EQ(PolyDerived::live_derived, 0);
        EXPECT_EQ(PolyBase::live_base, 0);
    }
}

/**
 * @brief A plain object, raw pointer, vector and std shared pointer cannot enter a factory handle.
 */
TEST(SharedPtrTest, FactoryOnlyConstruction)
{
    FreeValue stack_value{ 7 };
    std::vector<FreeValue> values(2);
    std::unique_ptr<FreeValue> unique(new FreeValue());
    auto shared = std::make_shared<FreeValue>();

    EXPECT_EQ(stack_value.value, 7);
    EXPECT_EQ(values.size(), 2U);
    EXPECT_TRUE(unique);
    EXPECT_TRUE(shared);

    auto owner = vn::make_shared<FreeValue>();
    sptr<FreeValue> copy(owner);
    EXPECT_EQ(owner.useCount(), 2U);
    auto weak = wptr<FreeValue>(owner);
    EXPECT_FALSE(weak.expired());
}

/**
 * @brief Over-aligned construction and throwing constructors allocate and clean up correctly.
 */
TEST(SharedPtrTest, AlignmentAndExceptionSafety)
{
    auto aligned = vn::make_shared<OverAlignedPayload>();
    ASSERT_TRUE(aligned);
    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(aligned.get()) % alignof(OverAlignedPayload), 0U);
    EXPECT_EQ(aligned->value, 7U);
    aligned.reset();

    ThrowingPayload::constructed = 0;
    ThrowingPayload::destroyed   = 0;
    EXPECT_THROW((void)vn::make_shared<ThrowingPayload>(true), int);
    EXPECT_EQ(ThrowingPayload::constructed, 1);
    EXPECT_EQ(ThrowingPayload::destroyed, 0) << "a throwing constructor must not invoke the destructor";
    {
        auto good = vn::make_shared<ThrowingPayload>(false);
        EXPECT_NE(good, nullptr);
        EXPECT_EQ(ThrowingPayload::constructed, 2);
    }
    EXPECT_EQ(ThrowingPayload::destroyed, 1);

    sptr<IncompletePayload> incomplete_owner;
    wptr<IncompletePayload> incomplete_weak;
    EXPECT_FALSE(incomplete_owner);
    EXPECT_TRUE(incomplete_weak.expired());
    sptr<IncompletePayload> copy = incomplete_owner;
    EXPECT_FALSE(copy);
    incomplete_owner = std::move(copy);
    incomplete_weak  = wptr<IncompletePayload>();
    EXPECT_TRUE(incomplete_weak.expired());
}

/**
 * @brief weakThis(object) works for every factory object and is empty before the payload is published.
 */
TEST(SharedPtrTest, WeakThisFromObject)
{
    SelfAware::live = 0;
    EXPECT_TRUE(vn::weakThis<SelfAware>(nullptr).expired());
    {
        auto owner = vn::make_shared<SelfAware>(5);
        ASSERT_TRUE(owner);
        EXPECT_TRUE(owner->unbound_in_constructor);
        EXPECT_FALSE(owner->weak().expired());
        EXPECT_EQ(SelfAware::live, 1);

        auto weak  = owner->weak();
        auto guard = weak.lock();
        ASSERT_TRUE(guard);
        EXPECT_EQ(guard.get(), owner.get());
        EXPECT_EQ(owner.useCount(), 2U);

        const SelfAware& const_ref = *owner;
        auto const_weak = const_ref.weak();
        auto const_guard = const_weak.lock();
        ASSERT_TRUE(const_guard);
        EXPECT_EQ(const_guard.get(), owner.get());
        EXPECT_EQ(owner.useCount(), 3U);

        owner.reset();
        EXPECT_EQ(SelfAware::live, 1);
        EXPECT_FALSE(weak.expired());
        guard.reset();
        const_guard.reset();
        EXPECT_EQ(SelfAware::live, 0);
        EXPECT_TRUE(weak.expired());
        EXPECT_FALSE(weak.lock());
        EXPECT_FALSE(const_weak.lock());
    }
    EXPECT_EQ(SelfAware::live, 0);
}

/**
 * @brief The new system and the frozen legacy hierarchy have no conversion between them.
 */
TEST(SharedPtrTest, NoLegacyInterop)
{
    auto legacy = vn::make_intrusive<LegacyRef>();
    ASSERT_TRUE(legacy);
    legacy->value = 4;
    EXPECT_EQ(legacy->value, 4);
    EXPECT_EQ(legacy->useCount(), 1UL);
    legacy.reset();

    auto owner = vn::make_shared<LegacyRef>();
    EXPECT_EQ(owner.useCount(), 1U);
    owner.reset();
}

/**
 * @brief The destructor runs at strong zero while weak handles exist, and weak handles survive into the destructor.
 */
TEST(SharedPtrTest, DestructionAndReclamation)
{
    LifetimeProbe::live = 0;
    {
        auto owner       = vn::make_shared<LifetimeProbe>();
        wptr<LifetimeProbe> weak(owner);
        EXPECT_EQ(LifetimeProbe::live, 1);
        owner.reset();
        EXPECT_EQ(LifetimeProbe::live, 0);
        EXPECT_TRUE(weak.expired());
        EXPECT_FALSE(weak.lock());
    }
    EXPECT_EQ(LifetimeProbe::live, 0);

    DestructorWeakProbe::live         = 0;
    DestructorWeakProbe::lock_was_empty = false;
    {
        auto owner = vn::make_shared<DestructorWeakProbe>();
        wptr<DestructorWeakProbe> external(owner);
        owner->member_weak = external;
        owner.reset();
        EXPECT_EQ(DestructorWeakProbe::live, 0);
        EXPECT_TRUE(DestructorWeakProbe::lock_was_empty);
        EXPECT_TRUE(external.expired());
        EXPECT_FALSE(external.lock());
    }
    EXPECT_EQ(DestructorWeakProbe::live, 0);
}

/**
 * @brief The handle size and alignment budget stays what the design promises before migrating hot paths.
 */
TEST(SharedPtrTest, CostBudget)
{
    static_assert(sizeof(sptr<LayoutPayload>) == 2U * sizeof(void*));
    static_assert(sizeof(wptr<LayoutPayload>) == 2U * sizeof(void*));
    static_assert(sizeof(vn::detail::ControlBlock) == 2U * sizeof(void*) + 2U * sizeof(std::uint32_t));
    static_assert(std::is_nothrow_destructible_v<sptr<LayoutPayload>>);
    static_assert(std::is_nothrow_move_constructible_v<sptr<LayoutPayload>>);
    static_assert(std::is_nothrow_move_assignable_v<sptr<LayoutPayload>>);

    auto owner = vn::make_shared<LayoutPayload>();
    owner->a   = 0xDEADBEEFU;
    for (int i = 0; i < 10000; ++i) {
        auto copy = owner;
        ASSERT_EQ(owner.useCount(), 2U);
        ASSERT_EQ(copy->a, 0xDEADBEEFU);
    }
    EXPECT_EQ(owner.useCount(), 1U);
}
