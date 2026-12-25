#include <vine/brepio/BrepLoader.hpp>

#include <array>
#include <span>
#include <string>
#include <utility>

#include <vine/progress/ProgressScope.hpp>

#include "BrepFormatTable.hpp"

#if defined(VN_BREPIO_HAS_OCCT)
#    include <sstream>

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
 * - OCCT's control readers take no progress range for reading and report progress only inside `TransferRoots`, so the
 *   parse is a stated share reported as one step when it returns, not a measurement. On a 112 MB assembly the parse
 *   took 7.7 s against 48.3 s of translation, which is why the parse owns the smaller part.
 */
constexpr double kParseShare = 0.15;

/**
 * @brief Bridges OpenCASCADE's progress indicator to a Vine progress stage.
 *
 * @details
 * - OCCT reports its position on [0, 1] through Show(); the stage adopts the delta since the last report as its next
 *   step, so a stage whose local length is 1.0 follows OCCT's scale directly.
 * - UserBreak() is what OCCT's progress scopes poll between work items; forwarding the stage's cancellation makes
 *   `TransferRoots` stop on the caller's request instead of running to the end.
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
 * @brief Reports the parse step and the translation of a reader on @p scope and returns the translated shape.
 *
 * @details
 * - The parse owns `kParseShare` and is reported as one step when the read returned: OCCT's control readers take no
 *   progress range for reading. The translation takes the rest and follows OCCT's own progress through
 *   `OcctProgress`, whose break check forwards the stage's cancellation.
 * - A null shape means the read or the translation produced none, or the caller stopped it; the caller tells the two
 *   apart by asking @p scope whether it was cancelled.
 *
 * @param reader The reader that parses the model; its already-loaded model is translated.
 * @param read   Reads into @p reader and returns the OCCT read status.
 * @param scope  The load's stage the parse and the translation report into.
 * @return The translated shape; null when the read failed, the shape is empty or the caller asked to stop.
 */
template <typename ReadFunction>
TopoDS_Shape parseAndTransfer(XSControl_Reader& reader, ReadFunction&& read, vn::progress::ProgressScope& scope)
{
    if (scope.isCancelled() || read() != IFSelect_RetDone) {
        return {};
    }
    (void)scope.next(kParseShare); // one step for the parse: OCCT's reader reports no progress inside it
    if (scope.isCancelled()) {
        return {};
    }

    vn::progress::ProgressScope transfer_stage(scope.next(1.0 - kParseShare), {}, 1.0);
    OcctProgress                 progress(transfer_stage);
    reader.TransferRoots(progress.Start());
    if (transfer_stage.isCancelled()) {
        return {}; // OCCT stopped on the break check; a partial shape is not an answer to hand out
    }
    return reader.OneShape();
}

/**
 * @brief Reads a solid from a file with the reader the format names.
 *
 * @param file_path The file to read, as UTF-8 bytes.
 * @param format    The format to parse as.
 * @param scope     The load's stage the parse and the translation report into.
 * @return The shape; null when the reader could not produce one or the caller asked to stop.
 */
TopoDS_Shape readFile(const std::string& file_path, BrepFormat format, vn::progress::ProgressScope& scope)
{
    switch (format) {
    case BrepFormat::Step: {
        STEPControl_Reader reader;
        return parseAndTransfer(reader, [&] { return reader.ReadFile(file_path.c_str()); }, scope);
    }
    case BrepFormat::Iges: {
        IGESControl_Reader reader;
        return parseAndTransfer(reader, [&] { return reader.ReadFile(file_path.c_str()); }, scope);
    }
    case BrepFormat::Brep: {
        TopoDS_Shape shape;
        BRep_Builder builder;
        BRepTools::Read(shape, file_path.c_str(), builder); // void since OCCT 8; a failure leaves the shape null
        return shape;
    }
    case BrepFormat::Unknown: break;
    }
    return {};
}

/**
 * @brief Reads a solid from a stream with the reader the format names.
 *
 * @param in     The stream holding the file.
 * @param format The format to parse as.
 * @param scope  The load's stage the parse and the translation report into.
 * @return The shape; null when the reader could not produce one or the caller asked to stop.
 */
TopoDS_Shape readStream(std::istream& in, BrepFormat format, vn::progress::ProgressScope& scope)
{
    switch (format) {
    case BrepFormat::Step: {
        STEPControl_Reader reader;
        return parseAndTransfer(reader, [&] { return reader.ReadStream("model.step", in); }, scope);
    }
    case BrepFormat::Iges: {
        IGESControl_Reader reader;
        return parseAndTransfer(reader, [&] { return reader.ReadStream("model.igs", in); }, scope);
    }
    case BrepFormat::Brep: {
        TopoDS_Shape shape;
        BRep_Builder builder;
        BRepTools::Read(shape, in, builder); // void since OCCT 8; a failed read leaves the shape null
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

    // The readers take a path; the fingerprint pass above already paid for reading the bytes.
    TopoDS_Shape shape = readFile(readerPath(file_path), format, scope);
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
    TopoDS_Shape       shape = readStream(image, format, scope);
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
