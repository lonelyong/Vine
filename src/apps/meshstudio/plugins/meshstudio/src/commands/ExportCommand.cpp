#include "ExportCommand.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>

#include <vine/appfw/Translation.hpp>
#include <vine/brep/TopologyMap.hpp>
#include <vine/io/IoError.hpp>
#include <vine/meshio/MeshFormat.hpp>
#include <vine/models/ModelSubset.hpp>
#include <meshstudio/kit/Operations.hpp>

#include "ModelCommandSupport.hpp"
#include "ModelDocument.hpp"
#include "ModelRenderView.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(ExportCommand, vn::appfw::Command)

namespace
{

/**
 * @brief The output parameter of one format's spelling: the path, restricted to that format's extension.
 *
 * @details
 * - The extension comes from `meshio::formatInfo()`, the row the caller's loop reads, so a format added to the
 *   exporter is offered here without a second list.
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
    output.description      = vn::appfw::translate("meshstudio", "Output mesh file (created or overwritten)");
    if (info.extension[0] != '\0') {
        output.extensions.push_back(vn::String::fromUtf8(info.extension));
    }
    return output;
}

} // namespace

vn::String ExportCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Mesh");
}

vn::String ExportCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Export the current model to a file");
}

vn::appfw::CommandRequirements ExportCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(ModelDocument::kTypeId) };
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> ExportCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;
    using vn::appfw::CommandValue;

    // One spelling per writable format: the first token names the format, and only the formats that HAVE a
    // binary/text variant declare `encoding`, so a spelling never offers an option it would ignore.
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
            encoding.description   = vn::appfw::translate("meshstudio", "Binary or text output");
            set.parameters.push_back(std::move(encoding));
        }

        CommandParameter scope;
        scope.name          = u8"scope";
        scope.kind          = CommandParameterKind::Choice;
        scope.choices       = { u8"all", u8"selected" };
        scope.default_value = CommandValue(u8"all");
        scope.description   = vn::appfw::translate("meshstudio", "Export the whole model or the current selection");
        set.parameters.push_back(std::move(scope));

        sets.push_back(std::move(set));
    }
    return sets;
}

std::vector<vn::appfw::CommandOutput> ExportCommand::outputs() const
{
    vn::appfw::CommandOutput written;
    written.name  = u8"output";
    written.shape = vn::appfw::CommandShape::leaf(vn::appfw::CommandParameterKind::File);
    return { written };
}

vn::async::Task<vn::appfw::CommandResult> ExportCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    ModelDocument* document = targetModel(context);
    if (document == nullptr || document->model() == nullptr) {
        co_return noModelDocument();
    }

    const vn::appfw::CommandArguments& args = context->arguments();

    // The selected spelling IS the target format: `export stl out.x` writes STL because stl was named, not because
    // the path happened to end in .stl.
    const vn::meshio::MeshFormat format = kit::formatFromName(args.setName());
    if (format == vn::meshio::MeshFormat::Unknown) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate("meshstudio", "Unknown output format"));
    }

    const auto output = args.value<vn::String>(u8"output");
    if (!output.has_value()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate("meshstudio", "export needs an output path"));
    }
    const std::filesystem::path path(output->as_std_u8str());

    bool text = false;
    if (const auto encoding = args.value<vn::String>(u8"encoding"); encoding.has_value()) {
        text = encoding->as_std_u8str() == u8"text";
    }

    const vn::String scope = args.value<vn::String>(u8"scope").value_or(vn::String(u8"all"));
    vn::sptr<vn::models::Model> export_model = document->sharedModel();
    if (scope.as_std_u8str() == u8"selected") {
        ModelRenderView* view = targetRenderView(context);
        if (view == nullptr) {
            co_return vn::appfw::CommandResult(
              vn::appfw::CommandStatus::NotApplicable,
              vn::appfw::translate("meshstudio", "No 3D view to take the selection from"));
        }
        vn::models::ModelSubset subset(*document->model());
        bool                    has_selection = false;
        if (const auto node = view->selectedNode(); node.has_value()) {
            subset.includeSubtree(*node);
            subset.includeAllEntries();
            has_selection = true;
        }
        else if (const std::span<const kit::TriangleRef> triangles = view->selectedTriangles(); !triangles.empty()) {
            for (const kit::TriangleRef& ref : triangles) {
                subset.includeEntry(ref.entry);
                subset.includeTriangle(ref.entry, ref.triangle);
            }
            subset.includeAllNodes();
            has_selection = true;
        }
        else if (!view->elementSelection().faces().empty()) {
            const vn::rptr<const vn::brep::TopologyMap> topology = document->topologyMap();
            if (topology == nullptr) {
                co_return vn::appfw::CommandResult(
                  vn::appfw::CommandStatus::NotApplicable,
                  vn::appfw::translate("meshstudio", "The selected faces have no tessellated geometry"));
            }
            bool has_geometry = false;
            view->elementSelection().faces().forEachSet([&](const std::size_t ordinal) {
                if (ordinal >= topology->faceCount()) {
                    return;
                }
                const vn::brep::ElementRecord& record = topology->face(static_cast<std::uint32_t>(ordinal));
                if (!record.span.has_value() || record.span->count == 0u) {
                    return;
                }
                subset.includeEntry(record.span->entry);
                for (std::uint32_t offset = 0u; offset < record.span->count; ++offset) {
                    subset.includeTriangle(record.span->entry, record.span->first_ordinal + offset);
                }
                has_geometry = true;
            });
            if (!has_geometry) {
                co_return vn::appfw::CommandResult(
                  vn::appfw::CommandStatus::NotApplicable,
                  vn::appfw::translate("meshstudio", "The selected faces have no tessellated geometry"));
            }
            subset.includeAllNodes();
            has_selection = true;
        }
        else if (!view->elementSelection().edges().empty()) {
            co_return vn::appfw::CommandResult(
              vn::appfw::CommandStatus::NotApplicable,
              vn::appfw::translate("meshstudio", "Edge selection cannot be exported as a mesh; select faces, triangles or a part"));
        }
        if (!has_selection) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                               vn::appfw::translate("meshstudio", "Nothing is selected"));
        }
        std::optional<vn::models::Model> built = subset.build();
        if (!built.has_value()) {
            co_return vn::appfw::CommandResult(
              vn::appfw::CommandStatus::NotApplicable,
              vn::appfw::translate("meshstudio", "The selection contains no mesh geometry"));
        }
        export_model = vn::make_shared<vn::models::Model>(std::move(*built));
    }
    else if (scope.as_std_u8str() != u8"all") {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate("meshstudio", "Unknown export scope"));
    }

    const vn::io::IoError error = kit::exportModel(*export_model, path, format, text);
    if (error != vn::io::IoError::Ok) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::String(u8"could not write ") + kit::pathText(path) + vn::String(u8" (") +
                                               vn::String::fromUtf8(vn::io::ioErrorName(error)) + vn::String(u8")"));
    }

    vn::appfw::CommandResult done(vn::appfw::CommandStatus::Success);
    done.setOutput(u8"output", vn::appfw::CommandValue(kit::pathText(path)));
    co_return done;
}

} // namespace meshstudio
