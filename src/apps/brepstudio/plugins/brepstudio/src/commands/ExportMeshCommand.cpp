#include "ExportMeshCommand.hpp"

#include <filesystem>
#include <span>
#include <string_view>
#include <vector>

#include <brepstudio/kit/Export.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/meshio/MeshFormat.hpp>

#include "BrepCommandSupport.hpp"
#include "BrepDocument.hpp"
#include "BrepRenderView.hpp"

namespace brepstudio
{

VN_OBJECT_META_IMPL(ExportMeshCommand, vn::appfw::Command)

namespace
{

/**
 * @brief The output parameter of one format's spelling: the path, restricted to that format's extension.
 *
 * @param info Static facts of the format this spelling writes.
 * @return The parameter, ready to place in that spelling's table.
 */
vn::appfw::CommandParameter outputParameter(const vn::meshio::MeshFormatInfo& info)
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;

    CommandParameter output;
    output.name             = u8"output";
    output.kind             = CommandParameterKind::File;
    output.require_existing = false;
    output.position         = 0;
    output.required         = true;
    output.description      = vn::appfw::translate("brepstudio", "Output mesh file (created or overwritten)");
    if (info.extension[0] != '\0') {
        output.extensions.push_back(vn::String::fromUtf8(info.extension));
    }
    return output;
}

} // namespace

vn::String ExportMeshCommand::group() const
{
    return vn::appfw::translate("brepstudio", "Document");
}

vn::String ExportMeshCommand::description() const
{
    return vn::appfw::translate("brepstudio", "Export the current B-rep document as a mesh file");
}

vn::appfw::CommandRequirements ExportMeshCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(BrepDocument::kTypeId) };
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> ExportMeshCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;
    using vn::appfw::CommandValue;

    std::vector<CommandParameterSet> sets;
    for (const vn::meshio::MeshFormat format : vn::meshio::allFormats()) {
        const vn::meshio::MeshFormatInfo& info = vn::meshio::formatInfo(format);

        CommandParameterSet set;
        set.name       = vn::String::fromUtf8(vn::meshio::formatName(format));
        set.parameters = { outputParameter(info) };

        if (info.has_encoding) {
            CommandParameter encoding;
            encoding.name          = u8"encoding";
            encoding.kind          = CommandParameterKind::Choice;
            encoding.choices       = { u8"binary", u8"text" };
            encoding.default_value = CommandValue(u8"binary");
            encoding.description   = vn::appfw::translate("brepstudio", "Binary or text output");
            set.parameters.push_back(std::move(encoding));
        }

        CommandParameter scope;
        scope.name          = u8"scope";
        scope.kind          = CommandParameterKind::Choice;
        scope.choices       = { u8"all", u8"visible", u8"selected" };
        scope.default_value = CommandValue(u8"all");
        scope.description   = vn::appfw::translate("brepstudio", "Export all occurrences, visible occurrences or the current selection");
        set.parameters.push_back(std::move(scope));

        CommandParameter materials;
        materials.name          = u8"materials";
        materials.kind          = CommandParameterKind::Choice;
        materials.choices       = { u8"single", u8"per_part" };
        materials.default_value = CommandValue(u8"single");
        materials.description   = vn::appfw::translate("brepstudio", "Use one material for the whole model or one material per part");
        set.parameters.push_back(std::move(materials));

        sets.push_back(std::move(set));
    }
    return sets;
}

std::vector<vn::appfw::CommandOutput> ExportMeshCommand::outputs() const
{
    vn::appfw::CommandOutput written;
    written.name  = u8"output";
    written.shape = vn::appfw::CommandShape::leaf(vn::appfw::CommandParameterKind::File);
    return { written };
}

vn::async::Task<vn::appfw::CommandResult> ExportMeshCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    BrepDocument* document = targetBrepDocument(context);
    if (document == nullptr || document->assembly() == nullptr || document->display() == nullptr) {
        co_return noBrepDocument();
    }

    const vn::appfw::CommandArguments& args = context->arguments();

    const vn::meshio::MeshFormat format = kit::meshFormatFromName(args.setName());
    if (format == vn::meshio::MeshFormat::Unknown) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate("brepstudio", "Unknown output format"));
    }

    const auto output = args.value<vn::String>(u8"output");
    if (!output.has_value()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate("brepstudio", "export_mesh needs an output path"));
    }
    const std::filesystem::path path(output->as_std_u8str());

    bool text = false;
    if (const auto encoding = args.value<vn::String>(u8"encoding"); encoding.has_value()) {
        text = encoding->as_std_u8str() == u8"text";
    }

    kit::MeshExportOptions options;
    const vn::String      scope = args.value<vn::String>(u8"scope").value_or(vn::String(u8"all"));
    if (scope.as_std_u8str() == u8"all") {
        options.scope = kit::MeshExportScope::All;
    }
    else if (scope.as_std_u8str() == u8"visible") {
        options.scope = kit::MeshExportScope::Visible;
    }
    else if (scope.as_std_u8str() == u8"selected") {
        options.scope = kit::MeshExportScope::Selected;
    }
    else {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate("brepstudio", "Unknown export scope"));
    }

    const vn::String materials = args.value<vn::String>(u8"materials").value_or(vn::String(u8"single"));
    if (materials.as_std_u8str() == u8"single") {
        options.material_mode = kit::MeshExportMaterialMode::Single;
    }
    else if (materials.as_std_u8str() == u8"per_part") {
        options.material_mode = kit::MeshExportMaterialMode::PerPart;
    }
    else {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate("brepstudio", "Unknown export material mode"));
    }

    if (options.scope == kit::MeshExportScope::Visible) {
        if (BrepRenderView* view = targetBrepView(context)) {
            options.selection.hidden_occurrences = view->hiddenOccurrences();
        }
    }
    else if (options.scope == kit::MeshExportScope::Selected) {
        BrepRenderView* view = targetBrepView(context);
        if (view == nullptr) {
            co_return vn::appfw::CommandResult(
              vn::appfw::CommandStatus::NotApplicable,
              vn::appfw::translate("brepstudio", "No 3D view to take the selection from"));
        }
        const BrepSelection& selection = view->selection();
        const std::span<const vn::brep::OccurrencePath> occurrences = selection.selectedOccurrences();
        options.selection.occurrences.assign(occurrences.begin(), occurrences.end());
        const std::span<const PlacedBody> bodies = selection.selectedBodies();
        options.selection.bodies.assign(bodies.begin(), bodies.end());
        options.selection.faces = selection.selectedElements(ElementKind::Face);
        if (options.selection.occurrences.empty() && options.selection.bodies.empty() &&
            options.selection.faces.empty()) {
            if (selection.count(ElementKind::Edge) > 0u) {
                co_return vn::appfw::CommandResult(
                  vn::appfw::CommandStatus::NotApplicable,
                  vn::appfw::translate("brepstudio", "Edge selection cannot be exported as a mesh; select faces, bodies or occurrences"));
            }
            if (selection.count(ElementKind::Vertex) > 0u || selection.count(ElementKind::Shell) > 0u) {
                co_return vn::appfw::CommandResult(
                  vn::appfw::CommandStatus::NotApplicable,
                  vn::appfw::translate("brepstudio", "This selection domain cannot be exported as a mesh"));
            }
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                               vn::appfw::translate("brepstudio", "Nothing is selected"));
        }
    }

    const kit::MeshExportResult result =
      kit::exportMesh(*document->assembly(), *document->display(), path, format, text, options);
    if (!result.ok) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, result.reason);
    }

    vn::appfw::CommandResult done(vn::appfw::CommandStatus::Success);
    done.setOutput(u8"output", vn::appfw::CommandValue(vn::String(path.u8string())));
    co_return done;
}

} // namespace brepstudio
