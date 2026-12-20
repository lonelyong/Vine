#include "RoboticsDocument.hpp"

#include <utility>

#include <vine/String.hpp>
#include <vine/appfw/Document.hpp>

namespace robotstudio
{

RoboticsDocument::RoboticsDocument(vn::String name, vn::appfw::DocumentSource source, const char8_t* type_id)
  : name_(std::move(name))
  , type_id_(type_id)
{
    setSource(std::move(source));
}

bool RoboticsDocument::saveAs(const vn::appfw::DocumentSource& source)
{
    if (!source.valid() || !writeSource(vn::appfw::fileSourcePath(source))) {
        return false;
    }
    setSource(source);
    markClean();
    return true;
}

} // namespace robotstudio
