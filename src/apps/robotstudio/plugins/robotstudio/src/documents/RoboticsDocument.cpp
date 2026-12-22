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

} // namespace robotstudio
