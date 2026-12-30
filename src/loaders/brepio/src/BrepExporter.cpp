#include <vine/brepio/BrepExporter.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#if defined(VN_BREPIO_HAS_OCCT)
#    include <BRepTools.hxx>
#    include <BRep_Builder.hxx>
#    include <IFSelect_ReturnStatus.hxx>
#    include <IGESControl_Writer.hxx>
#    include <STEPCAFControl_Writer.hxx>
#    include <STEPControl_StepModelType.hxx>
#    include <STEPControl_Writer.hxx>
#    include <TCollection_ExtendedString.hxx>
#    include <TDataStd_Name.hxx>
#    include <TDF_Label.hxx>
#    include <TopLoc_Location.hxx>
#    include <TopoDS_Compound.hxx>
#    include <TopoDS_Shape.hxx>
#    include <XCAFDoc_DocumentTool.hxx>
#    include <XCAFDoc_ShapeTool.hxx>
#    include <gp_Trsf.hxx>

#    include "XcafSupport.hpp"
#endif

VN_BREPIO_NS_BEGIN

namespace
{

/**
 * @brief Whether this build links the OpenCASCADE backend.
 *
 * Without it nothing can be written, so every export answers IoError::Unsupported instead of pretending the shape was
 * the problem.
 */
#if defined(VN_BREPIO_HAS_OCCT)
constexpr bool kBackendLinked = true;
#else
constexpr bool kBackendLinked = false;
#endif

/**
 * @brief Moves the bytes produced into @p image out without copying them.
 *
 * @details
 * - C++20's rvalue `basic_stringbuf::str()` hands out the stream's own string; @p image must not be used afterwards.
 *
 * @param image Memory image whose bytes are taken; borrowed and consumed.
 * @return The produced bytes.
 */
std::string takeImageString(std::ostringstream& image)
{
    return std::move(*image.rdbuf()).str();
}

/**
 * @brief Builds one export in a memory image and writes it to @p file_path only after the writer succeeded.
 *
 * @details
 * - A refusal from @p write creates no partial file and creates no missing parent directory.
 * - The image is moved out of the stream buffer, so a large export holds one output-sized buffer instead of two.
 *
 * @tparam Write Callable `(std::ostream&) -> vn::io::IoError` producing the file bytes.
 *
 * @param file_path Destination path; missing parent directories are created after @p write succeeds.
 * @param write     Format writer invoked into the memory image.
 * @return The writer's failure class, or IoFailure when the file cannot be written or an exception escapes.
 */
template <typename Write>
vn::io::IoError writeFileThroughImage(const std::filesystem::path& file_path, Write&& write)
{
    try {
        std::ostringstream image(std::ios::binary);
        const vn::io::IoError written = write(image);
        if (written != vn::io::IoError::Ok) {
            return written;
        }
        std::string bytes = takeImageString(image);
        if (file_path.has_parent_path()) {
            std::filesystem::create_directories(file_path.parent_path());
        }
        std::ofstream file(file_path, std::ios::binary);
        if (!file) {
            return vn::io::IoError::IoFailure;
        }
        file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        return file ? vn::io::IoError::Ok : vn::io::IoError::IoFailure;
    }
    catch (const std::exception&) {
        return vn::io::IoError::IoFailure;
    }
}

/**
 * @brief A source that produces nothing and states why.
 *
 * createSource() answers a source for every format, so a build without a backend reports the refusal through error()
 * instead of returning null: a container asks that question before it takes the source.
 */
class RefusedSource final : public vn::io::DataSource {
  public:
    /**
     * @brief Creates a source that reports @p error and yields no bytes.
     *
     * @param error The failure to report.
     */
    explicit RefusedSource(vn::io::IoError error) noexcept
      : error_(error)
    {}

    std::uint64_t size() const override
    {
        return 0;
    }

    void rewind() override
    {}

    [[nodiscard]] std::size_t read(std::span<std::byte>) override
    {
        return 0;
    }

    vn::io::IoError error() const override
    {
        return error_;
    }

  private:
    vn::io::IoError error_;
};

/**
 * @brief A source whose bytes are produced by the exporter on the first pull.
 *
 * Nothing is written at construction. The first size() or read() runs the writer into a memory image, after which the
 * bytes are held here and rewind() replays them - a package that saves twice exports once. The producer is released
 * once the image is built, so the source keeps only the produced bytes.
 */
class ExportedBlobSource final : public vn::io::DataSource {
  public:
    /// Writes the whole content into the stream it is handed, and reports why it could not.
    using Producer = std::function<vn::io::IoError(std::ostream&)>;

    /**
     * @brief Creates a source that runs the producer on the first pull.
     *
     * @param producer The writer; it is called at most once.
     */
    explicit ExportedBlobSource(Producer producer)
      : producer_(std::move(producer))
    {}

    std::uint64_t size() const override
    {
        produce();
        return static_cast<std::uint64_t>(bytes_.size());
    }

    void rewind() override
    {
        cursor_ = 0;
    }

    [[nodiscard]] std::size_t read(std::span<std::byte> out) override
    {
        produce();
        if (cursor_ >= bytes_.size()) {
            return 0;
        }
        const std::size_t count = std::min(out.size(), bytes_.size() - cursor_);
        std::memcpy(out.data(), bytes_.data() + cursor_, count);
        cursor_ += count;
        return count;
    }

    vn::io::IoError error() const override
    {
        return error_;
    }

  private:
    /**
     * @brief Runs the producer once; its failure is remembered and reported through error().
     */
    void produce() const
    {
        if (produced_) {
            return;
        }
        produced_ = true;

        std::ostringstream image(std::ios::binary);
        try {
            error_ = producer_(image);
            if (error_ == vn::io::IoError::Ok) {
                bytes_ = takeImageString(image);
            }
        }
        catch (const std::exception&) {
            error_ = vn::io::IoError::IoFailure;
        }
        // The bytes replace the producer's captured inputs for the remaining life of the source.
        producer_ = {};
    }

    mutable Producer        producer_;
    mutable std::string     bytes_;
    mutable bool            produced_{ false };
    mutable vn::io::IoError error_{ vn::io::IoError::Ok };
    std::size_t             cursor_{ 0 };
};

#if defined(VN_BREPIO_HAS_OCCT)

/**
 * @brief Writes one shape with the writer the format names.
 *
 * @param shape The shape to write.
 * @param format The target format.
 * @param out The stream to write.
 * @return IoError::Ok on success; IoFailure when the writer fails.
 */
vn::io::IoError writeStream(const TopoDS_Shape& shape, BrepFormat format, std::ostream& out)
{
    switch (format) {
    case BrepFormat::Step:
    {
        STEPControl_Writer writer;
        if (writer.Transfer(shape, STEPControl_AsIs) != IFSelect_RetDone) {
            return vn::io::IoError::InvalidData; // the solid is not something STEP can state
        }
        return writer.WriteStream(out) == IFSelect_RetDone ? vn::io::IoError::Ok : vn::io::IoError::IoFailure;
    }
    case BrepFormat::Iges:
    {
        IGESControl_Writer writer;
        if (!writer.AddShape(shape)) {
            return vn::io::IoError::InvalidData;
        }
        writer.ComputeModel();
        return writer.Write(out) ? vn::io::IoError::Ok : vn::io::IoError::IoFailure;
    }
    case BrepFormat::Brep:
        BRepTools::Write(shape, out); // void since OCCT 8; a failure surfaces as an exception or a bad stream
        return out ? vn::io::IoError::Ok : vn::io::IoError::IoFailure;
    case BrepFormat::Unknown: break;
    }
    return vn::io::IoError::Unsupported;
}

/**
 * @brief Writes one source name onto an XCAF label when it is non-empty.
 *
 * @param label Label that receives the name; borrowed.
 * @param name  UTF-8 source name; empty leaves the label unnamed.
 */
void setLabelName(const TDF_Label& label, const vn::String& name)
{
    if (name.empty()) {
        return;
    }
    const std::u16string text = name.toUtf16();
    TDataStd_Name::Set(label, TCollection_ExtendedString(text.c_str(), static_cast<int>(text.size())));
}

/**
 * @brief Converts one occurrence matrix into an OpenCASCADE location.
 *
 * @details
 * - The matrix bottom row must be the affine row `[0, 0, 0, 1]` and every entry must be finite; a transform that is
 *   not an affine placement is refused instead of being silently truncated. A singular linear part is refused by
 *   `gp_Trsf::SetValues` and surfaces as no location.
 *
 * @param matrix Occurrence local transform; borrowed.
 * @return The location, or no value when the matrix is not a valid affine placement.
 */
std::optional<TopLoc_Location> locationFromTransform(const vn::math::Mat4d& matrix)
{
    for (std::size_t row = 0u; row < 3u; ++row) {
        for (std::size_t column = 0u; column < 4u; ++column) {
            if (!std::isfinite(matrix.element(row, column))) {
                return std::nullopt;
            }
        }
    }
    if (std::abs(matrix.element(3u, 0u)) > 1.0e-12 || std::abs(matrix.element(3u, 1u)) > 1.0e-12 ||
        std::abs(matrix.element(3u, 2u)) > 1.0e-12 || std::abs(matrix.element(3u, 3u) - 1.0) > 1.0e-12) {
        return std::nullopt;
    }
    try {
        gp_Trsf transform;
        transform.SetValues(matrix.element(0u, 0u), matrix.element(0u, 1u), matrix.element(0u, 2u),
                            matrix.element(0u, 3u), matrix.element(1u, 0u), matrix.element(1u, 1u),
                            matrix.element(1u, 2u), matrix.element(1u, 3u), matrix.element(2u, 0u),
                            matrix.element(2u, 1u), matrix.element(2u, 2u), matrix.element(2u, 3u));
        return TopLoc_Location(transform);
    }
    catch (const std::exception&) {
        return std::nullopt;
    }
}

/**
 * @brief Builds one XCAF product-structure document from an immutable assembly source snapshot.
 *
 * @details
 * - Every reachable `AssemblyDefinition` and `Part` is created once and referenced by component occurrences, so a
 *   shared definition stays shared in the written product graph. Assembly definitions become assembly labels;
 *   part definitions become shape labels holding the part's body shapes (a compound when there is more than one body).
 *   Names, component names and occurrence transforms are transferred from the source values.
 */
class XcafAssemblyWriter {
  public:
    /**
     * @brief Creates a writer over one assembly snapshot and shape tool.
     *
     * @param assembly   Source snapshot; borrowed, must outlive the writer.
     * @param shape_tool Shape tool of the document receiving the product graph; borrowed.
     */
    XcafAssemblyWriter(const vn::brep::Assembly& assembly, occ::handle<XCAFDoc_ShapeTool> shape_tool)
      : assembly_(assembly)
      , shape_tool_(std::move(shape_tool))
    {}

    /**
     * @brief Builds the product labels rooted at the snapshot root definition.
     *
     * @return The root assembly label, or a null label when the graph could not be represented.
     */
    TDF_Label write()
    {
        if (shape_tool_.IsNull() || assembly_.parts().empty()) {
            return {};
        }
        return assemblyLabel(assembly_.root());
    }

  private:
    /// Returns the shared assembly label for @p id, creating it and its occurrences once.
    TDF_Label assemblyLabel(const vn::brep::AssemblyId id)
    {
        if (const auto found = assembly_labels_.find(id.value()); found != assembly_labels_.end()) {
            return found->second;
        }
        if (!active_definitions_.insert(id.value()).second) {
            return {};
        }

        const vn::rptr<const vn::brep::AssemblyDefinition> definition = assembly_.definition(id);
        if (definition == nullptr) {
            active_definitions_.erase(id.value());
            return {};
        }

        TopoDS_Compound empty_assembly;
        BRep_Builder    builder;
        builder.MakeCompound(empty_assembly);
        const TDF_Label label = shape_tool_->AddShape(empty_assembly, true);
        if (label.IsNull()) {
            active_definitions_.erase(id.value());
            return {};
        }
        setLabelName(label, definition->name());

        for (const vn::brep::Occurrence& occurrence : definition->occurrences()) {
            TDF_Label target;
            if (occurrence.placesPart()) {
                target = partLabel(*occurrence.part());
            }
            else {
                target = assemblyLabel(*occurrence.assembly());
            }
            if (target.IsNull()) {
                active_definitions_.erase(id.value());
                return {};
            }
            const std::optional<TopLoc_Location> location = locationFromTransform(occurrence.transform);
            if (!location.has_value()) {
                active_definitions_.erase(id.value());
                return {};
            }
            const TDF_Label component = shape_tool_->AddComponent(label, target, *location);
            if (component.IsNull()) {
                active_definitions_.erase(id.value());
                return {};
            }
            setLabelName(component, occurrence.name);
        }

        active_definitions_.erase(id.value());
        assembly_labels_.emplace(id.value(), label);
        return label;
    }

    /// Returns the shared part label for @p id, creating its body shape once.
    TDF_Label partLabel(const vn::brep::PartId id)
    {
        if (const auto found = part_labels_.find(id.value()); found != part_labels_.end()) {
            return found->second;
        }

        const vn::rptr<const vn::brep::Part> part = assembly_.part(id);
        if (part == nullptr || part->bodies().empty()) {
            return {};
        }

        TopoDS_Shape shape;
        if (part->bodies().size() == 1u) {
            const vn::rptr<const vn::models::BrepShape> body_shape = part->bodies().front()->shape();
            if (body_shape == nullptr || !body_shape->isValid() || body_shape->shape() == nullptr) {
                return {};
            }
            shape = *body_shape->shape();
        }
        else {
            TopoDS_Compound compound;
            BRep_Builder    builder;
            builder.MakeCompound(compound);
            for (const vn::sptr<const vn::brep::Body>& body : part->bodies()) {
                const vn::rptr<const vn::models::BrepShape> body_shape =
                  body != nullptr ? body->shape() : nullptr;
                if (body_shape == nullptr || !body_shape->isValid() || body_shape->shape() == nullptr ||
                    body_shape->shape()->IsNull()) {
                    return {};
                }
                builder.Add(compound, *body_shape->shape());
            }
            shape = compound;
        }
        if (shape.IsNull()) {
            return {};
        }

        const TDF_Label label = shape_tool_->AddShape(shape, false);
        if (label.IsNull()) {
            return {};
        }
        setLabelName(label, part->name());
        part_labels_.emplace(id.value(), label);
        return label;
    }

  private:
    const vn::brep::Assembly&                    assembly_;
    occ::handle<XCAFDoc_ShapeTool>               shape_tool_;
    std::unordered_map<std::uint64_t, TDF_Label> assembly_labels_;
    std::unordered_map<std::uint64_t, TDF_Label> part_labels_;
    std::unordered_set<std::uint64_t>            active_definitions_;
};

/**
 * @brief Writes an assembly snapshot as a STEP product structure into @p out.
 *
 * @details
 * - The XCAF document carries only names, product structure, transforms and body shapes, so the STEPCAF writer's
 *   unused passes are disabled: they would walk every label for attributes this document never holds.
 *
 * @param assembly Source snapshot to write; borrowed.
 * @param format   Target format; only `BrepFormat::Step` is accepted.
 * @param out      Stream receiving the bytes.
 * @return IoError::Ok on success; Unsupported for a format without product-structure writing, InvalidData for an
 *         invalid source/transform or refused transfer, IoFailure for an XCAF or stream failure.
 */
vn::io::IoError writeAssemblyStream(const vn::brep::Assembly& assembly, BrepFormat format, std::ostream& out)
{
    if (format != BrepFormat::Step) {
        return vn::io::IoError::Unsupported;
    }
    if (!vn::brep::validateAssembly(assembly).empty() || assembly.parts().empty()) {
        return vn::io::IoError::InvalidData;
    }

    detail::XcafDocumentScope xcaf;
    if (!xcaf.isValid()) {
        return vn::io::IoError::IoFailure;
    }
    const auto& document = xcaf.document();

    const occ::handle<XCAFDoc_ShapeTool> shape_tool = XCAFDoc_DocumentTool::ShapeTool(document->Main());
    if (shape_tool.IsNull()) {
        return vn::io::IoError::IoFailure;
    }
    XcafAssemblyWriter builder(assembly, shape_tool);
    if (builder.write().IsNull()) {
        return vn::io::IoError::InvalidData;
    }
    shape_tool->UpdateAssemblies();

    STEPCAFControl_Writer writer;
    writer.SetNameMode(true);
    writer.SetColorMode(false);
    writer.SetLayerMode(false);
    writer.SetPropsMode(false);
    writer.SetMetadataMode(false);
    writer.SetSHUOMode(false);
    writer.SetDimTolMode(false);
    writer.SetMaterialMode(false);
    writer.SetVisualMaterialMode(false);
    if (!writer.Transfer(document, STEPControl_AsIs)) {
        return vn::io::IoError::InvalidData;
    }
    return writer.WriteStream(out) == IFSelect_RetDone ? vn::io::IoError::Ok : vn::io::IoError::IoFailure;
}

#endif // VN_BREPIO_HAS_OCCT

} // namespace

BrepExporter::BrepExporter() = default;

vn::io::IoError BrepExporter::exportAs(const vn::models::BrepShape& shape, BrepFormat format, const std::filesystem::path& file_path) const
{
    if (format == BrepFormat::Unknown) {
        return vn::io::IoError::Unsupported;
    }
    if (!shape.isValid()) {
        return vn::io::IoError::InvalidData; // a solid without a shape has nothing to write
    }
    if (!kBackendLinked) {
        return vn::io::IoError::Unsupported;
    }

#if defined(VN_BREPIO_HAS_OCCT)
    return writeFileThroughImage(file_path, [&](std::ostream& out) { return writeStream(*shape.shape(), format, out); });
#else
    static_cast<void>(file_path);
    return vn::io::IoError::Unsupported; // no writer is linked into this build
#endif
}

vn::io::IoError BrepExporter::exportAs(const vn::models::BrepShape& shape, BrepFormat format, std::ostream& out) const
{
    if (format == BrepFormat::Unknown) {
        return vn::io::IoError::Unsupported;
    }
    if (!shape.isValid()) {
        return vn::io::IoError::InvalidData;
    }
    if (!kBackendLinked) {
        return vn::io::IoError::Unsupported;
    }

#if defined(VN_BREPIO_HAS_OCCT)
    try {
        return writeStream(*shape.shape(), format, out);
    }
    catch (const std::exception&) {
        return vn::io::IoError::IoFailure;
    }
#else
    static_cast<void>(out);
    return vn::io::IoError::Unsupported; // no writer is linked into this build
#endif
}

vn::io::IoError BrepExporter::exportAssembly(const vn::brep::Assembly& assembly, BrepFormat format,
                                             const std::filesystem::path& file_path) const
{
    if (!kBackendLinked || format != BrepFormat::Step) {
        return vn::io::IoError::Unsupported;
    }

#if defined(VN_BREPIO_HAS_OCCT)
    return writeFileThroughImage(file_path,
                                 [&](std::ostream& out) { return writeAssemblyStream(assembly, format, out); });
#else
    static_cast<void>(file_path);
    return vn::io::IoError::Unsupported;
#endif
}

vn::io::IoError BrepExporter::exportAssembly(const vn::brep::Assembly& assembly, BrepFormat format,
                                             std::ostream& out) const
{
    if (!kBackendLinked || format != BrepFormat::Step) {
        return vn::io::IoError::Unsupported;
    }

#if defined(VN_BREPIO_HAS_OCCT)
    try {
        return writeAssemblyStream(assembly, format, out);
    }
    catch (const std::exception&) {
        return vn::io::IoError::IoFailure;
    }
#else
    static_cast<void>(out);
    return vn::io::IoError::Unsupported;
#endif
}

std::shared_ptr<vn::io::DataSource> BrepExporter::createSource(vn::sptr<const vn::models::BrepShape> shape, BrepFormat format) const
{
    if (!shape) {
        return std::make_shared<RefusedSource>(vn::io::IoError::InvalidData); // nothing to write, in any build
    }
    if (format == BrepFormat::Unknown || !kBackendLinked) {
        return std::make_shared<RefusedSource>(vn::io::IoError::Unsupported);
    }

    return std::make_shared<ExportedBlobSource>([shape = std::move(shape), format](std::ostream& out) {
        return BrepExporter().exportAs(*shape, format, out);
    });
}

VN_BREPIO_NS_END
