#pragma once

#if defined(VN_BREPIO_HAS_OCCT)

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <istream>
#include <streambuf>
#include <string>

#include <DESTEP_Parameters.hxx>
#include <Message_ProgressIndicator.hxx>
#include <Message_ProgressRange.hxx>
#include <TopoDS_Shape.hxx>

#include <vine/brepio/BrepFormat.hpp>
#include <vine/logging/Log.hpp>
#include <vine/progress/ProgressRange.hpp>
#include <vine/progress/ProgressScope.hpp>

VN_BREPIO_NS_BEGIN

namespace detail
{

/// Share of a read's scale the parse owns; the translation takes the share the reader allots it.
inline constexpr double kParseShare = 0.15;

/// Bytes one stream read moves before cancellation and progress are observed again.
inline constexpr std::size_t kStreamChunk = 64U * 1024U;

/// Document name the STEP reader reports in its diagnostics for a stream, which carries no file name.
inline constexpr const char* kStepStreamName = "model.step";

/// Document name handed to the IGES reader for a stream; OCCT 8's IGES library has no stream read and refuses it.
inline constexpr const char* kIgesStreamName = "model.igs";

/**
 * @brief Reads @p in to its end into @p out, stopping between chunks when @p scope is cancelled.
 *
 * @details
 * - The drain checks cancellation and reports progress only here; the bytes are then fingerprinted and parsed
 *   from memory, so a stream entry hits the same content cache as the path entry.
 * - Bytes the stream already exposes through `in_avail()` are reserved up front, so a seekable/string stream does
 *   not grow the destination by repeated reallocation; streams that report none still grow geometrically.
 *
 * @param in    Stream to read; a failing stream ends the read.
 * @param out   Receives the bytes read so far, appended to what is already there.
 * @param scope The stage whose cancellation ends the drain.
 * @return true when the stream reached its end or the caller asked to stop, false when it broke.
 */
[[nodiscard]] bool drainStream(std::istream& in, std::string& out, const vn::progress::ProgressScope& scope);

/**
 * @brief Returns @p file_path as the UTF-8 bytes the OpenCASCADE readers expect.
 *
 * @details
 * - The readers decode a `const char*` path as UTF-8 on Windows (`OSD_OpenStream` builds the UTF-16 path from it),
 *   so the platform's ANSI narrow encoding (`std::filesystem::path::string()`) turns a name outside that code page
 *   into a path the reader cannot find. `MeshLoader` hands Assimp `u8string()` for the same reason.
 *
 * @param file_path Path to encode; borrowed.
 * @return The bytes; `c_str()` is NUL-terminated for the readers' `const char*` parameter.
 */
[[nodiscard]] std::string utf8Path(const std::filesystem::path& file_path);

/**
 * @brief Creates the STEP read parameters this module uses for every STEP parse.
 *
 * @details
 * - Starts from OCCT's process-level defaults (`DESTEP_Parameters::InitFromStatic()`), then pins the facts this
 *   module owns: UTF-8 code page, tessellated representations only when no exact B-rep exists (the display
 *   projection rebuilds its own mesh), and no sub-shape names (the source model reads product names only).
 * - Initializes OCCT's STEP controllers once before that read: `InitFromStatic()` reads `Interface_Static` names
 *   the controllers register, and an unregistered name answers zero, so the first STEP read in a process would
 *   otherwise run with a zeroed parameter set. The helper has no ordering precondition.
 *
 * @return The read parameters for one STEP reader.
 */
[[nodiscard]] DESTEP_Parameters stepReadParameters();

/**
 * @brief Streambuf wrapper that makes the STEP parse cancellable and reports the bytes the reader pulls.
 *
 * @details
 * - The wrapper fills one `kStreamChunk` (64 KiB) get area at a time from `inner_`, so the scanner's character
 *   interface (`sgetc`/`sbumpc`) is served from memory and reads of any size reach `inner_` only on a refill.
 * - Each refill checks cancellation and, when the document length is known, reports the refilled bytes into the
 *   parse stage. A stop therefore ends the stream at the next refill, consuming at most 64 KiB of input after the
 *   request; seeking drops the get area first so the inner stream stays at the logical position.
 * - Nothing is reported for bytes consumed out of the get area: one refill is one progress step and one
 *   cancellation check, which is what bounds both costs.
 */
class CountingStreamBuf final : public std::streambuf {
  public:
    /**
     * @brief Creates the wrapper over @p inner for one parse stage.
     *
     * @param inner           The buffer the reader pulls from; borrowed and must outlive the wrapper.
     * @param stage           The parse stage that carries cancellation and receives progress; borrowed and must
     *                        outlive the wrapper.
     * @param report_progress Whether refilled bytes advance @p stage's scale (true when the length is known).
     */
    CountingStreamBuf(std::streambuf* inner, vn::progress::ProgressScope& stage, bool report_progress) noexcept
      : inner_(inner)
      , stage_(stage)
      , report_progress_(report_progress)
    {
        setg(buffer_.data(), buffer_.data(), buffer_.data());
    }

  protected:
    /**
     * @brief Refills the get area from the inner buffer and returns its first byte.
     *
     * @return The first byte, or traits_type::eof() when the inner stream ended or the stage was cancelled.
     */
    std::streambuf::int_type underflow() override
    {
        if (gptr() < egptr()) {
            return traits_type::to_int_type(*gptr());
        }
        if (stage_.isCancelled()) {
            return traits_type::eof();
        }
        const std::streamsize got = inner_->sgetn(buffer_.data(), static_cast<std::streamsize>(buffer_.size()));
        if (got <= 0) {
            return traits_type::eof();
        }
        if (report_progress_) {
            (void)stage_.next(static_cast<double>(got));
        }
        setg(buffer_.data(), buffer_.data(), buffer_.data() + got);
        return traits_type::to_int_type(*gptr());
    }

    /**
     * @brief Moves up to @p count bytes into @p out, refilling the get area as needed.
     *
     * @param out   Destination buffer; receives the bytes moved.
     * @param count Bytes asked for.
     * @return Bytes actually moved; fewer than @p count when the stream ended or the stage was cancelled.
     */
    std::streamsize xsgetn(char_type* out, std::streamsize count) override
    {
        std::streamsize total = 0;
        while (total < count) {
            if (gptr() == egptr() && traits_type::eq_int_type(underflow(), traits_type::eof())) {
                break;
            }
            const std::streamsize available = static_cast<std::streamsize>(egptr() - gptr());
            const std::streamsize take      = std::min(count - total, available);
            traits_type::copy(out + total, gptr(), static_cast<std::size_t>(take));
            gbump(static_cast<int>(take));
            total += take;
        }
        return total;
    }

    /**
     * @brief Seeks the inner buffer after dropping the unconsumed part of the get area.
     *
     * @param offset Offset to seek by.
     * @param dir    Direction of the offset.
     * @param which  Which sequence the seek applies to; only input is supported.
     * @return The inner buffer's answer, or -1 for an output-only seek.
     */
    std::streambuf::pos_type seekoff(off_type offset, std::ios_base::seekdir dir, std::ios_base::openmode which) override
    {
        if ((which & std::ios_base::in) == 0) {
            return pos_type(off_type(-1));
        }
        const auto available = egptr() - gptr();
        if (available > 0) {
            const pos_type logical = inner_->pubseekoff(-static_cast<off_type>(available), std::ios_base::cur,
                                                         std::ios_base::in);
            setg(buffer_.data(), buffer_.data(), buffer_.data());
            if (logical == pos_type(off_type(-1))) {
                return logical;
            }
        }
        return inner_->pubseekoff(offset, dir, which);
    }

    /**
     * @brief Seeks the inner buffer to an absolute position after dropping the get area.
     *
     * @param position Position to seek to.
     * @param which    Which sequence the seek applies to; only input is supported.
     * @return The inner buffer's answer, or -1 for an output-only seek.
     */
    std::streambuf::pos_type seekpos(pos_type position, std::ios_base::openmode which) override
    {
        if ((which & std::ios_base::in) == 0) {
            return pos_type(off_type(-1));
        }
        setg(buffer_.data(), buffer_.data(), buffer_.data());
        return inner_->pubseekpos(position, which);
    }

  private:
    std::streambuf*                    inner_;           ///< The buffer the reader would read directly; borrowed.
    vn::progress::ProgressScope&       stage_;           ///< The parse stage that carries cancellation and progress; borrowed.
    bool                               report_progress_; ///< Whether refilled bytes advance the parse stage's scale.
    std::array<char_type, kStreamChunk> buffer_{};       ///< Bytes refilled by the last underflow().
};

/**
 * @brief Runs @p parse on a std::istream that wraps @p in in a CountingStreamBuf.
 *
 * @details
 * - The wrapper is installed for every STEP parse, known or unknown document length, so cancellation always ends
 *   the scan at the next refill; a known @p byte_length makes the refilled bytes the parse stage's scale.
 *
 * @tparam Parse Callable `(const char*, std::istream&) -> bool`.
 *
 * @param in           Stream holding the document; borrowed and read to its end or until cancellation.
 * @param name         Document name the reader reports in its diagnostics.
 * @param byte_length  Document length in bytes; 0 when unknown.
 * @param parse_stage  The parse stage whose cancellation and scale the wrapper uses.
 * @param parse        Starts the reader's parse on the wrapper stream.
 * @return Whether @p parse reported success.
 */
template <typename Parse>
bool parseStepStream(std::istream& in, const char* name, std::uint64_t byte_length,
                     vn::progress::ProgressScope& parse_stage, Parse&& parse)
{
    CountingStreamBuf counted(in.rdbuf(), parse_stage, byte_length > 0U);
    std::istream      stream(&counted);
    return parse(name, stream);
}

/**
 * @brief Bridges OpenCASCADE's progress indicator to a Vine progress scope.
 *
 * @details
 * - `Show()` receives OCCT's position on [0, 1]; the stage adopts the delta since the last report as its next step,
 *   so a stage with local length 1.0 follows OCCT's scale directly.
 * - `UserBreak()` is what OCCT's progress scopes poll between work items; forwarding the stage's cancellation makes
 *   `TransferRoots` / `Transfer` / `BRepTools::Read` stop on the caller's request instead of running to the end.
 * - `Show()` runs under OCCT's own indicator lock, so the stage sees one call at a time; `UserBreak()` may be polled
 *   concurrently and only reads the cancellation state.
 */
class OcctProgress final : public Message_ProgressIndicator {
  public:
    /**
     * @brief Creates the indicator that reports into @p stage.
     *
     * @param stage The scope the read's progress is reported into; borrowed and must outlive the indicator.
     */
    explicit OcctProgress(vn::progress::ProgressScope& stage) noexcept
      : stage_(stage)
    {}

  protected:
    /**
     * @brief Reports OCCT's current position as the next step of the stage.
     *
     * @param theScope The OCCT scope that advanced; ignored, the indicator's own position is the reported value.
     * @param isForce  Whether OCCT forces an update; ignored, every new position is reported.
     */
    void Show(const Message_ProgressScope& theScope, const bool isForce) override
    {
        (void)theScope;
        (void)isForce;

        const double position = GetPosition();
        const double delta    = position - reported_;
        if (delta > 0.0) {
            reported_ = position;
            (void)stage_.next(delta);
        }
    }

    /**
     * @brief Answers OpenCASCADE's break check from the stage's cancellation.
     *
     * @return true when the caller asked the read to stop.
     */
    bool UserBreak() override
    {
        return stage_.isCancelled();
    }

  private:
    vn::progress::ProgressScope& stage_;           ///< Borrowed scope the read's progress is reported into.
    double                       reported_{ 0.0 }; ///< Last OCCT position already reported to the scope.
};

/**
 * @brief Runs one reader's parse and translation stages with the shared progress split and cancellation checks.
 *
 * @details
 * - The parse owns `kParseShare` of @p scope and receives @p parse_length at most, so a reader that knows how many
 *   bytes it pulls reports them as it goes; the translation owns @p translate_share and follows OCCT's position
 *   through `OcctProgress`. The caller may retain the remaining share for a later stage (assembly source
 *   conversion).
 * - Both stages are optional by cancellation: before the parse, before the translation and after the translation
 *   (including during it through OCCT's break check). A stopped read returns false; no partial result is handed out.
 *
 * @tparam Parse     Callable `(ProgressScope&) -> bool`.
 * @tparam Translate Callable `(const Message_ProgressRange&) -> bool`.
 *
 * @param scope           The read's reporting band; borrowed.
 * @param parse_length    Local length of the parse stage: bytes pulled, or 1.0 when the parse reports one step.
 * @param translate_share Share of @p scope the translation owns.
 * @param label           Stage label for the trace markers (e.g. "STEP", "STEP assembly"); borrowed.
 * @param parse           Parses the document into the reader; true on success.
 * @param translate       Translates the parsed document into the shape or document; true on success.
 * @return true when both stages completed without cancellation or failure.
 */
template <typename Parse, typename Translate>
bool parseAndTranslate(vn::progress::ProgressScope& scope, double parse_length, double translate_share,
                       const char* label, Parse&& parse, Translate&& translate)
{
    if (scope.isCancelled()) {
        return false;
    }

    VN_LOGT("brepio: {} read start", label);
    vn::progress::ProgressScope parse_stage(scope.next(kParseShare), {}, parse_length);
    const bool                  parsed = parse(parse_stage);
    parse_stage.complete(); // whatever the parse did not report while running reports when it returns
    if (!parsed || scope.isCancelled()) {
        VN_LOGT("brepio: {} parse failed", label);
        return false;
    }
    VN_LOGT("brepio: {} parse done", label);

    vn::progress::ProgressScope translation_stage(scope.next(translate_share), {}, 1.0);
    OcctProgress                progress(translation_stage);
    const bool                  translated = translate(progress.Start());
    if (translation_stage.isCancelled() || !translated) {
        VN_LOGT("brepio: {} transfer failed", label);
        return false;
    }
    VN_LOGT("brepio: {} transfer done", label);
    return true;
}

/**
 * @brief Reads a B-rep solid from @p file_path with the reader @p format names.
 *
 * @details
 * - The path reaches OCCT as UTF-8 bytes (`utf8Path()`), never the ANSI `path::string()`, so a name outside the
 *   ANSI code page still opens.
 * - A STEP file is opened here and parsed through `readStep()`; an IGES file is read by the reader's own
 *   `ReadFile`, which reports no progress inside the parse; a BREP file reads through `BRepTools::Read`
 *   with OCCT's own progress range.
 *
 * @param file_path File to read.
 * @param format    Format to parse as; not BrepFormat::Unknown.
 * @param scope     The load's reporting band.
 * @return The shape; empty when the reader produced none or the caller asked to stop.
 */
[[nodiscard]] TopoDS_Shape readShapeFromFile(const std::filesystem::path& file_path, BrepFormat format,
                                              vn::progress::ProgressScope& scope);

/**
 * @brief Reads a B-rep solid from @p in with the reader @p format names.
 *
 * @details
 * - A STEP stream is parsed through `readStep()` with @p byte_length as the parse scale; a BREP stream reads through
 *   `BRepTools::Read` with OCCT's own progress range. OCCT 8's IGES library has no stream read, so an IGES stream
 *   yields no shape (the load answers InvalidData) - IGES is read from a path. Streams carry no file name, so the
 *   readers see a synthetic document name.
 *
 * @param in          Stream to parse.
 * @param byte_length Stream length in bytes; 0 when unknown.
 * @param format      Format to parse as; not BrepFormat::Unknown.
 * @param scope       The load's reporting band.
 * @return The shape; empty when the reader produced none or the caller asked to stop.
 */
[[nodiscard]] TopoDS_Shape readShapeFromStream(std::istream& in, std::uint64_t byte_length, BrepFormat format,
                                                vn::progress::ProgressScope& scope);

} // namespace detail

VN_BREPIO_NS_END

#endif // defined(VN_BREPIO_HAS_OCCT)
