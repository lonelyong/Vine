#include <vine/meshstudio/kit/Operations.hpp>

#include <cstdint>
#include <vector>

#include <vine/meshio/MeshExporter.hpp>

namespace vn::meshstudio::kit
{

vn::String pathText(const std::filesystem::path& path)
{
    return vn::String::fromLocal8Bit(path.string().c_str());
}

std::vector<vn::String> formatNames()
{
    std::vector<vn::String> names;
    const auto              last = static_cast<std::uint8_t>(vn::meshio::MeshFormat::ThreeMf);
    for (std::uint8_t value = 1; value <= last; ++value) {
        const auto format = static_cast<vn::meshio::MeshFormat>(value);
        names.push_back(vn::String::fromUtf8(vn::meshio::formatName(format)));
    }
    return names;
}

vn::meshio::MeshFormat formatFromName(const vn::String& name)
{
    const auto last = static_cast<std::uint8_t>(vn::meshio::MeshFormat::ThreeMf);
    for (std::uint8_t value = 1; value <= last; ++value) {
        const auto format = static_cast<vn::meshio::MeshFormat>(value);
        if (name == vn::String::fromUtf8(vn::meshio::formatName(format))) {
            return format;
        }
    }
    return vn::meshio::MeshFormat::Unknown;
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

} // namespace vn::meshstudio::kit
