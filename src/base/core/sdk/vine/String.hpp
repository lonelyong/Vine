#pragma once
#include "core_global.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <climits>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <initializer_list>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <vector>

VN_CORE_NS_BEGIN

/** Optimized C-style string length function
 *  Supports char, char16_t, and char32_t with platform-specific optimizations.
 *  @tparam T Character type (char, char16_t, or char32_t)
 *  @param data Null-terminated string pointer
 *  @return The length of the string (number of characters before null terminator)
 */
template <typename T>
size_t cstrlen(const T* data);

/** Specialization for char using strlen
 *  Uses optimized std::strlen for maximum performance.
 */
template <>
VN_CORE_API size_t cstrlen<char>(const char* data);

/** Specialization for char16_t
 *  Platform-optimized: uses wcslen on Windows, pointer traversal on Unix/Linux.
 */
template <>
VN_CORE_API size_t cstrlen<char16_t>(const char16_t* data);

/** Specialization for char32_t
 *  Platform-optimized: uses wcslen on Unix/Linux, pointer traversal on Windows.
 */
template <>
VN_CORE_API size_t cstrlen<char32_t>(const char32_t* data);

/** String class that wraps std::u8string and provides additional functionality
 *  such as encoding conversions, formatting, and splitting.
 *  The storage is UTF-8 code units: as_std_str() and std_str_view() hand the same bytes out
 *  without converting, and the fromXXX()/toXXX() helpers are the only places where the encoding changes.
 *  Naming: the container accessors carry the as_ prefix because "std::string" does not say that nothing is copied,
 *  while the view accessors do not need it - "_view" already means "aliases the storage, no copy".
 */
class VN_CORE_API String final {

  public:
    using impl_type              = std::u8string;
    using value_type             = std::u8string::value_type;
    using size_type              = std::u8string::size_type;
    using iterator               = std::u8string::iterator;
    using const_iterator         = std::u8string::const_iterator;
    using reverse_iterator       = std::u8string::reverse_iterator;
    using const_reverse_iterator = std::u8string::const_reverse_iterator;
    using view_type              = std::u8string_view;

    /** Not-found sentinel value, same semantics as std::u8string::npos. */
    static constexpr size_type npos = impl_type::npos;

  public:
    /** Default constructor, creates an empty string */
    constexpr String()
    {}

    /** Constructor that fills the string with count copies of ch
     *  @param count Number of characters to generate
     *  @param ch Character used to fill the string
     */
    constexpr String(size_type count, value_type ch)
      : stdstr_(count, ch)
    {}

    /** Constructor from iterator range [first, last)
     *  @param first Iterator to the first element
     *  @param last Iterator one-past the last element
     */
    template <typename InputIt>
    constexpr String(InputIt first, InputIt last)
      : stdstr_(first, last)
    {}

    /** Constructor from null-terminated C-style string */
    constexpr String(const value_type* data)
      : stdstr_(data)
    {}

    /** Constructor from character array with specified length */
    constexpr String(const value_type* data, size_type count)
      : stdstr_(data, count)
    {}

    /** Constructor from std::u8string */
    constexpr explicit String(const impl_type& str)
      : stdstr_(str)
    {}

    /** Constructor from substring of std::u8string
     *  @param str Source string
     *  @param pos Start position in str
     *  @param count Number of characters to copy (default: npos = until end)
     */
    constexpr String(const impl_type& str, size_type pos, size_type count = npos)
      : stdstr_(str, pos, count)
    {}

    /** Move constructor from std::u8string
     *  @param str Source string that will be moved from
     */
    constexpr explicit String(impl_type&& str)
      : stdstr_(std::move(str))
    {}

    /** Constructor from std::u8string_view
     *  @param str Source view
     */
    constexpr explicit String(view_type str)
      : stdstr_(str)
    {}

    /** Constructor from substring of std::u8string_view
     *  @param str Source view
     *  @param pos Start position in str
     *  @param count Number of characters to copy (default: npos = until end)
     */
    constexpr String(view_type str, size_type pos, size_type count = npos)
      : stdstr_(str.substr(pos, count))
    {}

    /** Constructor from initializer list of UTF-8 code units
     *  @param ilist Initial character sequence
     */
    constexpr String(std::initializer_list<value_type> ilist)
      : stdstr_(ilist)
    {}

    /** Copy constructor
     *  @param other Source string
     *  @note Not noexcept: deep copy can allocate, and a failed allocation must throw
     *        std::bad_alloc instead of terminating.
     */
    constexpr String(const String& other)
      : stdstr_(other.stdstr_)
    {}

    /** Move constructor */
    constexpr String(String&& other) noexcept
      : stdstr_(std::move(other.stdstr_))
    {}

  public:
    /** The same UTF-8 bytes seen as a std::string, without converting or copying: std::u8string
     *  and std::string are the same template over one-byte character types, and they lay out
     *  identically on every standard library we support.
     *  This is a deliberate reliance on that implementation detail, not something the C++
     *  standard defines: a program may only access an object through its own type - or through
     *  char / unsigned char / std::byte. The static_asserts next to the storage catch a layout
     *  change at compile time, and StringTest compares the small-string object bytes of the two
     *  instantiations at run time. If the storage type ever changes, this accessor is the first
     *  thing to revisit.
     *  @return Reference to the same bytes, typed as std::string
     */
    const std::string& as_std_str() const noexcept
    {
        return reinterpret_cast<const std::string&>(stdstr_);
    }

    /** A view of the same UTF-8 bytes as char: what the std::string-shaped world (ostreams,
     *  printf("%s"), Qt) wants. Fully defined - char may alias any object - and zero copy.
     *  @return View over the internal buffer; NUL-terminated, because it points into std::u8string
     *          storage, and valid until the string is modified
     */
    std::string_view std_str_view() const noexcept
    {
        return { reinterpret_cast<const char*>(stdstr_.data()), stdstr_.size() };
    }

    /** The internal UTF-8 storage itself, read-only - what encoding converters and
     *  std::u8string-shaped APIs need. Prefer std_u8str_view() when a view is enough.
     *  @return Const reference to the internal std::u8string
     */
    constexpr const std::u8string& as_std_u8str() const
    {
        return stdstr_;
    }

    /** A view of the internal UTF-8 buffer as char8_t: the same type, no conversion at all.
     *  @return View over the internal buffer, valid until the string is modified
     */
    constexpr std::u8string_view std_u8str_view() const noexcept
    {
        return stdstr_;
    }

    /** Get the number of characters in the string
     *  @return The length of the string
     */
    constexpr size_type size() const noexcept
    {
        return stdstr_.size();
    }

    /** Get the number of characters in the string (alias for size())
     *  @return The length of the string
     */
    constexpr size_type length() const noexcept
    {
        return stdstr_.length();
    }

    /** Get the allocated capacity of the string buffer
     *  @return The capacity of the allocated buffer
     */
    constexpr size_type capacity() const noexcept
    {
        return stdstr_.capacity();
    }

    /** Get the maximum size supported by the string implementation. */
    constexpr size_type max_size() const noexcept
    {
        return stdstr_.max_size();
    }

    /** Check if the string is empty
     *  @return true if the string has no characters, false otherwise
     */
    constexpr bool empty() const noexcept
    {
        return stdstr_.empty();
    }

    /** Get a mutable pointer to the string data
     *  @return Pointer to the internal character array
     *  @warning The returned pointer becomes invalid if the string is modified through methods like
     *           assign(), insert(), replace(), clear(), resize(), or any operation that changes capacity.
     *           Do not use the pointer after any such modification.
     *  @note The returned pointer is valid as long as the string is not modified
     */
    constexpr value_type* data() noexcept
    {
        return stdstr_.data();
    }

    /** Get a const pointer to the string data
     *  @return Const pointer to the internal character array
     *  @warning The returned pointer becomes invalid if the string is modified through methods like
     *           assign(), insert(), replace(), clear(), resize(), or any operation that changes capacity.
     *           Do not use the pointer after any such modification.
     *  @note The returned pointer is valid as long as the string is not modified
     */
    constexpr const value_type* data() const noexcept
    {
        return stdstr_.data();
    }

    /** Get a null-terminated pointer to UTF-8 code units. */
    constexpr const value_type* c_str() const noexcept
    {
        return stdstr_.c_str();
    }

    /** Access first character (undefined behavior if empty). */
    constexpr value_type& front() noexcept
    {
        return stdstr_.front();
    }

    /** Access first character (undefined behavior if empty). */
    constexpr const value_type& front() const noexcept
    {
        return stdstr_.front();
    }

    /** Access last character (undefined behavior if empty). */
    constexpr value_type& back() noexcept
    {
        return stdstr_.back();
    }

    /** Access last character (undefined behavior if empty). */
    constexpr const value_type& back() const noexcept
    {
        return stdstr_.back();
    }

    /** Clear the string, making it empty
     *  @note The capacity is not changed
     */
    constexpr void clear() noexcept
    {
        stdstr_.clear();
    }

    /** Append one character to the end of the string. */
    constexpr void push_back(value_type ch)
    {
        stdstr_.push_back(ch);
    }

    /** Remove the last character (undefined behavior if empty). */
    constexpr void pop_back()
    {
        stdstr_.pop_back();
    }

    /** Resize the string to a new size
     *  @param new_size The new size of the string
     *  @param ch Character to fill new positions with (default: null character)
     *  @note If new_size is larger than current size, appends ch characters
     *        If new_size is smaller than current size, truncates the string
     */
    constexpr void resize(size_type new_size, value_type ch = {})
    {
        stdstr_.resize(new_size, ch);
    }

    /** Reserve capacity for the string
     *  @param new_cap The new capacity to reserve
     *  @note If new_cap is less than current capacity, this call has no effect
     */
    constexpr void reserve(size_type new_cap)
    {
        stdstr_.reserve(new_cap);
    }

    /** Shrink the capacity to match the current size
     *  @note Releases unused memory allocated by the string
     */
    constexpr void shrink_to_fit() noexcept
    {
        stdstr_.shrink_to_fit();
    }

    /** Swap contents with another string
     *  @param s The string to swap with
     *  @note This operation is guaranteed to not throw
     */
    constexpr void swap(String& s) noexcept
    {
        stdstr_.swap(s.stdstr_);
    }

    /** Assign a character repeated count times
     *  @param count The number of times to repeat the character
     *  @param ch The character to assign
     *  @return Reference to this string
     *  @note Replaces the current string content
     */
    constexpr String& assign(size_type count, value_type ch)
    {
        stdstr_.assign(count, ch);
        return *this;
    }

    /** Compatibility overload: assign(ch, count). */
    constexpr String& assign(value_type ch, size_type count)
    {
        return assign(count, ch);
    }

    /** Assign from another string
     *  @param str The source string to assign
     *  @return Reference to this string
     *  @note Performs a deep copy of the source string
     */
    constexpr String& assign(const String& str)
    {
        stdstr_.assign(str.stdstr_);
        return *this;
    }

    /** Assign from UTF-8 string_view
     *  @param str Source view
     *  @return Reference to this string
     */
    constexpr String& assign(view_type str)
    {
        stdstr_.assign(str);
        return *this;
    }

    /** Assign from substring of UTF-8 string_view
     *  @param str Source view
     *  @param pos Start position in str
     *  @param count Number of characters to copy (default: npos = until end)
     *  @return Reference to this string
     */
    constexpr String& assign(view_type str, size_type pos, size_type count = npos)
    {
        stdstr_.assign(str.substr(pos, count));
        return *this;
    }

    /** Assign a substring from another string
     *  @param str The source string
     *  @param pos The starting position in the source string
     *  @param count The number of characters to copy
     *  @return Reference to this string
     *  @note Copies characters [pos, pos + count) from str
     */
    constexpr String& assign(const String& str, size_type pos, size_type count)
    {
        stdstr_.assign(str.stdstr_, pos, count);
        return *this;
    }

    /** Assign using move semantics from another string
     *  @param str The source string (will be moved from)
     *  @return Reference to this string
     *  @note Transfers ownership of the buffer from str to this string
     */
    constexpr String& assign(String&& str)
    {
        stdstr_.assign(std::move(str.stdstr_));
        return *this;
    }

    /** Assign from an iterator range
     *  @param begin Iterator to the beginning of the range
     *  @param end Iterator to the end of the range (exclusive)
     *  @return Reference to this string
     *  @note Copies all characters in the range [begin, end)
     */
    constexpr String& assign(const_iterator begin, const_iterator end)
    {
        stdstr_.assign(begin, end);
        return *this;
    }

    /** Assign from generic iterator range [first, last)
     *  @param first Iterator to the first element
     *  @param last Iterator one-past the last element
     *  @return Reference to this string
     */
    template <typename InputIt>
    constexpr String& assign(InputIt first, InputIt last)
    {
        stdstr_.assign(first, last);
        return *this;
    }

    /** Assign from a C-style character array
     *  @param data Pointer to the character array
     *  @param count The number of characters to copy (default: npos = until null terminator)
     *  @return Reference to this string
     *  @note If count is npos, all characters up to the null terminator are copied
     */
    constexpr String& assign(const value_type* data, size_type count)
    {
        stdstr_.assign(data, count);
        return *this;
    }

    /** Assign from null-terminated UTF-8 character array
     *  @param data Pointer to null-terminated UTF-8 code units
     *  @return Reference to this string
     */
    constexpr String& assign(const value_type* data)
    {
        stdstr_.assign(data);
        return *this;
    }

    /** Assign from initializer-list contents
     *  @param ilist Initial character sequence
     *  @return Reference to this string
     */
    constexpr String& assign(std::initializer_list<value_type> ilist)
    {
        stdstr_.assign(ilist);
        return *this;
    }

    /** Append count copies of a character
     *  @param count Number of copies to append
     *  @param ch Character to append
     *  @return Reference to this string
     */
    constexpr String& append(size_type count, value_type ch)
    {
        stdstr_.append(count, ch);
        return *this;
    }

    /** Append another String
     *  @param str Source string to append
     *  @return Reference to this string
     */
    constexpr String& append(const String& str)
    {
        stdstr_.append(str.stdstr_);
        return *this;
    }

    /** Append UTF-8 string_view
     *  @param str Source view to append
     *  @return Reference to this string
     */
    constexpr String& append(view_type str)
    {
        stdstr_.append(str);
        return *this;
    }

    /** Append substring [pos, pos+count) from another String
     *  @param str Source string
     *  @param pos Start position in str
     *  @param count Number of characters to append (default: npos = until end)
     *  @return Reference to this string
     */
    constexpr String& append(const String& str, size_type pos, size_type count = npos)
    {
        stdstr_.append(str.stdstr_, pos, count);
        return *this;
    }

    /** Append substring of UTF-8 string_view
     *  @param str Source view
     *  @param pos Start position in str
     *  @param count Number of characters to append (default: npos = until end)
     *  @return Reference to this string
     */
    constexpr String& append(view_type str, size_type pos, size_type count = npos)
    {
        stdstr_.append(str.substr(pos, count));
        return *this;
    }

    /** Append count code units from C-style UTF-8 array
     *  @param data Pointer to UTF-8 code units
     *  @param count Number of code units to append
     *  @return Reference to this string
     */
    constexpr String& append(const value_type* data, size_type count)
    {
        stdstr_.append(data, count);
        return *this;
    }

    /** Append null-terminated C-style UTF-8 array
     *  @param data Pointer to null-terminated UTF-8 code units
     *  @return Reference to this string
     */
    constexpr String& append(const value_type* data)
    {
        stdstr_.append(data);
        return *this;
    }

    /** Append from generic iterator range [first, last)
     *  @param first Iterator to first element
     *  @param last Iterator one-past last element
     *  @return Reference to this string
     */
    template <typename InputIt>
    constexpr String& append(InputIt first, InputIt last)
    {
        stdstr_.append(first, last);
        return *this;
    }

    /** Append initializer-list contents
     *  @param ilist Character sequence to append
     *  @return Reference to this string
     */
    constexpr String& append(std::initializer_list<value_type> ilist)
    {
        stdstr_.append(ilist);
        return *this;
    }

    /** Insert a single character at the specified position
     *  @param pos The position to insert at
     *  @param count
     *  @param ch The character to insert
     *  @return Reference to this string
     *  @note Shifts all characters from pos onwards to the right
     */
    constexpr String& insert(size_type pos, size_type count, value_type ch)
    {
        stdstr_.insert(pos, count, ch);
        return *this;
    }

    /** Insert a C-style string at the specified position
     *  @param pos The position to insert at
     *  @param data Pointer to the character array
     *  @param count The number of characters to insert (default: npos = until null terminator)
     *  @return Reference to this string
     *  @note If count is npos, all characters up to the null terminator are inserted
     */
    constexpr String& insert(size_type pos, const value_type* data, size_type count)
    {
        stdstr_.insert(pos, data, count);
        return *this;
    }

    /** Insert null-terminated UTF-8 C-string at the specified position
     *  @param pos The position to insert at
     *  @param data Pointer to null-terminated UTF-8 code units
     *  @return Reference to this string
     */
    constexpr String& insert(size_type pos, const value_type* data)
    {
        stdstr_.insert(pos, data);
        return *this;
    }

    /** Insert a string at the specified position
     *  @param pos The position to insert at
     *  @param str The source string to insert
     *  @return Reference to this string
     *  @note The entire str is inserted at position pos
     */
    constexpr String& insert(size_type pos, const String& str)
    {
        stdstr_.insert(pos, str.stdstr_);
        return *this;
    }

    /** Insert a substring at the specified position
     *  @param pos The position to insert at
     *  @param str The source string
     *  @param str_pos The starting position in the source string
     *  @param count The number of characters to insert (default: npos)
     *  @return Reference to this string
     *  @note Inserts characters [str_pos, str_pos + count) from str at position pos
     */
    constexpr String& insert(size_type pos, const String& str, size_type str_pos, size_type count = npos)
    {
        stdstr_.insert(pos, str.stdstr_, str_pos, count);
        return *this;
    }

    /** Insert one character before iterator position
     *  @param pos Insertion position
     *  @param ch Character to insert
     *  @return Iterator to inserted character
     */
    constexpr iterator insert(const_iterator pos, value_type ch)
    {
        return stdstr_.insert(pos, ch);
    }

    /** Insert count copies of a character before iterator position
     *  @param pos Insertion position
     *  @param count Number of copies to insert
     *  @param ch Character to insert
     *  @return Iterator to first inserted character
     */
    constexpr iterator insert(const_iterator pos, size_type count, value_type ch)
    {
        return stdstr_.insert(pos, count, ch);
    }

    /** Insert initializer-list contents before iterator position
     *  @param pos Insertion position
     *  @param ilist Character sequence to insert
     *  @return Iterator to first inserted character
     */
    constexpr iterator insert(const_iterator pos, std::initializer_list<value_type> ilist)
    {
        return stdstr_.insert(pos, ilist);
    }

    /** Replace a range with a single character
     *  @param pos The starting position of the range to replace
     *  @param count1 The number of characters to replace
     *  @param count2 The number of characters to insert
     *  @param ch The character to use as replacement
     *  @return Reference to this string
     *  @note Replaces characters [pos, pos + count1) with count2 copies of ch
     */
    constexpr String& replace(size_type pos, size_type count1, size_type count2, value_type ch)
    {
        stdstr_.replace(pos, count1, count2, ch);
        return *this;
    }

    /** Replace a range with a C-style string
     *  @param pos The starting position of the range to replace
     *  @param count The number of characters to replace
     *  @param data Pointer to the character array
     *  @param data_count The number of characters to use (default: npos = until null terminator)
     *  @return Reference to this string
     *  @note Replaces characters [pos, pos + count) with data[0..data_count)
     */
    constexpr String& replace(size_type pos, size_type count, const value_type* data, size_type data_count)
    {
        stdstr_.replace(pos, count, data, data_count);
        return *this;
    }

    /** Replace [pos, pos+count) with a null-terminated UTF-8 C-string
     *  @param pos The starting position of the range to replace
     *  @param count The number of characters to replace
     *  @param data Pointer to null-terminated UTF-8 code units
     *  @return Reference to this string
     */
    constexpr String& replace(size_type pos, size_type count, const value_type* data)
    {
        stdstr_.replace(pos, count, data);
        return *this;
    }

    /** Replace a range with another string
     *  @param pos The starting position of the range to replace
     *  @param count The number of characters to replace
     *  @param str The source string
     *  @return Reference to this string
     *  @note Replaces characters [pos, pos + count) with the entire str
     */
    constexpr String& replace(size_type pos, size_type count, const String& str)
    {
        stdstr_.replace(pos, count, str.stdstr_);
        return *this;
    }

    /** Replace a range with a substring
     *  @param pos The starting position of the range to replace
     *  @param count The number of characters to replace
     *  @param str The source string
     *  @param str_pos The starting position in the source string
     *  @param str_count The number of characters to use (default: npos)
     *  @return Reference to this string
     *  @note Replaces characters [pos, pos + count) with str[str_pos, str_pos + str_count)
     */
    constexpr String& replace(size_type pos, size_type count, const String& str, size_type str_pos, size_type str_count)
    {
        stdstr_.replace(pos, count, str.stdstr_, str_pos, str_count);
        return *this;
    }

    /** Replace iterator range [first, last) with count copies of ch
     *  @param first Range start
     *  @param last Range end (exclusive)
     *  @param count Number of copies to insert
     *  @param ch Character to insert
     *  @return Reference to this string
     */
    constexpr String& replace(const_iterator first, const_iterator last, size_type count, value_type ch)
    {
        stdstr_.replace(first, last, count, ch);
        return *this;
    }

    /** Replace iterator range [first, last) with another String
     *  @param first Range start
     *  @param last Range end (exclusive)
     *  @param str Replacement string
     *  @return Reference to this string
     */
    constexpr String& replace(const_iterator first, const_iterator last, const String& str)
    {
        stdstr_.replace(first, last, str.stdstr_);
        return *this;
    }

    /** Replace iterator range [first, last) with null-terminated UTF-8 C-string
     *  @param first Range start
     *  @param last Range end (exclusive)
     *  @param data Replacement null-terminated UTF-8 string
     *  @return Reference to this string
     */
    constexpr String& replace(const_iterator first, const_iterator last, const value_type* data)
    {
        stdstr_.replace(first, last, data);
        return *this;
    }

    /** Replace iterator range [first, last) with count code units from C-string
     *  @param first Range start
     *  @param last Range end (exclusive)
     *  @param data Replacement UTF-8 code units
     *  @param count Number of replacement code units
     *  @return Reference to this string
     */
    constexpr String& replace(const_iterator first, const_iterator last, const value_type* data, size_type count)
    {
        stdstr_.replace(first, last, data, count);
        return *this;
    }

    /** Replace iterator range [first, last) with initializer-list contents
     *  @param first Range start
     *  @param last Range end (exclusive)
     *  @param ilist Replacement character sequence
     *  @return Reference to this string
     */
    constexpr String& replace(const_iterator first, const_iterator last, std::initializer_list<value_type> ilist)
    {
        stdstr_.replace(first, last, ilist);
        return *this;
    }

    /** Erase count characters starting at index
     *  @param index Start position to erase
     *  @param count Number of characters to erase (default: npos = until end)
     *  @return Reference to this string
     */
    constexpr String& erase(size_type index = 0, size_type count = npos)
    {
        stdstr_.erase(index, count);
        return *this;
    }

    /** Erase character at iterator position and return iterator to next element. */
    constexpr iterator erase(const_iterator pos)
    {
        return stdstr_.erase(pos);
    }

    /** Erase iterator range [first, last) and return iterator to next element. */
    constexpr iterator erase(const_iterator first, const_iterator last)
    {
        return stdstr_.erase(first, last);
    }

    /** Get mutable reference to character at the specified index
     *  @param idx The index of the character
     *  @return Reference to the character
     *  @throws std::out_of_range if idx >= size()
     *  @warning The returned reference becomes invalid if the string is modified through methods like
     *           assign(), insert(), replace(), clear(), resize(), or any operation that changes capacity.
     *           Do not use the reference after any such modification.
     */
    constexpr value_type& at(size_type idx)
    {
        return stdstr_.at(idx);
    }

    /** Get const reference to character at the specified index
     *  @param idx The index of the character
     *  @return Const reference to the character
     *  @throws std::out_of_range if idx >= size()
     *  @warning The returned reference becomes invalid if the string is modified through methods like
     *           assign(), insert(), replace(), clear(), resize(), or any operation that changes capacity.
     *           Do not use the reference after any such modification.
     */
    constexpr const value_type& at(size_type idx) const
    {
        return stdstr_.at(idx);
    }

    /** Extract a substring
     *  @param start The starting position
     *  @param count The number of characters to extract (default: npos = to the end)
     *  @return A new string containing the substring
     *  @note Returns characters [start, start + count)
     *        If start >= size(), returns an empty string
     */
    constexpr String substr(size_type start, size_type count = npos) const
    {
        return String(stdstr_.substr(start, count));
    }

    /** Find the first occurrence of a character
     *  @param c The character to search for
     *  @param pos The starting position (default: 0)
     *  @return The index of the first occurrence, or npos if not found
     *  @note Searches in the range [pos, size())
     */
    constexpr size_type find(value_type c, size_type pos = 0) const
    {
        return stdstr_.find(c, pos);
    }

    /** Find the first occurrence of a substring
     *  @param str The substring to search for
     *  @param pos The starting position (default: 0)
     *  @return The index of the first occurrence, or npos if not found
     *  @note Searches in the range [pos, size())
     *        If str is empty, returns pos
     */
    constexpr size_type find(const String& str, size_type pos = 0) const
    {
        return stdstr_.find(str.stdstr_, pos);
    }

    /** Find the first occurrence of a C-style string
     *  @param data The C-style string to search for
     *  @param pos The starting position (default: 0)
     *  @return The index of the first occurrence, or npos if not found
     *  @note Searches in the range [pos, size())
     */
    constexpr size_type find(const value_type* data, size_type pos = 0) const
    {
        return stdstr_.find(data, pos);
    }

    /** Find the first occurrence of data[0..count) starting from pos
     *  @param data Pointer to UTF-8 code units to search for
     *  @param pos Starting search position
     *  @param count Number of code units from data used for matching
     *  @return The index of the first occurrence, or npos if not found
     */
    constexpr size_type find(const value_type* data, size_type pos, size_type count) const
    {
        return stdstr_.find(data, pos, count);
    }

    /** Find the first occurrence of a UTF-8 string_view starting from pos
     *  @param str The substring to search for
     *  @param pos Starting search position
     *  @return The index of the first occurrence, or npos if not found
     */
    constexpr size_type find(view_type str, size_type pos = 0) const noexcept
    {
        return stdstr_.find(str, pos);
    }

    /** Find the last occurrence of a character
     *  @param c The character to search for
     *  @param pos The starting position for backward search (default: npos = from the end)
     *  @return The index of the last occurrence, or npos if not found
     *  @note Searches backward in the range [0, pos]
     */
    constexpr size_type rfind(value_type c, size_type pos = npos) const
    {
        return stdstr_.rfind(c, pos);
    }

    /** Find the last occurrence of a substring
     *  @param str The substring to search for
     *  @param pos The starting position for backward search (default: npos = from the end)
     *  @return The index of the last occurrence, or npos if not found
     *  @note Searches backward in the range [0, pos]
     *        If str is empty, returns min(pos, size())
     */
    constexpr size_type rfind(const String& str, size_type pos = npos) const
    {
        return stdstr_.rfind(str.stdstr_, pos);
    }

    /** Find the last occurrence of a C-style string
     *  @param data The C-style string to search for
     *  @param pos The starting position for backward search (default: npos = from the end)
     *  @return The index of the last occurrence, or npos if not found
     *  @note Searches backward in the range [0, pos]
     */
    constexpr size_type rfind(const value_type* data, size_type pos = npos) const
    {
        return stdstr_.rfind(data, pos);
    }

    /** Find the last occurrence of data[0..count) searching backward from pos
     *  @param data Pointer to UTF-8 code units to search for
     *  @param pos Starting position for backward search
     *  @param count Number of code units from data used for matching
     *  @return The index of the last occurrence, or npos if not found
     */
    constexpr size_type rfind(const value_type* data, size_type pos, size_type count) const
    {
        return stdstr_.rfind(data, pos, count);
    }

    /** Find the last occurrence of a UTF-8 string_view searching backward from pos
     *  @param str The substring to search for
     *  @param pos Starting position for backward search
     *  @return The index of the last occurrence, or npos if not found
     */
    constexpr size_type rfind(view_type str, size_type pos = npos) const noexcept
    {
        return stdstr_.rfind(str, pos);
    }

    /** Find first character that matches any character in str
     *  @param str Set of candidate characters
     *  @param pos Starting search position
     *  @return The index of the first matching character, or npos if not found
     */
    constexpr size_type find_first_of(const String& str, size_type pos = 0) const
    {
        return stdstr_.find_first_of(str.stdstr_, pos);
    }

    /** Find first occurrence of character ch
     *  @param ch Character to search for
     *  @param pos Starting search position
     *  @return The index of the first occurrence, or npos if not found
     */
    constexpr size_type find_first_of(value_type ch, size_type pos = 0) const
    {
        return stdstr_.find_first_of(ch, pos);
    }

    /** Find first character matching any in null-terminated C-string data
     *  @param data Null-terminated set of candidate characters
     *  @param pos Starting search position
     *  @return The index of the first matching character, or npos if not found
     */
    constexpr size_type find_first_of(const value_type* data, size_type pos = 0) const
    {
        return stdstr_.find_first_of(data, pos);
    }

    /** Find first character matching any in data[0..count)
     *  @param data Pointer to candidate characters
     *  @param pos Starting search position
     *  @param count Number of candidate characters
     *  @return The index of the first matching character, or npos if not found
     */
    constexpr size_type find_first_of(const value_type* data, size_type pos, size_type count) const
    {
        return stdstr_.find_first_of(data, pos, count);
    }

    /** Find last character that matches any character in str
     *  @param str Set of candidate characters
     *  @param pos Starting position for backward search
     *  @return The index of the last matching character, or npos if not found
     */
    constexpr size_type find_last_of(const String& str, size_type pos = npos) const
    {
        return stdstr_.find_last_of(str.stdstr_, pos);
    }

    /** Find last occurrence of character ch
     *  @param ch Character to search for
     *  @param pos Starting position for backward search
     *  @return The index of the last occurrence, or npos if not found
     */
    constexpr size_type find_last_of(value_type ch, size_type pos = npos) const
    {
        return stdstr_.find_last_of(ch, pos);
    }

    /** Find last character matching any in null-terminated C-string data
     *  @param data Null-terminated set of candidate characters
     *  @param pos Starting position for backward search
     *  @return The index of the last matching character, or npos if not found
     */
    constexpr size_type find_last_of(const value_type* data, size_type pos = npos) const
    {
        return stdstr_.find_last_of(data, pos);
    }

    /** Find last character matching any in data[0..count)
     *  @param data Pointer to candidate characters
     *  @param pos Starting position for backward search
     *  @param count Number of candidate characters
     *  @return The index of the last matching character, or npos if not found
     */
    constexpr size_type find_last_of(const value_type* data, size_type pos, size_type count) const
    {
        return stdstr_.find_last_of(data, pos, count);
    }

    /** Find first character that is not in str
     *  @param str Set of characters to exclude
     *  @param pos Starting search position
     *  @return The index of the first non-matching character, or npos if not found
     */
    constexpr size_type find_first_not_of(const String& str, size_type pos = 0) const
    {
        return stdstr_.find_first_not_of(str.stdstr_, pos);
    }

    /** Find first character that is not ch
     *  @param ch Character to exclude
     *  @param pos Starting search position
     *  @return The index of the first non-matching character, or npos if not found
     */
    constexpr size_type find_first_not_of(value_type ch, size_type pos = 0) const
    {
        return stdstr_.find_first_not_of(ch, pos);
    }

    /** Find first character that is not in null-terminated C-string data
     *  @param data Null-terminated set of excluded characters
     *  @param pos Starting search position
     *  @return The index of the first non-matching character, or npos if not found
     */
    constexpr size_type find_first_not_of(const value_type* data, size_type pos = 0) const
    {
        return stdstr_.find_first_not_of(data, pos);
    }

    /** Find first character that is not in data[0..count)
     *  @param data Pointer to excluded characters
     *  @param pos Starting search position
     *  @param count Number of excluded characters
     *  @return The index of the first non-matching character, or npos if not found
     */
    constexpr size_type find_first_not_of(const value_type* data, size_type pos, size_type count) const
    {
        return stdstr_.find_first_not_of(data, pos, count);
    }

    /** Find last character that is not in str
     *  @param str Set of characters to exclude
     *  @param pos Starting position for backward search
     *  @return The index of the last non-matching character, or npos if not found
     */
    constexpr size_type find_last_not_of(const String& str, size_type pos = npos) const
    {
        return stdstr_.find_last_not_of(str.stdstr_, pos);
    }

    /** Find last character that is not ch
     *  @param ch Character to exclude
     *  @param pos Starting position for backward search
     *  @return The index of the last non-matching character, or npos if not found
     */
    constexpr size_type find_last_not_of(value_type ch, size_type pos = npos) const
    {
        return stdstr_.find_last_not_of(ch, pos);
    }

    /** Find last character that is not in null-terminated C-string data
     *  @param data Null-terminated set of excluded characters
     *  @param pos Starting position for backward search
     *  @return The index of the last non-matching character, or npos if not found
     */
    constexpr size_type find_last_not_of(const value_type* data, size_type pos = npos) const
    {
        return stdstr_.find_last_not_of(data, pos);
    }

    /** Find last character that is not in data[0..count)
     *  @param data Pointer to excluded characters
     *  @param pos Starting position for backward search
     *  @param count Number of excluded characters
     *  @return The index of the last non-matching character, or npos if not found
     */
    constexpr size_type find_last_not_of(const value_type* data, size_type pos, size_type count) const
    {
        return stdstr_.find_last_not_of(data, pos, count);
    }

    /** Compare this string with another String lexicographically
     *  @param str String to compare with
     *  @return Negative if *this < str, zero if equal, positive if *this > str
     *  @note Not noexcept: std::basic_string::compare(const basic_string&) is not.
     */
    constexpr int compare(const String& str) const
    {
        return stdstr_.compare(str.stdstr_);
    }

    /** Compare substring [pos, pos+count) with another String
     *  @param pos Start position in this string
     *  @param count Number of characters from this string
     *  @param str String to compare with
     *  @return Negative if left < right, zero if equal, positive if left > right
     */
    constexpr int compare(size_type pos, size_type count, const String& str) const
    {
        return stdstr_.compare(pos, count, str.stdstr_);
    }

    /** Compare substring [pos1, pos1+count1) with substring [pos2, pos2+count2) of str
     *  @param pos1 Start position in this string
     *  @param count1 Number of characters from this string
     *  @param str String to compare with
     *  @param pos2 Start position in str
     *  @param count2 Number of characters from str (default: npos = until end)
     *  @return Negative if left < right, zero if equal, positive if left > right
     */
    constexpr int compare(size_type pos1, size_type count1, const String& str, size_type pos2, size_type count2 = npos) const
    {
        return stdstr_.compare(pos1, count1, str.stdstr_, pos2, count2);
    }

    /** Compare this string with a null-terminated C-string
     *  @param data Null-terminated UTF-8 string to compare with
     *  @return Negative if *this < data, zero if equal, positive if *this > data
     */
    constexpr int compare(const value_type* data) const
    {
        return stdstr_.compare(data);
    }

    /** Compare substring [pos, pos+count) with a null-terminated C-string
     *  @param pos Start position in this string
     *  @param count Number of characters from this string
     *  @param data Null-terminated UTF-8 string to compare with
     *  @return Negative if left < right, zero if equal, positive if left > right
     */
    constexpr int compare(size_type pos, size_type count, const value_type* data) const
    {
        return stdstr_.compare(pos, count, data);
    }

    /** Compare substring [pos, pos+count1) with data[0..count2)
     *  @param pos Start position in this string
     *  @param count1 Number of characters from this string
     *  @param data UTF-8 code units to compare with
     *  @param count2 Number of code units from data
     *  @return Negative if left < right, zero if equal, positive if left > right
     */
    constexpr int compare(size_type pos, size_type count1, const value_type* data, size_type count2) const
    {
        return stdstr_.compare(pos, count1, data, count2);
    }

    /** Convert string to lowercase
     *  @return A new string with lowercase characters
     *  @note This string is not modified
     */
    String toLower() const;

    /** Convert string to uppercase
     *  @return A new string with uppercase characters
     *  @note This string is not modified
     */
    String toUpper() const;

    /** Remove whitespace from the beginning of the string (modifies in-place)
     *  @return Reference to this string
     *  @note Removes all leading whitespace characters (space, tab, newline, carriage return, form feed, vertical tab)
     */
    String& trimStart();

    /** Get a copy with whitespace removed from the beginning
     *  @return A new string with leading whitespace removed
     *  @note This string is not modified
     */
    String trimmedStart() const
    {
        String result(*this);
        return result.trimStart();
    }

    /** Get a copy with whitespace removed from the end
     *  @return A new string with trailing whitespace removed
     *  @note This string is not modified
     */
    String trimmedEnd() const
    {
        String result(*this);
        return result.trimEnd();
    }

    /** Remove whitespace from the end of the string (modifies in-place)
     *  @return Reference to this string
     *  @note Removes all trailing whitespace characters (space, tab, newline, carriage return, form feed, vertical tab)
     */
    String& trimEnd();

    /** Remove whitespace from both ends of the string (modifies in-place)
     *  @return Reference to this string
     *  @note Removes all leading and trailing whitespace characters
     */
    String& trim()
    {
        return trimStart().trimEnd();
    }

    /** Get a copy with whitespace removed from both ends
     *  @return A new string with all leading and trailing whitespace removed
     *  @note This string is not modified
     */
    String trimmed() const
    {
        String result(*this);
        return result.trim();
    }

    /** Check if the string equals another string
     *  @param other The string to compare with
     *  @param ignore_case If true, performs case-insensitive comparison (default: false)
     *  @return true if the strings are equal, false otherwise
     *  @note ignore_case folds ASCII letters only, byte by byte: it is not a Unicode case
     *        mapping, and non-ASCII bytes are compared as-is.
     */
    bool isEqual(const String& other, bool ignore_case = false) const
    {
        if (stdstr_.size() != other.stdstr_.size())
            return false;

        if (ignore_case) {
            return std::equal(stdstr_.begin(), stdstr_.end(), other.stdstr_.begin(), other.stdstr_.end(), [](char a, char b) {
                // tolower takes an int that must be representable as unsigned char or EOF:
                // UTF-8 bytes above 0x7F are negative chars, which would be undefined.
                return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
            });
        }
        else {
            return stdstr_ == other.stdstr_;
        }
    }

    /** Check if the string starts with a single character
     *  @param c The character to search for
     *  @param ignore_case If true, performs case-insensitive comparison (default: false)
     *  @return true if the string starts with the character, false otherwise
     *  @note ignore_case folds ASCII letters only.
     */
    bool startsWith(value_type c, bool ignore_case = false) const
    {
        if (stdstr_.empty())
            return false;

        if (ignore_case) {
            return std::tolower(static_cast<unsigned char>(stdstr_[0])) == std::tolower(static_cast<unsigned char>(c));
        }
        else {
            return stdstr_[0] == c;
        }
    }

    /** Check if the string starts with another string
     *  @param str The prefix to check for
     *  @param ignore_case If true, performs case-insensitive comparison (default: false)
     *  @return true if the string starts with str, false otherwise
     *  @note ignore_case folds ASCII letters only.
     */
    bool startsWith(const String& str, bool ignore_case = false) const
    {
        if (str.size() > stdstr_.size())
            return false;

        if (ignore_case) {
            return std::equal(str.stdstr_.begin(), str.stdstr_.end(), stdstr_.begin(), [](char a, char b) {
                return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
            });
        }
        else {
            return stdstr_.compare(0, str.size(), str.stdstr_) == 0;
        }
    }

    /** Check if the string ends with a single character
     *  @param c The character to search for
     *  @param ignore_case If true, performs case-insensitive comparison (default: false)
     *  @return true if the string ends with the character, false otherwise
     *  @note ignore_case folds ASCII letters only.
     */
    bool endsWith(value_type c, bool ignore_case = false) const
    {
        if (stdstr_.empty())
            return false;

        if (ignore_case) {
            return std::tolower(static_cast<unsigned char>(stdstr_.back())) == std::tolower(static_cast<unsigned char>(c));
        }
        else {
            return stdstr_.back() == c;
        }
    }

    /** Check if the string ends with another string
     *  @param str The suffix to check for
     *  @param ignore_case If true, performs case-insensitive comparison (default: false)
     *  @return true if the string ends with str, false otherwise
     *  @note ignore_case folds ASCII letters only.
     */
    bool endsWith(const String& str, bool ignore_case = false) const
    {
        if (str.size() > stdstr_.size())
            return false;

        if (ignore_case) {
            return std::equal(str.stdstr_.rbegin(), str.stdstr_.rend(), stdstr_.rbegin(), [](char a, char b) {
                return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
            });
        }
        else {
            return stdstr_.compare(stdstr_.size() - str.size(), str.size(), str.stdstr_) == 0;
        }
    }

    /** Split string by delimiter
     *  @param delimiter The character to split on
     *  @param keep_empty Whether to keep empty substrings (default: true)
     *  @return Vector of substrings
     *  @note If keep_empty is false, consecutive delimiters will not produce empty strings
     */
    std::vector<String> split(value_type delimiter, bool keep_empty = true) const;

    /** Split string by delimiter
     *  @param delimiters The characters to split on
     *  @param keep_empty Whether to keep empty substrings (default: true)
     *  @return Vector of substrings
     *  @note If keep_empty is false, consecutive delimiters will not produce empty strings
     */
    std::vector<String> split(const std::initializer_list<value_type>& delimiters, bool keep_empty = true) const;

    /** Split string by delimiter string
     *  @param delimiter The string to split on
     *  @param keep_empty Whether to keep empty substrings (default: true)
     *  @return Vector of substrings
     *  @note If keep_empty is false, consecutive delimiters will not produce empty strings
     */
    std::vector<String> split(const String& delimiter, bool keep_empty = true) const;

    /** Get iterator to the beginning of the string
     *  @return Iterator pointing to the first character
     *  @warning Any modification to the string through methods like assign(), insert(), replace(),
     *           clear(), resize(), or any operation that changes capacity invalidates all iterators.
     *           Do not use iterators after any such modification.
     */
    constexpr iterator begin() noexcept
    {
        return stdstr_.begin();
    }

    /** Get iterator to the end of the string
     *  @return Iterator pointing one past the last character
     *  @warning Any modification to the string through methods like assign(), insert(), replace(),
     *           clear(), resize(), or any operation that changes capacity invalidates all iterators.
     *           Do not use iterators after any such modification.
     */
    constexpr iterator end() noexcept
    {
        return stdstr_.end();
    }

    /** Get const iterator to the beginning of the string
     *  @return Const iterator pointing to the first character
     *  @warning Any modification to the string through methods like assign(), insert(), replace(),
     *           clear(), resize(), or any operation that changes capacity invalidates all iterators.
     *           Do not use iterators after any such modification.
     */
    constexpr const_iterator cbegin() const noexcept
    {
        return stdstr_.cbegin();
    }

    /** Get const iterator to the end of the string
     *  @return Const iterator pointing one past the last character
     *  @warning Any modification to the string through methods like assign(), insert(), replace(),
     *           clear(), resize(), or any operation that changes capacity invalidates all iterators.
     *           Do not use iterators after any such modification.
     */
    constexpr const_iterator cend() const noexcept
    {
        return stdstr_.cend();
    }

    /** Get reverse iterator to the last character
     *  @return Reverse iterator pointing to the last character
     */
    constexpr reverse_iterator rbegin() noexcept
    {
        return stdstr_.rbegin();
    }

    /** Get reverse iterator one before the first character
     *  @return Reverse iterator representing reverse end
     */
    constexpr reverse_iterator rend() noexcept
    {
        return stdstr_.rend();
    }

    /** Get const reverse iterator to the last character
     *  @return Const reverse iterator pointing to the last character
     */
    constexpr const_reverse_iterator crbegin() const noexcept
    {
        return stdstr_.crbegin();
    }

    /** Get const reverse iterator one before the first character
     *  @return Const reverse iterator representing reverse end
     */
    constexpr const_reverse_iterator crend() const noexcept
    {
        return stdstr_.crend();
    }

    /** Convert string to integer
     *  @return The integer value
     *  @param ok Optional pointer to bool, set to true if conversion succeeded, false otherwise
     *  @param base Numeric base of the text, 10 by default
     *  @note If the string cannot be converted to a valid integer, returns 0 and sets ok to false.
     *        The conversion stops at the first non-digit character (after optional leading whitespace).
     *        A value outside the range of int is a failure too: the result is not wrapped.
     *  @example String("123").toInt() returns 123
     *           String("45ab").toInt() returns 45 (stops at 'a')
     *           String("abc").toInt(&ok) returns 0, ok = false
     *           String("99999999999").toInt(&ok) returns 0, ok = false
     */
    int toInt(bool* ok = nullptr, int base = 10) const
    {
        auto  str    = reinterpret_cast<const char*>(stdstr_.c_str());
        char* endptr = nullptr;

        // strtol saturates at LONG_MIN/LONG_MAX and reports that through errno, so the
        // range check has to be explicit: casting the saturated value would wrap it.
        errno             = 0;
        const long value  = std::strtol(str, &endptr, base);
        const bool parsed = endptr != str && errno != ERANGE && value >= static_cast<long>(INT_MIN) && value <= static_cast<long>(INT_MAX);
        if (ok) {
            *ok = parsed;
        }
        return parsed ? static_cast<int>(value) : 0;
    }

    /** Convert string to double
     *  @return The double value
     *  @param ok Optional pointer to bool, set to true if conversion succeeded, false otherwise
     *  @note If the string cannot be converted to a valid double, returns 0.0 and sets ok to false.
     *        Supports formats: "123", "123.45", "1.23e-4", "-123.45", etc.
     *  @example String("123.45").toDouble() returns 123.45
     *           String("1.23e-4").toDouble() returns 0.000123
     *           String("abc").toDouble(&ok) returns 0.0, ok = false
     */
    double toDouble(bool* ok = nullptr) const
    {
        auto  str    = reinterpret_cast<const char*>(stdstr_.c_str());
        char* endptr = nullptr;
        auto  result = std::strtod(str, &endptr);
        if (ok) {
            *ok = (endptr != str); // Conversion succeeded if endptr moved past the start
        }
        return result;
    }

    /** Convert string to local 8-bit encoded bytes
     *  @return std::string containing local 8-bit encoded data
     *  @note On Windows, uses Win32 API to convert to the system's ANSI code page (CP_ACP)
     *        On Linux/other systems, not implemented yet and will throw an exception
     *  @throws Exception if the encoding is not supported on the platform
     */
    std::string toLocal8Bit() const;

    /** Convert string to UTF-16 encoded code units
     *  @return std::u16string containing UTF-16 encoded data
     *  @note The returned string contains properly encoded UTF-16 surrogates for characters beyond the BMP
     */
    std::u16string toUtf16() const;

    /** Convert string to UTF-32 encoded code units
     *  @return std::u32string containing UTF-32 encoded data
     *  @note The returned string contains properly encoded UTF-32 code units for all characters
     */
    std::u32string toUtf32() const;

  public:
    /** Create a string from local 8-bit encoded data
     *  @param data Pointer to local 8-bit encoded character array
     *  @param count The number of code units to read (default: npos = until null terminator)
     *  @return A new String with the decoded data
     *  @note The encoding depends on the platform's locale settings
     *  @throws e.g., invalid encoding or unsupported locale
     */
    static String fromLocal8Bit(const char* data, size_type count = std::string::npos);

    /** Create a string from UTF-16 encoded data
     *  @param data Pointer to UTF-16 encoded character array
     *  @param count The number of code units to read (default: npos = until null terminator)
     *  @return A new String with the decoded UTF-16 data
     *  @note Properly handles UTF-16 surrogate pairs for characters beyond the BMP
     *        If count is npos, processing continues until a null terminator is found
     */
    static String fromUtf16(const char16_t* data, size_type count = std::string::npos);

    /** Create a string from UTF-32 encoded data
     *  @param data Pointer to UTF-32 encoded character array
     *  @param count The number of code units to read (default: npos = until null terminator)
     *  @return A new String with the decoded UTF-32 data
     *  @note Properly handles UTF-32 code points
     *        If count is npos, processing continues until a null terminator is found
     */
    static String fromUtf32(const char32_t* data, size_type count = std::string::npos);

    /** Create a string from UTF-8 encoded bytes handed over as a narrow string - the mirror of
     *  as_std_str(), and the one place where bytes from a std::string-shaped API (std::filesystem,
     *  a third-party library, a plugin's own text) become a String.
     *  UTF-8 is what a String holds, so there is nothing to transcode and nothing to validate:
     *  the bytes are copied as they are, and the caller is saying "these are UTF-8" - which is
     *  what the project is throughout. The reverse direction is as_std_str().
     *  @param text UTF-8 bytes to copy; may be empty, and may contain embedded NULs
     *  @return A new String holding those bytes
     */
    static String fromUtf8(std::string_view text)
    {
        if (text.empty()) {
            return {};
        }
        return String(reinterpret_cast<const char8_t*>(text.data()), text.size());
    }

    /**
     * @brief Spells an `int` as text in @p base; the same digits number(long long, int) writes.
     *
     * @param value The number to spell.
     * @param base  Radix 2..36, 10 by default; outside that range the result is empty.
     * @return The number as text, with a minus sign for a negative value.
     */
    static String number(int value, int base = 10)
    {
        return number(static_cast<long long>(value), base);
    }

    /**
     * @brief Spells an `unsigned int` as text in @p base; the same digits number(unsigned long long, int) writes.
     *
     * @param value The number to spell; no sign can appear in the result.
     * @param base  Radix 2..36, 10 by default; outside that range the result is empty.
     * @return The number as text.
     */
    static String number(unsigned int value, int base = 10)
    {
        return number(static_cast<unsigned long long>(value), base);
    }

    /**
     * @brief Spells a `long` as text in @p base; the same digits number(long long, int) writes.
     *
     * @param value The number to spell.
     * @param base  Radix 2..36, 10 by default; outside that range the result is empty.
     * @return The number as text, with a minus sign for a negative value.
     */
    static String number(long value, int base = 10)
    {
        return number(static_cast<long long>(value), base);
    }

    /**
     * @brief Spells an `unsigned long` as text in @p base; the same digits number(unsigned long long, int) writes.
     *
     * @param value The number to spell; no sign can appear in the result.
     * @param base  Radix 2..36, 10 by default; outside that range the result is empty.
     * @return The number as text.
     */
    static String number(unsigned long value, int base = 10)
    {
        return number(static_cast<unsigned long long>(value), base);
    }

    /**
     * @brief Spells a signed 64-bit integer as text in @p base - the one place a String is built from a number.
     *
     * @details
     * - THE COUNTERPART OF `QString::number`. A sentence that names the numbers a host can act on ("asks for 8, this device
     *   offers 4") needs them as text, and a caller used to pair `std::to_string` with `fromUtf8` to get one.
     * - `std::to_chars` writes the digits (no locale, no iostreams) into a stack buffer, and the String copies them once;
     *   there is no template to parse, so spelling one value costs no formatting machinery.
     * - A whole sentence with placeholders is `vn::format()`'s job - that one parses a template, which one value does not
     *   need.
     * - THE OVERLOADS DIFFER ONLY IN PARAMETER TYPE: an int, a long and a long long holding the same value spell the same
     *   digits; the parameter's width decides what it can hold, nothing else.
     *
     * @param value The number to spell.
     * @param base  Radix of the digits, 2 to 36, 10 by default; outside that range no digit alphabet exists, and the
     *              result is empty rather than a guess.
     * @return The number as text; a negative value keeps its minus sign in every base ("-ff" in base 16, "-11111111" in
     *         base 2).
     * @note A floating-point overload is deliberately absent: no caller needs a rounded spelling today, and `vn::format()`
     *       covers the cases that exist.
     */
    static String number(long long value, int base = 10)
    {
        if (base < 2 || base > 36) {
            return {};
        }
        char       buffer[72]; // 64 binary digits of the widest value plus a sign: no base 2..36 spelling is longer
        const auto result = std::to_chars(buffer, buffer + sizeof buffer, value, base);
        if (result.ec != std::errc{}) {
            return {}; // unreachable with this buffer; a shrunken one fails closed instead of truncating
        }
        return fromUtf8(std::string_view(buffer, static_cast<std::size_t>(result.ptr - buffer)));
    }

    /**
     * @brief Spells an unsigned 64-bit integer as text in @p base - the unsigned twin of number(long long, int).
     *
     * @details
     * - THE BODY REPEATS ON PURPOSE: a value above `LLONG_MAX` has no signed spelling, so it cannot pass through the
     *   signed overload; the digits, the buffer and the checks are the same ones.
     *
     * @param value The number to spell; no sign can appear in the result.
     * @param base  Radix of the digits, 2 to 36, 10 by default; outside that range the result is empty.
     * @return The number as text.
     */
    static String number(unsigned long long value, int base = 10)
    {
        if (base < 2 || base > 36) {
            return {};
        }
        char       buffer[72]; // 64 binary digits of the widest value: no base 2..36 spelling is longer
        const auto result = std::to_chars(buffer, buffer + sizeof buffer, value, base);
        if (result.ec != std::errc{}) {
            return {}; // unreachable with this buffer; a shrunken one fails closed instead of truncating
        }
        return fromUtf8(std::string_view(buffer, static_cast<std::size_t>(result.ptr - buffer)));
    }

    /** Create a lowercase hex string from a byte sequence
     *  @param bytes The byte sequence to encode
     *  @return A new String with the lowercase hex representation
     *  @note Each byte is encoded as two hex digits
     */
    static String hex(std::span<const std::uint8_t> bytes);

  public:
    /** Assignment operator
     *  @param right The string to assign from
     *  @return Reference to this string
     *  @note Performs a deep copy of the source string
     */
    constexpr String& operator=(const String& right)
    {
        stdstr_ = right.stdstr_;
        return *this;
    }

    /** Move assignment operator
     *  @param right The string to move from
     *  @return Reference to this string
     *  @note Transfers ownership of the buffer from right to this string
     */
    constexpr String& operator=(String&& right) noexcept
    {
        stdstr_ = std::move(right.stdstr_);
        return *this;
    }

    /** Get mutable reference to character at specified index
     *  @param idx The index of the character
     *  @return Reference to the character
     *  @note Does not perform bounds checking
     */
    constexpr value_type& operator[](size_type idx)
    {
        return stdstr_[idx];
    }

    /** Get const reference to character at specified index
     *  @param idx The index of the character
     *  @return Const reference to the character
     *  @note Does not perform bounds checking
     */
    constexpr const value_type& operator[](size_type idx) const
    {
        return stdstr_[idx];
    }

    /** Equality comparison operator
     *  @param right The string to compare with
     *  @return true if the strings are equal, false otherwise
     */
    constexpr bool operator==(const String& right) const
    {
        return stdstr_ == right.stdstr_;
    }

    /** Inequality comparison operator
     *  @param right The string to compare with
     *  @return true if the strings are not equal, false otherwise
     */
    constexpr bool operator!=(const String& right) const
    {
        return stdstr_ != right.stdstr_;
    }

    /** Less than comparison operator
     *  @param right The string to compare with
     *  @return true if this string is lexicographically less than right
     */
    constexpr bool operator<(const String& right) const
    {
        return stdstr_ < right.stdstr_;
    }

    /** Greater than comparison operator
     *  @param right The string to compare with
     *  @return true if this string is lexicographically greater than right
     */
    constexpr bool operator>(const String& right) const
    {
        return stdstr_ > right.stdstr_;
    }

    /** Three-way comparison operator
     *  @param right The string to compare with
     *  @return The ordering of this string against right
     *  @note Comparing the UTF-8 bytes orders by code point, because UTF-8 preserves that order.
     *        This operator also supplies <= and >=, which are not declared separately.
     */
    constexpr std::strong_ordering operator<=>(const String& right) const noexcept
    {
        return stdstr_ <=> right.stdstr_;
    }

    /** String concatenation operator
     *  @param right The string to concatenate
     *  @return A new string containing this string followed by right
     *  @note This string is not modified
     */
    constexpr String operator+(const String& right) const
    {
        String result;
        result.stdstr_ = stdstr_ + right.stdstr_;
        return result;
    }

    /** Append operator
     *  @param right The string to append
     *  @return Reference to this string
     *  @note Appends right to the end of this string
     */
    constexpr String& operator+=(const String& right)
    {
        stdstr_ += right.stdstr_;
        return *this;
    }

    /** Implicit conversion to a read-only reference to the internal std::u8string
     *  @return Const reference to the internal std::u8string
     *  @note The interpretation of a String as another type is read-only by design: handing out a
     *        mutable std::u8string& would let any std::u8string& parameter change the size, the
     *        capacity and the SSO/heap state of this String without going through its API.
     *        Mutation stays possible, but element-wise and bounded, via data() plus resize().
     *  @warning Any modification to the string through methods like assign(), insert(), replace(),
     *           clear(), resize(), or any operation that changes capacity invalidates all references.
     *           Do not use the reference after any such modification.
     */
    constexpr operator const std::u8string&() const noexcept
    {
        return stdstr_;
    }

  private:
    /**
     * @brief Storage, and the layout assumption behind as_std_str().
     *
     * The two instantiations are the same template over one-byte character types; the asserts
     * below make a future divergence a compile error instead of silent memory corruption.
     * They are a tripwire, not a proof: the reinterpretation in as_std_str() stays a reliance
     * on the implementation, verified by the layout-fingerprint test in StringTest.
     */
    static_assert(sizeof(char) == sizeof(char8_t), "as_std_str() requires char and char8_t to have the same size");
    static_assert(sizeof(std::u8string) == sizeof(std::string), "as_std_str() requires equal string object sizes");
    static_assert(alignof(std::u8string) == alignof(std::string), "as_std_str() requires equal string object alignments");
    static_assert(std::is_same_v<std::u8string::traits_type::char_type, char8_t>);
    static_assert(std::is_same_v<std::string::traits_type::char_type, char>);

    std::u8string stdstr_; // Internal storage for string data
};

/** Check whether a byte sequence is well-formed UTF-8
 *  This is the question every boundary asks before bytes are trusted as text: text that arrives from outside - a stored
 *  name, a file's contents, a foreign library's property - is only CANDIDATE UTF-8, and this decides whether it is.
 *  String::fromUtf8() is the hand-over for the bytes that are: it asserts that claim, copies them and does not check -
 *  so a caller that cannot assert first asks here.
 *  Refused, because no UTF-8 encoder produces such bytes and accepting one would make two byte sequences mean one text:
 *  - a lead byte that begins no sequence (0x80..0xBF, a continuation with nothing to continue; 0xF8..0xFF);
 *  - a sequence cut short at the end of the bytes, or interrupted by a byte that is not 10xxxxxx;
 *  - an overlong spelling, i.e. more code units than the code point needs;
 *  - a surrogate (U+D800..U+DFFF);
 *  - a code point beyond U+10FFFF.
 *  Accepted, and carried unchanged by every operation of this class:
 *  - an embedded NUL, which is an ordinary byte rather than the end of the text;
 *  - the empty sequence.
 *  @param text The bytes to inspect
 *  @return true when the whole sequence is well-formed UTF-8, false otherwise
 *  @note constexpr: a literal is checked where it is written, by a static_assert
 */
inline constexpr bool isValidUtf8(std::string_view text) noexcept
{
    size_t at = 0;
    while (at < text.size()) {
        const auto lead = static_cast<unsigned char>(text[at]);
        if (lead < 0x80) {
            ++at; // 0xxxxxxx: the ASCII range, one code unit
            continue;
        }

        // The lead byte states the length: 110xxxxx -> 2 code units, 1110xxxx -> 3, 11110xxx -> 4.
        size_t   length = 0;
        char32_t lowest = 0; // the smallest code point this length may spell, which is what refuses an overlong form
        if ((lead & 0xE0) == 0xC0) {
            length = 2;
            lowest = 0x80;
        }
        else if ((lead & 0xF0) == 0xE0) {
            length = 3;
            lowest = 0x800;
        }
        else if ((lead & 0xF8) == 0xF0) {
            length = 4;
            lowest = 0x10000;
        }
        else {
            return false; // a continuation byte with nothing to continue, or a five-byte lead
        }

        if (at + length > text.size()) {
            return false; // cut short at the end of the bytes
        }

        char32_t code = lead & (0x7F >> length);
        for (size_t k = 1; k < length; ++k) {
            const auto next = static_cast<unsigned char>(text[at + k]);
            if ((next & 0xC0) != 0x80) {
                return false; // interrupted, so the bytes are text in no encoding after all
            }
            code = (code << 6) | (next & 0x3F);
        }
        if (code < lowest || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) {
            return false; // overlong, beyond the last code point, or a surrogate
        }
        at += length;
    }
    return true;
}

template <typename T>
inline size_t cstrlen(const T* data)
{
    const T* p = data;
    while (*p != T(0)) ++p;
    return p - data;
}

VN_CORE_NS_END

/** Hash support, so String can be a key of std::unordered_map / std::unordered_set.
 *  Declared next to the type, like the standard library does for std::string and std::string_view.
 */
template <>
struct std::hash<VN_ROOT_NS::String> {
    /** @brief Hashes the UTF-8 bytes of a String.
     *
     * @param str The string to hash.
     * @return A hash value computed from the same bytes that operator== compares.
     */
    std::size_t operator()(const VN_ROOT_NS::String& str) const noexcept
    {
        return std::hash<std::string_view>{}(str.std_str_view());
    }
};
