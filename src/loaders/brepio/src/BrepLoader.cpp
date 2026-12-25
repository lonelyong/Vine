#include <vine/brepio/BrepLoader.hpp>

#include <array>
#include <cstdint>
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
#    include <STEPControl_Reader.hxx>
#    include <TopoDS_Shape.hxx>
#    include <XSControl_Reader.hxx>
#endif

VN_BREPIO_NS_BEGIN

namespace
{

/**
 * @brief Whether this build links the OpenCASCADE backend.
 *
 * One switch decides the whole module's capability: without a backend there is nothing to parse or write, so
 * supportedExtensions() stays empty and every load answers IoError::Unsupported. formatFromPath() keeps naming the
 * formats, because the format is a fact and the ability to read it is not.
 */
#if defined(VN_BREPIO_HAS_OCCT)
constexpr bool kBackendAvailable = true;
#else
constexpr bool kBackendAvailable = false;
#endif

} // namespace

#if defined(VN_BREPIO_HAS_OCCT)

namespace
{

/**
 * @brief Reads a whole stream into a string, so the bytes can be fingerprinted and parsed.
 *
 * @param in    The stream to read; a failing stream ends the read.
 * @param out   Receives the bytes read so far, appended to what is already there.
 * @param scope The stage whose cancellation ends the drain between 64 KiB chunks.
 * @return true when the stream reached its end or the caller asked to stop, false when it broke.
 */
bool drain(std::istream& in, std::string& out, const vn::progress::ProgressScope& scope)
{
    std::array<char, 64U * 1024U> chunk{};
    while (!scope.isCancelled()) {
        in.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        const std::streamsize got = in.gcount();
        if (got > 0) {
            out.append(chunk.data(), static_cast<std::size_t>(got));
        }
        if (got < static_cast<std::streamsize>(chunk.size())) {
            break;
        }
    }
    return !in.bad();
}

/**
 * @brief The path bytes the OpenCASCADE readers expect: UTF-8.
 *
 * @details
 * - The readers decode a `const char*` path as UTF-8 on Windows (`OSD_OpenStream` builds the UTF-16 path from it), so
 *   the platform's ANSI narrow encoding (`std::filesystem::path::string()`) turns a name outside that code page into
 *   a path the reader cannot find. `MeshLoader` hands Assimp `u8string()` for the same reason.
 *
 * @param file_path The path to spell; borrowed.
 * @return The UTF-8 bytes, NUL-terminated for the readers' `const char*` parameter.
 */
std::string readerPath(const std::filesystem::path& file_path)
{
    const std::u8string utf8 = file_path.u8string();
    return std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
}

/**
 * @brief Share of a B-rep load's scale the OCCT parse owns before the translation takes the rest.
 *
 * @details
 * - The parse's share is filled by the bytes the reader pulls from the stream it is handed (`CountingStreamBuf`): a
 *   STEP file's parse follows the scanner's block reads, so the share advances with the file while the parse runs.
 *   IGES has no stream read in OCCT 8's work library, so its parse reports the share as one step when it returns.
 * - On a 112 MB assembly the parse took 7.7 s against 48.3 s of translation, which is why the parse owns the smaller
 *   part.
 */
constexpr double kParseShare = 0.15;

/**
 * @brief Wraps another stream buffer so every byte pulled through it advances @p stage.
 *
 * @details
 * - OCCT's STEP reader parses through the `std::istream` it is handed: its scanner pulls the document block by
 *   block while it parses, so counting the bytes handed out reports the parse while it runs instead of in one step
 *   after it returns. A block read reports its length at once; a byte pulled one at a time reports 1.
 * - Nothing is buffered here: the wrapper holds no get area, so `sgetc()` peeks the inner buffer's current byte and
 *   `sbumpc()` consumes it through `uflow()`. `seekoff()` / `seekpos()` forward to the inner buffer and report
 *   nothing, because a seek consumes no content.
 */
class CountingStreamBuf final : public std::streambuf {
  public:
    /**
     * @brief Creates the wrapper that reports the pulled bytes into @p stage.
     *
     * @param inner The buffer the reader pulls from; borrowed, and must outlive the wrapper.
     * @param stage The parse's stage the pulled bytes report into; borrowed, and must outlive the wrapper.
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
     * @brief Moves @p count bytes out of the inner buffer and reports the count the inner buffer moved.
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
 * @brief Bridges OpenCASCADE's progress indicator to a Vine progress stage.
 *
 * @details
 * - OCCT reports its position on [0, 1] through Show(); the stage adopts the delta since the last report as its next
 *   step, so a stage whose local length is 1.0 follows OCCT's scale directly.
 * - UserBreak() is what OCCT's progress scopes poll between work items; forwarding the stage's cancellation makes
 *   `TransferRoots` / `BRepTools::Read` stop on the caller's request instead of running to the end.
 * - Show() runs under the OCCT indicator's own mutex, so the stage sees one call at a time; UserBreak() may be
 *   polled concurrently and reads only the indicator's stop state.
 */
class OcctProgress final : public Message_ProgressIndicator {
  public:
    /**
     * @brief Creates the indicator that reports into @p stage.
     *
     * @param stage The stage the translation's progress is reported into; borrowed, and must outlive the indicator.
     */
    explicit OcctProgress(vn::progress::ProgressScope& stage) noexcept
      : stage_(stage)
    {}

  protected:
    /**
     * @brief Reports OCCT's current position as the next step of the stage.
     *
     * @param theScope The OCCT scope that advanced; ignored, the indicator's own position is the reported value.
     * @param isForce  Whether OCCT forces an update; ignored, every new position is worth reporting.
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
    vn::progress::ProgressScope& stage_;           ///< Borrowed stage the translation reports into.
    double                       reported_{ 0.0 }; ///< Last OCCT position already reported to the stage.
};

/**
 * @brief Translates every root of @p reader over the rest of @p scope and answers the shape.
 *
 * @details
 * - The translation owns `1 - kParseShare` of @p scope and follows OCCT's own progress through `OcctProgress`,
 *   whose break check forwards the stage's cancellation.
 * - A null result means the translation produced no shape or the caller asked to stop; the caller tells the two
 *   apart by asking @p scope whether it was cancelled.
 *
 * @param reader The reader whose loaded model is translated.
 * @param scope  The load's stage the parse and the translation report into.
 * @return The translated shape; null when the translation produced none or the caller asked to stop.
 */
TopoDS_Shape transferRoots(XSControl_Reader& reader, vn::progress::ProgressScope& scope)
{
    vn::progress::ProgressScope transfer_stage(scope.next(1.0 - kParseShare), {}, 1.0);
    OcctProgress                progress(transfer_stage);
    reader.TransferRoots(progress.Start());
    if (transfer_stage.isCancelled()) {
        return {}; // OCCT stopped on the break check; a partial shape is not an answer to hand out
    }
    return reader.OneShape();
}

/**
 * @brief Parses @p in with @p reader over a byte-counted parse stage, then translates the roots.
 *
 * @details
 * - The parse owns `kParseShare` of @p scope and reports the bytes @p reader pulls out of @p in through
 *   `CountingStreamBuf`, so the share advances with the document while it is parsed. A @p byte_length of 0 means the
 *   length is unknown: the parse then reports its share as one step when it returns.
 * - The translation takes the rest of @p scope through transferRoots().
 * - A null shape means the read or the translation produced none, or the caller stopped it; the caller tells the two
 *   apart by asking @p scope whether it was cancelled.
 *
 * @param reader      The reader that parses the document.
 * @param name        The document name the reader reports in its diagnostics.
 * @param in          The stream to parse; borrowed, and its buffer is wrapped for the parse's duration.
 * @param byte_length The document's length in bytes; 0 when unknown.
 * @param scope       The load's stage the parse and the translation report into.
 * @return The translated shape; null when the read failed, the shape is empty or the caller asked to stop.
 */
TopoDS_Shape parseStreamAndTransfer(XSControl_Reader& reader, const char* name, std::istream& in,
                                    std::uint64_t byte_length, vn::progress::ProgressScope& scope)
{
    if (scope.isCancelled()) {
        return {};
    }

    IFSelect_ReturnStatus status = IFSelect_RetFail;
    {
        vn::progress::ProgressScope parse_stage(scope.next(kParseShare), {},
                                                byte_length > 0U ? static_cast<double>(byte_length) : 1.0);
        if (byte_length > 0U) {
            CountingStreamBuf counted(in.rdbuf(), parse_stage);
            std::istream      stream(&counted);
            status = reader.ReadStream(name, stream);
        }
        else {
            status = reader.ReadStream(name, in);
        }
    }
    if (status != IFSelect_RetDone || scope.isCancelled()) {
        return {};
    }
    return transferRoots(reader, scope);
}

/**
 * @brief Parses a document by path with @p reader and translates its roots.
 *
 * @details
 * - The reader opens the file itself and reports no progress inside the parse, so the parse owns `kParseShare` of
 *   @p scope as one step reported when it returns - the path OCCT 8's IGES work library allows.
 * - The translation takes the rest of @p scope through transferRoots().
 * - A null shape means the read or the translation produced none, or the caller stopped it; the caller tells the two
 *   apart by asking @p scope whether it was cancelled.
 *
 * @param reader The reader that parses the document.
 * @param read   Reads the document into @p reader and returns the OCCT read status.
 * @param scope  The load's stage the parse and the translation report into.
 * @return The translated shape; null when the read failed, the shape is empty or the caller asked to stop.
 */
template <typename ReadFunction>
TopoDS_Shape parseAndTransfer(XSControl_Reader& reader, ReadFunction&& read, vn::progress::ProgressScope& scope)
{
    if (scope.isCancelled() || read() != IFSelect_RetDone) {
        return {};
    }
    (void)scope.next(kParseShare); // one step for the parse: the reader reports no progress inside it
    if (scope.isCancelled()) {
        return {};
    }
    return transferRoots(reader, scope);
}

/**
 * @brief Reads a solid from a file with the reader the format names.
 *
 * @details
 * - A STEP file is opened here and parsed through `ReadStream` with `CountingStreamBuf` over its buffer, so the
 *   parse reports its share as bytes are pulled; IGES reads through the reader's own `ReadFile`; a BREP file reads
 *   through `BRepTools::Read` with OCCT's own progress range.
 * - The path is handed to OCCT as UTF-8 bytes (`readerPath()`), never the ANSI `path::string()`, so a path outside
 *   the ANSI code page still opens; the STEP stream is opened from the `std::filesystem::path` itself.
 *
 * @param file_path The file to read.
 * @param format    The format to parse as.
 * @param scope     The load's stage the parse and the translation report into.
 * @return The shape; null when the reader could not produce one or the caller asked to stop.
 */
TopoDS_Shape readFile(const std::filesystem::path& file_path, BrepFormat format, vn::progress::ProgressScope& scope)
{
    const std::string path = readerPath(file_path);
    switch (format) {
    case BrepFormat::Step: {
        std::ifstream file(file_path, std::ios::binary);
        if (!file) {
            return {}; // the file vanished or cannot be opened: the read produced no solid
        }
        std::error_code size_ec;
        const auto      size = std::filesystem::file_size(file_path, size_ec);
        STEPControl_Reader reader;
        return parseStreamAndTransfer(reader, path.c_str(), file,
                                      size_ec ? 0U : static_cast<std::uint64_t>(size), scope);
    }
    case BrepFormat::Iges: {
        IGESControl_Reader reader;
        return parseAndTransfer(reader, [&] { return reader.ReadFile(path.c_str()); }, scope);
    }
    case BrepFormat::Brep: {
        if (scope.isCancelled()) {
            return {};
        }
        TopoDS_Shape shape;
        BRep_Builder builder;
        OcctProgress progress(scope);
        BRepTools::Read(shape, path.c_str(), builder, progress.Start()); // a failure leaves the shape null
        return shape;
    }
    case BrepFormat::Unknown: break;
    }
    return {};
}

/**
 * @brief Reads a solid from a stream with the reader the format names.
 *
 * @details
 * - A STEP stream is parsed through `ReadStream` with `CountingStreamBuf` over its buffer and @p byte_length as the
 *   parse's scale, so the parse reports its share as bytes are pulled; IGES and BREP read through the reader's own
 *   stream entry (BREP with OCCT's progress range).
 *
 * @param in          The stream holding the file.
 * @param byte_length The stream's content length in bytes; 0 when unknown.
 * @param format      The format to parse as.
 * @param scope       The load's stage the parse and the translation report into.
 * @return The shape; null when the reader could not produce one or the caller asked to stop.
 */
TopoDS_Shape readStream(std::istream& in, std::uint64_t byte_length, BrepFormat format, vn::progress::ProgressScope& scope)
{
    switch (format) {
    case BrepFormat::Step: {
        STEPControl_Reader reader;
        return parseStreamAndTransfer(reader, "model.step", in, byte_length, scope);
    }
    case BrepFormat::Iges: {
        IGESControl_Reader reader;
        return parseAndTransfer(reader, [&] { return reader.ReadStream("model.igs", in); }, scope);
    }
    case BrepFormat::Brep: {
        if (scope.isCancelled()) {
            return {};
        }
        TopoDS_Shape shape;
        BRep_Builder builder;
        OcctProgress progress(scope);
        BRepTools::Read(shape, in, builder, progress.Start()); // a failed read leaves the shape null
        return shape;
    }
    case BrepFormat::Unknown: break;
    }
    return {};
}

/**
 * @brief Wraps a shape the reader produced into the geometry handle the API hands out.
 *
 * @param shape The shape; ownership moves into the returned solid.
 * @return The solid, or InvalidData when the reader produced nothing.
 */
vn::io::Result<vn::sptr<vn::models::BrepShape>> wrap(TopoDS_Shape shape)
{
    if (shape.IsNull()) {
        return vn::io::IoError::InvalidData;
    }
    auto brep = vn::make_shared<vn::models::BrepShape>();
    brep->setShape(std::make_shared<const TopoDS_Shape>(std::move(shape)));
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
        if (!kBackendAvailable) {
            return parsed; // no reader: offering a file this loader would refuse is worse than offering none
        }
        for (const BrepFormat format : detail::allFormats()) {
            for (const char* const extension : detail::extensionsOf(format)) {
                parsed.insert(String::fromUtf8(std::string(extension)));
            }
        }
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
    const BrepFormat format = formatFromPath(file_path);
    if (format == BrepFormat::Unknown) {
        return vn::io::IoError::Unsupported; // names no format this module handles
    }

#if !defined(VN_BREPIO_HAS_OCCT)
    // No reader is linked into this build, so the answer does not depend on the path: it is the same for a file that
    // exists and one that does not, and it is stated before the file is touched (or its bytes fingerprinted).
    return vn::io::IoError::Unsupported;
#endif

    std::error_code ec;
    if (file_path.empty() || !std::filesystem::is_regular_file(file_path, ec) || ec) {
        return vn::io::IoError::NotFound;
    }
    if (portion.isCancelled()) {
        return vn::io::IoError::Cancelled; // stopped before the file is touched
    }

    vn::crypto::ByteSequenceFingerprint fingerprint;
    try {
        fingerprint = vn::crypto::ByteSequenceFingerprint(file_path);
    }
    catch (const std::exception&) {
        return vn::io::IoError::IoFailure; // a file this process may not read is not a solid either
    }

    if (auto cached = cache_.get(fingerprint); cached.ok()) {
        return *cached.value; // a cache hit reads nothing, so the consumed portion reports its end at once
    }

#if defined(VN_BREPIO_HAS_OCCT)
    vn::progress::ProgressScope scope(std::move(portion), {}, 1.0);
    if (scope.isCancelled()) {
        return vn::io::IoError::Cancelled;
    }

    TopoDS_Shape shape = readFile(file_path, format, scope);
    if (scope.isCancelled()) {
        return vn::io::IoError::Cancelled; // a stopped read produced no whole shape and caches nothing
    }
    auto loaded = wrap(std::move(shape));
    if (!loaded) {
        return loaded;
    }
    (void)cache_.set(fingerprint, *loaded, std::nullopt);
    return loaded;
#endif
}

vn::io::Result<vn::sptr<vn::models::BrepShape>> BrepLoader::load(std::istream& in, BrepFormat format,
                                                                  vn::progress::ProgressRange portion)
{
    if (format == BrepFormat::Unknown) {
        return vn::io::IoError::Unsupported; // a stream has no extension, so the caller must state the format
    }

#if defined(VN_BREPIO_HAS_OCCT)
    if (portion.isCancelled()) {
        return vn::io::IoError::Cancelled; // stopped before the stream is touched
    }
    vn::progress::ProgressScope scope(std::move(portion), {}, 1.0);

    std::string bytes;
    if (!drain(in, bytes, scope)) {
        return vn::io::IoError::IoFailure; // a stream that broke is not content to parse
    }
    if (scope.isCancelled()) {
        return vn::io::IoError::Cancelled; // the drain ended on the caller's stop, not on the end of the stream
    }
    if (bytes.empty()) {
        return vn::io::IoError::InvalidData;
    }

    // The same content loaded through either entry hashes to the same fingerprint, so it is parsed once.
    const vn::crypto::ByteSequenceFingerprint fingerprint(std::span<const std::byte>(reinterpret_cast<const std::byte*>(bytes.data()), bytes.size()));
    if (auto cached = cache_.get(fingerprint); cached.ok()) {
        return *cached.value; // a cache hit reads nothing, so the consumed portion reports its end at once
    }

    std::istringstream image(bytes, std::ios::binary);
    TopoDS_Shape       shape = readStream(image, static_cast<std::uint64_t>(bytes.size()), format, scope);
    if (scope.isCancelled()) {
        return vn::io::IoError::Cancelled; // a stopped read produced no whole shape and caches nothing
    }
    auto loaded = wrap(std::move(shape));
    if (!loaded) {
        return loaded;
    }
    (void)cache_.set(fingerprint, *loaded, std::nullopt);
    return loaded;
#else
    static_cast<void>(in);
    static_cast<void>(portion);
    return vn::io::IoError::Unsupported; // no reader is linked into this build
#endif
}

VN_BREPIO_NS_END
