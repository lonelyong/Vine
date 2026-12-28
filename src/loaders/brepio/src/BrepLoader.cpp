#include <vine/brepio/BrepLoader.hpp>

#include <cstdint>
#include <exception>
#include <filesystem>
#include <istream>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <utility>

#include <vine/brep/Assembly.hpp>
#include <vine/crypto/ByteSequenceFingerprint.hpp>
#include <vine/io/IoError.hpp>
#include <vine/models/BrepShape.hpp>
#include <vine/progress/ProgressScope.hpp>
#include <vine/runtime/InMemoryCache.hpp>

#include "BrepFormatTable.hpp"

#if defined(VN_BREPIO_HAS_OCCT)
#    include <TopoDS_Shape.hxx>

#    include "ReadSupport.hpp"
#    include "XcafAssemblyReader.hpp"
#endif

VN_BREPIO_NS_BEGIN

#if defined(VN_BREPIO_HAS_OCCT)

namespace
{

using Fingerprint = vn::crypto::ByteSequenceFingerprint;

/// Value cache keyed by one file's content fingerprint.
template <typename Value>
using FingerprintCache = vn::runtime::InMemoryCache<Fingerprint, Value>;

/**
 * @brief Answers the cached value for @p fingerprint or runs @p read and stores the result.
 *
 * @details
 * - A cache hit answers the object an earlier read answered and reports the consumed portion's end at once.
 * - A read the caller stopped answers `Cancelled` and stores nothing: a partial value cached under the content's
 *   fingerprint would be handed out by every later load of the same bytes. A read that produced no value answers
 *   `InvalidData`.
 *
 * @tparam Value Cached value type (`sptr`; null means the read produced no value).
 * @tparam Read  Callable `(ProgressScope&) -> Value`.
 *
 * @param cache       The loader's content cache.
 * @param fingerprint Content key the value is looked up and stored under.
 * @param scope       The load's reporting band; also carries the caller's cancellation.
 * @param read        The read that builds a fresh value on a cache miss.
 * @return The value, or the failure class.
 */
template <typename Value, typename Read>
vn::io::Result<Value> readThroughCache(FingerprintCache<Value>& cache, const Fingerprint& fingerprint,
                                       vn::progress::ProgressScope& scope, Read&& read)
{
    if (auto cached = cache.get(fingerprint); cached.ok()) {
        return std::move(*cached.value);
    }
    if (scope.isCancelled()) {
        return vn::io::IoError::Cancelled;
    }

    Value value = read(scope);
    if (scope.isCancelled()) {
        return vn::io::IoError::Cancelled; // a stopped read produced no whole value, and caches nothing
    }
    if (value == nullptr) {
        return vn::io::IoError::InvalidData;
    }

    (void)cache.set(fingerprint, value, std::nullopt);
    return value;
}

/**
 * @brief Runs one path-entry load: format check, file check, fingerprint and content cache.
 *
 * @tparam Value Cached value type.
 * @tparam Read  Callable `(const path&, BrepFormat, ProgressScope&) -> Value`.
 *
 * @param file_path Path to read; its extension selects the format.
 * @param portion   The load's reporting band; consumed by the call.
 * @param cache     The loader's content cache.
 * @param read      The format reader invoked on a cache miss.
 * @return The value, or the failure class.
 */
template <typename Value, typename Read>
vn::io::Result<Value> loadPath(const std::filesystem::path& file_path, vn::progress::ProgressRange portion,
                               FingerprintCache<Value>& cache, Read&& read)
{
    const BrepFormat format = formatFromPath(file_path);
    if (format == BrepFormat::Unknown) {
        return vn::io::IoError::Unsupported; // names no format this module handles
    }

    std::error_code ec;
    if (file_path.empty() || !std::filesystem::is_regular_file(file_path, ec) || ec) {
        return vn::io::IoError::NotFound;
    }

    vn::progress::ProgressScope scope(std::move(portion), {}, 1.0);
    if (scope.isCancelled()) {
        return vn::io::IoError::Cancelled; // stopped before the file is fingerprinted
    }

    Fingerprint fingerprint;
    try {
        fingerprint = Fingerprint(file_path);
    }
    catch (const std::exception&) {
        return vn::io::IoError::IoFailure; // a file this process may not read is not a value either
    }

    return readThroughCache(cache, fingerprint, scope, [&](vn::progress::ProgressScope& read_scope) {
        return read(file_path, format, read_scope);
    });
}

/**
 * @brief Runs one stream-entry load: format check, drain, fingerprint and content cache.
 *
 * @details
 * - The stream is landed once as bytes (with cancellation between chunks), fingerprinted and parsed from an
 *   in-memory stream moved out of that same string, so a stream entry hits the same cache as the path entry
 *   without a second copy of the content.
 *
 * @tparam Value Cached value type.
 * @tparam Read  Callable `(istream&, uint64_t byte_length, BrepFormat, ProgressScope&) -> Value`.
 *
 * @param in      Stream to read; consumed to its end or until cancellation.
 * @param format  Format to parse as; mandatory because a stream carries no extension.
 * @param portion The load's reporting band; consumed by the call.
 * @param cache   The loader's content cache.
 * @param read    The format reader invoked on a cache miss.
 * @return The value, or the failure class.
 */
template <typename Value, typename Read>
vn::io::Result<Value> loadStream(std::istream& in, BrepFormat format, vn::progress::ProgressRange portion,
                                 FingerprintCache<Value>& cache, Read&& read)
{
    if (format == BrepFormat::Unknown) {
        return vn::io::IoError::Unsupported; // a stream has no extension, so the caller must state the format
    }

    vn::progress::ProgressScope scope(std::move(portion), {}, 1.0);
    if (scope.isCancelled()) {
        return vn::io::IoError::Cancelled; // stopped before the stream is touched
    }

    std::string bytes;
    if (!detail::drainStream(in, bytes, scope)) {
        return vn::io::IoError::IoFailure; // a stream that broke is not content to parse
    }
    if (scope.isCancelled()) {
        return vn::io::IoError::Cancelled; // the drain ended on the caller's stop, not on the end of the stream
    }
    if (bytes.empty()) {
        return vn::io::IoError::InvalidData;
    }

    // The same content loaded through either entry hashes to the same fingerprint, so it is parsed once.
    const Fingerprint fingerprint(std::as_bytes(std::span<const char>(bytes.data(), bytes.size())));
    return readThroughCache(cache, fingerprint, scope, [&](vn::progress::ProgressScope& read_scope) {
        const std::uint64_t byte_length = static_cast<std::uint64_t>(bytes.size());
        std::istringstream image(std::move(bytes), std::ios::binary);
        return read(image, byte_length, format, read_scope);
    });
}

/**
 * @brief Wraps a translated backend shape as a `BrepShape`, or null when the shape is empty.
 *
 * @param shape Shape to take over; consumed.
 * @return The owned shape handle, or null for an empty shape.
 */
vn::sptr<vn::models::BrepShape> wrapShape(TopoDS_Shape shape)
{
    if (shape.IsNull()) {
        return {};
    }
    auto brep = vn::make_shared<vn::models::BrepShape>();
    brep->setShape(std::make_shared<const TopoDS_Shape>(std::move(shape)));
    return brep;
}

} // namespace

#endif // defined(VN_BREPIO_HAS_OCCT)

BrepLoader::BrepLoader() = default;

BrepLoader::~BrepLoader() = default;

const std::set<String>& BrepLoader::supportedExtensions()
{
    static const std::set<String> extensions = [] {
        std::set<String> parsed;
#if defined(VN_BREPIO_HAS_OCCT)
        for (const BrepFormat format : detail::allFormats()) {
            for (const char* const extension : detail::extensionsOf(format)) {
                parsed.insert(String::fromUtf8(std::string(extension)));
            }
        }
#endif
        // Without a reader, offering a file this loader would refuse is worse than offering none.
        return parsed;
    }();
    return extensions;
}

void BrepLoader::clearCache()
{
    (void)cache_.clear();
    (void)assembly_cache_.clear();
}

vn::io::Result<vn::sptr<vn::models::BrepShape>> BrepLoader::load(const std::filesystem::path& file_path,
                                                                  vn::progress::ProgressRange portion)
{
#if !defined(VN_BREPIO_HAS_OCCT)
    // No reader is linked into this build: the answer does not depend on the path - existing or not, it is Unsupported -
    // and is stated before the file is touched or its bytes fingerprinted.
    static_cast<void>(file_path);
    static_cast<void>(portion);
    return vn::io::IoError::Unsupported;
#else
    return loadPath(file_path, std::move(portion), cache_,
                    [](const std::filesystem::path& path, BrepFormat format, vn::progress::ProgressScope& scope) {
                        return wrapShape(detail::readShapeFromFile(path, format, scope));
                    });
#endif
}

vn::io::Result<vn::sptr<vn::models::BrepShape>> BrepLoader::load(std::istream& in, BrepFormat format,
                                                                  vn::progress::ProgressRange portion)
{
#if !defined(VN_BREPIO_HAS_OCCT)
    static_cast<void>(in);
    static_cast<void>(format);
    static_cast<void>(portion);
    return vn::io::IoError::Unsupported; // no reader is linked into this build
#else
    return loadStream(in, format, std::move(portion), cache_,
                      [](std::istream& stream, std::uint64_t byte_length, BrepFormat stream_format,
                         vn::progress::ProgressScope& scope) {
                          return wrapShape(detail::readShapeFromStream(stream, byte_length, stream_format, scope));
                      });
#endif
}

vn::io::Result<vn::sptr<const vn::brep::Assembly>> BrepLoader::loadAssembly(
  const std::filesystem::path& file_path, vn::progress::ProgressRange portion)
{
#if !defined(VN_BREPIO_HAS_OCCT)
    static_cast<void>(file_path);
    static_cast<void>(portion);
    return vn::io::IoError::Unsupported;
#else
    return loadPath(file_path, std::move(portion), assembly_cache_,
                    [](const std::filesystem::path& path, BrepFormat format, vn::progress::ProgressScope& scope) {
                        return detail::readAssemblyFromFile(path, format, scope);
                    });
#endif
}

vn::io::Result<vn::sptr<const vn::brep::Assembly>> BrepLoader::loadAssembly(std::istream& in, BrepFormat format,
                                                                            vn::progress::ProgressRange portion)
{
#if !defined(VN_BREPIO_HAS_OCCT)
    static_cast<void>(in);
    static_cast<void>(format);
    static_cast<void>(portion);
    return vn::io::IoError::Unsupported;
#else
    return loadStream(in, format, std::move(portion), assembly_cache_,
                      [](std::istream& stream, std::uint64_t byte_length, BrepFormat stream_format,
                         vn::progress::ProgressScope& scope) {
                          return detail::readAssemblyFromStream(stream, byte_length, stream_format, scope);
                      });
#endif
}

VN_BREPIO_NS_END
