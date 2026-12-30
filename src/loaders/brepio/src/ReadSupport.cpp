#include "ReadSupport.hpp"

#if defined(VN_BREPIO_HAS_OCCT)

#include <array>
#include <fstream>
#include <istream>
#include <mutex>
#include <string>
#include <utility>

#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <IGESControl_Reader.hxx>
#include <Message_ProgressRange.hxx>
#include <Resource_FormatType.hxx>
#include <STEPCAFControl_Controller.hxx>
#include <STEPControl_Controller.hxx>
#include <STEPControl_Reader.hxx>
#include <TopoDS_Shape.hxx>

#include <vine/logging/Log.hpp>
#include <vine/progress/ProgressScope.hpp>

VN_BREPIO_NS_BEGIN

namespace detail
{

namespace
{

/**
 * @brief Reads a STEP document from @p in and translates it.
 *
 * @details
 * - Every parse goes through `parseStepStream`, so cancellation ends the scan at the next refill whatever the known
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
    const DESTEP_Parameters parameters = stepReadParameters();
    const bool         report_progress = byte_length > 0U;
    const double       parse_length    = report_progress ? static_cast<double>(byte_length) : 1.0;
    const bool         translated      = parseAndTranslate(
      scope, parse_length, 1.0 - kParseShare, "STEP",
      [&](vn::progress::ProgressScope& parse_stage) {
          return parseStepStream(in, name, byte_length, parse_stage,
                                 [&](const char* stream_name, std::istream& stream) {
                                     return reader.ReadStream(stream_name, parameters, stream) == IFSelect_RetDone;
                                 });
      },
      [&](const Message_ProgressRange& range) {
          reader.TransferRoots(range);
          return true;
      });
    return translated ? reader.OneShape() : TopoDS_Shape{};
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
    VN_LOGT("brepio: BREP read start");
    TopoDS_Shape shape;
    BRep_Builder builder;
    OcctProgress progress(scope);
    read(shape, builder, progress.Start());
    VN_LOGT("brepio: BREP read done");
    return shape;
}

/**
 * @brief Reads an IGES document through @p reader and translates its roots.
 *
 * @details
 * - OCCT 8's IGES reader has no progress-aware parse: the parse owns its stated share as one step when @p read
 *   returns, while the translation follows OCCT's own progress through the rest.
 *
 * @tparam Read Callable `() -> bool` starting the IGES parse.
 *
 * @param reader The IGES reader whose parsed document is translated.
 * @param scope  The load's reporting band.
 * @param read   Starts the parse into @p reader.
 * @return The translated shape; empty when the parse or translation failed or the caller asked to stop.
 */
template <typename Read>
TopoDS_Shape readIges(IGESControl_Reader& reader, vn::progress::ProgressScope& scope, Read&& read)
{
    const bool translated = parseAndTranslate(
      scope, 1.0, 1.0 - kParseShare, "IGES", [&](vn::progress::ProgressScope&) { return read(); },
      [&](const Message_ProgressRange& range) {
          reader.TransferRoots(range);
          return true;
      });
    return translated ? reader.OneShape() : TopoDS_Shape{};
}

/**
 * @brief Initializes the OCCT STEP controllers once, so the `Interface_Static` families they register exist.
 *
 * @details
 * - `DESTEP_Parameters::InitFromStatic()` reads names that exist only after a STEP controller has been created:
 *   `Interface_Static::Standards()` (from the `XSControl_Controller` constructor) registers the `XSTEP` family,
 *   `STEPControl_Controller::Init()` the `step` family, and `STEPCAFControl_Controller::Init()` the `stepcaf` family.
 *   An unregistered name answers zero, so a process's first STEP read before any reader or writer exists would
 *   otherwise hand `InitFromStatic()` a zeroed parameter set (precision 0, modes off).
 */
void ensureStepControllersInitialized()
{
    static std::once_flag once;
    std::call_once(once, [] {
        STEPControl_Controller::Init();
        STEPCAFControl_Controller::Init();
    });
}

} // namespace

bool drainStream(std::istream& in, std::string& out, const vn::progress::ProgressScope& scope)
{
    if (const std::streamsize available = in.rdbuf()->in_avail(); available > 0) {
        out.reserve(out.size() + static_cast<std::size_t>(available));
    }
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

std::string utf8Path(const std::filesystem::path& file_path)
{
    const std::u8string utf8 = file_path.u8string();
    return std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
}

DESTEP_Parameters stepReadParameters()
{
    ensureStepControllersInitialized();

    DESTEP_Parameters parameters;
    parameters.InitFromStatic();
    parameters.ReadTessellated   = DESTEP_Parameters::RWMode_Tessellated_OnNoBRep;
    parameters.ReadCodePage      = Resource_FormatType_UTF8;
    parameters.ReadSubshapeNames = false;
    return parameters;
}

TopoDS_Shape readShapeFromFile(const std::filesystem::path& file_path, BrepFormat format,
                               vn::progress::ProgressScope& scope)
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
        return readIges(reader, scope, [&]() { return reader.ReadFile(utf8_path.c_str()) == IFSelect_RetDone; });
    }
    case BrepFormat::Brep:
        return readBrep(scope, [&](TopoDS_Shape& shape, BRep_Builder& builder, const Message_ProgressRange& progress) {
            BRepTools::Read(shape, utf8_path.c_str(), builder, progress);
        });
    case BrepFormat::Unknown: break;
    }
    return {};
}

TopoDS_Shape readShapeFromStream(std::istream& in, std::uint64_t byte_length, BrepFormat format,
                                 vn::progress::ProgressScope& scope)
{
    switch (format) {
    case BrepFormat::Step:
        return readStep(in, kStepStreamName, byte_length, scope);
    case BrepFormat::Iges: {
        IGESControl_Reader reader;
        // OCCT 8's IGES library has no stream read: ReadStream fails, so an IGES stream yields no shape.
        return readIges(reader, scope,
                        [&]() { return reader.ReadStream(kIgesStreamName, in) == IFSelect_RetDone; });
    }
    case BrepFormat::Brep:
        return readBrep(scope, [&](TopoDS_Shape& shape, BRep_Builder& builder, const Message_ProgressRange& progress) {
            BRepTools::Read(shape, in, builder, progress);
        });
    case BrepFormat::Unknown: break;
    }
    return {};
}

} // namespace detail

VN_BREPIO_NS_END

#endif // defined(VN_BREPIO_HAS_OCCT)
