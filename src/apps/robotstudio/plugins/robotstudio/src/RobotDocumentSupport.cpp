#include "RobotDocumentSupport.hpp"

namespace robotstudio
{

vn::String pathText(const std::filesystem::path& path)
{
    return vn::String::fromLocal8Bit(path.string().c_str());
}

std::filesystem::path pathOf(const vn::appfw::DocumentSource& source)
{
    return std::filesystem::path(std::string(source.address.as_std_str()));
}

} // namespace robotstudio
