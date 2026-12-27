#include <meshstudio/kit/Operations.hpp>

#include <utility>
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

vn::io::Result<vn::sptr<vn::models::Model>> loadModel(const std::filesystem::path& input, vn::progress::ProgressRange progress)
{
    // The loader has the byte-level progress AND cancellation seam of its own, so this is one pass-through: the
    // range is the loader's, and it is the first place a read reports anything finer than "done". B-rep formats are
    // outside MeshStudio's format table and answer Unsupported here before any file is read.
    vn::meshio::MeshLoader loader(loadOptions());
    return loader.load(input, std::move(progress));
}

vn::io::IoError exportModel(const vn::models::Model& model, const std::filesystem::path& output, vn::meshio::MeshFormat format, bool text)
{
    vn::meshio::MeshExporter::Options options;
    options.encoding = text ? vn::meshio::MeshExporter::Encoding::Text : vn::meshio::MeshExporter::Encoding::Binary;
    vn::meshio::MeshExporter exporter(options);
    return exporter.exportAs(model, format, output);
}

} // namespace meshstudio::kit
