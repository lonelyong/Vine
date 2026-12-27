#pragma once

#include "brepio_global.hpp"

#include <filesystem>
#include <istream>
#include <set>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/brep/Assembly.hpp>
#include <vine/brep/Part.hpp>
#include <vine/crypto/ByteSequenceFingerprint.hpp>
#include <vine/models/BrepShape.hpp>
#include <vine/io/IoError.hpp>
#include <vine/progress/ProgressRange.hpp>
#include <vine/runtime/InMemoryCache.hpp>

#include "BrepFormat.hpp"

VN_BREPIO_NS_BEGIN

/**
 * @brief Loads boundary-representation models (STEP, IGES, B-rep).
 *
 * @details
 * - Every entry answers a vn::io::Result: the value on success, the failure class otherwise.
 * - A build without the OpenCASCADE backend keeps this contract but cannot open anything: supportedExtensions() is
 *   empty and every load answers IoError::Unsupported. formatFromPath() still names the format - the format is a
 *   fact, the ability to read it is not.
 * - Loaded solids and immutable assembly sources are cached by content fingerprint, so loading the same file again
 *   reuses what was built before.
 * - Both entries take a `vn::progress::ProgressRange`: a STEP parse reports the bytes OCCT's scanner pulls through
 *   the stream (when the document length is known, from its first read on), the translation reports OCCT's own
 *   progress, and the stream always checks the range's cancellation so a stopped parse ends at the next read - while
 *   an empty range is unobserved, so a caller with no progress bar runs one code path (`meshstudio.md` 2.16).
 *
 * @warning The cache is not thread-safe: one loader instance must not be used from two threads at the same time.
 */
class VN_BREPIO_API BrepLoader {
  public:
    BrepLoader();
    BrepLoader(const BrepLoader&) = delete;
    BrepLoader(BrepLoader&&)      = delete;
    ~BrepLoader();

  public:
    /**
     * @brief Returns the file extensions this loader can read.
     *
     * The single source of truth for "what can be opened": generated from the format table, and empty when the build
     * has no backend, because a file picker must not offer a STEP file this loader would refuse.
     *
     * @return The supported extension set (e.g. {".stp", ".step", ...}), empty without a backend.
     */
    static const std::set<vn::String>& supportedExtensions();

    /**
     * @brief Drops every cached solid.
     *
     * @details What callers already hold stays valid: this releases the cache's share, not theirs.
     */
    void clearCache();

    /**
     * @brief Loads a B-rep solid from a file.
     *
     * @details
     * - Progress is reported through @p portion: the parse owns a stated share and a STEP file's share follows the
     *   bytes OCCT's scanner pulls through the stream, so the parse reports while it runs; an IGES parse reports its
     *   share as one step when the file read returns. The translation reports OCCT's own progress through the rest,
     *   and a BREP file reports OCCT's own read progress for its whole share.
     * - Cancellation is observed before the read starts, on every STEP parse read through `CountingStreamBuf`
     *   (always installed, at most 64 KiB of input between checks), before the translation and between the
     *   translation's work items (through OCCT's break check); a stopped read answers `Cancelled`, produces no solid
     *   and caches nothing. IGES has no progress-aware stream read, so a stop arriving inside an IGES parse lands
     *   when its file read returns.
     *
     * @param file_path The model file path; its extension selects the format.
     * @param portion   Where this read reports on the caller's scale, consumed by the call; empty = unobserved.
     * @return The solid, or the failure class: Unsupported when the extension names no format or this build has no
     *         backend, NotFound when the file is not there, IoFailure when it cannot be read, InvalidData when it cannot
     *         be parsed, Cancelled when the caller asked to stop.
     */
    [[nodiscard]] vn::io::Result<vn::sptr<vn::models::BrepShape>> load(const std::filesystem::path& file_path,
                                                                        vn::progress::ProgressRange portion = {});

    /**
     * @brief Loads a B-rep solid from a stream.
     *
     * A stream carries no file name, so the format is stated rather than inferred. Unlike the mesh loader there is no
     * guessing: the readers are selected by the format, they do not sniff the content.
     *
     * @details
     * - The stream is drained first, with @p portion's cancellation checked between 64 KiB chunks; the bytes then
     *   take the same parse and translation split as the path entry.
     *
     * @param in      The stream to read; it is read to its end, or until @p portion is cancelled.
     * @param format  The format to parse as; BrepFormat::Unknown is refused with IoError::Unsupported.
     * @param portion Where this read reports on the caller's scale, consumed by the call; empty = unobserved.
     * @return The solid, or the failure class (see the path entry); `Cancelled` when the caller asked to stop.
     */
    [[nodiscard]] vn::io::Result<vn::sptr<vn::models::BrepShape>> load(std::istream& in, BrepFormat format,
                                                                        vn::progress::ProgressRange portion = {});

    /**
     * @brief Loads a B-rep assembly source from a file.
     *
     * @details
     * - STEP is read through the XCAF product path so product/assembly labels, component references, names and
     *   instance transforms survive; repeated references share a `brep::Part` and its bodies. IGES uses the same
     *   XCAF reader when the format has product structure; BREP and files without product structure become one
     *   synthetic part over bodies from their top-level solids/shells.
     * - The source snapshot is immutable and cached by content fingerprint like `load()`. A later edit creates a new
     *   source snapshot and never mutates a cached one. Progress and cancellation follow the shape load path.
     *
     * @param file_path File to read; its extension selects the format.
     * @param portion   Where this read reports on the caller's scale, consumed by the call; empty = unobserved.
     * @return The assembly source, or a failure class (`Unsupported` without backend/format, `NotFound`, `IoFailure`,
     *         `InvalidData`, `Cancelled`).
     */
    [[nodiscard]] vn::io::Result<vn::sptr<const vn::brep::Assembly>> loadAssembly(
      const std::filesystem::path& file_path, vn::progress::ProgressRange portion = {});

    /**
     * @brief Loads a B-rep assembly source from a stream.
     *
     * @details
     * - The format is mandatory because a stream carries no extension. Bytes are drained once with cancellation and
     *   fingerprinted for the same content cache as the path entry; STEP/BREP streams are parsed through the XCAF /
     *   shape reader, while an IGES stream follows the existing backend rule (OCCT 8 has no IGES stream read).
     *
     * @param in      Stream to parse; read to its end or until @p portion is cancelled.
     * @param format  Format to parse as; `BrepFormat::Unknown` is refused with `Unsupported`.
     * @param portion Where this read reports on the caller's scale, consumed by the call; empty = unobserved.
     * @return The assembly source, or a failure class (see the path entry).
     */
    [[nodiscard]] vn::io::Result<vn::sptr<const vn::brep::Assembly>> loadAssembly(
      std::istream& in, BrepFormat format, vn::progress::ProgressRange portion = {});

  private:
    /// Solids already built, keyed by the content fingerprint of the file they came from.
    vn::runtime::InMemoryCache<vn::crypto::ByteSequenceFingerprint, vn::sptr<vn::models::BrepShape>> cache_;
    /// Immutable assembly sources already built, keyed by the content fingerprint they came from.
    vn::runtime::InMemoryCache<vn::crypto::ByteSequenceFingerprint, vn::sptr<const vn::brep::Assembly>> assembly_cache_;
};

VN_BREPIO_NS_END
