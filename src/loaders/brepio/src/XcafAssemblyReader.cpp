#include "XcafAssemblyReader.hpp"

#if defined(VN_BREPIO_HAS_OCCT)

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <DESTEP_Parameters.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <IGESCAFControl_Reader.hxx>
#include <Message_ProgressRange.hxx>
#include <NCollection_Sequence.hxx>
#include <STEPCAFControl_Reader.hxx>
#include <TCollection_ExtendedString.hxx>
#include <TDF_Label.hxx>
#include <TDocStd_Document.hxx>
#include <TDataStd_Name.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS_Iterator.hxx>
#include <TopoDS_Shape.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>
#include <gp_Trsf.hxx>

#include <vine/String.hpp>
#include <vine/ThreadPool.hpp>
#include <vine/brep/Assembly.hpp>
#include <vine/brep/Body.hpp>
#include <vine/brep/Part.hpp>
#include <vine/logging/Log.hpp>
#include <vine/models/BrepShape.hpp>
#include <vine/progress/ProgressScope.hpp>

#include "ReadSupport.hpp"
#include "XcafSupport.hpp"

VN_BREPIO_NS_BEGIN

namespace detail
{

namespace
{

/// Share of an assembly read's scale reserved for turning XCAF labels into source bodies and topology.
constexpr double kAssemblyConversionShare = 0.10;

/// A shared part definition whose graph identity and body shapes are known before topology is built.
struct PendingPart {
    vn::brep::PartId          id;          ///< Stable part definition id.
    vn::String                name;        ///< Part name read from its label.
    std::vector<TopoDS_Shape> body_shapes; ///< Body shapes to index, in part body order.
};

/**
 * @brief Product structure extracted before any body topology is built.
 *
 * @details
 * - Holds everything the source materialization needs without XCAF document state: stable ids, names, occurrence
 *   transforms and copied shape handles. Once this value is produced, the XCAF document and its process lock can be
 *   released before the body topology build runs.
 */
struct PendingAssembly {
    vn::brep::AssemblyId                                      root;        ///< Root assembly definition id.
    std::vector<vn::sptr<const vn::brep::AssemblyDefinition>> definitions; ///< Shared assembly definitions.
    std::vector<PendingPart>                                  parts;       ///< Shared parts and their body shapes.
};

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
    const TCollection_ExtendedString& text   = attribute->Get();
    const int                         length = text.Length();
    if (length <= 0) {
        return {};
    }
    return vn::String::fromUtf16(text.ToExtString(), static_cast<std::size_t>(length));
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
 * @brief Builds one indexed `Body` per body shape, in parallel when more than one body is present.
 *
 * @details
 * - Each task owns one shape and writes one preallocated slot; the main thread reports one progress step per
 *   completed slot and drains every queued task on cancellation or enqueue refusal.
 * - A single body runs inline to avoid thread-pool overhead; an empty shape slot is a body that could not be
 *   indexed, which the caller turns into a refusal when a part is left without bodies.
 *
 * @param body_shapes Body shapes in part/body order; borrowed, must outlive the call.
 * @param scope       Conversion stage whose progress and cancellation drive the build.
 * @return Body slots in the same order as @p body_shapes, or no value when a task failed, the pool refused work,
 *         or cancellation was observed.
 */
std::optional<std::vector<vn::sptr<const vn::brep::Body>>>
buildBodyRevisions(const std::vector<const TopoDS_Shape*>& body_shapes, vn::progress::ProgressScope& scope)
{
    if (body_shapes.empty() || scope.isCancelled()) {
        return std::nullopt;
    }

    const std::size_t                           total_bodies = body_shapes.size();
    std::vector<vn::sptr<const vn::brep::Body>> bodies(total_bodies);
    const double                                step = 1.0 / static_cast<double>(total_bodies);
    std::atomic<bool>                           failed{ false };
    const auto                                  build_body = [&](const std::size_t body_index) {
        bodies[body_index] = bodyFromShape(
          vn::brep::BodyId(static_cast<std::uint64_t>(body_index + 1u)), *body_shapes[body_index]);
    };

    if (total_bodies == 1u) {
        try {
            build_body(0u);
        }
        catch (...) {
            return std::nullopt;
        }
        if (!scope.isCancelled()) {
            (void)scope.next(step);
        }
        if (scope.isCancelled()) {
            return std::nullopt;
        }
        return bodies;
    }

    vn::ThreadPool&                pool = vn::ThreadPool::defaultPool();
    std::vector<std::future<void>> tasks;
    tasks.reserve(total_bodies);

    bool enqueue_failed = false;
    try {
        for (std::size_t body_index = 0u; body_index < total_bodies; ++body_index) {
            tasks.push_back(pool.enqueue([&, body_index]() {
                if (failed.load(std::memory_order_acquire) || scope.isCancelled()) {
                    return;
                }
                try {
                    build_body(body_index);
                }
                catch (...) {
                    failed.store(true, std::memory_order_release);
                }
            }));
        }
    }
    catch (...) {
        failed.store(true, std::memory_order_release);
        enqueue_failed = true;
    }

    bool stopped = false;
    for (std::future<void>& task : tasks) {
        try {
            task.get();
        }
        catch (...) {
            failed.store(true, std::memory_order_release);
        }
        if (!stopped && !scope.isCancelled()) {
            (void)scope.next(step);
        }
        else {
            stopped = true;
        }
    }
    if (enqueue_failed || stopped || failed.load(std::memory_order_acquire) || scope.isCancelled()) {
        return std::nullopt;
    }
    return bodies;
}

/**
 * @brief Materializes one pending product graph into an immutable assembly snapshot.
 *
 * @details
 * - Builds one immutable `Body` per body shape through `buildBodyRevisions()`, then groups the successful slots back
 *   into their parts. A part with no indexable body refuses the snapshot; no partial assembly is exposed.
 *
 * @param graph Pending product graph whose graph traversal has already finished; consumed.
 * @param scope Conversion stage whose progress advances per body and whose cancellation stops further tasks.
 * @return The immutable assembly snapshot, or null when a body could not be built or cancellation/refusal occurred.
 */
vn::sptr<const vn::brep::Assembly> materializeAssembly(PendingAssembly&& graph, vn::progress::ProgressScope& scope)
{
    if (scope.isCancelled() || graph.parts.empty()) {
        return {};
    }

    std::size_t total_body_shapes = 0u;
    for (const PendingPart& part : graph.parts) {
        total_body_shapes += part.body_shapes.size();
    }
    std::vector<const TopoDS_Shape*> body_shapes;
    body_shapes.reserve(total_body_shapes);
    for (const PendingPart& part : graph.parts) {
        for (const TopoDS_Shape& body_shape : part.body_shapes) {
            body_shapes.push_back(&body_shape);
        }
    }
    std::optional<std::vector<vn::sptr<const vn::brep::Body>>> built =
      buildBodyRevisions(body_shapes, scope);
    if (!built.has_value()) {
        return {};
    }
    std::vector<vn::sptr<const vn::brep::Body>> bodies = std::move(*built);

    std::vector<vn::sptr<const vn::brep::Part>> parts;
    parts.reserve(graph.parts.size());
    std::size_t body_offset = 0u;
    for (PendingPart& pending : graph.parts) {
        std::vector<vn::sptr<const vn::brep::Body>> part_bodies;
        part_bodies.reserve(pending.body_shapes.size());
        for (std::size_t index = 0u; index < pending.body_shapes.size(); ++index) {
            if (bodies[body_offset + index] != nullptr) {
                part_bodies.push_back(std::move(bodies[body_offset + index]));
            }
        }
        body_offset += pending.body_shapes.size();
        if (part_bodies.empty()) {
            return {};
        }
        parts.push_back(vn::make_shared<vn::brep::Part>(pending.id, std::move(pending.name), std::move(part_bodies)));
    }
    return vn::make_shared<vn::brep::Assembly>(graph.root, std::move(graph.definitions), std::move(parts));
}

/**
 * @brief Builds a synthetic one-part pending assembly around a shape with no XCAF product structure.
 *
 * @param shape Shape to wrap; borrowed.
 * @return A pending graph with a synthetic root assembly definition, one part occurrence and one shared part, or no
 *         value when the shape has no body candidates.
 */
std::optional<PendingAssembly> shapePendingAssembly(const TopoDS_Shape& shape)
{
    if (shape.IsNull()) {
        return std::nullopt;
    }
    std::vector<TopoDS_Shape> body_shapes;
    collectBodyShapes(shape, body_shapes);
    if (body_shapes.empty()) {
        return std::nullopt;
    }

    const vn::brep::PartId     part_id(1u);
    const vn::brep::AssemblyId root_id(1u);
    vn::brep::Occurrence       instance;
    instance.id     = vn::brep::OccurrenceId(1u);
    instance.target = part_id;
    const auto root = vn::make_shared<vn::brep::AssemblyDefinition>(
      root_id, vn::String(), std::vector<vn::brep::Occurrence>{ std::move(instance) });

    PendingAssembly pending;
    pending.root = root_id;
    pending.definitions.push_back(root);
    pending.parts.push_back(PendingPart{ part_id, vn::String(), std::move(body_shapes) });
    return pending;
}

/**
 * @brief Builds a synthetic one-part assembly around a shape with no XCAF product structure.
 *
 * @param shape Shape to wrap; borrowed.
 * @param scope Conversion stage whose progress advances once per body and whose cancellation stops the build.
 * @return An assembly with a synthetic root assembly definition, one part occurrence and one shared part definition.
 */
vn::sptr<const vn::brep::Assembly> assemblyFromShape(const TopoDS_Shape& shape, vn::progress::ProgressScope& scope)
{
    if (scope.isCancelled()) {
        return {};
    }
    std::optional<PendingAssembly> pending = shapePendingAssembly(shape);
    if (!pending.has_value()) {
        return {};
    }
    return materializeAssembly(std::move(*pending), scope);
}

/**
 * @brief Converts one XCAF document's product-label graph into an immutable B-rep assembly source.
 *
 * @details
 * - The builder walks the label graph and records safe shared part references plus each part's body shapes into a
 *   `PendingAssembly`; it never builds a `Body` or touches backend geometry beyond copying shape handles. The caller
 *   can release the XCAF document and its process lock before `materializeAssembly()` builds body topology.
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
     * @brief Converts the document's free shape labels into a pending product graph.
     *
     * @param free_labels Top-level labels returned by the shape tool; borrowed.
     * @param scope       Conversion stage whose cancellation aborts the graph walk.
     * @return The pending graph, or no value when the label graph is invalid/empty or cancellation was observed.
     */
    std::optional<PendingAssembly> build(const NCollection_Sequence<TDF_Label>& free_labels,
                                         const vn::progress::ProgressScope& scope)
    {
        if (scope.isCancelled() || free_labels.IsEmpty() || shape_tool_.IsNull()) {
            return std::nullopt;
        }

        vn::brep::AssemblyId root_id;
        if (free_labels.Length() == 1) {
            const TDF_Label& free_label = free_labels.Value(1);
            const TDF_Label  definition = definitionLabel(free_label);
            if (!XCAFDoc_ShapeTool::IsReference(free_label) && XCAFDoc_ShapeTool::IsAssembly(definition)) {
                const std::optional<vn::brep::AssemblyId> built = assemblyForLabel(definition, scope);
                if (!built.has_value()) {
                    return std::nullopt;
                }
                root_id = *built;
            }
        }

        if (!root_id.isValid()) {
            root_id = next_assembly_id();
            std::vector<vn::brep::Occurrence> occurrences;
            occurrences.reserve(static_cast<std::size_t>(free_labels.Length()));
            for (int index = 1; index <= free_labels.Length(); ++index) {
                if (scope.isCancelled()) {
                    return std::nullopt;
                }
                const TDF_Label      free_label = free_labels.Value(index);
                const TDF_Label      definition = definitionLabel(free_label);
                vn::brep::Occurrence occurrence;
                occurrence.id        = next_occurrence_id();
                occurrence.name      = nodeName(free_label, definition);
                occurrence.transform = matrixFromLocation(XCAFDoc_ShapeTool::GetLocation(free_label));
                if (XCAFDoc_ShapeTool::IsAssembly(definition)) {
                    const std::optional<vn::brep::AssemblyId> built = assemblyForLabel(definition, scope);
                    if (!built.has_value()) {
                        return std::nullopt;
                    }
                    occurrence.target = *built;
                }
                else {
                    const std::optional<vn::brep::PartId> built = partForLabel(definition);
                    if (!built.has_value()) {
                        return std::nullopt;
                    }
                    occurrence.target = *built;
                }
                occurrences.push_back(std::move(occurrence));
            }
            definitions_.push_back(vn::make_shared<vn::brep::AssemblyDefinition>(
              root_id, vn::String(), std::move(occurrences)));
        }

        if (definitions_.empty() || pending_parts_.empty()) {
            return std::nullopt;
        }
        PendingAssembly pending;
        pending.root        = root_id;
        pending.definitions = std::move(definitions_);
        pending.parts       = std::move(pending_parts_);
        return pending;
    }

  private:
    /// Removes one recursion-cycle marker on every exit from assemblyForLabel().
    struct ActiveLabelGuard {
        std::unordered_set<TDF_Label>& labels; ///< Active-label set borrowed from the builder.
        TDF_Label                      label;  ///< Label whose marker is removed.

        ~ActiveLabelGuard()
        {
            labels.erase(label);
        }
    };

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

    /// Records the shared part definition id and its body shapes for a shape label, creating it once.
    std::optional<vn::brep::PartId> partForLabel(const TDF_Label& definition)
    {
        if (const auto found = part_by_label_.find(definition); found != part_by_label_.end()) {
            return found->second;
        }

        TopoDS_Shape shape = XCAFDoc_ShapeTool::GetShape(definition);
        if (shape.IsNull()) {
            return std::nullopt;
        }
        if (!shape.Location().IsIdentity()) {
            shape = shape.Located(TopLoc_Location());
        }

        std::vector<TopoDS_Shape> body_shapes;
        collectBodyShapes(shape, body_shapes);
        if (body_shapes.empty()) {
            return std::nullopt;
        }

        const vn::brep::PartId part_id = next_part_id();
        pending_parts_.push_back(PendingPart{ part_id, nameOfLabel(definition), std::move(body_shapes) });
        part_by_label_.emplace(definition, part_id);
        return part_id;
    }

    /// Builds one shared assembly definition recursively; cycles refuse the conversion.
    std::optional<vn::brep::AssemblyId> assemblyForLabel(const TDF_Label& definition,
                                                         const vn::progress::ProgressScope& scope)
    {
        if (scope.isCancelled()) {
            return std::nullopt;
        }
        if (const auto found = assembly_by_label_.find(definition); found != assembly_by_label_.end()) {
            return found->second;
        }
        if (!active_labels_.insert(definition).second) {
            return std::nullopt; // product-structure cycle
        }
        ActiveLabelGuard guard{ active_labels_, definition };

        NCollection_Sequence<TDF_Label> components;
        if (!XCAFDoc_ShapeTool::GetComponents(definition, components, false)) {
            return std::nullopt;
        }

        std::vector<vn::brep::Occurrence> occurrences;
        occurrences.reserve(static_cast<std::size_t>(components.Length()));
        for (int index = 1; index <= components.Length(); ++index) {
            if (scope.isCancelled()) {
                return std::nullopt;
            }
            const TDF_Label       component = components.Value(index);
            const TDF_Label       referred  = definitionLabel(component);
            vn::brep::Occurrence  occurrence;
            occurrence.id        = next_occurrence_id();
            occurrence.name      = nodeName(component, referred);
            occurrence.transform = matrixFromLocation(XCAFDoc_ShapeTool::GetLocation(component));
            if (XCAFDoc_ShapeTool::IsAssembly(referred)) {
                const std::optional<vn::brep::AssemblyId> built = assemblyForLabel(referred, scope);
                if (!built.has_value()) {
                    return std::nullopt;
                }
                occurrence.target = *built;
            }
            else {
                const std::optional<vn::brep::PartId> built = partForLabel(referred);
                if (!built.has_value()) {
                    return std::nullopt;
                }
                occurrence.target = *built;
            }
            occurrences.push_back(std::move(occurrence));
        }

        const vn::brep::AssemblyId assembly_id = next_assembly_id();
        definitions_.push_back(vn::make_shared<vn::brep::AssemblyDefinition>(
          assembly_id, nameOfLabel(definition), std::move(occurrences)));
        assembly_by_label_.emplace(definition, assembly_id);
        return assembly_id;
    }

    occ::handle<XCAFDoc_ShapeTool> shape_tool_;
    std::unordered_map<TDF_Label, vn::brep::PartId>            part_by_label_;
    std::unordered_map<TDF_Label, vn::brep::AssemblyId>        assembly_by_label_;
    std::vector<PendingPart>                                   pending_parts_;
    std::vector<vn::sptr<const vn::brep::AssemblyDefinition>> definitions_;
    std::unordered_set<TDF_Label>                              active_labels_;
    std::uint64_t                                              next_part_{ 1u };
    std::uint64_t                                              next_assembly_{ 1u };
    std::uint64_t                                              next_occurrence_{ 1u };
};

/**
 * @brief Extracts a pending product graph from a transferred XCAF document.
 *
 * @param document XCAF document holding the product labels; borrowed.
 * @param scope    Load reporting band whose cancellation aborts the graph walk.
 * @return The pending graph, or no value when no product/body shape could be extracted or cancellation was observed.
 */
std::optional<PendingAssembly> pendingAssemblyFromXcafDocument(const occ::handle<TDocStd_Document>& document,
                                                               const vn::progress::ProgressScope& scope)
{
    if (scope.isCancelled() || document.IsNull()) {
        return std::nullopt;
    }
    const occ::handle<XCAFDoc_ShapeTool> shape_tool = XCAFDoc_DocumentTool::ShapeTool(document->Main());
    if (shape_tool.IsNull()) {
        return std::nullopt;
    }
    NCollection_Sequence<TDF_Label> free_labels;
    shape_tool->GetFreeShapes(free_labels);
    XcafAssemblyBuilder builder(shape_tool);
    return builder.build(free_labels, scope);
}

/// Configures an IGES XCAF reader with the modes the source conversion consumes.
void configureIgesXcafReader(IGESCAFControl_Reader& reader)
{
    reader.SetNameMode(true);
    reader.SetColorMode(false);
    reader.SetLayerMode(false);
}

/**
 * @brief Reads one XCAF product document, splits its read/conversion bands and converts it into an assembly source.
 *
 * @details
 * - `parseAndTranslate()` owns `kParseShare` of @p scope for the parse and `transfer_share` for the OCCT transfer;
 *   `kAssemblyConversionShare` is retained for converting labels into source bodies and topology. The conversion
 *   stage reports progress per body and observes cancellation between bodies.
 *
 * @tparam Reader    Product-aware OCCT reader type (`STEPCAFControl_Reader` or `IGESCAFControl_Reader`).
 * @tparam Configure Callable `(Reader&) -> void` applying the reader's modes and parameters.
 * @tparam Parse     Callable `(Reader&, ProgressScope&) -> bool` parsing the source into the reader.
 *
 * @param scope        The load's reporting band.
 * @param parse_length Local length of the parse stage.
 * @param format_label Stage label for the trace markers (`STEP assembly` / `IGES assembly`); borrowed.
 * @param configure    Applies reader modes before parsing.
 * @param parse        Parses the source and reports through the parse stage.
 * @return The assembly source, or null on parse/transfer/conversion failure or cancellation.
 */
template <typename Reader, typename Configure, typename Parse>
vn::sptr<const vn::brep::Assembly> readXcafAssembly(vn::progress::ProgressScope& scope, double parse_length,
                                                    const char* format_label, Configure&& configure, Parse&& parse)
{
    if (scope.isCancelled()) {
        return {};
    }

    std::optional<PendingAssembly> pending;
    {
        XcafDocumentScope document_scope;
        if (!document_scope.isValid()) {
            VN_LOGT("brepio: {} document failed", format_label);
            return {};
        }

        Reader reader;
        configure(reader);
        const bool read = parseAndTranslate(
          scope, parse_length, 1.0 - kParseShare - kAssemblyConversionShare, format_label,
          [&](vn::progress::ProgressScope& parse_stage) { return parse(reader, parse_stage); },
          [&](const Message_ProgressRange& range) { return reader.Transfer(document_scope.document(), range); });
        if (!read || scope.isCancelled()) {
            return {};
        }
        pending = pendingAssemblyFromXcafDocument(document_scope.document(), scope);
        if (!pending.has_value() || scope.isCancelled()) {
            VN_LOGT("brepio: {} extract failed", format_label);
            return {};
        }
        VN_LOGT("brepio: {} extract done", format_label);
    }

    vn::progress::ProgressScope conversion_stage(scope.next(kAssemblyConversionShare), {}, 1.0);
    vn::sptr<const vn::brep::Assembly> assembly = materializeAssembly(std::move(*pending), conversion_stage);
    if (conversion_stage.isCancelled() || assembly == nullptr) {
        VN_LOGT("brepio: {} convert failed", format_label);
        return {};
    }
    VN_LOGT("brepio: {} convert done", format_label);
    return assembly;
}

/**
 * @brief Reads a STEP stream through the XCAF product path into an assembly source.
 *
 * @param in          Stream holding the STEP document.
 * @param name        Synthetic document name for diagnostics.
 * @param byte_length Document length in bytes; 0 when unknown.
 * @param scope       The load's reporting band.
 * @return The assembly source, or null on parse/transfer/conversion failure or cancellation.
 */
vn::sptr<const vn::brep::Assembly> readStepAssembly(std::istream& in, const char* name, std::uint64_t byte_length,
                                                    vn::progress::ProgressScope& scope)
{
    // Tessellated shapes are a fallback for STEP files without B-rep only; exact B-rep faces must not import a
    // file-supplied mesh (the display projection rebuilds its own mesh). UTF-8 keeps product names stable.
    const DESTEP_Parameters parameters = stepReadParameters();

    const bool   report_progress = byte_length > 0U;
    const double parse_length    = report_progress ? static_cast<double>(byte_length) : 1.0;
    return readXcafAssembly<STEPCAFControl_Reader>(
      scope, parse_length, "STEP assembly",
      [](STEPCAFControl_Reader& reader) {
          reader.SetNameMode(true);
          reader.SetColorMode(false);
          reader.SetLayerMode(false);
          reader.SetPropsMode(false);
          reader.SetMetaMode(false);
          reader.SetGDTMode(false);
          reader.SetMatMode(false);
          reader.SetViewMode(false);
          reader.SetSHUOMode(false);
          reader.SetProductMetaMode(false);
      },
      [&](STEPCAFControl_Reader& reader, vn::progress::ProgressScope& parse_stage) {
          return parseStepStream(in, name, byte_length, parse_stage,
                                 [&](const char* stream_name, std::istream& stream) {
                                     return reader.ChangeReader().ReadStream(stream_name, parameters, stream) ==
                                            IFSelect_RetDone;
                                 });
      });
}

/**
 * @brief Reads an IGES file through the XCAF product path into an assembly source.
 *
 * @param utf8_path UTF-8 file path; borrowed.
 * @param scope     The load's reporting band.
 * @return The assembly source, or null on parse/transfer/conversion failure or cancellation.
 */
vn::sptr<const vn::brep::Assembly> readIgesAssemblyFile(const std::string& utf8_path,
                                                        vn::progress::ProgressScope& scope)
{
    return readXcafAssembly<IGESCAFControl_Reader>(
      scope, 1.0, "IGES assembly", configureIgesXcafReader,
      [&](IGESCAFControl_Reader& reader, vn::progress::ProgressScope&) {
          return reader.ReadFile(utf8_path.c_str()) == IFSelect_RetDone;
      });
}

/**
 * @brief Reads an IGES stream through the XCAF product path into an assembly source.
 *
 * @details
 * - OCCT 8's IGES library has no stream read: `ReadStream` refuses the stream, so the read yields no assembly. The
 *   path entry is the supported IGES source.
 *
 * @param in    Stream holding the IGES document.
 * @param scope The load's reporting band.
 * @return The assembly source, or null (including OCCT 8's unsupported stream read).
 */
vn::sptr<const vn::brep::Assembly> readIgesAssemblyStream(std::istream& in, vn::progress::ProgressScope& scope)
{
    return readXcafAssembly<IGESCAFControl_Reader>(
      scope, 1.0, "IGES assembly", configureIgesXcafReader,
      [&](IGESCAFControl_Reader& reader, vn::progress::ProgressScope&) {
          return reader.ReadStream(kIgesStreamName, in) == IFSelect_RetDone;
      });
}

/**
 * @brief Reads a non-XCAF shape into a synthetic assembly with a dedicated conversion band.
 *
 * @tparam ReadShape Callable `(ProgressScope&) -> TopoDS_Shape`.
 *
 * @param scope      The load's reporting band.
 * @param read_shape Reads the backend shape with the reader band's scope.
 * @return The assembly source, or null when the shape read produced none or cancellation stopped either stage.
 */
template <typename ReadShape>
vn::sptr<const vn::brep::Assembly> readSyntheticAssembly(vn::progress::ProgressScope& scope, ReadShape&& read_shape)
{
    if (scope.isCancelled()) {
        return {};
    }
    TopoDS_Shape shape;
    {
        vn::progress::ProgressScope read_stage(scope.next(1.0 - kAssemblyConversionShare), {}, 1.0);
        shape = read_shape(read_stage);
        if (read_stage.isCancelled() || shape.IsNull()) {
            return {};
        }
    }
    vn::progress::ProgressScope conversion_stage(scope.next(kAssemblyConversionShare), {}, 1.0);
    VN_LOGT("brepio: BREP assembly convert start");
    vn::sptr<const vn::brep::Assembly> assembly = assemblyFromShape(shape, conversion_stage);
    if (conversion_stage.isCancelled() || assembly == nullptr) {
        VN_LOGT("brepio: BREP assembly convert failed");
        return {};
    }
    VN_LOGT("brepio: BREP assembly convert done");
    return assembly;
}

} // namespace

vn::sptr<const vn::brep::Assembly> readAssemblyFromFile(const std::filesystem::path& file_path, BrepFormat format,
                                                        vn::progress::ProgressScope& scope)
{
    switch (format) {
    case BrepFormat::Step: {
        std::ifstream file(file_path, std::ios::binary);
        if (!file) {
            return {};
        }
        std::error_code   size_ec;
        const auto        size      = std::filesystem::file_size(file_path, size_ec);
        const std::string utf8_name = utf8Path(file_path);
        return readStepAssembly(file, utf8_name.c_str(), size_ec ? 0U : static_cast<std::uint64_t>(size), scope);
    }
    case BrepFormat::Iges:
        return readIgesAssemblyFile(utf8Path(file_path), scope);
    case BrepFormat::Brep:
        return readSyntheticAssembly(scope, [&](vn::progress::ProgressScope& read_stage) {
            return readShapeFromFile(file_path, format, read_stage);
        });
    case BrepFormat::Unknown:
        break;
    }
    return {};
}

vn::sptr<const vn::brep::Assembly> readAssemblyFromStream(std::istream& in, std::uint64_t byte_length,
                                                          BrepFormat format, vn::progress::ProgressScope& scope)
{
    switch (format) {
    case BrepFormat::Step:
        return readStepAssembly(in, kStepStreamName, byte_length, scope);
    case BrepFormat::Iges:
        return readIgesAssemblyStream(in, scope);
    case BrepFormat::Brep:
        return readSyntheticAssembly(scope, [&](vn::progress::ProgressScope& read_stage) {
            return readShapeFromStream(in, byte_length, format, read_stage);
        });
    case BrepFormat::Unknown:
        break;
    }
    return {};
}

} // namespace detail

VN_BREPIO_NS_END

#endif // defined(VN_BREPIO_HAS_OCCT)
