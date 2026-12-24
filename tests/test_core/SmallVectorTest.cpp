#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

#include <vine/SmallVector.hpp>

using namespace vn;

namespace
{

struct ThrowingMoveCopyable {
    inline static int copies_before_throw  = -1;
    inline static int moves_before_throw   = -1;
    inline static int move_construct_count = 0;

    int value = 0;

    ThrowingMoveCopyable() = default;
    explicit ThrowingMoveCopyable(int input)
      : value(input)
    {}

    ThrowingMoveCopyable(const ThrowingMoveCopyable& other)
      : value(other.value)
    {
        if (copies_before_throw == 0)
            throw std::runtime_error("copy");
        if (copies_before_throw > 0)
            --copies_before_throw;
    }

    ThrowingMoveCopyable(ThrowingMoveCopyable&& other) noexcept(false)
      : value(other.value)
    {
        if (moves_before_throw == 0)
            throw std::runtime_error("move");
        if (moves_before_throw > 0)
            --moves_before_throw;
        ++move_construct_count;
        other.value = -1;
    }
};

struct ThrowingDefaultValue {
    inline static int constructs_before_throw = -1;

    int value = 7;

    ThrowingDefaultValue()
    {
        if (constructs_before_throw == 0)
            throw std::runtime_error("default");
        if (constructs_before_throw > 0)
            --constructs_before_throw;
    }
};

struct ThrowStateGuard {
    ~ThrowStateGuard()
    {
        ThrowingMoveCopyable::copies_before_throw       = -1;
        ThrowingMoveCopyable::moves_before_throw        = -1;
        ThrowingMoveCopyable::move_construct_count      = 0;
        ThrowingDefaultValue::constructs_before_throw   = -1;
    }
};

template <typename Vector>
bool dataLivesInsideObject(const Vector& vector)
{
    const auto* data = reinterpret_cast<const char*>(vector.data());
    const auto* base = reinterpret_cast<const char*>(&vector);
    return data >= base && data < base + sizeof(Vector);
}

static_assert(std::is_nothrow_move_constructible_v<SmallVector<int, 4>>);
static_assert(std::is_nothrow_move_assignable_v<SmallVector<int, 4>>);
static_assert(!std::is_copy_constructible_v<SmallVector<std::unique_ptr<int>, 4>>);
static_assert(!std::is_copy_assignable_v<SmallVector<std::unique_ptr<int>, 4>>);

} // namespace

TEST(SmallVector, defaultConstructEmpty)
{
    SmallVector<int, 8> v;
    EXPECT_TRUE(v.empty());
    EXPECT_EQ(v.size(), 0u);
    EXPECT_GE(v.capacity(), 8u);
}

TEST(SmallVector, pushBackAndAccess)
{
    SmallVector<int, 4> v;
    v.push_back(1);
    v.push_back(2);
    v.push_back(3);

    EXPECT_EQ(v.size(), 3u);
    EXPECT_EQ(v[0], 1);
    EXPECT_EQ(v[1], 2);
    EXPECT_EQ(v[2], 3);
    EXPECT_EQ(v.front(), 1);
    EXPECT_EQ(v.back(), 3);
}

TEST(SmallVector, pushBackBeyondInline)
{
    SmallVector<int, 2> v;
    v.push_back(1);
    v.push_back(2);
    v.push_back(3); // triggers heap allocation

    EXPECT_EQ(v.size(), 3u);
    EXPECT_EQ(v[0], 1);
    EXPECT_EQ(v[1], 2);
    EXPECT_EQ(v[2], 3);
    EXPECT_GT(v.capacity(), 2u);
}

TEST(SmallVector, popBack)
{
    SmallVector<int, 8> v;
    v.push_back(1);
    v.push_back(2);
    v.pop_back();

    EXPECT_EQ(v.size(), 1u);
    EXPECT_EQ(v.back(), 1);
}

TEST(SmallVector, clear)
{
    SmallVector<int, 8> v;
    v.push_back(1);
    v.push_back(2);
    v.clear();

    EXPECT_TRUE(v.empty());
    EXPECT_EQ(v.size(), 0u);
}

TEST(SmallVector, resizeGrow)
{
    SmallVector<int, 8> v;
    v.resize(5);

    EXPECT_EQ(v.size(), 5u);
    for (size_t i = 0; i < 5; ++i) EXPECT_EQ(v[i], 0); // default-constructed ints
}

TEST(SmallVector, resizeShrink)
{
    SmallVector<int, 8> v;
    v.push_back(1);
    v.push_back(2);
    v.push_back(3);
    v.resize(1);

    EXPECT_EQ(v.size(), 1u);
    EXPECT_EQ(v[0], 1);
}

TEST(SmallVector, copyConstructor)
{
    SmallVector<int, 4> a;
    a.push_back(10);
    a.push_back(20);

    SmallVector<int, 4> b(a);
    EXPECT_EQ(b.size(), 2u);
    EXPECT_EQ(b[0], 10);
    EXPECT_EQ(b[1], 20);
}

TEST(SmallVector, copyAssignment)
{
    SmallVector<int, 4> a;
    a.push_back(1);
    a.push_back(2);

    SmallVector<int, 4> b;
    b.push_back(99);
    b = a;

    EXPECT_EQ(b.size(), 2u);
    EXPECT_EQ(b[0], 1);
    EXPECT_EQ(b[1], 2);
}

TEST(SmallVector, moveConstructor)
{
    SmallVector<int, 4> a;
    a.push_back(5);
    a.push_back(6);

    SmallVector<int, 4> b(std::move(a));
    EXPECT_EQ(b.size(), 2u);
    EXPECT_EQ(b[0], 5);
    EXPECT_EQ(b[1], 6);
    EXPECT_TRUE(a.empty()); // moved-from
}

TEST(SmallVector, moveAssignment)
{
    SmallVector<int, 4> a;
    a.push_back(7);
    a.push_back(8);

    SmallVector<int, 4> b;
    b.push_back(99);
    b = std::move(a);

    EXPECT_EQ(b.size(), 2u);
    EXPECT_EQ(b[0], 7);
    EXPECT_EQ(b[1], 8);
}

TEST(SmallVector, emplaceBack)
{
    SmallVector<std::string, 4> v;
    v.emplace_back(3, 'x');

    EXPECT_EQ(v.size(), 1u);
    EXPECT_EQ(v[0], "xxx");
}

TEST(SmallVector, atBoundsCheck)
{
    SmallVector<int, 4> v;
    v.push_back(1);
    v.push_back(2);

    EXPECT_EQ(v.at(0), 1);
    EXPECT_EQ(v.at(1), 2);
    EXPECT_THROW(v.at(2), std::out_of_range);
}

TEST(SmallVector, iteratorLoop)
{
    SmallVector<int, 4> v;
    v.push_back(1);
    v.push_back(2);
    v.push_back(3);

    int sum = 0;
    for (auto x : v) sum += x;
    EXPECT_EQ(sum, 6);
}

TEST(SmallVector, constIterator)
{
    SmallVector<int, 4> v;
    v.push_back(10);
    v.push_back(20);

    const auto& cv  = v;
    int         sum = 0;
    for (auto it = cv.cbegin(); it != cv.cend(); ++it) sum += *it;
    EXPECT_EQ(sum, 30);
}

TEST(SmallVector, initializerList)
{
    SmallVector<int, 8> v = { 1, 2, 3, 4, 5 };
    EXPECT_EQ(v.size(), 5u);
    for (int i = 0; i < 5; ++i) EXPECT_EQ(v[i], i + 1);
}

TEST(SmallVector, nonTrivialType)
{
    SmallVector<std::string, 3> v;
    v.push_back("hello");
    v.push_back("world");

    EXPECT_EQ(v.size(), 2u);
    EXPECT_EQ(v[0], "hello");
    EXPECT_EQ(v[1], "world");
}

TEST(SmallVector, dataAccess)
{
    SmallVector<int, 4> v;
    v.push_back(1);
    v.push_back(2);
    v.push_back(3);

    int* p = v.data();
    EXPECT_EQ(p[0], 1);
    EXPECT_EQ(p[1], 2);
    EXPECT_EQ(p[2], 3);
}

TEST(SmallVector, reserve)
{
    SmallVector<int, 2> v;
    v.reserve(10);
    EXPECT_GE(v.capacity(), 10u);
    EXPECT_TRUE(v.empty());
}

TEST(SmallVector, explicitCountConstructor)
{
    SmallVector<int, 4> v(3);
    EXPECT_EQ(v.size(), 3u);
    EXPECT_EQ(v[0], 0);
    EXPECT_EQ(v[1], 0);
    EXPECT_EQ(v[2], 0);
}

TEST(SmallVector, popBackOnEmpty)
{
    SmallVector<int, 4> v;
    v.pop_back(); // should be a no-op
    EXPECT_TRUE(v.empty());
    EXPECT_EQ(v.size(), 0u);
}

TEST(SmallVector, selfAssignment)
{
    SmallVector<int, 4> v;
    v.push_back(1);
    v.push_back(2);
    v = v;
    EXPECT_EQ(v.size(), 2u);
    EXPECT_EQ(v[0], 1);
    EXPECT_EQ(v[1], 2);
}

TEST(SmallVector, copyConstructorHeapSource)
{
    SmallVector<int, 2> a;
    a.push_back(1);
    a.push_back(2);
    a.push_back(3); // now on heap

    SmallVector<int, 2> b(a);
    EXPECT_EQ(b.size(), 3u);
    EXPECT_EQ(b[0], 1);
    EXPECT_EQ(b[1], 2);
    EXPECT_EQ(b[2], 3);
    // b should also be on heap (copied all 3 elements)
    EXPECT_GE(b.capacity(), 3u);
}

TEST(SmallVector, moveConstructorStealHeap)
{
    SmallVector<int, 2> a;
    a.push_back(1);
    a.push_back(2);
    a.push_back(3); // heap
    const auto cap_a = a.capacity();

    SmallVector<int, 2> b(std::move(a));
    EXPECT_EQ(b.size(), 3u);
    EXPECT_EQ(b[0], 1);
    EXPECT_EQ(b[1], 2);
    EXPECT_EQ(b[2], 3);
    EXPECT_EQ(b.capacity(), cap_a); // stole the buffer
    EXPECT_TRUE(a.empty());
    EXPECT_GE(a.capacity(), 2u); // back to inline capacity
}

TEST(SmallVector, moveAssignmentHeapToInline)
{
    SmallVector<int, 2> a;
    a.push_back(1);
    a.push_back(2);
    EXPECT_LE(a.capacity(), 2u); // inline

    SmallVector<int, 2> b;
    b.push_back(10);
    b.push_back(20);
    b.push_back(30); // heap

    b = std::move(a);
    EXPECT_EQ(b.size(), 2u);
    EXPECT_EQ(b[0], 1);
    EXPECT_EQ(b[1], 2);
    EXPECT_LE(b.capacity(), 2u); // moved inline
}

TEST(SmallVector, shrinkToFitBackToInline)
{
    SmallVector<int, 4> v;
    v.push_back(1);
    v.push_back(2);
    v.push_back(3);
    v.push_back(4);
    v.push_back(5); // heap, capacity = 8
    EXPECT_GT(v.capacity(), 4u);

    v.pop_back();
    v.pop_back(); // size = 3 < 4 (InlineCapacity)
    v.shrink_to_fit();

    EXPECT_EQ(v.size(), 3u);
    EXPECT_LE(v.capacity(), 4u); // back to inline
    EXPECT_EQ(v[0], 1);
    EXPECT_EQ(v[1], 2);
    EXPECT_EQ(v[2], 3);
}

TEST(SmallVector, shrinkToFitHeapReduce)
{
    SmallVector<int, 3> v;
    for (int i = 0; i < 10; ++i) v.push_back(i); // heap, capacity = 12

    v.resize(6); // size = 6, capacity = 12
    v.shrink_to_fit();

    EXPECT_EQ(v.size(), 6u);
    EXPECT_EQ(v.capacity(), 6u); // heap shrunk to size
    for (int i = 0; i < 6; ++i) EXPECT_EQ(v[i], i);
}

TEST(SmallVector, copyPreservesNonTrivialSource)
{
    const std::string first  = "first-long-value-outside-sso";
    const std::string second = "second-long-value-outside-sso";

    SmallVector<std::string, 1> inline_source;
    inline_source.push_back(first);
    SmallVector<std::string, 1> inline_copy(inline_source);
    ASSERT_EQ(inline_source.size(), 1u);
    EXPECT_EQ(inline_source[0], first);
    ASSERT_EQ(inline_copy.size(), 1u);
    EXPECT_EQ(inline_copy[0], first);

    SmallVector<std::string, 1> heap_source;
    heap_source.push_back(first);
    heap_source.push_back(second);
    SmallVector<std::string, 1> heap_copy(heap_source);
    ASSERT_EQ(heap_source.size(), 2u);
    EXPECT_EQ(heap_source[0], first);
    EXPECT_EQ(heap_source[1], second);
    ASSERT_EQ(heap_copy.size(), 2u);
    EXPECT_EQ(heap_copy[0], first);
    EXPECT_EQ(heap_copy[1], second);
}

TEST(SmallVector, copyAssignmentPreservesNonTrivialSource)
{
    const std::string first  = "first-long-value-outside-sso";
    const std::string second = "second-long-value-outside-sso";

    SmallVector<std::string, 1> source;
    source.push_back(first);
    source.push_back(second);

    SmallVector<std::string, 1> target;
    target.push_back("old-long-value-outside-sso");
    target = source;

    ASSERT_EQ(source.size(), 2u);
    EXPECT_EQ(source[0], first);
    EXPECT_EQ(source[1], second);
    ASSERT_EQ(target.size(), 2u);
    EXPECT_EQ(target[0], first);
    EXPECT_EQ(target[1], second);
}

TEST(SmallVector, initializerListCopiesInsteadOfMoving)
{
    ThrowStateGuard guard;

    const ThrowingMoveCopyable first(1);
    const ThrowingMoveCopyable second(2);
    const ThrowingMoveCopyable third(3);
    SmallVector<ThrowingMoveCopyable, 1> v = { first, second, third };

    ASSERT_EQ(v.size(), 3u);
    EXPECT_EQ(v[0].value, 1);
    EXPECT_EQ(v[1].value, 2);
    EXPECT_EQ(v[2].value, 3);
    EXPECT_EQ(ThrowingMoveCopyable::move_construct_count, 0);
}

TEST(SmallVector, copyConstructorLeavesSourceIntactOnFailure)
{
    ThrowStateGuard guard;

    SmallVector<ThrowingMoveCopyable, 1> source;
    source.emplace_back(1);
    source.emplace_back(2);
    ASSERT_EQ(source.size(), 2u);

    using Vector = SmallVector<ThrowingMoveCopyable, 1>;
    ThrowingMoveCopyable::copies_before_throw = 0;
    EXPECT_THROW(
      {
          Vector copy(source);
          (void)copy;
      },
      std::runtime_error);

    ASSERT_EQ(source.size(), 2u);
    EXPECT_EQ(source[0].value, 1);
    EXPECT_EQ(source[1].value, 2);
}

TEST(SmallVector, selfReferentialPushBackAcrossReallocation)
{
    const std::string first  = "first-long-self-reference-value";
    const std::string second = "second-long-self-reference-value";

    SmallVector<std::string, 2> inline_vector;
    inline_vector.push_back(first);
    inline_vector.push_back(second);
    inline_vector.push_back(inline_vector[0]);
    ASSERT_EQ(inline_vector.size(), 3u);
    EXPECT_EQ(inline_vector[0], first);
    EXPECT_EQ(inline_vector[1], second);
    EXPECT_EQ(inline_vector[2], first);

    SmallVector<std::string, 2> heap_vector;
    heap_vector.push_back(first);
    heap_vector.push_back(second);
    heap_vector.push_back("third-long-self-reference-value");
    heap_vector.push_back("fourth-long-self-reference-value");
    heap_vector.emplace_back(heap_vector[0]);
    ASSERT_EQ(heap_vector.size(), 5u);
    EXPECT_EQ(heap_vector[0], first);
    EXPECT_EQ(heap_vector[4], first);

    SmallVector<std::string, 2> moved_vector;
    moved_vector.push_back(first);
    moved_vector.push_back(second);
    moved_vector.push_back(std::move(moved_vector[0]));
    ASSERT_EQ(moved_vector.size(), 3u);
    EXPECT_EQ(moved_vector[1], second);
    EXPECT_EQ(moved_vector[2], first);
}

TEST(SmallVector, reserveCopiesWhenMoveMayThrow)
{
    ThrowStateGuard guard;

    SmallVector<ThrowingMoveCopyable, 1> v;
    v.emplace_back(1);
    v.emplace_back(2);
    ASSERT_EQ(v.size(), 2u);
    ASSERT_EQ(v.capacity(), 2u);

    ThrowingMoveCopyable::copies_before_throw = 1;
    ThrowingMoveCopyable::moves_before_throw  = 1;
    EXPECT_THROW(v.reserve(8), std::runtime_error);

    EXPECT_EQ(v.capacity(), 2u);
    ASSERT_EQ(v.size(), 2u);
    EXPECT_EQ(v[0].value, 1);
    EXPECT_EQ(v[1].value, 2);

    ThrowingMoveCopyable::copies_before_throw = -1;
    ThrowingMoveCopyable::moves_before_throw  = -1;
    v.reserve(8);
    EXPECT_EQ(v.capacity(), 8u);
    ASSERT_EQ(v.size(), 2u);
    EXPECT_EQ(v[0].value, 1);
    EXPECT_EQ(v[1].value, 2);
}

TEST(SmallVector, resizeRollsBackWhenDefaultConstructionThrows)
{
    ThrowStateGuard guard;

    SmallVector<ThrowingDefaultValue, 2> v;
    v.resize(1);
    ASSERT_EQ(v.size(), 1u);

    ThrowingDefaultValue::constructs_before_throw = 1;
    EXPECT_THROW(v.resize(3), std::runtime_error);
    EXPECT_EQ(v.size(), 1u);
    EXPECT_EQ(v.capacity(), 2u);
    EXPECT_EQ(v[0].value, 7);

    ThrowingDefaultValue::constructs_before_throw = -1;
    v.reserve(4);
    ASSERT_EQ(v.capacity(), 4u);
    ThrowingDefaultValue::constructs_before_throw = 1;
    EXPECT_THROW(v.resize(4), std::runtime_error);
    EXPECT_EQ(v.size(), 1u);
    EXPECT_EQ(v.capacity(), 4u);
    EXPECT_EQ(v[0].value, 7);
}

TEST(SmallVector, shrinkToFitAtInlineCapacityReturnsToInlineStorage)
{
    SmallVector<int, 4> v;
    for (int i = 0; i < 5; ++i) v.push_back(i);
    v.pop_back();
    ASSERT_EQ(v.size(), 4u);

    v.shrink_to_fit();
    EXPECT_EQ(v.size(), 4u);
    EXPECT_EQ(v.capacity(), 4u);
    EXPECT_TRUE(dataLivesInsideObject(v));
    for (int i = 0; i < 4; ++i) EXPECT_EQ(v[i], i);
}

TEST(SmallVector, moveOnlyTypeIsNotCopyable)
{
    SmallVector<std::unique_ptr<int>, 2> v;
    v.push_back(std::make_unique<int>(1));
    v.push_back(std::make_unique<int>(2));
    v.push_back(std::make_unique<int>(3));

    SmallVector<std::unique_ptr<int>, 2> moved(std::move(v));
    EXPECT_TRUE(v.empty());
    EXPECT_EQ(v.capacity(), 2u);
    ASSERT_EQ(moved.size(), 3u);
    EXPECT_EQ(*moved[2], 3);

    SmallVector<std::unique_ptr<int>, 2> assigned;
    assigned = std::move(moved);
    EXPECT_TRUE(moved.empty());
    EXPECT_EQ(moved.capacity(), 2u);
    ASSERT_EQ(assigned.size(), 3u);
    EXPECT_EQ(*assigned[0], 1);
}

TEST(SmallVector, reserveRejectsCapacityBeyondMaxSize)
{
    SmallVector<int, 4> v;
    v.push_back(1);
    const auto old_capacity = v.capacity();

    EXPECT_LE(static_cast<std::size_t>(v.max_size()) * sizeof(int),
              static_cast<std::size_t>(std::numeric_limits<std::ptrdiff_t>::max()));
    EXPECT_THROW(v.reserve(v.max_size() + 1), std::length_error);
    EXPECT_EQ(v.size(), 1u);
    EXPECT_EQ(v[0], 1);
    EXPECT_EQ(v.capacity(), old_capacity);
}

TEST(SmallVector, respectsOverAlignedElementAlignment)
{
    struct alignas(64) OverAlignedValue {
        int value = 0;
    };

    auto is_aligned = [](const void* pointer)
    {
        return reinterpret_cast<std::uintptr_t>(pointer) % alignof(OverAlignedValue) == 0;
    };

    SmallVector<OverAlignedValue, 2> v;
    EXPECT_TRUE(is_aligned(v.data()));
    v.push_back(OverAlignedValue{ 1 });
    v.push_back(OverAlignedValue{ 2 });
    EXPECT_TRUE(is_aligned(v.data()));
    v.push_back(OverAlignedValue{ 3 });
    EXPECT_TRUE(is_aligned(v.data()));
    ASSERT_EQ(v.size(), 3u);
    EXPECT_EQ(v[2].value, 3);
}

TEST(SmallVector, resizeBeyondInlineGrowsStorage)
{
    SmallVector<int, 2> v;
    v.resize(5);
    ASSERT_EQ(v.size(), 5u);
    EXPECT_GE(v.capacity(), 5u);
    for (int i = 0; i < 5; ++i) EXPECT_EQ(v[i], 0);

    v.resize(9);
    ASSERT_EQ(v.size(), 9u);
    EXPECT_GE(v.capacity(), 9u);
    for (int i = 0; i < 9; ++i) EXPECT_EQ(v[i], 0);

    v.resize(4);
    EXPECT_EQ(v.size(), 4u);
    for (int i = 0; i < 4; ++i) EXPECT_EQ(v[i], 0);
}

TEST(SmallVector, swapHandlesInlineAndHeapStorage)
{
    SmallVector<std::string, 2> inline_vector;
    inline_vector.push_back("inline-long-value");
    SmallVector<std::string, 2> heap_vector;
    heap_vector.push_back("first-long-value");
    heap_vector.push_back("second-long-value");
    heap_vector.push_back("third-long-value");

    swap(inline_vector, heap_vector);
    ASSERT_EQ(inline_vector.size(), 3u);
    EXPECT_EQ(inline_vector[0], "first-long-value");
    EXPECT_EQ(inline_vector[2], "third-long-value");
    EXPECT_FALSE(dataLivesInsideObject(inline_vector));
    ASSERT_EQ(heap_vector.size(), 1u);
    EXPECT_EQ(heap_vector[0], "inline-long-value");
    EXPECT_TRUE(dataLivesInsideObject(heap_vector));

    inline_vector.swap(inline_vector);
    ASSERT_EQ(inline_vector.size(), 3u);
    EXPECT_EQ(inline_vector[1], "second-long-value");
}
