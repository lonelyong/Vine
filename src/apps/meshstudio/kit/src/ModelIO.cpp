#include <meshstudio/kit/Operations.hpp>

#include <vector>

#include <vine/meshio/MeshExporter.hpp>

namespace meshstudio::kit
{

vn::String pathText(const std::filesystem::path& path)
{
    return vn::String::fromLocal8Bit(path.string().c_str());
}

std::vector<vn::String> formatNames()
{
    std::vector<vn::String> names;
    for (const vn::meshio::MeshFormat format : vn::meshio::allFormats()) {
        names.push_back(vn::String::fromUtf8(vn::meshio::formatName(format)));
    }
    return names;
}

vn::meshio::MeshFormat formatFromName(const vn::String& name)
{
    for (const vn::meshio::MeshFormat format : vn::meshio::allFormats()) {
        if (name == vn::String::fromUtf8(vn::meshio::formatName(format))) {
            return format;
        }
    }
    return vn::meshio::MeshFormat::Unknown;
}

vn::io::Result<vn::intrusive_ptr<vn::models::Model>> loadModel(const std::filesystem::path& input, const OperationContext& context)
{
    // The loader has no progress seam of its own, so its scale has one point: the read returned. A caller that shows a
    // bar composes this into a wider band and finishes it after the steps it owns (see the header).
    auto loaded = loadModel(input);
    if (loaded.ok()) {
        context.report(1.0);
    }
    return loaded;
}

vn::io::Result<vn::intrusive_ptr<vn::models::Model>> loadModel(const std::filesystem::path& input)
{
    vn::meshio::MeshLoader loader(loadOptions());
    return loader.load(input);
}

vn::io::IoError exportModel(const vn::models::Model& model, const std::filesystem::path& output, vn::meshio::MeshFormat format, bool text)
{
    vn::meshio::MeshExporter::Options options;
    options.encoding = text ? vn::meshio::MeshExporter::Encoding::Text : vn::meshio::MeshExporter::Encoding::Binary;
    vn::meshio::MeshExporter exporter(options);
    return exporter.exportAs(model, format, output);
}

} // namespace meshstudio::kit
