#include <vine/brepio/BrepLoader.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <exception>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <vine/progress/ProgressScope.hpp>

#include "BrepFormatTable.hpp"

#if defined(VN_BREPIO_HAS_OCCT)
#    include <fstream>
#    include <sstream>
#    include <streambuf>

#    include <BRepTools.hxx>
#    include <BRep_Builder.hxx>
#    include <DESTEP_Parameters.hxx>
#    include <IFSelect_ReturnStatus.hxx>
#    include <IGESCAFControl_Reader.hxx>
#    include <IGESControl_Reader.hxx>
#    include <Message_ProgressIndicator.hxx>
#    include <Message_ProgressRange.hxx>
#    include <NCollection_Sequence.hxx>
#    include <Resource_FormatType.hxx>
#    include <STEPCAFControl_Reader.hxx>
#    include <STEPControl_Reader.hxx>
#    include <TCollection_AsciiString.hxx>
#    include <TCollection_ExtendedString.hxx>
#    include <TDF_Label.hxx>
#    include <TDF_Tool.hxx>
#    include <TDocStd_Document.hxx>
#    include <TDataStd_Name.hxx>
#    include <TopAbs_ShapeEnum.hxx>
#    include <TopExp_Explorer.hxx>
#    include <TopLoc_Location.hxx>
#    include <TopoDS.hxx>
#    include <TopoDS_Iterator.hxx>
#    include <TopoDS_Shape.hxx>
#    include <XCAFApp_Application.hxx>
#    include <XCAFDoc_DocumentTool.hxx>
#    include <XCAFDoc_ShapeTool.hxx>
#    include <XSControl_Reader.hxx>
#    include <gp_Trsf.hxx>
#endif

VN_BREPIO_NS_BEGIN

#if defined(VN_BREPIO_HAS_OCCT)

namespace
{

/**
 * @brief Share of a read's scale the parse owns; the translation takes the rest.
 *
 * @details
 * - When the document length is known, a STEP parse fills this share by the bytes its scanner pulls through
 *   `CountingStreamBuf`, so it reports while it runs; a STEP parse of unknown length and an IGES parse report the
 *   share as one step when the read returns. On a 112 MB assembly the parse took 7.7 s against 48.3 s of
 *   translation, which is why the parse owns the smaller part.
 */
constexpr double kParseShare = 0.15;

/// Bytes one stream read moves before it re-checks the caller's cancellation and reports progress.
constexpr std::size_t kStreamChunk = 64U * 1024U;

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
    std::array<char, kStreamChunk> chunk{};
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
 * @brief Streambuf wrapper that makes the STEP parse cancellable and optionally reports the bytes a reader pulls.
 *
 * @details
 * - OCCT's STEP reader parses through the `std::istream` it is handed: its scanner pulls the document block by block,
 *   so counting the bytes passed out reports the parse while it runs instead of in one step after it returns. The
 *   wrapper is installed for every STEP parse; when the document length is known, the bytes are the parse stage's
 *   scale, and when it is unknown the share still reports as one step when the parse returns.
 * - The same reads are the parse's cancellation boundary: OCCT's `ReadStream` takes no progress range and never polls
 *   `UserBreak()`, so when the stage is cancelled the wrapper ends the stream at the next read instead of letting the
 *   scanner consume the rest of the file; the reader then fails and the loader answers `Cancelled`.
 * - Nothing is buffered here: the wrapper holds no get area, so `sgetc()` peeks the inner buffer's current byte and
 *   `sbumpc()` consumes it through `uflow()`. Block reads move at most `kStreamChunk` bytes per cancellation check.
 *   Seeks forward to the inner buffer; a seek consumes no content.
 */
class CountingStreamBuf final : public std::streambuf {
  public:
    /**
     * @brief Creates the wrapper that checks cancellation and optionally reports the bytes pulled from @p inner.
     *
     * @param inner           The buffer the reader pulls from; borrowed, and must outlive the wrapper.
     * @param stage           The parse stage that carries cancellation and receives progress; borrowed, and must
     *                        outlive the wrapper.
     * @param report_progress Whether pulled bytes advance @p stage's scale (true when the length is known).
     */
    CountingStreamBuf(std::streambuf* inner, vn::progress::ProgressScope& stage, bool report_progress) noexcept
      : inner_(inner)
      , stage_(stage)
      , report_progress_(report_progress)
    {}

  protected:
    /**
     * @brief Peeks the inner buffer's current byte without consuming it.
     *
     * @return The byte, or traits_type::eof() when the inner stream ended or the stage was cancelled.
     */
    int_type underflow() override
    {
        if (stage_.isCancelled()) {
            return traits_type::eof();
        }
        return inner_->sgetc();
    }

    /**
     * @brief Consumes one byte from the inner buffer and reports it when progress is scaled.
     *
     * @return The byte, or traits_type::eof() when the inner stream ended or the stage was cancelled.
     */
    int_type uflow() override
    {
        if (stage_.isCancelled()) {
            return traits_type::eof();
        }
        const int_type value = inner_->sbumpc();
        if (value != traits_type::eof() && report_progress_) {
            (void)stage_.next(1.0);
        }
        return value;
    }

    /**
     * @brief Moves up to @p count bytes out of the inner buffer, checking cancellation between pieces.
     *
     * @details
     * - Reads move in `kStreamChunk` pieces, checking cancellation between them, so a large parser read cannot hide
     *   a stop request for longer than one piece.
     *
     * @param out   Destination buffer; receives the bytes moved.
     * @param count Bytes asked for.
     * @return Bytes actually moved; fewer than @p count when the stream ended or the stage was cancelled.
     */
    std::streamsize xsgetn(char_type* out, std::streamsize count) override
    {
        std::streamsize total = 0;
        while (total < count) {
            if (stage_.isCancelled()) {
                break;
            }
            const std::streamsize piece = std::min<std::streamsize>(
              count - total, static_cast<std::streamsize>(kStreamChunk));
            const std::streamsize got = inner_->sgetn(out + total, piece);
            if (got <= 0) {
                break;
            }
            total += got;
            if (report_progress_) {
                (void)stage_.next(static_cast<double>(got));
            }
        }
        return total;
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
    std::streambuf*              inner_;           // The buffer the reader would read directly; borrowed.
    vn::progress::ProgressScope& stage_;           // The parse stage that carries cancellation and progress; borrowed.
    bool                         report_progress_; // Whether pulled bytes advance the parse stage's scale.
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
 * - Every parse goes through `CountingStreamBuf`, so cancellation ends the scan at the next read whatever the known
 *   length. A known @p byte_length makes the pulled bytes the parse stage's scale, so the share reports while the
 *   document is scanned; 0 means unknown, and the share still reports as one step when the parse returns.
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
    const bool         report_progress = byte_length > 0U;
    const double       parse_length    = report_progress ? static_cast<double>(byte_length) : 1.0;
    return parseAndTranslate(reader, scope, parse_length, [&](vn::progress::ProgressScope& parse_stage) {
        CountingStreamBuf counted(in.rdbuf(), parse_stage, report_progress);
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
 * @brief Converts an OpenCASCADE location into a column-vector 4x4 matrix.
 *
 * @param location Location to convert; borrowed.
 * @return The transform in the models/brep matrix convention.
 */
vn::math::Mat4d matrixFromLocation(const TopLoc_Location& location)
{
    const gp_Trsf transformation = location.Transformation();
    vn::math::Mat4d matrix;
    for (int row = 1; row <= 3; ++row) {
        for (int column = 1; column <= 4; ++column) {
            matrix.element(static_cast<std::size_t>(row - 1), static_cast<std::size_t>(column - 1)) =
              transformation.Value(row, column);
        }
    }
    return matrix;
}

/**
 * @brief Reads a label's UTF-8 name from its XCAF `TDataStd_Name` attribute.
 *
 * @param label Label to read; borrowed.
 * @return The name, or an empty string when the label carries none.
 */
vn::String nameOfLabel(const TDF_Label& label)
{
    occ::handle<TDataStd_Name> attribute;
    if (!label.FindAttribute(TDataStd_Name::GetID(), attribute) || attribute.IsNull()) {
        return {};
    }
    const TCollection_ExtendedString& text = attribute->Get();
    const int                         length = text.Length();
    if (length <= 0) {
        return {};
    }
    return vn::String::fromUtf16(text.ToExtString(), static_cast<std::size_t>(length));
}

/**
 * @brief Returns a stable string key for one TDF label inside one document.
 *
 * @param label Label to key; borrowed.
 * @return The label entry as UTF-8/ASCII bytes.
 */
std::string labelKey(const TDF_Label& label)
{
    TCollection_AsciiString entry;
    TDF_Tool::Entry(label, entry);
    return std::string(entry.ToCString());
}

/**
 * @brief Reports whether a shape carries at least one face or edge.
 *
 * @param shape Shape to inspect; borrowed.
 * @return true when the shape has drawable/topological elements.
 */
bool hasElements(const TopoDS_Shape& shape)
{
    for (TopExp_Explorer faces(shape, TopAbs_FACE); faces.More(); faces.Next()) {
        return true;
    }
    for (TopExp_Explorer edges(shape, TopAbs_EDGE); edges.More(); edges.Next()) {
        return true;
    }
    return false;
}

/**
 * @brief Splits a shape container into body shapes at its solid/shell boundaries.
 *
 * @details
 * - A compound or compsolid is a container, not a body; its top-level solids/shells become bodies under one part
 *   definition. A non-container shape with faces/edges stays one body. Locations on children are preserved.
 *
 * @param shape Shape to split; borrowed.
 * @param out   Receives body shapes in traversal order.
 */
void collectBodyShapes(const TopoDS_Shape& shape, std::vector<TopoDS_Shape>& out)
{
    if (shape.IsNull()) {
        return;
    }
    const TopAbs_ShapeEnum type = shape.ShapeType();
    if (type == TopAbs_COMPOUND || type == TopAbs_COMPSOLID) {
        const std::size_t before = out.size();
        for (TopoDS_Iterator it(shape, false, true); it.More(); it.Next()) {
            collectBodyShapes(it.Value(), out);
        }
        if (out.size() == before && hasElements(shape)) {
            out.push_back(shape);
        }
        return;
    }
    if (type == TopAbs_SOLID || type == TopAbs_SHELL || hasElements(shape)) {
        out.push_back(shape);
    }
}

/**
 * @brief Wraps one backend body shape as an indexed immutable body revision.
 *
 * @param id    Stable body definition id assigned by the source builder.
 * @param shape Body shape to index; borrowed into a copied shared handle.
 * @return The body revision, or null when the shape has no elements or the backend is absent.
 */
vn::sptr<const vn::brep::Body> bodyFromShape(vn::brep::BodyId id, const TopoDS_Shape& shape)
{
    if (shape.IsNull()) {
        return {};
    }
    auto brep_shape = vn::make_shared<vn::models::BrepShape>();
    brep_shape->setShape(std::make_shared<const TopoDS_Shape>(shape));
    return vn::brep::makeBody(id, vn::sptr<const vn::models::BrepShape>(brep_shape));
}

/**
 * @brief Builds a synthetic one-part assembly around a shape with no XCAF product structure.
 *
 * @param shape Shape to wrap; borrowed.
 * @return An assembly with a synthetic root assembly definition, one part occurrence and one shared part definition.
 */
vn::sptr<const vn::brep::Assembly> assemblyFromShape(const TopoDS_Shape& shape)
{
    std::vector<TopoDS_Shape> body_shapes;
    collectBodyShapes(shape, body_shapes);
    std::vector<vn::sptr<const vn::brep::Body>> bodies;
    vn::brep::BodyId next_body(1u);
    for (const TopoDS_Shape& body_shape : body_shapes) {
        if (auto body = bodyFromShape(next_body, body_shape); body != nullptr) {
            bodies.push_back(std::move(body));
            next_body = vn::brep::BodyId(next_body.value() + 1u);
        }
    }
    if (bodies.empty()) {
        return {};
    }

    const vn::brep::PartId                    part_id(1u);
    const vn::brep::AssemblyId                root_id(1u);
    const auto                                part =
      vn::make_shared<vn::brep::Part>(part_id, vn::String(), std::move(bodies));
    vn::brep::Occurrence                      instance;
    instance.id     = vn::brep::OccurrenceId(1u);
    instance.target = part_id;
    const auto root = vn::make_shared<vn::brep::AssemblyDefinition>(
      root_id, vn::String(), std::vector<vn::brep::Occurrence>{ std::move(instance) });
    std::vector<vn::sptr<const vn::brep::Part>>              parts{ part };
    std::vector<vn::sptr<const vn::brep::AssemblyDefinition>> definitions{ root };
    return vn::make_shared<vn::brep::Assembly>(root_id, std::move(definitions), std::move(parts));
}

/**
 * @brief Converts one XCAF document's product-label graph into an immutable B-rep assembly source.
 *
 * @details
 * - Free shape/assembly labels become free products under an assembly snapshot root: a single free assembly label
 *   can be the root definition directly, while multiple free products or a single free part shape share a synthetic
 *   root definition. An assembly label maps to one shared `AssemblyDefinition` whose occurrences reference either a
 *   shared `Part` or another shared `AssemblyDefinition` by stable id. Repeated references therefore reuse the same
 *   definition without expanding its contents; occurrence paths distinguish each placement. Cycles in the label
 *   graph are refused. Names are read from `TDataStd_Name`, falling back from an unnamed component to the referred
 *   definition; absent names remain empty.
 */
class XcafAssemblyBuilder {
  public:
    /**
     * @brief Creates a builder over one XCAF shape tool.
     *
     * @param shape_tool Shape tool of the document being converted; borrowed.
     */
    explicit XcafAssemblyBuilder(occ::handle<XCAFDoc_ShapeTool> shape_tool)
      : shape_tool_(std::move(shape_tool))
    {}

    /**
     * @brief Converts the document's free shape labels.
     *
     * @param free_labels Top-level labels returned by the shape tool; borrowed.
     * @return The assembly snapshot, or null when the label graph is invalid/empty.
     */
    vn::sptr<const vn::brep::Assembly> build(const NCollection_Sequence<TDF_Label>& free_labels)
    {
        if (free_labels.IsEmpty() || shape_tool_.IsNull()) {
            return {};
        }

        vn::brep::AssemblyId root_id;
        if (free_labels.Length() == 1) {
            const TDF_Label&           free_label = free_labels.Value(1);
            const TDF_Label            definition = definitionLabel(free_label);
            if (!XCAFDoc_ShapeTool::IsReference(free_label) && XCAFDoc_ShapeTool::IsAssembly(definition)) {
                const std::optional<vn::brep::AssemblyId> built = assemblyForLabel(definition);
                if (!built.has_value()) {
                    return {};
                }
                root_id = *built;
            }
        }

        if (!root_id.isValid()) {
            root_id = next_assembly_id();
            std::vector<vn::brep::Occurrence> occurrences;
            occurrences.reserve(static_cast<std::size_t>(free_labels.Length()));
            for (int index = 1; index <= free_labels.Length(); ++index) {
                const TDF_Label          free_label = free_labels.Value(index);
                const TDF_Label          definition = definitionLabel(free_label);
                vn::brep::Occurrence     occurrence;
                occurrence.id        = next_occurrence_id();
                occurrence.name      = nodeName(free_label, definition);
                occurrence.transform = matrixFromLocation(XCAFDoc_ShapeTool::GetLocation(free_label));
                if (XCAFDoc_ShapeTool::IsAssembly(definition)) {
                    const std::optional<vn::brep::AssemblyId> built = assemblyForLabel(definition);
                    if (!built.has_value()) {
                        return {};
                    }
                    occurrence.target = *built;
                }
                else {
                    const std::optional<vn::brep::PartId> built = partForLabel(definition);
                    if (!built.has_value()) {
                        return {};
                    }
                    occurrence.target = *built;
                }
                occurrences.push_back(std::move(occurrence));
            }
            definitions_.push_back(vn::make_shared<vn::brep::AssemblyDefinition>(
              root_id, vn::String(), std::move(occurrences)));
        }

        if (definitions_.empty() || parts_.empty()) {
            return {};
        }
        return vn::make_shared<vn::brep::Assembly>(root_id, std::move(definitions_), std::move(parts_));
    }

  private:
    /// Returns the definition label behind a reference label, or the label itself.
    TDF_Label definitionLabel(const TDF_Label& label) const
    {
        if (XCAFDoc_ShapeTool::IsReference(label)) {
            TDF_Label referred;
            if (XCAFDoc_ShapeTool::GetReferredShape(label, referred)) {
                return referred;
            }
        }
        return label;
    }

    /// Returns the occurrence name from the instance label, falling back to the referred definition label.
    vn::String nodeName(const TDF_Label& label, const TDF_Label& definition) const
    {
        vn::String name = nameOfLabel(label);
        if (name.empty() && !(label == definition)) {
            name = nameOfLabel(definition);
        }
        return name;
    }

    /// Allocates the next stable part definition id.
    vn::brep::PartId next_part_id()
    {
        return vn::brep::PartId(next_part_++);
    }

    /// Allocates the next stable body definition id.
    vn::brep::BodyId next_body_id()
    {
        return vn::brep::BodyId(next_body_++);
    }

    /// Allocates the next stable assembly definition id.
    vn::brep::AssemblyId next_assembly_id()
    {
        return vn::brep::AssemblyId(next_assembly_++);
    }

    /// Allocates the next stable occurrence id.
    vn::brep::OccurrenceId next_occurrence_id()
    {
        return vn::brep::OccurrenceId(next_occurrence_++);
    }

    /// Returns the shared part definition id for a shape label, creating it once.
    std::optional<vn::brep::PartId> partForLabel(const TDF_Label& definition)
    {
        const std::string key = labelKey(definition);
        if (const auto found = part_by_label_.find(key); found != part_by_label_.end()) {
            return found->second;
        }

        TopoDS_Shape shape = XCAFDoc_ShapeTool::GetShape(definition);
        if (shape.IsNull()) {
            return std::nullopt;
        }
        shape = shape.Located(TopLoc_Location());

        std::vector<TopoDS_Shape> body_shapes;
        collectBodyShapes(shape, body_shapes);
        std::vector<vn::sptr<const vn::brep::Body>> bodies;
        for (const TopoDS_Shape& body_shape : body_shapes) {
            if (auto body = bodyFromShape(next_body_id(), body_shape); body != nullptr) {
                bodies.push_back(std::move(body));
            }
        }
        if (bodies.empty()) {
            return std::nullopt;
        }

        const vn::brep::PartId part_id = next_part_id();
        parts_.push_back(vn::make_shared<vn::brep::Part>(part_id, nameOfLabel(definition), std::move(bodies)));
        part_by_label_.emplace(key, part_id);
        return part_id;
    }

    /// Builds one shared assembly definition recursively; cycles refuse the conversion.
    std::optional<vn::brep::AssemblyId> assemblyForLabel(const TDF_Label& definition)
    {
        const std::string key = labelKey(definition);
        if (const auto found = assembly_by_label_.find(key); found != assembly_by_label_.end()) {
            return found->second;
        }
        if (active_labels_.contains(key)) {
            return std::nullopt; // product-structure cycle
        }
        active_labels_.insert(key);

        NCollection_Sequence<TDF_Label> components;
        if (!XCAFDoc_ShapeTool::GetComponents(definition, components, false)) {
            active_labels_.erase(key);
            return std::nullopt;
        }

        std::vector<vn::brep::Occurrence> occurrences;
        occurrences.reserve(static_cast<std::size_t>(components.Length()));
        for (int index = 1; index <= components.Length(); ++index) {
            const TDF_Label       component = components.Value(index);
            const TDF_Label       referred  = definitionLabel(component);
            vn::brep::Occurrence  occurrence;
            occurrence.id        = next_occurrence_id();
            occurrence.name      = nodeName(component, referred);
            occurrence.transform = matrixFromLocation(XCAFDoc_ShapeTool::GetLocation(component));
            if (XCAFDoc_ShapeTool::IsAssembly(referred)) {
                const std::optional<vn::brep::AssemblyId> built = assemblyForLabel(referred);
                if (!built.has_value()) {
                    active_labels_.erase(key);
                    return std::nullopt;
                }
                occurrence.target = *built;
            }
            else {
                const std::optional<vn::brep::PartId> built = partForLabel(referred);
                if (!built.has_value()) {
                    active_labels_.erase(key);
                    return std::nullopt;
                }
                occurrence.target = *built;
            }
            occurrences.push_back(std::move(occurrence));
        }

        const vn::brep::AssemblyId assembly_id = next_assembly_id();
        definitions_.push_back(vn::make_shared<vn::brep::AssemblyDefinition>(
          assembly_id, nameOfLabel(definition), std::move(occurrences)));
        assembly_by_label_.emplace(key, assembly_id);
        active_labels_.erase(key);
        return assembly_id;
    }

    occ::handle<XCAFDoc_ShapeTool> shape_tool_;
    std::unordered_map<std::string, vn::brep::PartId>        part_by_label_;
    std::unordered_map<std::string, vn::brep::AssemblyId>    assembly_by_label_;
    std::vector<vn::sptr<const vn::brep::Part>>              parts_;
    std::vector<vn::sptr<const vn::brep::AssemblyDefinition>> definitions_;
    std::unordered_set<std::string>                          active_labels_;
    std::uint64_t                                            next_part_{ 1u };
    std::uint64_t                                            next_body_{ 1u };
    std::uint64_t                                            next_assembly_{ 1u };
    std::uint64_t                                            next_occurrence_{ 1u };
};

/// Closes an XCAF document when the read finishes, including on an early refusal.
struct XcafDocumentCloser {
    occ::handle<TDocStd_Document> document;

    ~XcafDocumentCloser()
    {
        if (!document.IsNull()) {
            if (const auto application = XCAFApp_Application::GetApplication(); !application.IsNull()) {
                application->Close(document);
            }
        }
    }
};

/// Restores the process-wide XCAF auto-naming switch after one source conversion.
struct AutoNamingRestorer {
    bool previous{ XCAFDoc_ShapeTool::AutoNaming() };

    AutoNamingRestorer()
    {
        XCAFDoc_ShapeTool::SetAutoNaming(false);
    }

    ~AutoNamingRestorer()
    {
        XCAFDoc_ShapeTool::SetAutoNaming(previous);
    }
};

/**
 * @brief Creates an empty XCAF document for one product-structure read.
 *
 * @param document Receives the new document.
 * @return true when the XCAF application created a document.
 */
bool createXcafDocument(occ::handle<TDocStd_Document>& document)
{
    const auto application = XCAFApp_Application::GetApplication();
    if (application.IsNull()) {
        return false;
    }
    application->NewDocument("MDTV-XCAF", document);
    return !document.IsNull();
}

/**
 * @brief Parses with @p reader, transfers into @p document and reports progress/cancellation.
 *
 * @tparam Reader Product-aware reader type (`STEPCAFControl_Reader` or `IGESCAFControl_Reader`).
 * @tparam Parse  Callable `(ProgressScope&) -> bool` parsing the source into @p reader.
 *
 * @param reader       Reader whose parsed document is transferred.
 * @param document     XCAF document receiving the product tree.
 * @param scope        The load's reporting band.
 * @param parse_length Local length of the parse stage.
 * @param parse        Parses the source and reports through the parse stage.
 * @return true when both parse and transfer completed without cancellation.
 */
template <typename Reader, typename Parse>
bool parseAndTransferXcaf(Reader& reader, const occ::handle<TDocStd_Document>& document, vn::progress::ProgressScope& scope,
                          double parse_length, Parse&& parse)
{
    if (scope.isCancelled()) {
        return false;
    }

    vn::progress::ProgressScope parse_stage(scope.next(kParseShare), {}, parse_length);
    const bool                  parsed = parse(parse_stage);
    parse_stage.complete();
    if (!parsed || scope.isCancelled()) {
        return false;
    }

    vn::progress::ProgressScope translate_stage(scope.next(1.0 - kParseShare), {}, 1.0);
    OcctProgress                progress(translate_stage);
    const bool                  transferred = reader.Transfer(document, progress.Start());
    if (translate_stage.isCancelled()) {
        return false;
    }
    return transferred;
}

/**
 * @brief Converts a transferred XCAF document into a B-rep assembly source.
 *
 * @param document XCAF document holding the product labels; borrowed.
 * @return The immutable assembly source, or null when no product/body could be built.
 */
vn::sptr<const vn::brep::Assembly> assemblyFromXcafDocument(const occ::handle<TDocStd_Document>& document)
{
    if (document.IsNull()) {
        return {};
    }
    const occ::handle<XCAFDoc_ShapeTool> shape_tool = XCAFDoc_DocumentTool::ShapeTool(document->Main());
    if (shape_tool.IsNull()) {
        return {};
    }
    NCollection_Sequence<TDF_Label> free_labels;
    shape_tool->GetFreeShapes(free_labels);
    XcafAssemblyBuilder builder(shape_tool);
    return builder.build(free_labels);
}

/**
 * @brief Reads a STEP stream through the XCAF product path into an assembly source.
 *
 * @details
 * - Every parse goes through `CountingStreamBuf`, so cancellation ends the scan at the next read whatever the known
 *   length. A known @p byte_length makes the pulled bytes the parse stage's scale, so the share reports while the
 *   document is scanned; 0 means unknown, and the share still reports as one step when the parse returns.
 *
 * @param in          Stream holding the STEP document.
 * @param name        Synthetic document name for diagnostics.
 * @param byte_length Document length in bytes; 0 when unknown.
 * @param scope       The load's reporting band.
 * @return The assembly source, or null on parse/transfer/cancellation failure.
 */
vn::sptr<const vn::brep::Assembly> readStepAssembly(std::istream& in, const char* name, std::uint64_t byte_length,
                                                        vn::progress::ProgressScope& scope)
{
    occ::handle<TDocStd_Document> document;
    if (!createXcafDocument(document)) {
        return {};
    }
    XcafDocumentCloser closer{ document };
    AutoNamingRestorer naming;
    STEPCAFControl_Reader reader;
    reader.SetNameMode(true);
    reader.SetColorMode(false);
    reader.SetLayerMode(false);
    reader.SetPropsMode(false);

    // Tessellated shapes are a fallback for STEP files without B-rep only. Exact B-rep faces must not import a
    // file-supplied mesh: it can be coarse or disagree with the exact surface, and the display projection rebuilds
    // its own mesh anyway. UTF-8 matches FreeCAD's STEP reader and keeps product names stable.
    DESTEP_Parameters parameters;
    parameters.InitFromStatic();
    parameters.ReadTessellated = DESTEP_Parameters::RWMode_Tessellated_OnNoBRep;
    parameters.ReadCodePage    = Resource_FormatType_UTF8;

    const bool   report_progress = byte_length > 0U;
    const double parse_length    = report_progress ? static_cast<double>(byte_length) : 1.0;
    const bool   ok = parseAndTransferXcaf(reader, document, scope, parse_length, [&](vn::progress::ProgressScope& parse_stage) {
        CountingStreamBuf counted(in.rdbuf(), parse_stage, report_progress);
        std::istream      stream(&counted);
        return reader.ChangeReader().ReadStream(name, parameters, stream) == IFSelect_RetDone;
    });
    if (!ok) {
        return {};
    }
    return assemblyFromXcafDocument(document);
}

/**
 * @brief Reads an IGES file through the XCAF product path into an assembly source.
 *
 * @param utf8_path UTF-8 file path; borrowed.
 * @param scope     The load's reporting band.
 * @return The assembly source, or null on parse/transfer/cancellation failure.
 */
vn::sptr<const vn::brep::Assembly> readIgesAssemblyFile(const std::string& utf8_path, vn::progress::ProgressScope& scope)
{
    occ::handle<TDocStd_Document> document;
    if (!createXcafDocument(document)) {
        return {};
    }
    XcafDocumentCloser closer{ document };
    AutoNamingRestorer naming;
    IGESCAFControl_Reader reader;
    reader.SetNameMode(true);
    reader.SetColorMode(false);
    reader.SetLayerMode(false);

    const bool ok = parseAndTransferXcaf(reader, document, scope, 1.0, [&](vn::progress::ProgressScope&) {
        return reader.ReadFile(utf8_path.c_str()) == IFSelect_RetDone;
    });
    if (!ok) {
        return {};
    }
    return assemblyFromXcafDocument(document);
}

/**
 * @brief Reads a B-rep file/stream into an assembly source without XCAF product structure.
 *
 * @param format Format-specific read; @p Brep reads through the shape reader and wraps one synthetic part.
 * @param read_shape Callable taking the load's progress band and returning a translated shape.
 * @return The assembly source, or null when the shape read failed or produced no body.
 */
template <typename ReadShape>
vn::sptr<const vn::brep::Assembly> readSyntheticAssembly(ReadShape&& read_shape)
{
    TopoDS_Shape shape = read_shape();
    if (shape.IsNull()) {
        return {};
    }
    return assemblyFromShape(shape);
}

/**
 * @brief Reads an assembly source from @p file_path with the reader @p format names.
 *
 * @param file_path File to read.
 * @param format    Format to parse as; not Unknown.
 * @param scope     The load's reporting band.
 * @return The assembly source, or null when the read produced none or was cancelled.
 */
vn::sptr<const vn::brep::Assembly> readAssemblyFromFile(const std::filesystem::path& file_path, BrepFormat format,
                                                             vn::progress::ProgressScope& scope)
{
    const std::string utf8_path = utf8Path(file_path);
    switch (format) {
    case BrepFormat::Step: {
        std::ifstream file(file_path, std::ios::binary);
        if (!file) {
            return {};
        }
        std::error_code size_ec;
        const auto      size = std::filesystem::file_size(file_path, size_ec);
        return readStepAssembly(file, utf8_path.c_str(), size_ec ? 0U : static_cast<std::uint64_t>(size), scope);
    }
    case BrepFormat::Iges:
        return readIgesAssemblyFile(utf8_path, scope);
    case BrepFormat::Brep:
        return readSyntheticAssembly([&]() { return readShapeFromFile(file_path, format, scope); });
    case BrepFormat::Unknown:
        break;
    }
    return {};
}

/**
 * @brief Reads an assembly source from @p in with the reader @p format names.
 *
 * @param in          Stream holding the document.
 * @param byte_length Document length in bytes; 0 when unknown.
 * @param format      Format to parse as; not Unknown.
 * @param scope       The load's reporting band.
 * @return The assembly source, or null when the read produced none or was cancelled.
 */
vn::sptr<const vn::brep::Assembly> readAssemblyFromStream(std::istream& in, std::uint64_t byte_length, BrepFormat format,
                                                               vn::progress::ProgressScope& scope)
{
    switch (format) {
    case BrepFormat::Step:
        return readStepAssembly(in, kStepStreamName, byte_length, scope);
    case BrepFormat::Iges: {
        occ::handle<TDocStd_Document> document;
        if (!createXcafDocument(document)) {
            return {};
        }
        XcafDocumentCloser closer{ document };
        AutoNamingRestorer naming;
        IGESCAFControl_Reader reader;
        reader.SetNameMode(true);
        reader.SetColorMode(false);
        reader.SetLayerMode(false);
        const bool ok = parseAndTransferXcaf(reader, document, scope, 1.0, [&](vn::progress::ProgressScope&) {
            return reader.ReadStream(kIgesStreamName, in) == IFSelect_RetDone;
        });
        if (!ok) {
            return {};
        }
        return assemblyFromXcafDocument(document);
    }
    case BrepFormat::Brep:
        return readSyntheticAssembly([&]() { return readShapeFromStream(in, byte_length, format, scope); });
    case BrepFormat::Unknown:
        break;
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

/**
 * @brief Answers the cached assembly source for @p fingerprint, or runs @p read_assembly on a miss.
 *
 * @tparam Cache         The loader's assembly content cache type.
 * @tparam ReadAssembly  Callable taking the load's progress band and returning a source snapshot.
 *
 * @param cache         The loader's assembly cache.
 * @param fingerprint   Content key the source is looked up and stored under.
 * @param scope         The load's reporting band; also carries the caller's cancellation.
 * @param read_assembly  The read that builds an assembly source on a cache miss.
 * @return The source, or the failure class.
 */
template <typename Cache, typename ReadAssembly>
vn::io::Result<vn::sptr<const vn::brep::Assembly>> readAssemblyThroughCache(
  Cache& cache, const vn::crypto::ByteSequenceFingerprint& fingerprint, vn::progress::ProgressScope& scope,
  ReadAssembly&& read_assembly)
{
    if (auto cached = cache.get(fingerprint); cached.ok()) {
        return *cached.value;
    }
    if (scope.isCancelled()) {
        return vn::io::IoError::Cancelled;
    }

    vn::sptr<const vn::brep::Assembly> assembly = read_assembly(scope);
    if (scope.isCancelled()) {
        return vn::io::IoError::Cancelled;
    }
    if (assembly == nullptr) {
        return vn::io::IoError::InvalidData;
    }

    (void)cache.set(fingerprint, assembly, std::nullopt);
    return assembly;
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

vn::io::Result<vn::sptr<const vn::brep::Assembly>> BrepLoader::loadAssembly(const std::filesystem::path& file_path,
                                                                                      vn::progress::ProgressRange portion)
{
#if !defined(VN_BREPIO_HAS_OCCT)
    static_cast<void>(file_path);
    static_cast<void>(portion);
    return vn::io::IoError::Unsupported;
#else
    const BrepFormat format = formatFromPath(file_path);
    if (format == BrepFormat::Unknown) {
        return vn::io::IoError::Unsupported;
    }

    std::error_code ec;
    if (file_path.empty() || !std::filesystem::is_regular_file(file_path, ec) || ec) {
        return vn::io::IoError::NotFound;
    }

    vn::progress::ProgressScope scope(std::move(portion), {}, 1.0);
    if (scope.isCancelled()) {
        return vn::io::IoError::Cancelled;
    }

    vn::crypto::ByteSequenceFingerprint fingerprint;
    try {
        fingerprint = vn::crypto::ByteSequenceFingerprint(file_path);
    }
    catch (const std::exception&) {
        return vn::io::IoError::IoFailure;
    }

    return readAssemblyThroughCache(assembly_cache_, fingerprint, scope, [&](vn::progress::ProgressScope& read_scope) {
        return readAssemblyFromFile(file_path, format, read_scope);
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
    if (format == BrepFormat::Unknown) {
        return vn::io::IoError::Unsupported;
    }

    vn::progress::ProgressScope scope(std::move(portion), {}, 1.0);
    if (scope.isCancelled()) {
        return vn::io::IoError::Cancelled;
    }

    std::string bytes;
    if (!drainStream(in, bytes, scope)) {
        return vn::io::IoError::IoFailure;
    }
    if (scope.isCancelled()) {
        return vn::io::IoError::Cancelled;
    }
    if (bytes.empty()) {
        return vn::io::IoError::InvalidData;
    }

    const vn::crypto::ByteSequenceFingerprint fingerprint(
      std::as_bytes(std::span<const char>(bytes.data(), bytes.size())));
    return readAssemblyThroughCache(assembly_cache_, fingerprint, scope, [&](vn::progress::ProgressScope& read_scope) {
        const std::uint64_t byte_length = static_cast<std::uint64_t>(bytes.size());
        std::istringstream  image(bytes, std::ios::binary);
        return readAssemblyFromStream(image, byte_length, format, read_scope);
    });
#endif
}

VN_BREPIO_NS_END
