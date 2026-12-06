#pragma once

#include <filesystem>
#include <memory>
#include <utility>

#include <vine/String.hpp>
#include <vine/appfw/ContentDocument.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/intrusive_ptr.hpp>
#include <vine/robotics/kinematics/State.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Workcell.hpp>
#include <vine/raw_ptr.hpp>

namespace robotstudio
{

/// The path text a document source carries; UTF-8 on the wire, local bytes on the way in.
vn::String pathText(const std::filesystem::path& path);

/// The path a document source recorded.
std::filesystem::path pathOf(const vn::appfw::DocumentSource& source);

} // namespace robotstudio
