#include <vine/brepio/BrepLoader.hpp>

#include <array>
#include <cstdint>
#include <exception>
#include <span>
#include <string>
#include <utility>

#include <vine/progress/ProgressScope.hpp>

#include "BrepFormatTable.hpp"

#if defined(VN_BREPIO_HAS_OCCT)
#    include <fstream>
#    include <sstream>
#    include <streambuf>

#    include <BRepTools.hxx>
#    include <BRep_Builder.hxx>
#    include <IFSelect_ReturnStatus.hxx>
#    include <IGESControl_Reader.hxx>
#    include <Message_ProgressIndicator.hxx>
#    include <Message_ProgressRange.hxx>
#    include <STEPControl_Reader.hxx>
#    include <TopoDS_Shape.hxx>
#    include <XSControl_Reader.hxx>
#endif

VN_BREPIO_NS_BEGIN

#if defined(VN_BREPIO_HAS_OCCT)

namespace
{

/**
 * @brief Share of a read's scale the parse owns; the translation takes the rest.
 *
 * @details
 * - A STEP parse fills this share by the bytes its scanner pulls through `CountingStreamBuf`, so it reports while it
 *   runs; an IGES parse reports the share as one step when the read returns. On a 112 MB assembly the parse took
 *   7.7 s against 48.3 s of translation, which is why the parse owns the smaller part.
 */
constexpr double kParseShare = 0.15;

/// Bytes a stream drain moves per read before it checks the caller's cancellation again.
constexpr std::size_t kDrainChunk = 64U * 1024U;

/// Document name the STEP reader reports in its diagnostics for a stream, which carries no file name.
constexpr const char* kStepStreamName = "model.step";

/// Document name handed to the IGES reader for a stream; OCCT 8's IGES library has no stream read and refuses it.
constexpr const char* kIgesStreamName = "model.igs";

/**
 * @brief Reads @p in to its end into @p out, stopping between chunks when @p scope is cancelled.
 *
 * @param in    Stream to read; a failing stream ends the read.
 * @param out   Receives the bytes read so far, appended to what is already there.
 * @param scope The stage whose cancellation ends the drain.
 * @return true when the stream reached its end or the caller asked to stop, false when it broke.
 */
bool drainStream(std::istream& in, std::string& out, const vn::progress::ProgressScope& scope)
{
    std::array<char, kDrainChunk> chunk{};
    while (!scope.isCancelled()) {
        in.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        const std::streamsize got = in.gcount();
        if (got > 0) {
            out.append(chunk.data(), static_cast<std::size_t>(got));
        }
        if (got < static_cast<std::streamsize>(chunk.size())) {
            break; // the end, or a source that broke - gcount() stops the loop either way
        }
    }
    return !in.bad();
}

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
std::string utf8Path(const std::filesystem::path& file_path)
{
    const std::u8string utf8 = file_path.u8string();
    return std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
}

/**
 * @brief Streambuf wrapper that reports the bytes a reader pulls into a progress stage.
 *
 * @details
 * - OCCT's STEP reader parses through the `std::istream` it is handed: its scanner pulls the document block by block,
 *   so counting the bytes passed out reports the parse while it runs instead of in one step after it returns.
 * - Nothing is buffered here: the wrapper holds no get area, so `sgetc()` peeks the inner buffer's current byte and
 *   `sbumpc()` consumes it through `uflow()`. Seeks forward to the inner buffer; a seek consumes no content.
 */
class CountingStreamBuf final : public std::streambuf {
  public:
    /**
     * @brief Creates the wrapper that reports the bytes pulled from @p inner into @p stage.
     *
     * @param inner The buffer the reader pulls from; borrowed, and must outlive the wrapper.
     * @param stage The parse stage the pulled bytes report into; borrowed, and must outlive the wrapper.
     */
    CountingStreamBuf(std::streambuf* inner, vn::progress::ProgressScope& stage) noexcept
      : inner_(inner)
      , stage_(stage)
    {}

  protected:
    /**
     * @brief Peeks the inner buffer's current byte without consuming it.
     *
     * @return The byte, or traits_type::eof() at the end of the inner stream.
     */
    int_type underflow() override
    {
        return inner_->sgetc();
    }

    /**
     * @brief Consumes one byte from the inner buffer and reports it.
     *
     * @return The byte, or traits_type::eof() at the end of the inner stream.
     */
    int_type uflow() override
    {
        const int_type value = inner_->sbumpc();
        if (value != traits_type::eof()) {
            (void)stage_.next(1.0);
        }
        return value;
    }

    /**
     * @brief Moves up to @p count bytes out of the inner buffer and reports the count the inner buffer moved.
     *
     * @param out   Destination buffer; receives the bytes moved.
     * @param count Bytes asked for.
     * @return Bytes actually moved.
     */
    std::streamsize xsgetn(char_type* out, std::streamsize count) override
    {
        const std::streamsize got = inner_->sgetn(out, count);
        if (got > 0) {
            (void)stage_.next(static_cast<double>(got));
        }
        return got;
    }

    /**
     * @brief Forwards a relative seek to the inner buffer without reporting.
     *
     * @param offset Offset to seek by.
     * @param dir    Direction of the offset.
     * @param which  Which sequence the seek applies to.
     * @return The inner buffer's answer.
     */
    pos_type seekoff(off_type offset, std::ios_base::seekdir dir, std::ios_base::openmode which) override
    {
        return inner_->pubseekoff(offset, dir, which);
    }

    /**
     * @brief Forwards an absolute seek to the inner buffer without reporting.
     *
     * @param position Position to seek to.
     * @param which    Which sequence the seek applies to.
     * @return The inner buffer's answer.
     */
    pos_type seekpos(pos_type position, std::ios_base::openmode which) override
    {
        return inner_->pubseekpos(position, which);
    }

  private:
    std::streambuf*              inner_; // The buffer the reader would read directly; borrowed.
    vn::progress::ProgressScope& stage_; // The parse stage the pulled bytes report into; borrowed.
};

/**
 * @brief Bridges OpenCASCADE's progress indicator to a Vine progress scope.
 *
 * @details
 * - `Show()` receives OCCT's position on [0, 1]; the stage adopts the delta since the last report as its next step,
 *   so a stage with local length 1.0 follows OCCT's scale directly.
 * - `UserBreak()` is what OCCT's progress scopes poll between work items; forwarding the stage's cancellation makes
 *   `TransferRoots` / `BRepTools::Read` stop on the caller's request instead of running to the end.
 * - `Show()` runs under OCCT's own indicator lock, so the stage sees one call at a time; `UserBreak()` may be polled
 *   concurrently and only reads the cancellation state.
 */
class OcctProgress final : public Message_ProgressIndicator {
  public:
    /**
     * @brief Creates the indicator that reports into @p stage.
     *
     * @param stage The scope the read's progress is reported into; borrowed, and must outlive the indicator.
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
 * @brief Parses a document with @p reader and translates its roots, splitting @p scope into parse and translation.
 *
 * @details
 * - The parse owns `kParseShare` of @p scope and is handed a stage whose local length is @p parse_length, so a reader
 *   that knows how many bytes it pulls can report them as it goes (`CountingStreamBuf`); a reader that reports
 *   nothing inside the call leaves the whole share to be reported when it returns.
 * - The translation owns the rest and follows OCCT's position through `OcctProgress`. A stop seen inside the
 *   translation returns an empty shape: a partial translation is not a solid to hand out.
 *
 * @param reader       The reader whose parsed document is translated.
 * @param scope        The load's reporting band.
 * @param parse_length Local length of the parse stage: bytes pulled, or 1.0 when the parse reports one step.
 * @param parse        Parses the document into @p reader and reports into the stage it is handed; returns true on
 *                     success.
 * @return The translated shape; empty when the parse or the translation produced none or the caller asked to stop.
 */
template <typename Parse>
TopoDS_Shape parseAndTranslate(XSControl_Reader& reader, vn::progress::ProgressScope& scope, double parse_length, Parse&& parse)
{
    if (scope.isCancelled()) {
        return {};
    }

    vn::progress::ProgressScope parse_stage(scope.next(kParseShare), {}, parse_length);
    const bool                  parsed = parse(parse_stage);
    parse_stage.complete(); // whatever the parse did not report while running reports when it returns
    if (!parsed || scope.isCancelled()) {
        return {};
    }

    vn::progress::ProgressScope translate_stage(scope.next(1.0 - kParseShare), {}, 1.0);
    OcctProgress                progress(translate_stage);
    reader.TransferRoots(progress.Start());
    if (translate_stage.isCancelled()) {
        return {}; // OCCT stopped on the break check; a partial shape is not an answer to hand out
    }
    return reader.OneShape();
}

/**
 * @brief Reads a STEP document from @p in and translates it.
 *
 * @details
 * - A known @p byte_length makes the bytes the scanner pulls through `CountingStreamBuf` the parse stage's scale, so
 *   the parse share reports while the document is scanned; 0 means unknown, and the share reports as one step.
 *
 * @param in          Stream holding the document.
 * @param name        Document name the reader reports in its diagnostics.
 * @param byte_length Document length in bytes; 0 when unknown.
 * @param scope       The load's reporting band.
 * @return The translated shape; empty when the parse or the translation failed or the caller asked to stop.
 */
TopoDS_Shape readStep(std::istream& in, const char* name, std::uint64_t byte_length, vn::progress::ProgressScope& scope)
{
    STEPControl_Reader reader;
    const double       parse_length = byte_length > 0U ? static_cast<double>(byte_length) : 1.0;
    return parseAndTranslate(reader, scope, parse_length, [&](vn::progress::ProgressScope& parse_stage) {
        if (byte_length == 0U) {
            return reader.ReadStream(name, in) == IFSelect_RetDone; // no length to scale the parse share by
        }
        CountingStreamBuf counted(in.rdbuf(), parse_stage);
        std::istream      stream(&counted);
        return reader.ReadStream(name, stream) == IFSelect_RetDone;
    });
}

/**
 * @brief Reads a BREP document through OCCT's own progress-aware reader.
 *
 * @details
 * - A BREP read has no separate translation phase: `BRepTools::Read` receives @p scope's range directly and reports
 *   its read through the progress indicator. A failed read leaves the shape null.
 *
 * @tparam Read Callable starting the read: `(TopoDS_Shape&, BRep_Builder&, const Message_ProgressRange&)`.
 *
 * @param scope The load's reporting band.
 * @param read  Starts the read into the shape, builder and progress range it is handed.
 * @return The shape; empty when the read failed or the caller asked to stop.
 */
template <typename Read>
TopoDS_Shape readBrep(vn::progress::ProgressScope& scope, Read&& read)
{
    if (scope.isCancelled()) {
        return {};
    }
    TopoDS_Shape shape;
    BRep_Builder builder;
    OcctProgress progress(scope);
    read(shape, builder, progress.Start());
    return shape;
}

/**
 * @brief Reads a solid from @p file_path with the reader @p format names.
 *
 * @details
 * - The path reaches OCCT as UTF-8 bytes (`utf8Path()`), never the ANSI `path::string()`, so a name outside the ANSI
 *   code page still opens.
 * - A STEP file is opened here and parsed through `readStep()` by the bytes scanned; an IGES file is read by the
 *   reader's own `ReadFile`, which reports no progress inside the parse; a BREP file reads through `BRepTools::Read`
 *   with OCCT's own progress range.
 *
 * @param file_path File to read.
 * @param format    Format to parse as; not BrepFormat::Unknown.
 * @param scope     The load's reporting band.
 * @return The shape; empty when the reader produced none or the caller asked to stop.
 */
TopoDS_Shape readShapeFromFile(const std::filesystem::path& file_path, BrepFormat format, vn::progress::ProgressScope& scope)
{
    const std::string utf8_path = utf8Path(file_path);
    switch (format) {
    case BrepFormat::Step: {
        std::ifstream file(file_path, std::ios::binary);
        if (!file) {
            return {}; // the file vanished or cannot be opened: the read produced no solid
        }
        std::error_code size_ec;
        const auto      size = std::filesystem::file_size(file_path, size_ec);
        return readStep(file, utf8_path.c_str(), size_ec ? 0U : static_cast<std::uint64_t>(size), scope);
    }
    case BrepFormat::Iges: {
        IGESControl_Reader reader;
        return parseAndTranslate(reader, scope, 1.0, [&](vn::progress::ProgressScope&) {
            return reader.ReadFile(utf8_path.c_str()) == IFSelect_RetDone;
        });
    }
    case BrepFormat::Brep:
        return readBrep(scope, [&](TopoDS_Shape& shape, BRep_Builder& builder, const Message_ProgressRange& progress) {
            BRepTools::Read(shape, utf8_path.c_str(), builder, progress);
        });
    case BrepFormat::Unknown: break;
    }
    return {};
}

/**
 * @brief Reads a solid from @p in with the reader @p format names.
 *
 * @details
 * - A STEP stream is parsed by `readStep()` with @p byte_length as the parse scale; a BREP stream reads through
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
TopoDS_Shape readShapeFromStream(std::istream& in, std::uint64_t byte_length, BrepFormat format, vn::progress::ProgressScope& scope)
{
    switch (format) {
    case BrepFormat::Step:
        return readStep(in, kStepStreamName, byte_length, scope);
    case BrepFormat::Iges: {
        IGESControl_Reader reader;
        // OCCT 8's IGES library has no stream read: ReadStream fails, so an IGES stream yields no shape.
        return parseAndTranslate(reader, scope, 1.0, [&](vn::progress::ProgressScope&) {
            return reader.ReadStream(kIgesStreamName, in) == IFSelect_RetDone;
        });
    }
    case BrepFormat::Brep:
        return readBrep(scope, [&](TopoDS_Shape& shape, BRep_Builder& builder, const Message_ProgressRange& progress) {
            BRepTools::Read(shape, in, builder, progress);
        });
    case BrepFormat::Unknown: break;
    }
    return {};
}

/**
 * @brief Answers the cached solid for @p fingerprint, or runs @p read_shape and stores the wrapped result.
 *
 * @details
 * - A cache hit answers the very object an earlier read answered; @p read_shape is not called and the consumed
 *   portion reports its end at once.
 * - A read the caller stopped answers `Cancelled` and stores nothing: a partial shape cached under the content's
 *   fingerprint would be handed out by every later load of the same bytes. A read that produced no shape answers
 *   `InvalidData`.
 *
 * @tparam Cache     The loader's content cache type.
 * @tparam ReadShape Callable taking the read's `ProgressScope&` and answering the `TopoDS_Shape` it read.
 *
 * @param cache       The loader's content cache.
 * @param fingerprint Content key the solid is looked up and stored under.
 * @param scope       The load's reporting band; also carries the caller's cancellation.
 * @param read_shape  The read that builds a solid on a cache miss.
 * @return The solid, or the failure class.
 */
template <typename Cache, typename ReadShape>
vn::io::Result<vn::sptr<vn::models::BrepShape>> readThroughCache(Cache& cache,
                                                                 const vn::crypto::ByteSequenceFingerprint& fingerprint,
                                                                 vn::progress::ProgressScope& scope,
                                                                 ReadShape&& read_shape)
{
    if (auto cached = cache.get(fingerprint); cached.ok()) {
        return *cached.value; // a cache hit reads nothing, so the consumed portion reports its end at once
    }
    if (scope.isCancelled()) {
        return vn::io::IoError::Cancelled;
    }

    TopoDS_Shape shape = read_shape(scope);
    if (scope.isCancelled()) {
        return vn::io::IoError::Cancelled; // a stopped read produced no whole shape, and caches nothing
    }
    if (shape.IsNull()) {
        return vn::io::IoError::InvalidData;
    }

    auto brep = vn::make_shared<vn::models::BrepShape>();
    brep->setShape(std::make_shared<const TopoDS_Shape>(std::move(shape)));
    (void)cache.set(fingerprint, brep, std::nullopt);
    return brep;
}

} // namespace

#endif // VN_BREPIO_HAS_OCCT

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

    vn::crypto::ByteSequenceFingerprint fingerprint;
    try {
        fingerprint = vn::crypto::ByteSequenceFingerprint(file_path);
    }
    catch (const std::exception&) {
        return vn::io::IoError::IoFailure; // a file this process may not read is not a solid either
    }

    return readThroughCache(cache_, fingerprint, scope, [&](vn::progress::ProgressScope& read_scope) {
        return readShapeFromFile(file_path, format, read_scope);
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
    if (format == BrepFormat::Unknown) {
        return vn::io::IoError::Unsupported; // a stream has no extension, so the caller must state the format
    }

    vn::progress::ProgressScope scope(std::move(portion), {}, 1.0);
    if (scope.isCancelled()) {
        return vn::io::IoError::Cancelled; // stopped before the stream is touched
    }

    std::string bytes;
    if (!drainStream(in, bytes, scope)) {
        return vn::io::IoError::IoFailure; // a stream that broke is not content to parse
    }
    if (scope.isCancelled()) {
        return vn::io::IoError::Cancelled; // the drain ended on the caller's stop, not on the end of the stream
    }
    if (bytes.empty()) {
        return vn::io::IoError::InvalidData;
    }

    // The same content loaded through either entry hashes to the same fingerprint, so it is parsed once.
    const vn::crypto::ByteSequenceFingerprint fingerprint(std::as_bytes(std::span<const char>(bytes.data(), bytes.size())));
    return readThroughCache(cache_, fingerprint, scope, [&](vn::progress::ProgressScope& read_scope) {
        const std::uint64_t byte_length = static_cast<std::uint64_t>(bytes.size());
        std::istringstream  image(std::move(bytes), std::ios::binary);
        return readShapeFromStream(image, byte_length, format, read_scope);
    });
#endif
}

VN_BREPIO_NS_END
