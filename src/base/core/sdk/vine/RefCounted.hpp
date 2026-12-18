#pragma once

#include "core_global.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>

#include "intrusive_ptr.hpp"

VN_CORE_NS_BEGIN

template <typename Derived>
class RefCounted;

namespace detail
{

/**
 * @brief The reference counts co-allocated before a `RefCounted` payload.
 *
 * @details
 * - `strong` counts owning `intrusive_ptr`s; `weak` counts storage keepers (weak handles plus one implicit token held
 *   by the allocation). The payload is destroyed when `strong` reaches zero; the allocation is freed when `weak` reaches
 *   zero, so a weak handle can always read `strong` after the payload's lifetime has ended.
 * - The block lives in the same allocation as the payload, immediately before it: strong operations reach it by a
 *   compile-time displacement from the payload pointer, with no stored block pointer and no extra allocation. The
 *   block also stores the payload address (for `lock()`) and alignment (for freeing without a complete `T`).
 */
struct MonitorBlock {
    std::atomic<std::uint32_t> strong{ 0 };        ///< Owning strong references.
    std::atomic<std::uint32_t> weak{ 1 };          ///< Weak handles plus the allocation's implicit token.
    void*                      payload{ nullptr }; ///< The payload address (valid while strong > 0).
    std::size_t                alignment{ 0 };     ///< The payload alignment used to free the allocation.
};

/**
 * @brief Gets the byte displacement from an allocation's base to its payload.
 *
 * @details
 * - The block is aligned to both its own alignment and the payload's, so the payload returned by `operator new` is
 *   aligned for `T` and the block at the allocation's base is aligned for `MonitorBlock`.
 *
 * @tparam T The payload type.
 * @return The header size rounded up to the payload/block alignment.
 */
template <typename T>
constexpr std::size_t monitorOffset() noexcept
{
    using U = std::remove_cv_t<T>;
    constexpr std::size_t align = alignof(U) > alignof(MonitorBlock) ? alignof(U) : alignof(MonitorBlock);
    return ((sizeof(MonitorBlock) + align - 1) / align) * align;
}

/**
 * @brief Gets the monitor block that owns @p payload's counts.
 *
 * @tparam T Payload type (cv-qualified allowed).
 * @param payload The payload pointer returned by `new T` or held by `intrusive_ptr<T>`.
 * @return The block at the start of the same allocation.
 */
template <typename T>
inline MonitorBlock* monitorOf(T* payload) noexcept
{
    using U = std::remove_cv_t<T>;
    static_assert(std::is_base_of_v<RefCounted<U>, U>, "weak_intrusive_ptr<T> requires T to derive from RefCounted<T>");
    constexpr std::size_t offset = monitorOffset<U>();
    auto* const base = reinterpret_cast<std::byte*>(const_cast<U*>(payload)) - offset;
    return reinterpret_cast<MonitorBlock*>(base);
}

/**
 * @brief Frees the allocation a monitor block starts.
 *
 * @param block The monitor block at the allocation's base (must not be null and must have its alignment set).
 */
inline void deallocateMonitorBlock(MonitorBlock* block) noexcept
{
#if defined(__cpp_aligned_new)
    if (block->alignment > __STDCPP_DEFAULT_NEW_ALIGNMENT__) {
        ::operator delete(static_cast<void*>(block), std::align_val_t{ block->alignment });
    }
    else {
        ::operator delete(static_cast<void*>(block));
    }
#else
    ::operator delete(static_cast<void*>(block));
#endif
}

} // namespace detail

/**
 * @brief The weak counterpart of `intrusive_ptr<T>` for `RefCounted<T>` objects.
 *
 * @details
 * - A weak handle does not keep its object alive and exposes no raw pointer: the object is reachable only through
 *   `lock()`, which atomically returns an owning `intrusive_ptr<T>` while the object is alive or an empty pointer once
 *   it has been destroyed.
 * - The handle stores one monitor-block pointer (8 bytes); copy and drop need no complete `T`, and `lock()` takes no
 *   lock and allocates nothing (the live path reads `block->payload` after its successful CAS).
 * - Separate handle objects may be copied, dropped, locked and expired on different threads; accesses to the same
 *   handle object require external synchronisation, as with `std::weak_ptr`.
 *
 * @tparam T The payload type; must be a `RefCounted<T>` (cv-qualified allowed).
 */
template <typename T>
class weak_intrusive_ptr {
  private:
    template <typename>
    friend class weak_intrusive_ptr;
    template <typename>
    friend class RefCounted;

    /// The monitor block (at the allocation's base); null for an empty handle.
    detail::MonitorBlock* block_{ nullptr };

    struct MintTag {}; ///< Tag selecting the private mint constructor.

    /**
     * @brief Mints a weak handle from a live object's monitor block, adding one weak reference.
     *
     * @param block The live object's monitor block (never null).
     * @param tag The type tag selecting this private overload.
     */
    explicit weak_intrusive_ptr(detail::MonitorBlock* block, MintTag tag) noexcept
      : block_(block)
    {
        (void)tag;
        addWeak();
    }

    /**
     * @brief Adds one weak reference to the monitor block, if any.
     */
    void addWeak() noexcept
    {
        if (block_ != nullptr) {
            block_->weak.fetch_add(1, std::memory_order_relaxed);
        }
    }

    /**
     * @brief Drops this handle's weak reference and frees the allocation when it was the last keeper.
     */
    void releaseWeak() noexcept
    {
        if (block_ == nullptr) {
            return;
        }
        if (block_->weak.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            detail::deallocateMonitorBlock(block_);
        }
        block_ = nullptr;
    }

  public:
    using element_type = T;

    /** @brief Constructs an empty handle. */
    weak_intrusive_ptr() noexcept = default;

    /**
     * @brief Constructs an empty handle from nullptr.
     *
     * @param nullptr_value The null pointer value (ignored).
     */
    weak_intrusive_ptr(std::nullptr_t nullptr_value) noexcept
    {
        (void)nullptr_value;
    }

    /**
     * @brief Mints a weak handle from an owning pointer.
     *
     * @details
     * - The owner keeps the object alive while this runs, so the two counts cannot race.
     *
     * @param owner An owning pointer to the same `T`; may be null (the handle is then empty).
     */
    weak_intrusive_ptr(const intrusive_ptr<T>& owner) noexcept
      : block_(owner.get() != nullptr ? detail::monitorOf(owner.get()) : nullptr)
    {
        addWeak();
    }

    /**
     * @brief Copies a weak handle, adding one weak reference.
     *
     * @param other Handle to copy.
     */
    weak_intrusive_ptr(const weak_intrusive_ptr& other) noexcept
      : block_(other.block_)
    {
        addWeak();
    }

    /**
     * @brief Moves a weak handle without touching either count.
     *
     * @param other Handle to move from; left empty.
     */
    weak_intrusive_ptr(weak_intrusive_ptr&& other) noexcept
      : block_(other.block_)
    {
        other.block_ = nullptr;
    }

    /** @brief Drops this handle's weak reference. */
    ~weak_intrusive_ptr() noexcept
    {
        releaseWeak();
    }

    /**
     * @brief Copy-assigns a weak handle.
     *
     * @param other Handle to copy.
     * @return `*this`.
     */
    weak_intrusive_ptr& operator=(const weak_intrusive_ptr& other) noexcept
    {
        if (this != &other) {
            weak_intrusive_ptr(other).swap(*this);
        }
        return *this;
    }

    /**
     * @brief Move-assigns a weak handle.
     *
     * @param other Handle to move from; left empty.
     * @return `*this`.
     */
    weak_intrusive_ptr& operator=(weak_intrusive_ptr&& other) noexcept
    {
        if (this != &other) {
            weak_intrusive_ptr(std::move(other)).swap(*this);
        }
        return *this;
    }

    /**
     * @brief Releases the reference and becomes empty.
     *
     * @return `*this`.
     */
    weak_intrusive_ptr& operator=(std::nullptr_t) noexcept
    {
        reset();
        return *this;
    }

    /**
     * @brief Gets an owning pointer when the object is alive.
     *
     * @details
     * - A compare-exchange increments the strong count only from a non-zero value. A successful exchange is ordered
     *   before any `1 -> 0` transition, so the returned owner keeps the payload alive; zero is absorbing and never
     *   becomes non-zero again.
     * - The dead path is one relaxed load; the live path is one acquire compare-exchange; no lock and no allocation.
     *
     * @return An owning pointer, or an empty pointer when the object has been destroyed.
     */
    [[nodiscard]] intrusive_ptr<T> lock() const noexcept
    {
        if (block_ == nullptr) {
            return intrusive_ptr<T>();
        }
        std::uint32_t count = block_->strong.load(std::memory_order_relaxed);
        for (;;) {
            if (count == 0) {
                return intrusive_ptr<T>();
            }
            if (block_->strong.compare_exchange_weak(count, count + 1, std::memory_order_acquire, std::memory_order_relaxed)) {
                return intrusive_ptr<T>(static_cast<T*>(block_->payload), false);
            }
        }
    }

    /**
     * @brief Reports whether the payload has already been destroyed.
     *
     * @details
     * - A snapshot: false means the payload was alive at this load, not that it remains alive; `lock()` is the only
     *   reservation. A true answer is final because zero is absorbing.
     *
     * @return true when empty or the strong count is zero.
     */
    bool expired() const noexcept
    {
        return block_ == nullptr || block_->strong.load(std::memory_order_relaxed) == 0;
    }

    /** @brief Releases the reference and becomes empty. */
    void reset() noexcept
    {
        weak_intrusive_ptr().swap(*this);
    }

    /**
     * @brief Swaps two weak handles without touching any count.
     *
     * @param other Handle to swap with.
     */
    void swap(weak_intrusive_ptr& other) noexcept
    {
        std::swap(block_, other.block_);
    }
};

/**
 * @brief CRTP mixin giving an intrusive object strong reference counting and thread-safe weak references.
 *
 * @details
 * - Derive `Derived` from `RefCounted<Derived>` to make it ownable by `intrusive_ptr<Derived>` and
 *   `make_intrusive<Derived>`, and to let any thread hold a `weak_intrusive_ptr<Derived>` that can be atomically
 *   upgraded with `lock()`.
 * - The base is empty: `sizeof(Derived)` and `alignof(Derived)` match the same type without the mixin. A
 *   `detail::MonitorBlock` holds the strong and weak counts, the payload address and the allocation alignment; it is
 *   co-allocated immediately before the payload by the mixin's class-scope `operator new`, so there is no second
 *   allocation and no stored control-block pointer.
 * - A copy costs one relaxed atomic increment and a release one acq_rel decrement; the last release destroys the
 *   payload in place on that thread and then drops the allocation's implicit weak token. A weak handle copy is one
 *   relaxed increment on `weak`; the allocation is freed when the last weak handle drops
 *   (`detail::deallocateMonitorBlock`).
 * - Objects must be constructed through scalar `new` (ordinary `new Derived` or `make_intrusive<Derived>`);
 *   stack/member storage, array `new`, placement `new`, `std::make_shared` and a derived class's own allocation
 *   functions are forbidden. The mixin deletes the array and placement allocation overloads so accidental bypasses
 *   fail to compile. A class further derived from a `RefCounted<Base>` must keep `Base` at offset zero (first
 *   non-virtual base) and must not raise the alignment beyond `alignof(Base)`, so the mixin's compile-time header
 *   displacement stays the one used by `operator new`.
 * - Copy and move are deleted: a reference-counted object has identity. The destructor is protected and runs exactly
 *   once, on the thread that drops the last strong reference, before the allocation's implicit weak token is dropped.
 *
 * @tparam Derived The deriving type; must be complete when its ref functions, `useCount()` or `weakRef()` are used.
 */
template <typename Derived>
class RefCounted {
  public:
    RefCounted() noexcept                    = default;
    RefCounted(const RefCounted&)            = delete;
    RefCounted& operator=(const RefCounted&) = delete;
    RefCounted(RefCounted&&)                 = delete;
    RefCounted& operator=(RefCounted&&)      = delete;

  public:
    /**
     * @brief Gets the current strong reference count.
     *
     * @return The number of `intrusive_ptr`s currently referencing the object.
     */
    unsigned long useCount() const noexcept
    {
        return static_cast<unsigned long>(detail::monitorOf(static_cast<const Derived*>(this))->strong.load(std::memory_order_relaxed));
    }

    /**
     * @brief Mints a weak handle over this object.
     *
     * @details
     * - Valid while the object is alive (including inside its destructor body, before the implicit weak token is
     *   dropped). The result is empty once the strong count is zero.
     *
     * @return A weak handle that does not keep the object alive.
     */
    [[nodiscard]] weak_intrusive_ptr<Derived> weakRef() noexcept
    {
        return weak_intrusive_ptr<Derived>(detail::monitorOf(static_cast<Derived*>(this)), typename weak_intrusive_ptr<Derived>::MintTag{});
    }

    /**
     * @brief Mints a const weak handle over this object.
     *
     * @return A const weak handle that does not keep the object alive.
     */
    [[nodiscard]] weak_intrusive_ptr<const Derived> weakRef() const noexcept
    {
        return weak_intrusive_ptr<const Derived>(detail::monitorOf(static_cast<const Derived*>(this)), typename weak_intrusive_ptr<const Derived>::MintTag{});
    }

  public:
    /**
     * @brief Allocates the monitor block and payload in the same allocation.
     *
     * @param size Payload size supplied by the `new` expression.
     * @return The payload pointer at the allocation's base plus the header displacement.
     */
    static void* operator new(std::size_t size)
    {
        return allocate(size);
    }

    /**
     * @brief Allocates for an over-aligned payload.
     *
     * @param size Payload size supplied by the `new` expression.
     * @param align Alignment requested by the compiler (must be the payload's alignment).
     * @return The payload pointer.
     */
    static void* operator new(std::size_t size, std::align_val_t align)
    {
        (void)align;
        return allocate(size);
    }

    /**
     * @brief Frees an allocation made by `operator new`.
     *
     * @param pointer Payload pointer returned by `operator new`, or null (ignored).
     * @return No value.
     */
    void operator delete(void* pointer) noexcept
    {
        deallocate(pointer);
    }

    /**
     * @brief Sized deallocation matching `operator new`.
     *
     * @param pointer Payload pointer returned by `operator new`, or null.
     * @param size Payload size supplied by the compiler (the stored alignment drives the free).
     * @return No value.
     */
    void operator delete(void* pointer, std::size_t size) noexcept
    {
        (void)size;
        deallocate(pointer);
    }

    /**
     * @brief Aligned deallocation matching the aligned `operator new`.
     *
     * @param pointer Payload pointer returned by `operator new`, or null.
     * @param align Alignment supplied by the compiler (the stored alignment drives the free).
     * @return No value.
     */
    void operator delete(void* pointer, std::align_val_t align) noexcept
    {
        (void)align;
        deallocate(pointer);
    }

    /**
     * @brief Sized aligned deallocation matching the aligned `operator new`.
     *
     * @param pointer Payload pointer returned by `operator new`, or null.
     * @param size Payload size supplied by the compiler.
     * @param align Alignment supplied by the compiler.
     * @return No value.
     */
    void operator delete(void* pointer, std::size_t size, std::align_val_t align) noexcept
    {
        (void)size;
        (void)align;
        deallocate(pointer);
    }

    /// Array allocation is forbidden: an array cannot be owned by one `intrusive_ptr`.
    static void* operator new[](std::size_t) = delete;
    /// Placement allocation is forbidden: it would bypass the monitor header.
    static void* operator new(std::size_t, void*) = delete;

  protected:
    ~RefCounted() = default;

  private:
    /**
     * @brief Increments the strong count through ADL.
     *
     * @param p The base subobject of the owning `Derived`.
     */
    friend void intrusive_ptr_add_ref(const RefCounted* p) noexcept
    {
        const auto* const self = static_cast<const Derived*>(p);
        detail::monitorOf(self)->strong.fetch_add(1, std::memory_order_relaxed);
    }

    /**
     * @brief Decrements the strong count; destroys the payload on the last one and releases the implicit weak token.
     *
     * @details
     * - The payload destructor runs while the monitor block is still alive; the allocation is freed only when the weak
     *   count also reaches zero (no weak handles remain). Nothing is called on this path.
     *
     * @param p The base subobject of the last owning `Derived`.
     */
    friend void intrusive_ptr_release(const RefCounted* p) noexcept
    {
        const auto* const          self  = static_cast<const Derived*>(p);
        detail::MonitorBlock* const block = detail::monitorOf(self);
        if (block->strong.fetch_sub(1, std::memory_order_acq_rel) != 1) {
            return;
        }
        std::destroy_at(const_cast<Derived*>(self));
        if (block->weak.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            detail::deallocateMonitorBlock(block);
        }
    }

    /**
     * @brief Allocates the header plus @p size bytes and placement-constructs the monitor block.
     *
     * @param size Payload size.
     * @return The payload pointer.
     */
    static void* allocate(std::size_t size)
    {
        constexpr std::size_t offset = detail::monitorOffset<Derived>();
        constexpr std::size_t align  = alignof(Derived);
        void*                 base   = nullptr;
#if defined(__cpp_aligned_new)
        if constexpr (align > __STDCPP_DEFAULT_NEW_ALIGNMENT__) {
            base = ::operator new(offset + size, std::align_val_t{ align });
        }
        else {
            base = ::operator new(offset + size);
        }
#else
        (void)align;
        base = ::operator new(offset + size);
#endif
        auto* const block = ::new (base) detail::MonitorBlock();
        block->payload    = static_cast<std::byte*>(base) + offset;
        block->alignment  = align;
        return block->payload;
    }

    /**
     * @brief Recovers the allocation's base from a payload pointer and frees it.
     *
     * @param pointer Payload pointer, or null.
     */
    static void deallocate(void* pointer) noexcept
    {
        if (pointer == nullptr) {
            return;
        }
        constexpr std::size_t offset = detail::monitorOffset<Derived>();
        detail::MonitorBlock* const block = reinterpret_cast<detail::MonitorBlock*>(static_cast<std::byte*>(pointer) - offset);
        detail::deallocateMonitorBlock(block);
    }
};

VN_CORE_NS_END
