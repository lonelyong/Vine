#include <brepstudio/kit/Export.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <unordered_set>
#include <utility>
#include <vector>

#include <vine/io/IoError.hpp>
#include <vine/meshio/MeshExporter.hpp>
#include <vine/models/ModelSubset.hpp>
#include <vine/models/Shape.hpp>

namespace brepstudio::kit
{

namespace
{

/**
 * @brief Reports whether one model entry carries triangles a mesh export can write.
 *
 * @param entry Model entry to inspect.
 * @return true when the entry has a triangle-bearing mesh; false for null or line entries.
 */
bool isFaceEntry(const vn::models::Model::Entry& entry)
{
    return entry.mesh != nullptr && entry.mesh->shapeType() != vn::models::ShapeType::LineMesh &&
           entry.mesh->triangleCount() > 0u;
}

/**
 * @brief Reports whether @p path or one of its ancestor paths is in @p hidden.
 *
 * @param hidden Hidden occurrence paths.
 * @param path   Occurrence path to test.
 * @return true when the path is hidden directly or through an ancestor.
 */
bool isHiddenPath(const std::unordered_set<vn::brep::OccurrencePath, vn::brep::OccurrencePathHash>& hidden,
                  const vn::brep::OccurrencePath& path)
{
    if (hidden.empty()) {
        return false;
    }
    if (hidden.contains(vn::brep::OccurrencePath{})) {
        return true;
    }
    std::vector<vn::brep::OccurrenceId> prefix;
    prefix.reserve(path.depth());
    for (const vn::brep::OccurrenceId id : path.ids()) {
        prefix.push_back(id);
        if (hidden.contains(vn::brep::OccurrencePath(prefix))) {
            return true;
        }
    }
    return false;
}

/**
 * @brief Includes every triangle-bearing entry of @p model in @p subset.
 *
 * @param subset Subset plan to extend.
 * @param model  Source model whose entries are inspected.
 */
void includeAllFaceEntries(vn::models::ModelSubset& subset, const vn::models::Model& model)
{
    for (std::uint32_t entry = 0u; entry < model.meshes().size(); ++entry) {
        if (isFaceEntry(model.meshes()[entry])) {
            subset.includeEntry(entry);
        }
    }
}

/**
 * @brief Resolves one placed body owner against the source and projection.
 *
 * @param assembly  Source assembly.
 * @param topology  Projection sidecar.
 * @param owner     Occurrence/part/body owner to resolve.
 * @param node_out  Receives the projected model node index.
 * @param body_out  Receives the body record.
 * @param reason    Receives a refusal reason.
 * @return true when the owner names a projected body of the source assembly.
 */
bool resolveBodyOwner(const vn::brep::Assembly& assembly, const vn::brep::AssemblyTopology& topology,
                      const vn::brep::ElementOwner& owner, std::uint32_t& node_out,
                      vn::rptr<const vn::brep::AssemblyBodyRecord>& body_out, vn::String& reason)
{
    const std::optional<std::uint32_t> node = topology.nodeIndex(owner.occurrence);
    if (!node.has_value()) {
        reason = vn::String::fromUtf8("the selected occurrence is not in the current projection");
        return false;
    }
    const std::span<const vn::brep::AssemblyNodeRecord> nodes = topology.nodeRecords();
    if (*node >= nodes.size() || nodes[*node].part != owner.part) {
        reason = vn::String::fromUtf8("the selected body owner does not match the projected occurrence");
        return false;
    }
    body_out = topology.body(owner.part, owner.body);
    if (body_out == nullptr || body_out->topology_map == nullptr) {
        reason = vn::String::fromUtf8("the selected body is not in the current projection");
        return false;
    }
    const vn::rptr<const vn::brep::Part> part = assembly.part(owner.part);
    if (part == nullptr || part->body(owner.body) == nullptr) {
        reason = vn::String::fromUtf8("the selected body is not in the source assembly");
        return false;
    }
    node_out = *node;
    return true;
}

} // namespace

MeshExportModelResult buildMeshExportModel(const vn::brep::Assembly& assembly,
                                           const vn::brep::TessellatedAssembly& display,
                                           const MeshExportOptions& options)
{
    MeshExportModelResult result;
    if (display.model == nullptr || display.topology == nullptr) {
        result.reason = vn::String::fromUtf8("the document has no display projection");
        return result;
    }
    if (!display.topology->matchesModel(*display.model)) {
        result.reason = vn::String::fromUtf8("the display projection does not fit its source model");
        return result;
    }

    const vn::models::Model&                 model    = *display.model;
    const vn::brep::AssemblyTopology&        topology = *display.topology;
    const std::span<const vn::brep::AssemblyNodeRecord> node_records = topology.nodeRecords();
    vn::models::ModelSubset                  subset(model);

    switch (options.scope) {
    case MeshExportScope::All:
        subset.includeAllNodes();
        includeAllFaceEntries(subset, model);
        break;
    case MeshExportScope::Visible: {
        std::unordered_set<vn::brep::OccurrencePath, vn::brep::OccurrencePathHash> hidden;
        hidden.reserve(options.selection.hidden_occurrences.size());
        for (const vn::brep::OccurrencePath& path : options.selection.hidden_occurrences) {
            hidden.insert(path);
        }
        for (std::uint32_t node = 0u; node < node_records.size(); ++node) {
            if (!isHiddenPath(hidden, node_records[node].path)) {
                subset.includeNode(node);
            }
        }
        includeAllFaceEntries(subset, model);
        break;
    }
    case MeshExportScope::Selected: {
        struct FaceSelection {
            std::uint32_t node{ 0 };
            std::uint32_t entry{ 0 };
            std::uint32_t first_triangle{ 0 };
            std::uint32_t triangle_count{ 0 };
        };
        struct BodySelection {
            std::uint32_t              node{ 0 };
            std::vector<std::uint32_t> entries;
        };

        std::vector<FaceSelection> faces;
        std::vector<BodySelection> bodies;
        std::vector<std::uint32_t> occurrence_nodes;
        bool                       has_selection = false;

        for (const vn::brep::ElementAddress& face : options.selection.faces) {
            if (face.kind != vn::brep::ElementKind::Face) {
                result.reason = vn::String::fromUtf8("only face elements can be exported as a mesh");
                return result;
            }
            std::uint32_t                                  node = 0u;
            vn::rptr<const vn::brep::AssemblyBodyRecord>   body_record = nullptr;
            if (!resolveBodyOwner(assembly, topology, face.owner, node, body_record, result.reason)) {
                return result;
            }
            const vn::rptr<const vn::brep::Part> part = assembly.part(face.owner.part);
            const vn::rptr<const vn::brep::Body> body = part != nullptr ? part->body(face.owner.body) : nullptr;
            if (body == nullptr) {
                result.reason = vn::String::fromUtf8("the selected face body is not in the source assembly");
                return result;
            }
            const std::optional<std::uint32_t> ordinal =
              body->topology().ordinalOf(vn::brep::ElementKind::Face, face.element);
            if (!ordinal.has_value() || *ordinal >= body_record->topology_map->faceCount()) {
                result.reason = vn::String::fromUtf8("the selected face is not in the source body");
                return result;
            }
            const vn::brep::ElementRecord& record = body_record->topology_map->face(*ordinal);
            if (!record.span.has_value() || record.span->count == 0u) {
                result.reason = vn::String::fromUtf8("the selected face has no tessellated geometry");
                return result;
            }
            const vn::brep::ElementSpan& span = *record.span;
            if (span.entry >= model.meshes().size() || !isFaceEntry(model.meshes()[span.entry])) {
                result.reason = vn::String::fromUtf8("the selected face span does not fit the display model");
                return result;
            }
            const std::uint64_t end = static_cast<std::uint64_t>(span.first_ordinal) + span.count;
            if (end > model.meshes()[span.entry].mesh->triangleCount()) {
                result.reason = vn::String::fromUtf8("the selected face span does not fit the display model");
                return result;
            }
            faces.push_back(FaceSelection{ node, span.entry, span.first_ordinal, span.count });
            has_selection = true;
        }

        for (const vn::brep::ElementOwner& owner : options.selection.bodies) {
            std::uint32_t                                node = 0u;
            vn::rptr<const vn::brep::AssemblyBodyRecord> body_record = nullptr;
            if (!resolveBodyOwner(assembly, topology, owner, node, body_record, result.reason)) {
                return result;
            }
            BodySelection selection;
            selection.node = node;
            for (const std::uint32_t entry : body_record->entries) {
                if (entry < model.meshes().size() && isFaceEntry(model.meshes()[entry])) {
                    selection.entries.push_back(entry);
                }
            }
            bodies.push_back(std::move(selection));
            has_selection = true;
        }

        for (const vn::brep::OccurrencePath& path : options.selection.occurrences) {
            const std::optional<std::uint32_t> node = topology.nodeIndex(path);
            if (!node.has_value()) {
                result.reason = vn::String::fromUtf8("the selected occurrence is not in the current projection");
                return result;
            }
            occurrence_nodes.push_back(*node);
            has_selection = true;
        }
        if (!has_selection) {
            result.reason = vn::String::fromUtf8("nothing is selected");
            return result;
        }

        // A selected occurrence includes its whole subtree, so its nodes take no per-node body/face filter: an
        // additive selection of an occurrence and one of its faces/bodies must keep the whole occurrence, not narrow
        // it to the narrower item. Likewise a selected body keeps whole body entries, so faces on that body are
        // already covered. Only the narrowest uncovered selection becomes a per-node filter.
        std::vector<bool>                          whole_nodes(model.nodes().size(), false);
        std::map<std::uint32_t, std::vector<std::uint32_t>> body_entries;
        for (const std::uint32_t root_node : occurrence_nodes) {
            subset.includeSubtree(root_node);
            std::vector<std::uint32_t> stack{ root_node };
            while (!stack.empty()) {
                const std::uint32_t node = stack.back();
                stack.pop_back();
                if (node >= model.nodes().size() || whole_nodes[node]) {
                    continue;
                }
                whole_nodes[node] = true;
                for (const std::uint32_t entry : model.nodes()[node].meshes) {
                    if (entry < model.meshes().size() && isFaceEntry(model.meshes()[entry])) {
                        subset.includeNodeEntry(node, entry);
                    }
                }
                for (const std::uint32_t child : model.nodes()[node].children) {
                    if (child < model.nodes().size()) {
                        stack.push_back(child);
                    }
                }
            }
        }
        for (const BodySelection& selection : bodies) {
            subset.includeNode(selection.node);
            if (selection.node >= whole_nodes.size() || whole_nodes[selection.node]) {
                continue;
            }
            std::vector<std::uint32_t>& covered = body_entries[selection.node];
            for (const std::uint32_t entry : selection.entries) {
                subset.includeNodeEntry(selection.node, entry);
                covered.push_back(entry);
            }
        }
        for (const FaceSelection& selection : faces) {
            subset.includeNode(selection.node);
            if (selection.node < whole_nodes.size() && whole_nodes[selection.node]) {
                continue;
            }
            if (const auto found = body_entries.find(selection.node); found != body_entries.end() &&
                std::find(found->second.begin(), found->second.end(), selection.entry) != found->second.end()) {
                continue;
            }
            for (std::uint32_t offset = 0u; offset < selection.triangle_count; ++offset) {
                subset.includeNodeTriangle(selection.node, selection.entry, selection.first_triangle + offset);
            }
        }
        break;
    }
    }

    std::optional<vn::models::Model> built = subset.build();
    if (!built.has_value()) {
        result.reason = vn::String::fromUtf8("the selection contains no mesh geometry");
        return result;
    }

    std::size_t triangles = 0u;
    for (const vn::models::Model::Node& node : built->nodes()) {
        for (const std::uint32_t entry : node.meshes) {
            if (entry < built->meshes().size() && built->meshes()[entry].mesh != nullptr) {
                triangles += built->meshes()[entry].mesh->triangleCount();
            }
        }
    }
    if (triangles == 0u) {
        result.reason = vn::String::fromUtf8("the selection contains no mesh geometry");
        return result;
    }

    result.nodes     = built->nodes().size();
    result.triangles = triangles;
    result.model     = vn::make_shared<vn::models::Model>(std::move(*built));
    result.ok        = true;
    return result;
}

MeshExportResult exportMesh(const vn::brep::Assembly& assembly, const vn::brep::TessellatedAssembly& display,
                            const std::filesystem::path& output, const vn::meshio::MeshFormat format,
                            const bool text, const MeshExportOptions& options)
{
    MeshExportResult result;
    if (format == vn::meshio::MeshFormat::Unknown) {
        result.reason = vn::String::fromUtf8("unknown mesh format");
        return result;
    }

    MeshExportModelResult built = buildMeshExportModel(assembly, display, options);
    if (!built.ok || built.model == nullptr) {
        result.reason = std::move(built.reason);
        return result;
    }

    vn::meshio::MeshExporter::Options exporter_options;
    exporter_options.encoding = text ? vn::meshio::MeshExporter::Encoding::Text
                                     : vn::meshio::MeshExporter::Encoding::Binary;
    vn::meshio::MeshExporter exporter(exporter_options);
    const vn::io::IoError    error = exporter.exportAs(*built.model, format, output);
    if (error != vn::io::IoError::Ok) {
        result.reason = vn::String::fromUtf8("could not write the mesh file (") +
                        vn::String::fromUtf8(vn::io::ioErrorName(error)) + vn::String::fromUtf8(")");
        return result;
    }

    result.nodes     = built.nodes;
    result.triangles = built.triangles;
    result.ok        = true;
    return result;
}

std::vector<vn::String> meshFormatNames()
{
    std::vector<vn::String> names;
    const std::span<const vn::meshio::MeshFormat> formats = vn::meshio::allFormats();
    names.reserve(formats.size());
    for (const vn::meshio::MeshFormat format : formats) {
        names.push_back(vn::String::fromUtf8(vn::meshio::formatName(format)));
    }
    return names;
}

vn::meshio::MeshFormat meshFormatFromName(const vn::String& name)
{
    const std::span<const vn::meshio::MeshFormat> formats = vn::meshio::allFormats();
    for (const vn::meshio::MeshFormat format : formats) {
        if (name == vn::String::fromUtf8(vn::meshio::formatName(format))) {
            return format;
        }
    }
    return vn::meshio::MeshFormat::Unknown;
}

} // namespace brepstudio::kit
