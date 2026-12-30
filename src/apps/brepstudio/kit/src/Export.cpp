#include <brepstudio/kit/Export.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include <vine/Colorf.hpp>
#include <vine/String.hpp>
#include <vine/io/IoError.hpp>
#include <vine/meshio/MeshExporter.hpp>
#include <vine/models/ColorMaterial.hpp>
#include <vine/models/ModelSubset.hpp>
#include <vine/models/Shape.hpp>

namespace brepstudio::kit
{

namespace
{

/// Linear RGBA colors cycled across exported part nodes in `MeshExportMaterialMode::PerPart`.
constexpr std::array<vn::Colorf, 8> kPartMaterialPalette = {
    vn::Colorf(0.72f, 0.23f, 0.18f, 1.0f), // red
    vn::Colorf(0.18f, 0.42f, 0.72f, 1.0f), // blue
    vn::Colorf(0.20f, 0.56f, 0.25f, 1.0f), // green
    vn::Colorf(0.72f, 0.46f, 0.12f, 1.0f), // amber
    vn::Colorf(0.45f, 0.25f, 0.68f, 1.0f), // violet
    vn::Colorf(0.12f, 0.52f, 0.54f, 1.0f), // teal
    vn::Colorf(0.68f, 0.28f, 0.47f, 1.0f), // rose
    vn::Colorf(0.42f, 0.43f, 0.18f, 1.0f), // olive
};

/// Longest byte count kept from a part node's name inside the derived material name.
constexpr std::size_t kMaxPartLabelBytes = 48u;

/**
 * @brief Turns a part node's name into the readable label of its derived material.
 *
 * @details
 * - Valid UTF-8 text keeps its non-ASCII code points so Chinese or mixed names stay readable; ASCII letters, digits,
 *   '.', '-' and '_' survive, other ASCII bytes become '_'. Leading and trailing '_' are trimmed and the result is
 *   capped at @ref kMaxPartLabelBytes on a UTF-8 code-point boundary so a very long node name cannot dominate the
 *   file. An empty, wholly unsafe or non-UTF-8 name yields an empty label, leaving just `part_<ordinal>`.
 *
 * @param node_name Source node name (UTF-8); may be empty.
 * @return Sanitized label; empty when nothing usable remains.
 */
std::string sanitizedPartLabel(const vn::String& node_name)
{
    const std::string_view node_text = node_name.std_str_view();
    if (!vn::isValidUtf8(node_text)) {
        return {};
    }
    std::string label;
    label.reserve(node_text.size());
    for (const char character : node_text) {
        const auto byte = static_cast<unsigned char>(character);
        if (byte >= 0x80u) {
            label.push_back(character); // valid UTF-8 sequence: keep the part's text readable
            continue;
        }
        const bool safe = (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') ||
                          (byte >= '0' && byte <= '9') || byte == '.' || byte == '-' || byte == '_';
        label.push_back(safe ? character : '_');
    }
    const std::size_t first = label.find_first_not_of('_');
    if (first == std::string::npos) {
        return {};
    }
    if (first > 0u) {
        label.erase(0u, first);
    }
    while (!label.empty() && label.back() == '_') {
        label.pop_back();
    }
    if (label.size() > kMaxPartLabelBytes) {
        std::size_t kept = kMaxPartLabelBytes;
        while (kept > 0u && (static_cast<unsigned char>(label[kept]) & 0xC0u) == 0x80u) {
            --kept;
        }
        label.resize(kept);
        while (!label.empty() && label.back() == '_') {
            label.pop_back();
        }
    }
    return label;
}

/**
 * @brief Builds the unique, format-safe material name for one exported part node.
 *
 * @details
 * - The ordinal makes the name unique even when two nodes share a name or have an empty name; the sanitized label
 *   from `sanitizedPartLabel()` keeps it readable. The derived name is format-safe text while the model node keeps
 *   its UTF-8 name.
 *
 * @param ordinal   One-based material ordinal in the derived model's node/mesh order.
 * @param node_name Source node name (UTF-8); may be empty.
 * @return The material name, for example `part_1_first` or `part_2_零件`.
 */
std::string partMaterialName(const std::size_t ordinal, const vn::String& node_name)
{
    std::string       name  = "part_" + std::to_string(ordinal);
    const std::string label = sanitizedPartLabel(node_name);
    if (!label.empty()) {
        name += '_';
        name += label;
    }
    return name;
}

/**
 * @brief Replaces every face-bearing node's entry materials with one derived material per node.
 *
 * @details
 * - Node/material order is the derived model's node order, so names and palette colors are deterministic for one
 *   export. Each node's entries share one new `ColorMaterial`; entries are copied so two nodes that shared a source
 *   entry get distinct materials while still sharing the source mesh pointer. Nodes without meshes (root/assembly
 *   nodes) consume no material.
 *
 * @param model Derived export model to decorate in place.
 */
void applyPartMaterials(vn::models::Model& model)
{
    const std::vector<vn::models::Model::Entry> source_entries = model.meshes();
    std::vector<vn::models::Model::Node>        nodes          = model.nodes();
    std::vector<vn::models::Model::Entry>       entries;
    std::size_t                                 entry_count = 0u;
    for (const vn::models::Model::Node& node : nodes) {
        entry_count += node.meshes.size();
    }
    entries.reserve(entry_count);

    std::size_t ordinal = 0u;
    for (vn::models::Model::Node& node : nodes) {
        if (node.meshes.empty()) {
            continue;
        }
        ++ordinal;
        auto material = vn::make_shared<vn::models::ColorMaterial>(
          kPartMaterialPalette[(ordinal - 1u) % kPartMaterialPalette.size()]);
        material->setName(vn::String::fromUtf8(partMaterialName(ordinal, node.name)));

        std::vector<std::uint32_t> node_meshes;
        node_meshes.reserve(node.meshes.size());
        for (const std::uint32_t entry_index : node.meshes) {
            vn::models::Model::Entry entry = source_entries[entry_index];
            entry.material                 = material;
            node_meshes.push_back(static_cast<std::uint32_t>(entries.size()));
            entries.push_back(std::move(entry));
        }
        node.meshes = std::move(node_meshes);
    }

    model.setNodes(std::move(nodes));
    model.setMeshes(std::move(entries));
}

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
 * @brief Resolves one placed body against the source and projection.
 *
 * @param assembly  Source assembly.
 * @param topology  Projection sidecar.
 * @param owner     Placed body to resolve.
 * @param node_out  Receives the projected model node index.
 * @param body_out  Receives the body record.
 * @param reason    Receives a refusal reason.
 * @return true when the owner names a projected body of the source assembly.
 */
bool resolveBodyOwner(const vn::brep::Assembly& assembly, const vn::brep::AssemblyTopology& topology,
                      const vn::brep::PlacedBody& owner, std::uint32_t& node_out,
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
    if (!display.matches(assembly)) {
        result.reason = vn::String::fromUtf8("the display projection does not match its source assembly");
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

        for (const vn::brep::PlacedBody& owner : options.selection.bodies) {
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
    if (options.material_mode == MeshExportMaterialMode::PerPart) {
        applyPartMaterials(*built);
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
