#pragma once

#include <array>
#include <bit>
#include <charconv>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <span>
#include <sstream>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include <vine/String.hpp>
#include <vine/logging/Log.hpp>
#include <vine/models/Array.hpp>
#include <vine/io/Vfs.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/robotics/io/robot_io_global.hpp>
#include <vine/robotics/kinematics/Q.hpp>

VN_ROBOTICS_IO_NS_BEGIN

namespace detail
{

/**
 * @brief The virtual path a UTF-8 text spells.
 *
 * Document attributes hold paths as text while the file system speaks
 * std::filesystem::path, so this is where the two meet. The bytes are taken as UTF-8,
 * which is what the file system and every archive below it store.
 *
 * @param text The path as written, in UTF-8.
 * @return The path; an empty text is the virtual root.
 */
inline std::filesystem::path vfsPath(const vn::String& text)
{
    return std::filesystem::path(text.as_std_u8str());
}

/**
 * @brief Writes a 32-bit number in the order the binary formats here define.
 *
 * @details
 * - Little-endian whatever the machine is: a file states its own byte order so that a reader on the other one does not
 *   have to guess. The binary mesh and triangle-tree formats are both written this way.
 *
 * @param out Where to write the four bytes.
 * @param value The number; byte-swapped on a machine of the other order.
 */
inline void putU32Le(char* out, std::uint32_t value) noexcept
{
    if constexpr (std::endian::native == std::endian::big) {
        value = (value >> 24) | ((value >> 8) & 0xFF00u) | ((value << 8) & 0xFF0000u) | (value << 24);
    }
    std::memcpy(out, &value, sizeof(value));
}

/**
 * @brief Reads a 32-bit number written in the order the binary formats here define.
 *
 * @param in The four bytes to read.
 * @return The number.
 */
inline std::uint32_t getU32Le(const char* in) noexcept
{
    std::uint32_t value = 0;
    std::memcpy(&value, in, sizeof(value));
    if constexpr (std::endian::native == std::endian::big) {
        value = (value >> 24) | ((value >> 8) & 0xFF00u) | ((value << 8) & 0xFF0000u) | (value << 24);
    }
    return value;
}

/**
 * @brief Writes a float in the order the binary formats here define (see putU32Le()).
 *
 * @param out Where to write the four bytes.
 * @param value The number.
 */
inline void putFloatLe(char* out, float value) noexcept
{
    putU32Le(out, std::bit_cast<std::uint32_t>(value));
}

/**
 * @brief Reads a float written in the order the binary formats here define.
 *
 * @param in The four bytes to read.
 * @return The number.
 */
inline float getFloatLe(const char* in) noexcept
{
    return std::bit_cast<float>(getU32Le(in));
}

/**
 * @brief Reads a whole virtual file as UTF-8 text.
 *
 * The file system itself deals in bytes; this is the text view the XML parsers need.
 *
 * @param vfs The file system to read from.
 * @param path The virtual file path.
 * @return The text, or the failure read() would report.
 */
inline vn::io::Result<vn::String> readText(const vn::io::Vfs& vfs, const std::filesystem::path& path)
{
    const auto bytes = vfs.read(path);
    if (!bytes) {
        return bytes.error();
    }
    const std::vector<unsigned char>& data = bytes.value();
    if (data.empty()) {
        return vn::String{};
    }
    return vn::String::fromUtf8(std::string_view(reinterpret_cast<const char*>(data.data()), data.size()));
}

/**
 * @brief Writes UTF-8 text as a virtual file.
 *
 * @param vfs The file system to write to.
 * @param path The virtual file path.
 * @param text The UTF-8 text to store.
 * @return The failure addFile() would report.
 */
inline vn::io::IoError writeText(vn::io::Vfs& vfs, const std::filesystem::path& path, const vn::String& text)
{
    const auto* bytes = reinterpret_cast<const unsigned char*>(text.data());
    return vfs.addFile(path, std::span<const unsigned char>(bytes, text.size()));
}

/**
 * @brief Appends a printf-formatted warning line to a diagnostics buffer.
 *
 * Per-operation diagnostics live on the parse/export context, keeping the IO
 * classes stateless and reentrant.
 *
 * @param msgs The diagnostics buffer to append to.
 * @param fmt printf-style format string.
 * @param ... Arguments.
 */
inline void appendWarning(std::string& msgs, const char* fmt, ...)
{
    std::va_list args;
    va_start(args, fmt);
    std::va_list args_copy;
    va_copy(args_copy, args);
    const int length = std::vsnprintf(nullptr, 0, fmt, args_copy);
    va_end(args_copy);
    if (length > 0) {
        // vsnprintf counts the characters WITHOUT the terminating NUL, so the buffer has to be one byte longer than the
        // text and the second call has to be told that real capacity; otherwise the terminator is written past size().
        std::string buffer(static_cast<std::size_t>(length) + 1, '\0');
        std::vsnprintf(buffer.data(), buffer.size(), fmt, args);
        buffer.resize(static_cast<std::size_t>(length));
        if (!msgs.empty()) {
            msgs += '\n';
        }
        msgs += buffer;
    }
    va_end(args);
}

/**
 * @brief Emits the collected warnings of one IO operation to the framework log.
 *
 * @details
 * - The parse / export context collects the non-fatal problems so one operation's messages stay together, but the
 *   context dies with the call: a caller cannot reach the buffer, and a warning nobody sees is the same as no warning.
 *   The log is the channel an application already installs a sink on, so a skipped geometry, material or solver
 *   fallback is observable without making the load fail (G4: the failure mode is stated, not silent).
 * - Each warning line becomes one record.
 *
 * @param msgs The warning lines, newline-separated (as appendWarning() builds them).
 */
inline void flushWarnings(const std::string& msgs)
{
    if (msgs.empty()) {
        return;
    }
    std::size_t begin = 0;
    while (begin <= msgs.size()) {
        const std::size_t end  = msgs.find('\n', begin);
        const std::size_t stop = end == std::string::npos ? msgs.size() : end;
        if (stop > begin) {
            VN_LOGW("{}", std::string_view(msgs).substr(begin, stop - begin));
        }
        if (end == std::string::npos) {
            break;
        }
        begin = end + 1;
    }
}

/**
 * @brief Converts a double to its shortest round-trip string.
 *
 * @param value The value to convert.
 * @return The decimal string.
 */
inline String doubleToStr(double value)
{
    std::array<char, 32> buffer;
    const auto           result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
    if (result.ec != std::errc()) {
        return String(u8"0");
    }
    const std::size_t length = static_cast<std::size_t>(result.ptr - buffer.data());
    return String::fromUtf8(std::string_view(buffer.data(), length));
}

/**
 * @brief Converts a float to its shortest round-trip string.
 *
 * @details
 * - A float widened to double does not print as the decimal the author wrote (0.2f becomes 0.20000000298023224), so the
 *   float writers format the float itself instead of borrowing the double one.
 *
 * @param value The value to convert.
 * @return The decimal string.
 */
inline String floatToStr(float value)
{
    std::array<char, 32> buffer;
    const auto           result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
    if (result.ec != std::errc()) {
        return String(u8"0");
    }
    const std::size_t length = static_cast<std::size_t>(result.ptr - buffer.data());
    return String::fromUtf8(std::string_view(buffer.data(), length));
}

/**
 * @brief Parses a double from a string.
 *
 * @param str The decimal string.
 * @param out Receives the value.
 * @return true when the whole string was a valid double.
 */
inline bool strToDouble(const String& str, double& out)
{
    std::string text   = str.as_std_str();
    double      value  = 0.0;
    const auto  result = std::from_chars(text.data(), text.data() + text.size(), value);
    if (result.ec == std::errc() && result.ptr == text.data() + text.size()) {
        out = value;
        return true;
    }
    return false;
}

/**
 * @brief Parses a float from a string.
 *
 * @details
 * - The parse is correctly rounded at float precision, so it matches what reading the text as a double and narrowing it
 *   would give, without the widening/narrowing pair in between.
 *
 * @param str The decimal string.
 * @param out Receives the value.
 * @return true when the whole string was a valid float.
 */
inline bool strToFloat(const String& str, float& out)
{
    std::string text   = str.as_std_str();
    float       value  = 0.0f;
    const auto  result = std::from_chars(text.data(), text.data() + text.size(), value);
    if (result.ec == std::errc() && result.ptr == text.data() + text.size()) {
        out = value;
        return true;
    }
    return false;
}

/**
 * @brief Converts joint values to a space-separated string.
 *
 * @param q The joint values.
 * @return The space-separated string.
 */
inline String qToStr(const kinematics::Q& q)
{
    std::string out;
    for (std::size_t i = 0; i < q.size(); ++i) {
        if (i) {
            out.push_back(' ');
        }
        std::array<char, 32> buffer;
        const auto           result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), q[i]);
        out.append(buffer.data(), static_cast<std::size_t>(result.ptr - buffer.data()));
    }
    return String::fromUtf8(out);
}

/**
 * @brief Parses a space-separated string into joint values.
 *
 * @param str The space-separated numbers.
 * @param out Receives the joint values.
 * @return true when at least one value was parsed.
 */
inline bool strToQ(const String& str, kinematics::Q& out)
{
    out = kinematics::Q{};
    std::istringstream stream(str.as_std_str());
    double             value = 0.0;
    while (stream >> value) {
        out.append(value);
    }
    return !out.empty();
}

/**
 * @brief Converts a 3-vector to a space-separated string.
 *
 * @param v The vector.
 * @return The space-separated string.
 */
inline String vec3ToStr(const math::Vec3d& v)
{
    std::string out =
        std::string(doubleToStr(v.x).as_std_str()) + ' ' + std::string(doubleToStr(v.y).as_std_str()) + ' ' + std::string(doubleToStr(v.z).as_std_str());
    return String::fromUtf8(out);
}

/**
 * @brief Parses a space-separated string into a 3-vector.
 *
 * @param str The space-separated numbers.
 * @param out Receives the vector.
 * @return true on success.
 */
inline bool strToVec3(const String& str, math::Vec3d& out)
{
    double             x = 0.0, y = 0.0, z = 0.0;
    std::istringstream stream(str.as_std_str());
    if (!(stream >> x >> y >> z)) {
        return false;
    }
    out = math::Vec3d(x, y, z);
    return true;
}

/**
 * @brief Parses a space-separated string into a float 3-vector.
 *
 * @param str The space-separated numbers.
 * @param out Receives the vector.
 * @return true on success.
 */
inline bool strToVec3(const String& str, math::Vec3f& out)
{
    float              x = 0.0f, y = 0.0f, z = 0.0f;
    std::istringstream stream(str.as_std_str());
    if (!(stream >> x >> y >> z)) {
        return false;
    }
    out = math::Vec3f(x, y, z);
    return true;
}

/**
 * @brief Returns the parent directory part of a VFS path.
 *
 * @param path The VFS path.
 * @return The parent path, or an empty path when path has no parent.
 */
inline std::filesystem::path vfsParentDir(const std::filesystem::path& path)
{
    return path.parent_path();
}

/**
 * @brief Converts a filesystem path to its file name as a virtual path.
 *
 * The name is taken from the path's own form: the native narrow form would encode a
 * non-ASCII name in the local code page, which the file system - and every archive
 * below it - would then read as broken UTF-8.
 *
 * @param path The filesystem path.
 * @return The leaf name.
 */
inline std::filesystem::path pathLeafName(const std::filesystem::path& path)
{
    return path.filename();
}

/**
 * @brief Checks whether a string ends with the given suffix.
 *
 * @param text The string to test.
 * @param suffix The suffix to look for.
 * @return true when text ends with suffix.
 */
inline bool endsWith(const String& text, const char* suffix)
{
    const std::string& t = text.as_std_str();
    const std::string  s(suffix);
    return s.size() <= t.size() && t.compare(t.size() - s.size(), s.size(), s) == 0;
}

static_assert(sizeof(vn::math::Vec3f) == 3U * sizeof(float), "a geometry bin holds a packed float3 array");
static_assert(sizeof(vn::math::Vec2f) == 2U * sizeof(float), "a geometry bin holds a packed float2 array");

/**
 * @brief A sink that appends raw bytes to a typed array.
 *
 * Reading an entry straight into the array it describes needs no byte buffer of its own: the array grows as the bytes
 * arrive. A byte count that does not end on an element boundary is not content that can be read, so it is reported by
 * finalize() - the same rule every other sink follows.
 *
 * @tparam T The element type; it has to be a plain type, since the bytes are the array's own layout.
 */
template <typename T>
class ArraySink final : public vn::io::DataSink {
  public:
    /**
     * @brief Builds a sink that fills an array.
     *
     * @param out The array to fill; it is cleared.
     */
    explicit ArraySink(std::vector<T>& out)
      : out_(out)
    {
        static_assert(std::is_trivially_copyable_v<T>, "an array read from bytes has to be a plain type");
        static_assert(sizeof(T) <= sizeof(pending_), "the partial element has to fit the buffer");
        out_.clear();
    }

    /**
     * @brief Appends one chunk.
     *
     * @param bytes The bytes to append.
     * @return IoError::Ok always; the array only fails by throwing, which the caller sees as such.
     */
    vn::io::IoError write(std::span<const std::byte> bytes) override
    {
        std::size_t at = 0;
        if (pending_size_ > 0) {
            // Completing a partly received element first, so the tail of the previous chunk is not dropped.
            const std::size_t take = std::min(sizeof(T) - pending_size_, bytes.size());
            std::memcpy(pending_.data() + pending_size_, bytes.data(), take);
            pending_size_ += take;
            at = take;
            if (pending_size_ == sizeof(T)) {
                T value{};
                std::memcpy(&value, pending_.data(), sizeof(T));
                out_.push_back(value);
                pending_size_ = 0;
            }
        }

        if (at < bytes.size()) {
            const std::size_t whole = (bytes.size() - at) / sizeof(T);
            if (whole > 0) {
                const std::size_t base = out_.size();
                out_.resize(base + whole);
                std::memcpy(reinterpret_cast<std::byte*>(out_.data()) + base * sizeof(T), bytes.data() + at, whole * sizeof(T));
                at += whole * sizeof(T);
            }
            const std::size_t rest = bytes.size() - at;
            if (rest > 0) {
                std::memcpy(pending_.data(), bytes.data() + at, rest);
                pending_size_ = rest;
            }
        }
        return vn::io::IoError::Ok;
    }

    /**
     * @brief Reports whether the content ended on an element boundary.
     *
     * @return IoError::Ok when it did, IoError::InvalidData when a partial element is left over.
     */
    [[nodiscard]] vn::io::IoError finalize() const noexcept
    {
        return pending_size_ == 0 ? vn::io::IoError::Ok : vn::io::IoError::InvalidData;
    }

  private:
    std::vector<T>&           out_;
    std::array<std::byte, 16> pending_{}; // Bytes of an element that has not arrived whole.
    std::size_t               pending_size_{ 0 };
};

/**
 * @brief Throws when the caller asked the operation to stop.
 *
 * @details
 * - A parse reports cancellation by throwing `std::runtime_error`, the same channel every other load failure uses; the
 *   kit that handed the token in checks its own token to tell a cancelled read from a damaged file.
 *
 * @param stop Cancellation token to observe; an empty token never requests a stop.
 * @throws std::runtime_error when @p stop has a stop requested.
 */
inline void throwIfCancelled(const std::stop_token& stop)
{
    if (stop.stop_requested()) {
        throw std::runtime_error("the operation was cancelled");
    }
}

/**
 * @brief Reads exactly as many bytes as the span holds.
 *
 * @param source The entry being read.
 * @param out    Receives the bytes.
 * @param stop   Cancellation observed between chunks; a requested stop ends the read early.
 * @return true when they all arrived, false when the entry ended first or the read was cancelled.
 */
inline bool readExact(vn::io::VfsEntrySource& source, std::span<std::byte> out, const std::stop_token& stop = {})
{
    std::size_t done = 0;
    while (done < out.size()) {
        if (stop.stop_requested()) {
            return false;
        }
        const std::size_t got = source.read(out.subspan(done));
        if (got == 0) {
            return false; // the entry ended before the bytes it said it holds
        }
        done += got;
    }
    return true;
}

/**
 * @brief Reads exactly one array's bytes out of an entry that is being streamed.
 *
 * @tparam T The array's element type.
 * @param source The entry being read.
 * @param count  Elements to read.
 * @param out    Receives the array; it is cleared first.
 * @param stop   Cancellation observed between chunks; a requested stop ends the read early.
 * @return true when the bytes arrived and ended on an element boundary.
 */
template <typename T>
bool readBlock(vn::io::VfsEntrySource& source, std::uint64_t count, std::vector<T>& out, const std::stop_token& stop = {})
{
    ArraySink<T>                       sink(out);
    std::uint64_t                      bytes = count * sizeof(T);
    std::uint64_t                      done  = 0;
    std::array<std::byte, 64U * 1024U> chunk{};
    while (done < bytes) {
        if (stop.stop_requested()) {
            return false;
        }
        const std::size_t want = static_cast<std::size_t>(std::min<std::uint64_t>(chunk.size(), bytes - done));
        const std::size_t got  = source.read(std::span<std::byte>(chunk.data(), want));
        if (got == 0) {
            return false;
        }
        if (sink.write(std::span<const std::byte>(chunk.data(), got)) != vn::io::IoError::Ok) {
            return false;
        }
        done += got;
    }
    return sink.finalize() == vn::io::IoError::Ok;
}

} // namespace detail

VN_ROBOTICS_IO_NS_END
