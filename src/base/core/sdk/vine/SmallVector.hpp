#pragma once
#include "core_global.hpp"

#include <cassert>
#include <cstddef>
#include <initializer_list>
#include <limits>
#include <memory>
#include <new>
#include <stdexcept>
#include <type_traits>
#include <utility>

VN_CORE_NS_BEGIN

/**
 * @brief Small-buffer-optimized vector that stores up to InlineCapacity elements inside the object.
 *
 * @details
 * - The first InlineCapacity elements live in an inline buffer; growth beyond it allocates on the heap.
 * - Copy construction and copy assignment copy elements and leave the source unchanged. Move construction and
 *   move assignment steal the heap buffer when possible, otherwise move elements and leave the source empty with
 *   inline capacity.
 * - Any operation that grows the vector invalidates pointers, references and iterators into it.
 *
 * @note Not thread-safe.
 * @warning T's destructor must not throw; copy operations require copy-constructible T and growth requires T to be
 *          move- or copy-constructible.
 */
template <typename T, std::size_t InlineCapacity>
class SmallVector {
    static_assert(InlineCapacity > 0, "SmallVector requires InlineCapacity >= 1");

  public:
    using value_type      = T;
    using size_type       = std::size_t;
    using difference_type = std::ptrdiff_t;
    using reference       = T&;
    using const_reference = const T&;
    using pointer         = T*;
    using const_pointer   = const T*;
    using iterator        = T*;
    using const_iterator  = const T*;

  public:
    /**
     * @brief Constructs an empty vector backed by the inline buffer.
     */
    SmallVector() noexcept
      : data_(inline_ptr())
      , size_(0)
      , capacity_(InlineCapacity)
    {}

    /**
     * @brief Constructs a vector of count value-initialized elements.
     *
     * @param count The number of elements.
     */
    explicit SmallVector(size_type count)
      : SmallVector()
    {
        resize(count);
    }

    /**
     * @brief Constructs a vector by copying the elements of an initializer list.
     *
     * @param init The elements to copy.
     */
    SmallVector(std::initializer_list<T> init)
      requires std::is_copy_constructible_v<T>
      : SmallVector()
    {
        reserve(init.size());
        copy_elements(init.begin(), init.size(), data_);
        size_ = init.size();
    }

    /**
     * @brief Copies another vector, leaving the source unchanged.
     *
     * @param other The vector to copy.
     */
    SmallVector(const SmallVector& other)
      requires std::is_copy_constructible_v<T>
      : SmallVector()
    {
        reserve(other.size_);
        copy_elements(other.data_, other.size_, data_);
        size_ = other.size_;
    }

    /**
     * @brief Moves another vector, leaving it empty with inline capacity.
     *
     * @param other The vector to move from.
     */
    SmallVector(SmallVector&& other) noexcept(std::is_nothrow_move_constructible_v<T>
                                               && std::is_nothrow_destructible_v<T>)
      : SmallVector()
    {
        move_from(std::move(other));
    }

    /**
     * @brief Destroys all elements and releases heap storage when present.
     */
    ~SmallVector() noexcept
    {
        destroy_and_reset();
    }

    /**
     * @brief Copies the elements of another vector into this one.
     *
     * @details
     * - Provides the basic exception guarantee: if allocation or copying throws, this vector remains valid but
     *   may be empty and lose its previous contents.
     *
     * @param other The vector to copy.
     * @return *this.
     */
    SmallVector& operator=(const SmallVector& other)
      requires std::is_copy_constructible_v<T>
    {
        if (this != &other) {
            destroy_elements();
            reserve(other.size_);
            copy_elements(other.data_, other.size_, data_);
            size_ = other.size_;
        }
        return *this;
    }

    /**
     * @brief Replaces this vector's contents by moving another vector.
     *
     * @param other The vector to move from; left empty with inline capacity.
     * @return *this.
     */
    SmallVector& operator=(SmallVector&& other) noexcept(std::is_nothrow_move_constructible_v<T>
                                                         && std::is_nothrow_destructible_v<T>)
    {
        if (this != &other) {
            destroy_and_reset();
            move_from(std::move(other));
        }
        return *this;
    }

  public:
    /**
     * @brief Returns the number of elements.
     *
     * @return The current element count.
     */
    size_type size() const noexcept
    {
        return size_;
    }

    /**
     * @brief Returns the number of elements the current storage can hold.
     *
     * @return The current capacity.
     */
    size_type capacity() const noexcept
    {
        return capacity_;
    }

    /**
     * @brief Returns the largest possible number of elements.
     *
     * @details
     * - Bounded so that the byte size and pointer difference of the storage stay representable.
     *
     * @return The largest supported element count.
     */
    size_type max_size() const noexcept
    {
        return kMaxSize;
    }

    /**
     * @brief Returns true when the vector contains no elements.
     *
     * @return true when size() is zero.
     */
    bool empty() const noexcept
    {
        return size_ == 0;
    }

    /**
     * @brief Returns a reference to element i without bounds checking.
     *
     * @param i Zero-based element index; must be less than size().
     * @return A reference to element i.
     */
    reference operator[](size_type i) noexcept
    {
        assert(i < size_);
        return data_[i];
    }

    /**
     * @brief Returns a const reference to element i without bounds checking.
     *
     * @param i Zero-based element index; must be less than size().
     * @return A const reference to element i.
     */
    const_reference operator[](size_type i) const noexcept
    {
        assert(i < size_);
        return data_[i];
    }

    /**
     * @brief Returns a reference to element i.
     *
     * @param i Zero-based element index.
     * @return A reference to element i.
     * @throws std::out_of_range when i is not less than size().
     */
    reference at(size_type i)
    {
        if (i >= size_)
            throw std::out_of_range("SmallVector::at");
        return data_[i];
    }

    /**
     * @brief Returns a const reference to element i.
     *
     * @param i Zero-based element index.
     * @return A const reference to element i.
     * @throws std::out_of_range when i is not less than size().
     */
    const_reference at(size_type i) const
    {
        if (i >= size_)
            throw std::out_of_range("SmallVector::at");
        return data_[i];
    }

    /**
     * @brief Returns a reference to the first element; requires !empty().
     *
     * @return A reference to the first element.
     */
    reference front() noexcept
    {
        assert(!empty());
        return data_[0];
    }

    /**
     * @brief Returns a const reference to the first element; requires !empty().
     *
     * @return A const reference to the first element.
     */
    const_reference front() const noexcept
    {
        assert(!empty());
        return data_[0];
    }

    /**
     * @brief Returns a reference to the last element; requires !empty().
     *
     * @return A reference to the last element.
     */
    reference back() noexcept
    {
        assert(!empty());
        return data_[size_ - 1];
    }

    /**
     * @brief Returns a const reference to the last element; requires !empty().
     *
     * @return A const reference to the last element.
     */
    const_reference back() const noexcept
    {
        assert(!empty());
        return data_[size_ - 1];
    }

    /**
     * @brief Returns a pointer to the element storage.
     *
     * @return A pointer to the contiguous element storage.
     */
    pointer data() noexcept
    {
        return data_;
    }

    /**
     * @brief Returns a const pointer to the element storage.
     *
     * @return A const pointer to the contiguous element storage.
     */
    const_pointer data() const noexcept
    {
        return data_;
    }

    /**
     * @brief Returns an iterator to the first element.
     *
     * @return An iterator to the first element.
     */
    iterator begin() noexcept
    {
        return data_;
    }

    /**
     * @brief Returns a const iterator to the first element.
     *
     * @return A const iterator to the first element.
     */
    const_iterator begin() const noexcept
    {
        return data_;
    }

    /**
     * @brief Returns a const iterator to the first element.
     *
     * @return A const iterator to the first element.
     */
    const_iterator cbegin() const noexcept
    {
        return data_;
    }

    /**
     * @brief Returns an iterator one past the last element.
     *
     * @return An iterator one past the last element.
     */
    iterator end() noexcept
    {
        return data_ + size_;
    }

    /**
     * @brief Returns a const iterator one past the last element.
     *
     * @return A const iterator one past the last element.
     */
    const_iterator end() const noexcept
    {
        return data_ + size_;
    }

    /**
     * @brief Returns a const iterator one past the last element.
     *
     * @return A const iterator one past the last element.
     */
    const_iterator cend() const noexcept
    {
        return data_ + size_;
    }

    /**
     * @brief Appends a copy of value at the end.
     *
     * @param value The value to copy; it may refer to an element of this vector.
     */
    void push_back(const T& value)
    {
        emplace_back(value);
    }

    /**
     * @brief Appends value at the end by moving it.
     *
     * @param value The value to move; it may refer to an element of this vector.
     */
    void push_back(T&& value)
    {
        emplace_back(std::move(value));
    }

    /**
     * @brief Constructs a new element in place at the end.
     *
     * @details
     * - When reallocation is needed, the new element is constructed from args before old elements are relocated, so
     *   args may refer to elements of this vector.
     *
     * @param args Arguments forwarded to the T constructor.
     * @return A reference to the new last element.
     * @throws std::length_error when growth would exceed max_size().
     */
    template <typename... Args>
    reference emplace_back(Args&&... args)
    {
        if (size_ < capacity_) {
            T* const element = std::construct_at(data_ + size_, std::forward<Args>(args)...);
            ++size_;
            return *element;
        }
        return grow_and_emplace_back(std::forward<Args>(args)...);
    }

    /**
     * @brief Destroys the last element; does nothing when the vector is empty.
     */
    void pop_back() noexcept
    {
        if (empty())
            return;
        --size_;
        std::destroy_at(data_ + size_);
    }

    /**
     * @brief Ensures capacity is at least new_capacity.
     *
     * @details
     * - Existing pointers, references and iterators are invalidated when a new buffer is allocated.
     * - Provides the strong exception guarantee when T is copy-constructible or nothrow move-constructible. A
     *   move-only T with a potentially throwing move constructor gets the basic guarantee.
     *
     * @param new_capacity The requested capacity.
     * @throws std::length_error when new_capacity exceeds max_size().
     */
    void reserve(size_type new_capacity)
    {
        if (new_capacity <= capacity_)
            return;
        if (new_capacity > kMaxSize)
            throw std::length_error("SmallVector::reserve");

        const size_type old_size = size_;
        T* const        new_data = allocate_and_relocate(new_capacity, old_size);
        commit_storage(new_data, new_capacity, old_size);
    }

    /**
     * @brief Changes the number of elements.
     *
     * @details
     * - Shrinking destroys the removed tail elements without changing capacity.
     * - Growing value-initializes appended elements, reallocating with geometric capacity when count exceeds
     *   capacity(), and provides the strong exception guarantee when construction fails; a move-only T with a
     *   potentially throwing move constructor gets the basic guarantee during relocation.
     *
     * @param count The new number of elements.
     * @throws std::length_error when count exceeds max_size().
     */
    void resize(size_type count)
    {
        if (count < size_) {
            std::destroy_n(data_ + count, size_ - count);
            size_ = count;
            return;
        }
        if (count == size_)
            return;

        if (count > capacity_) {
            grow_and_default_construct(count);
            return;
        }

        const size_type old_size = size_;
        try {
            while (size_ < count) {
                std::construct_at(data_ + size_);
                ++size_;
            }
        }
        catch (...) {
            std::destroy_n(data_ + old_size, size_ - old_size);
            size_ = old_size;
            throw;
        }
    }

    /**
     * @brief Destroys all elements while keeping the current capacity.
     */
    void clear() noexcept
    {
        destroy_elements();
    }

    /**
     * @brief Reduces storage to fit the current size.
     *
     * @details
     * - Releases the heap allocation and returns elements to the inline buffer when size() <= InlineCapacity.
     * - When the vector stays on the heap, shrinks the allocation to exactly size() if it is smaller than capacity().
     * - Provides the strong exception guarantee when T is copy-constructible or nothrow move-constructible; otherwise
     *   relocation has the basic guarantee.
     */
    void shrink_to_fit()
    {
        if (!using_heap())
            return;

        if (size_ <= InlineCapacity) {
            T* const inline_data = inline_ptr();
            relocate_elements(data_, size_, inline_data);
            commit_storage(inline_data, InlineCapacity, size_);
            return;
        }

        if (size_ < capacity_) {
            const size_type new_size = size_;
            T* const        new_data = allocate_and_relocate(new_size, new_size);
            commit_storage(new_data, new_size, new_size);
        }
    }

    /**
     * @brief Exchanges the contents of two vectors.
     *
     * @param other The vector to exchange contents with.
     */
    void swap(SmallVector& other) noexcept(std::is_nothrow_move_constructible_v<T> && std::is_nothrow_destructible_v<T>)
    {
        if (this == &other)
            return;
        SmallVector temporary(std::move(*this));
        *this = std::move(other);
        other = std::move(temporary);
    }

  private:
    /**
     * @brief Returns a pointer to the inline element storage.
     */
    T* inline_ptr() noexcept
    {
        return reinterpret_cast<T*>(buffer_);
    }

    /**
     * @brief Returns a const pointer to the inline element storage.
     */
    const T* inline_ptr() const noexcept
    {
        return reinterpret_cast<const T*>(buffer_);
    }

    /**
     * @brief Returns true when elements live in heap storage instead of the inline buffer.
     */
    bool using_heap() const noexcept
    {
        return data_ != inline_ptr();
    }

    /**
     * @brief Computes the capacity for growing to at least minimum.
     *
     * @details
     * - Doubles the current capacity when that covers the request, bounded by max_size(); otherwise uses minimum.
     *
     * @param minimum The minimum required capacity.
     * @return The chosen capacity, at least minimum.
     * @throws std::length_error when minimum exceeds max_size().
     */
    size_type growth_capacity(size_type minimum) const
    {
        if (minimum > kMaxSize)
            throw std::length_error("SmallVector capacity exceeds max_size()");
        const size_type doubled = capacity_ > kMaxSize / 2 ? kMaxSize : capacity_ * 2;
        return minimum > doubled ? minimum : doubled;
    }

    /**
     * @brief Allocates raw uninitialized heap storage respecting T's alignment.
     *
     * @param n Element count; must not exceed kMaxSize.
     */
    static T* allocate(size_type n)
    {
        assert(n > 0);
        assert(n <= kMaxSize);
        if constexpr (alignof(T) > alignof(std::max_align_t)) {
            return static_cast<T*>(::operator new(sizeof(T) * n, std::align_val_t(alignof(T))));
        }
        else {
            return static_cast<T*>(::operator new(sizeof(T) * n));
        }
    }

    /**
     * @brief Frees heap storage previously returned by allocate().
     */
    static void deallocate(T* p) noexcept
    {
        if constexpr (alignof(T) > alignof(std::max_align_t)) {
            ::operator delete(p, std::align_val_t(alignof(T)));
        }
        else {
            ::operator delete(p);
        }
    }

    /**
     * @brief Owns one raw heap buffer and frees it on destruction unless released.
     */
    class StorageGuard {
      public:
        /**
         * @brief Takes ownership of a heap buffer.
         *
         * @param data The buffer to own.
         */
        explicit StorageGuard(T* data) noexcept
          : data_(data)
        {}

        StorageGuard(const StorageGuard&)            = delete;
        StorageGuard& operator=(const StorageGuard&) = delete;

        ~StorageGuard() noexcept
        {
            if (data_ != nullptr)
                SmallVector::deallocate(data_);
        }

      public:
        /**
         * @brief Returns the owned buffer.
         *
         * @return The owned buffer pointer.
         */
        T* data() const noexcept
        {
            return data_;
        }

        /**
         * @brief Relinquishes ownership and returns the buffer.
         *
         * @return The previously owned buffer pointer.
         */
        T* release() noexcept
        {
            T* const data = data_;
            data_         = nullptr;
            return data;
        }

      private:
        T* data_;
    };

    /**
     * @brief Copy-constructs n elements from src into uninitialized dst.
     *
     * @details
     * - On exception, already constructed elements in dst are destroyed and the exception is rethrown; src is unchanged.
     */
    static void copy_elements(const T* src, size_type n, T* dst)
    {
        static_assert(std::is_copy_constructible_v<T>, "SmallVector copy operations require copy-constructible T");
        if (n == 0)
            return;
        std::uninitialized_copy_n(src, n, dst);
    }

    /**
     * @brief Move-constructs n elements from src into uninitialized dst.
     *
     * @details
     * - On exception, already constructed elements in dst are destroyed and the exception is rethrown; elements of
     *   src that were already moved from remain valid but unspecified.
     */
    static void move_elements(T* src, size_type n, T* dst)
    {
        static_assert(std::is_move_constructible_v<T>, "SmallVector move operations require move-constructible T");
        if (n == 0)
            return;
        std::uninitialized_move_n(src, n, dst);
    }

    /**
     * @brief Relocates n elements from src into uninitialized dst.
     *
     * @details
     * - Uses move construction unless T is copyable and its move constructor may throw, in which case it copies to
     *   keep src intact when an exception is thrown.
     * - On exception, already constructed elements in dst are destroyed and the exception is rethrown.
     */
    static void relocate_elements(T* src, size_type n, T* dst)
    {
        if constexpr (!std::is_move_constructible_v<T>) {
            static_assert(std::is_copy_constructible_v<T>, "SmallVector requires T to be move- or copy-constructible");
            copy_elements(src, n, dst);
        }
        else if constexpr (std::is_nothrow_move_constructible_v<T> || !std::is_copy_constructible_v<T>) {
            move_elements(src, n, dst);
        }
        else {
            copy_elements(src, n, dst);
        }
    }

    /**
     * @brief Destroys all live elements and resets size to zero.
     */
    void destroy_elements() noexcept
    {
        std::destroy_n(data_, size_);
        size_ = 0;
    }

    /**
     * @brief Destroys old elements, releases old storage, and installs a new buffer and size.
     */
    void commit_storage(T* new_data, size_type new_capacity, size_type new_size) noexcept
    {
        const bool old_on_heap = using_heap();
        T* const   old_data    = data_;
        std::destroy_n(old_data, size_);
        if (old_on_heap)
            deallocate(old_data);
        data_     = new_data;
        capacity_ = new_capacity;
        size_     = new_size;
    }

    /**
     * @brief Destroys all elements and resets the vector to the empty inline state.
     */
    void destroy_and_reset() noexcept
    {
        commit_storage(inline_ptr(), InlineCapacity, 0);
    }

    /**
     * @brief Allocates new storage and relocates count old elements into it.
     */
    T* allocate_and_relocate(size_type new_capacity, size_type count)
    {
        assert(count <= new_capacity);
        StorageGuard storage(allocate(new_capacity));
        relocate_elements(data_, count, storage.data());
        return storage.release();
    }

    /**
     * @brief Grows the storage and default-constructs the appended elements with rollback on failure.
     */
    void grow_and_default_construct(size_type count)
    {
        const size_type new_capacity = growth_capacity(count);
        StorageGuard    storage(allocate(new_capacity));
        T* const        new_data = storage.data();
        const size_type old_size = size_;
        size_type       appended = 0;
        try {
            for (size_type i = old_size; i < count; ++i) {
                std::construct_at(new_data + i);
                ++appended;
            }
            relocate_elements(data_, old_size, new_data);
        }
        catch (...) {
            std::destroy_n(new_data + old_size, appended);
            throw;
        }
        commit_storage(storage.release(), new_capacity, count);
    }

    /**
     * @brief Allocates new storage, constructs the new last element first, and relocates old elements.
     *
     * @details
     * - Constructing the new element before relocating old elements makes self-referential emplace_back(expr)
     *   safe across reallocation.
     */
    template <typename... Args>
    reference grow_and_emplace_back(Args&&... args)
    {
        const size_type new_capacity = growth_capacity(size_ + 1);
        StorageGuard    storage(allocate(new_capacity));
        T* const        new_data    = storage.data();
        T* const        new_element = std::construct_at(new_data + size_, std::forward<Args>(args)...);
        try {
            relocate_elements(data_, size_, new_data);
        }
        catch (...) {
            std::destroy_at(new_element);
            throw;
        }
        const size_type new_size = size_ + 1;
        commit_storage(storage.release(), new_capacity, new_size);
        return *new_element;
    }

    /**
     * @brief Transfers state from another vector into an empty inline-backed target.
     */
    void move_from(SmallVector&& other) noexcept(std::is_nothrow_move_constructible_v<T>
                                                 && std::is_nothrow_destructible_v<T>)
    {
        if (other.using_heap()) {
            data_     = other.data_;
            size_     = other.size_;
            capacity_ = other.capacity_;

            other.data_     = other.inline_ptr();
            other.size_     = 0;
            other.capacity_ = InlineCapacity;
            return;
        }

        const size_type count = other.size_;
        if (count == 0)
            return;
        relocate_elements(other.data_, count, data_);
        std::destroy_n(other.data_, count);
        other.size_ = 0;
        size_       = count;
    }

  private:
    inline static constexpr size_type kMaxSize =
      static_cast<size_type>(std::numeric_limits<difference_type>::max()) / sizeof(T);
    static_assert(InlineCapacity <= kMaxSize, "SmallVector inline capacity exceeds max_size()");

    /// Uninitialized inline element storage aligned for T.
    alignas(T) std::byte buffer_[sizeof(T) * InlineCapacity];
    /// Active element storage: inline buffer or heap allocation.
    T* data_;
    /// Number of live elements.
    size_type size_;
    /// Number of elements the active storage can hold.
    size_type capacity_;
};

/**
 * @brief Exchanges the contents of two vectors.
 *
 * @param left The first vector.
 * @param right The second vector.
 */
template <typename T, std::size_t InlineCapacity>
void swap(SmallVector<T, InlineCapacity>& left, SmallVector<T, InlineCapacity>& right) noexcept(noexcept(left.swap(right)))
{
    left.swap(right);
}

VN_CORE_NS_END
