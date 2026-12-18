#pragma once

#include "core_global.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>

VN_CORE_NS_BEGIN

/**
 * @brief Raw, non-owning pointer alias.
 *
 * @details
 * - `raw_ptr<T>` is a plain `T*`. It denotes a non-owning reference to an object whose lifetime is managed elsewhere.
 * - It never participates in reference counting and never deletes the pointee.
 */
template <typename T>
using raw_ptr = T*;

template <typename T>
class sptr;

template <typename T>
class wptr;

namespace detail
{

struct SptrAccess;
struct WptrAccess;

/**
 * @brief The type-erased operations a control block uses to end its payload's lifetime.
 */
struct ControlOps;

/**
 * @brief The control block co-allocated before a factory-created object.
 *
 * @details
 * - `ops` and `object` are immutable after the factory publishes the handle; `object` is the exact address of the
 *   object constructed by `make_shared<T>`, independent of any base subobject adjustment held by a handle.
 * - `strong` counts owning handles; `weak` counts weak handles plus the allocation's implicit token. The payload is
 *   destroyed when `strong` reaches zero; the allocation is freed when `weak` reaches zero.
 */
struct ControlBlock {
    const ControlOps*      ops{ nullptr };      ///< Per-payload destroy and deallocate operations.
    void*                  object{ nullptr };   ///< The exact factory-constructed payload address; set before publication.
    std::atomic<std::uint32_t> strong{ 1 };     ///< Owning strong handles.
    std::atomic<std::uint32_t> weak{ 1 };       ///< Weak handles plus the allocation's implicit token.

    /**
     * @brief Initializes a block with the initial strong and weak counts and no published payload yet.
     *
     * @param ops_value Operations for the exact factory-constructed payload type.
     */
    explicit ControlBlock(const ControlOps* ops_value) noexcept
      : ops(ops_value)
    {}

    ControlBlock(const ControlBlock&)            = delete;
    ControlBlock& operator=(const ControlBlock&) = delete;
};

/**
 * @brief The static per-payload operation table stored in a control block.
 */
struct ControlOps {
    using DestroyFn    = void (*)(void*) noexcept;            ///< Destroys the exact payload type in place.
    using DeallocateFn = void (*)(ControlBlock*) noexcept;    ///< Frees the whole allocation with its matching alignment.

    DestroyFn    destroy{ nullptr };    ///< Destroys the exact payload type in place.
    DeallocateFn deallocate{ nullptr }; ///< Frees the whole allocation with its matching alignment.
};

/**
 * @brief Gets the alignment used for one block-plus-payload allocation.
 *
 * @tparam T The payload type.
 * @return The larger of `alignof(ControlBlock)` and `alignof(T)`.
 */
template <typename T>
constexpr std::size_t blockPayloadAlignment() noexcept
{
    return alignof(T) > alignof(ControlBlock) ? alignof(T) : alignof(ControlBlock);
}

/**
 * @brief Gets the byte displacement from the allocation base to the aligned payload.
 *
 * @tparam T The payload type.
 * @return The block's size rounded up to the allocation alignment.
 */
template <typename T>
constexpr std::size_t blockPayloadOffset() noexcept
{
    constexpr std::size_t alignment = blockPayloadAlignment<T>();
    return ((sizeof(ControlBlock) + alignment - 1U) / alignment) * alignment;
}

/**
 * @brief Destroys the exact payload type in place.
 *
 * @tparam T The factory-constructed payload type.
 * @param object The exact payload address stored in the control block (never null).
 */
template <typename T>
void destroyObject(void* object) noexcept
{
    std::destroy_at(static_cast<T*>(object));
}

/**
 * @brief Frees one block-plus-payload allocation with the alignment used to allocate it.
 *
 * @tparam T The payload type whose alignment and offset selected the allocation form.
 * @param block The control block at the allocation's base (never null).
 */
template <typename T>
void deallocateBlock(ControlBlock* block) noexcept
{
    constexpr std::size_t alignment = blockPayloadAlignment<T>();
    if constexpr (alignment > __STDCPP_DEFAULT_NEW_ALIGNMENT__) {
        ::operator delete(static_cast<void*>(block), std::align_val_t{ alignment });
    }
    else {
        ::operator delete(static_cast<void*>(block));
    }
}

/**
 * @brief Gets the static per-type operation table.
 *
 * @tparam T The exact factory-constructed payload type.
 * @return The operation table for @p T.
 */
template <typename T>
const ControlOps* opsFor() noexcept
{
    static constexpr ControlOps table{ &destroyObject<T>, &deallocateBlock<T> };
    return &table;
}

/**
 * @brief Allocates the single block-plus-payload allocation for @p T.
 *
 * @tparam T The payload type.
 * @return The raw allocation address (aligned for both the block and the payload).
 */
template <typename T>
void* allocateBlock()
{
    constexpr std::size_t bytes     = blockPayloadOffset<T>() + sizeof(T);
    constexpr std::size_t alignment = blockPayloadAlignment<T>();
    if constexpr (alignment > __STDCPP_DEFAULT_NEW_ALIGNMENT__) {
        return ::operator new(bytes, std::align_val_t{ alignment });
    }
    else {
        return ::operator new(bytes);
    }
}

/**
 * @brief Adds one strong reference to a block, if any.
 *
 * @param block The control block, or null for an empty handle.
 */
inline void addStrong(ControlBlock* block) noexcept
{
    if (block != nullptr) {
        block->strong.fetch_add(1, std::memory_order_relaxed);
    }
}

/**
 * @brief Releases one strong reference, destroying the payload and implicit weak token on the last one.
 *
 * @param block The control block, or null for an empty handle.
 */
inline void releaseStrong(ControlBlock* block) noexcept
{
    if (block == nullptr) {
        return;
    }
    if (block->strong.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        block->ops->destroy(block->object);
        if (block->weak.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            block->ops->deallocate(block);
        }
    }
}

/**
 * @brief Adds one weak reference to a block, if any.
 *
 * @param block The control block, or null for an empty handle.
 */
inline void addWeak(ControlBlock* block) noexcept
{
    if (block != nullptr) {
        block->weak.fetch_add(1, std::memory_order_relaxed);
    }
}

/**
 * @brief Releases one weak reference, freeing the allocation on the last one.
 *
 * @param block The control block, or null for an empty handle.
 */
inline void releaseWeak(ControlBlock* block) noexcept
{
    if (block == nullptr) {
        return;
    }
    if (block->weak.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        block->ops->deallocate(block);
    }
}

} // namespace detail

/**
 * @brief Shared, factory-created owning handle to a `T`.
 *
 * @details
 * - `sptr<T>` stores a control block and the adjusted `T*` this handle names (16 bytes on x86-64). It has no
 *   constructor from `T*`: the only creation entry is `make_shared<T>`, copies/moves, compatible conversions and
 *   pointer casts. A plain stack, member, vector or `new` object can therefore never enter shared ownership.
 * - Copying adds one strong reference; the last strong release destroys the exact factory-constructed `T` through
 *   the block's operation table, so a base-typed handle still destroys the complete most-derived object.
 * - `useCount()` is a snapshot query, not a reservation. Separate handle objects may be used on different threads;
 *   concurrent mutation of one handle object needs external synchronisation.
 *
 * @tparam T The referenced type; may be const-qualified. Handle declarations and copies work with an incomplete `T`,
 *         while `make_shared<T>`, dereference and pointer conversions need complete types.
 */
template <typename T>
class sptr {
  private:
    struct AdoptTag {};

    template <typename>
    friend class sptr;
    template <typename>
    friend class wptr;
    friend struct detail::SptrAccess;

  public:
    using element_type = T;

    /** @brief Constructs an empty handle. */
    sptr() noexcept = default;

    /**
     * @brief Constructs an empty handle from nullptr.
     *
     * @param nullptr_value The null pointer value (ignored).
     */
    sptr(std::nullptr_t nullptr_value) noexcept
    {
        (void)nullptr_value;
    }

    /**
     * @brief Copies an owning handle, adding one strong reference.
     *
     * @param other The handle to copy.
     */
    sptr(const sptr& other) noexcept
      : block_(other.block_)
      , pointer_(other.pointer_)
    {
        detail::addStrong(block_);
    }

    /**
     * @brief Moves an owning handle without touching any count.
     *
     * @param other The handle to move from; left empty.
     */
    sptr(sptr&& other) noexcept
      : block_(other.block_)
      , pointer_(other.pointer_)
    {
        other.block_   = nullptr;
        other.pointer_ = nullptr;
    }

    /**
     * @brief Converts a compatible owning handle, adding one strong reference.
     *
     * @tparam U Source element type whose pointer converts to `T*`.
     * @param other The handle to convert.
     */
    template <typename U, std::enable_if_t<std::is_convertible_v<U*, T*>, int> = 0>
    sptr(const sptr<U>& other) noexcept
      : block_(other.block_)
      , pointer_(static_cast<T*>(other.pointer_))
    {
        detail::addStrong(block_);
    }

    /** @brief Drops this handle's strong reference. */
    ~sptr() noexcept
    {
        detail::releaseStrong(block_);
    }

    /**
     * @brief Copy-assigns an owning handle.
     *
     * @param other The handle to copy.
     * @return `*this`.
     */
    sptr& operator=(const sptr& other) noexcept
    {
        if (this != &other) {
            sptr(other).swap(*this);
        }
        return *this;
    }

    /**
     * @brief Move-assigns an owning handle.
     *
     * @param other The handle to move from; left empty.
     * @return `*this`.
     */
    sptr& operator=(sptr&& other) noexcept
    {
        if (this != &other) {
            sptr(std::move(other)).swap(*this);
        }
        return *this;
    }

    /**
     * @brief Assigns a compatible owning handle.
     *
     * @tparam U Source element type whose pointer converts to `T*`.
     * @param other The handle to convert and assign.
     * @return `*this`.
     */
    template <typename U, std::enable_if_t<std::is_convertible_v<U*, T*>, int> = 0>
    sptr& operator=(const sptr<U>& other) noexcept
    {
        sptr(other).swap(*this);
        return *this;
    }

    /**
     * @brief Releases the reference and becomes empty.
     *
     * @param nullptr_value The null pointer value (ignored).
     * @return `*this`.
     */
    sptr& operator=(std::nullptr_t nullptr_value) noexcept
    {
        (void)nullptr_value;
        reset();
        return *this;
    }

    /** @brief Releases the reference and becomes empty. */
    void reset() noexcept
    {
        sptr().swap(*this);
    }

    /**
     * @brief Swaps two owning handles without touching any count.
     *
     * @param other The handle to swap with.
     */
    void swap(sptr& other) noexcept
    {
        std::swap(block_, other.block_);
        std::swap(pointer_, other.pointer_);
    }

    /**
     * @brief Gets the pointer this handle names.
     *
     * @return The adjusted pointer, or nullptr for an empty handle.
     */
    T* get() const noexcept
    {
        return pointer_;
    }

    /**
     * @brief Provides member access to the managed object.
     *
     * @return The adjusted pointer this handle names.
     */
    T* operator->() const noexcept
    {
        return pointer_;
    }

    /**
     * @brief Dereferences the managed object.
     *
     * @return A reference to the object this handle names.
     */
    T& operator*() const
    {
        return *pointer_;
    }

    /**
     * @brief Checks whether the handle is non-empty.
     *
     * @return true when the handle names an object.
     */
    explicit operator bool() const noexcept
    {
        return pointer_ != nullptr;
    }

    /**
     * @brief Checks whether the handle is non-empty.
     *
     * @return true when the handle names an object.
     */
    bool hasValue() const noexcept
    {
        return pointer_ != nullptr;
    }

    /**
     * @brief Gets a snapshot of the current strong reference count.
     *
     * @return The strong count, or zero for an empty handle.
     */
    std::uint32_t useCount() const noexcept
    {
        return block_ != nullptr ? block_->strong.load(std::memory_order_relaxed) : std::uint32_t{ 0 };
    }

    friend bool operator==(const sptr& a, const sptr& b) noexcept
    {
        return a.pointer_ == b.pointer_;
    }

    friend bool operator!=(const sptr& a, const sptr& b) noexcept
    {
        return a.pointer_ != b.pointer_;
    }

    friend bool operator==(const sptr& a, T* b) noexcept
    {
        return a.pointer_ == b;
    }

    friend bool operator==(T* a, const sptr& b) noexcept
    {
        return a == b.pointer_;
    }

    friend bool operator!=(const sptr& a, T* b) noexcept
    {
        return a.pointer_ != b;
    }

    friend bool operator!=(T* a, const sptr& b) noexcept
    {
        return a != b.pointer_;
    }

    friend bool operator==(const sptr& a, std::nullptr_t) noexcept
    {
        return a.pointer_ == nullptr;
    }

    friend bool operator==(std::nullptr_t, const sptr& a) noexcept
    {
        return a.pointer_ == nullptr;
    }

    friend bool operator!=(const sptr& a, std::nullptr_t) noexcept
    {
        return a.pointer_ != nullptr;
    }

    friend bool operator!=(std::nullptr_t, const sptr& a) noexcept
    {
        return a.pointer_ != nullptr;
    }

  private:
    sptr(detail::ControlBlock* block, T* pointer, AdoptTag) noexcept
      : block_(block)
      , pointer_(pointer)
    {}

    static sptr adopt(detail::ControlBlock* block, T* pointer) noexcept
    {
        return sptr(block, pointer, AdoptTag{});
    }

    static sptr share(detail::ControlBlock* block, T* pointer) noexcept
    {
        sptr result(block, pointer, AdoptTag{});
        detail::addStrong(result.block_);
        return result;
    }

  private:
    detail::ControlBlock* block_{ nullptr }; ///< The control block shared by all handles to this object.
    T*                     pointer_{ nullptr }; ///< The adjusted pointer this handle names; null exactly when block_ is null.
};

namespace detail
{

struct SptrAccess {
    /**
     * @brief Creates an owning handle that adopts an existing strong count.
     *
     * @tparam T The referenced type.
     * @param block The control block (never null).
     * @param pointer The adjusted pointer the handle names.
     * @return The adopting handle.
     */
    template <typename T>
    static sptr<T> adopt(ControlBlock* block, T* pointer) noexcept
    {
        return sptr<T>::adopt(block, pointer);
    }

    /**
     * @brief Creates an owning handle that adds one strong reference.
     *
     * @tparam T The referenced type.
     * @param block The control block (may be null for an empty source).
     * @param pointer The adjusted pointer the handle names.
     * @return The sharing handle.
     */
    template <typename T>
    static sptr<T> share(ControlBlock* block, T* pointer) noexcept
    {
        return sptr<T>::share(block, pointer);
    }

    /**
     * @brief Reads the control block stored by an owning handle.
     *
     * @tparam T The referenced type.
     * @param handle The owning handle to inspect.
     * @return The handle's control block, or null for an empty handle.
     */
    template <typename T>
    static ControlBlock* block(const sptr<T>& handle) noexcept
    {
        return handle.block_;
    }
};

} // namespace detail

/**
 * @brief Non-owning weak handle to a `sptr`-managed object.
 *
 * @details
 * - `wptr<T>` stores the control block and the adjusted `T*` this handle names. It keeps the allocation alive but not
 *   the object itself, exposes no raw access, and can only upgrade through `lock()`.
 * - `lock()` is one atomic compare-exchange on the block's strong count: a live object returns an owning `sptr<T>`,
 *   and a destroyed object returns an empty handle. Zero is absorbing.
 * - `expired()` is a snapshot; only the handle returned by `lock()` reserves the object's lifetime.
 *
 * @tparam T The referenced type; may be const-qualified. Handle declarations, copies, `expired()` and `lock()` work
 *         with an incomplete `T`.
 */
template <typename T>
class wptr {
  private:
    struct MintTag {};

    template <typename>
    friend class wptr;
    friend struct detail::WptrAccess;

  public:
    using element_type = T;

    /** @brief Constructs an empty handle. */
    wptr() noexcept = default;

    /**
     * @brief Constructs an empty handle from nullptr.
     *
     * @param nullptr_value The null pointer value (ignored).
     */
    wptr(std::nullptr_t nullptr_value) noexcept
    {
        (void)nullptr_value;
    }

    /**
     * @brief Copies a weak handle, adding one weak reference.
     *
     * @param other The handle to copy.
     */
    wptr(const wptr& other) noexcept
      : block_(other.block_)
      , pointer_(other.pointer_)
    {
        detail::addWeak(block_);
    }

    /**
     * @brief Moves a weak handle without touching any count.
     *
     * @param other The handle to move from; left empty.
     */
    wptr(wptr&& other) noexcept
      : block_(other.block_)
      , pointer_(other.pointer_)
    {
        other.block_   = nullptr;
        other.pointer_ = nullptr;
    }

    /**
     * @brief Constructs a weak handle from an owning handle, adding one weak reference.
     *
     * @tparam U Source element type whose pointer converts to `T*`.
     * @param owner The owning handle to observe; may be empty.
     */
    template <typename U, std::enable_if_t<std::is_convertible_v<U*, T*>, int> = 0>
    wptr(const sptr<U>& owner) noexcept
      : block_(owner.block_)
      , pointer_(static_cast<T*>(owner.pointer_))
    {
        detail::addWeak(block_);
    }

    /**
     * @brief Converts a compatible weak handle, adding one weak reference.
     *
     * @tparam U Source element type whose pointer converts to `T*`.
     * @param other The weak handle to convert.
     */
    template <typename U, std::enable_if_t<std::is_convertible_v<U*, T*>, int> = 0>
    wptr(const wptr<U>& other) noexcept
      : block_(other.block_)
      , pointer_(static_cast<T*>(other.pointer_))
    {
        detail::addWeak(block_);
    }

    /** @brief Drops this handle's weak reference. */
    ~wptr() noexcept
    {
        detail::releaseWeak(block_);
    }

    /**
     * @brief Copy-assigns a weak handle.
     *
     * @param other The handle to copy.
     * @return `*this`.
     */
    wptr& operator=(const wptr& other) noexcept
    {
        if (this != &other) {
            wptr(other).swap(*this);
        }
        return *this;
    }

    /**
     * @brief Move-assigns a weak handle.
     *
     * @param other The handle to move from; left empty.
     * @return `*this`.
     */
    wptr& operator=(wptr&& other) noexcept
    {
        if (this != &other) {
            wptr(std::move(other)).swap(*this);
        }
        return *this;
    }

    /**
     * @brief Assigns a compatible weak handle.
     *
     * @tparam U Source element type whose pointer converts to `T*`.
     * @param other The weak handle to convert and assign.
     * @return `*this`.
     */
    template <typename U, std::enable_if_t<std::is_convertible_v<U*, T*>, int> = 0>
    wptr& operator=(const wptr<U>& other) noexcept
    {
        wptr(other).swap(*this);
        return *this;
    }

    /**
     * @brief Assigns a weak handle observing an owning handle.
     *
     * @tparam U Source element type whose pointer converts to `T*`.
     * @param owner The owning handle to observe.
     * @return `*this`.
     */
    template <typename U, std::enable_if_t<std::is_convertible_v<U*, T*>, int> = 0>
    wptr& operator=(const sptr<U>& owner) noexcept
    {
        wptr(owner).swap(*this);
        return *this;
    }

    /**
     * @brief Releases the weak reference and becomes empty.
     *
     * @param nullptr_value The null pointer value (ignored).
     * @return `*this`.
     */
    wptr& operator=(std::nullptr_t nullptr_value) noexcept
    {
        (void)nullptr_value;
        reset();
        return *this;
    }

    /**
     * @brief Gets an owning handle when the object is still alive.
     *
     * @details
     * - The compare-exchange increments the strong count only from a non-zero value. A successful exchange is
     *   ordered before any `1 -> 0` transition, so the returned handle keeps the payload alive; zero is absorbing.
     * - The dead path is one relaxed load; the live path is one acquire compare-exchange; no lock and no allocation.
     * - Keep the returned handle while using the object; dropping it immediately releases the reservation.
     *
     * @return An owning handle, or an empty handle once the payload has been destroyed.
     */
    sptr<T> lock() const noexcept
    {
        if (block_ == nullptr) {
            return sptr<T>();
        }
        std::uint32_t count = block_->strong.load(std::memory_order_relaxed);
        for (;;) {
            if (count == 0) {
                return sptr<T>();
            }
            if (block_->strong.compare_exchange_weak(count, count + 1, std::memory_order_acquire, std::memory_order_relaxed)) {
                return sptr<T>::adopt(block_, pointer_);
            }
        }
    }

    /**
     * @brief Reports whether the payload has already been destroyed.
     *
     * @details
     * - A snapshot: false means the payload was alive at this load, not that it stays alive; `lock()` is the only
     *   reservation. A true answer is final because zero is absorbing.
     *
     * @return true when empty or the strong count is zero.
     */
    bool expired() const noexcept
    {
        return block_ == nullptr || block_->strong.load(std::memory_order_relaxed) == 0;
    }

    /** @brief Releases the weak reference and becomes empty. */
    void reset() noexcept
    {
        wptr().swap(*this);
    }

    /**
     * @brief Swaps two weak handles without touching any count.
     *
     * @param other The handle to swap with.
     */
    void swap(wptr& other) noexcept
    {
        std::swap(block_, other.block_);
        std::swap(pointer_, other.pointer_);
    }

  private:
    /**
     * @brief Builds a weak handle over an existing block, adding one weak reference.
     *
     * @param block The control block (never null).
     * @param pointer The adjusted pointer the handle names.
     * @param tag Private constructor tag.
     */
    wptr(detail::ControlBlock* block, T* pointer, MintTag tag) noexcept
      : block_(block)
      , pointer_(pointer)
    {
        (void)tag;
        detail::addWeak(block_);
    }

  private:
    detail::ControlBlock* block_{ nullptr }; ///< The control block whose counts this handle observes.
    T*                     pointer_{ nullptr }; ///< The adjusted pointer this handle names; null exactly when block_ is null.
};

namespace detail
{

struct WptrAccess {
    /**
     * @brief Creates a weak handle over an existing block, adding one weak reference.
     *
     * @tparam T The referenced type.
     * @param block The control block (never null).
     * @param pointer The adjusted pointer the handle names.
     * @return The new weak handle.
     */
    template <typename T>
    static wptr<T> fromBlock(ControlBlock* block, T* pointer) noexcept
    {
        return wptr<T>(block, pointer, typename wptr<T>::MintTag{});
    }
};

} // namespace detail

/**
 * @brief Gets a weak handle to a factory-created object from inside one of its member functions.
 *
 * @details
 * - Every object created by `make_shared<T>` carries its control block immediately before the payload, so a member
 *   function of the exact factory type can recover it from `this` with no per-object weak-self base or member and
 *   no opt-in declaration. `weakThis(this)` returns a fresh weak handle over that block.
 * - The object must be created by `make_shared<U>` for the same `U` as the pointer's unqualified type, and the pointer
 *   must name that exact object: an inherited method called through a base subobject, a stack/member/vector object
 *   or any other non-factory pointer has no valid block and violates this precondition.
 * - Calling `weakThis(this)` during construction returns empty because the factory publishes the payload address
 *   after the constructor returns; a throwing constructor can therefore never leave a dangling weak handle.
 * - A const pointer yields a `wptr<const T>`; the weak handle does not keep the payload alive and upgrades only
 *   through `lock()`.
 *
 * @tparam T The object type, possibly const-qualified.
 * @param object The exact factory-created object pointer (may be null; null returns empty).
 * @return A weak handle to the object, or an empty handle when construction has not completed or @p object is null.
 */
template <typename T>
wptr<T> weakThis(T* object) noexcept
{
    if (object == nullptr) {
        return wptr<T>();
    }
    using U = std::remove_cv_t<T>;
    auto* const bytes = reinterpret_cast<std::byte*>(const_cast<U*>(object));
    auto* const block = reinterpret_cast<detail::ControlBlock*>(bytes - detail::blockPayloadOffset<U>());
    if (block->object != static_cast<void*>(bytes)) {
        return wptr<T>();
    }
    return detail::WptrAccess::fromBlock<T>(block, object);
}

/**
 * @brief Constructs an object and returns the first owning handle to it.
 *
 * @details
 * - One allocation holds the control block at its base and the aligned payload after it. The block starts with
 *   `strong = 1` and `weak = 1`, so the returned handle adopts the initial strong count without an extra increment.
 * - The control block's payload address is published after construction and before the handle is returned, so
 *   `weakThis(this)` during construction returns empty and a throwing constructor leaves no dangling weak handle.
 * - If construction throws, the allocation is freed and `T`'s destructor is not called.
 *
 * @tparam T The non-array, unqualified object type to construct.
 * @tparam Args Constructor argument types.
 * @param args Arguments forwarded to `T`'s constructor.
 * @return The first owning handle to the new object.
 */
template <typename T, typename... Args>
sptr<T> make_shared(Args&&... args)
{
    static_assert(std::is_object_v<T> && !std::is_array_v<T> && !std::is_const_v<T> && !std::is_volatile_v<T>,
                  "make_shared<T> requires one unqualified, non-array object type");

    constexpr std::size_t offset = detail::blockPayloadOffset<T>();
    auto* const           base   = static_cast<std::byte*>(detail::allocateBlock<T>());
    auto* const           block  = ::new (static_cast<void*>(base)) detail::ControlBlock(detail::opsFor<T>());

    T* object = nullptr;
    try {
        object = ::new (static_cast<void*>(base + offset)) T(std::forward<Args>(args)...);
    }
    catch (...) {
        detail::deallocateBlock<T>(block);
        throw;
    }

    block->object = static_cast<void*>(object);
    return detail::SptrAccess::adopt<T>(block, object);
}

/**
 * @brief Performs a static pointer cast on a shared handle.
 *
 * @tparam T Target element type.
 * @tparam U Source element type.
 * @param source The handle to cast.
 * @return A new handle sharing the same control block with `static_cast<T*>(source.get())`.
 */
template <typename T, typename U>
sptr<T> static_pointer_cast(const sptr<U>& source) noexcept
{
    return detail::SptrAccess::share<T>(detail::SptrAccess::block(source), static_cast<T*>(source.get()));
}

/**
 * @brief Performs a dynamic pointer cast on a shared handle.
 *
 * @tparam T Target element type (must be polymorphic or void).
 * @tparam U Source element type.
 * @param source The handle to cast.
 * @return A new handle sharing the same control block, or an empty handle when the dynamic cast fails.
 */
template <typename T, typename U>
sptr<T> dynamic_pointer_cast(const sptr<U>& source)
{
    if (!source) {
        return sptr<T>();
    }
    T* const pointer = dynamic_cast<T*>(source.get());
    if (pointer == nullptr) {
        return sptr<T>();
    }
    return detail::SptrAccess::share<T>(detail::SptrAccess::block(source), pointer);
}

/**
 * @brief Performs a const-removing pointer cast on a shared handle.
 *
 * @tparam T Target element type.
 * @tparam U Source element type.
 * @param source The handle to cast.
 * @return A new handle sharing the same control block with `const_cast<T*>(source.get())`.
 */
template <typename T, typename U>
sptr<T> const_pointer_cast(const sptr<U>& source) noexcept
{
    return detail::SptrAccess::share<T>(detail::SptrAccess::block(source), const_cast<T*>(source.get()));
}

VN_CORE_NS_END
