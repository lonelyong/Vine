#pragma once

#include <filesystem>
#include <memory>

#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Workcell.hpp>

namespace robotstudio
{

/**
 * @brief A device file path: the payload a caller opens a device document from.
 */
struct DeviceFilePayload : public vn::Object {
    VN_OBJECT_META_DECL;

    /// The file to read.
    std::filesystem::path path;
};

/**
 * @brief An already-read device plus the identity the read computed (the worker/install split's payload).
 */
struct LoadedDevicePayload : public vn::Object {
    VN_OBJECT_META_DECL;

    /// Display name for the document (the file name).
    vn::String display_name;
    /// Where the content came from; the document saves back through it.
    vn::appfw::DocumentSource source;
    /// The device the read produced; null means the read failed.
    std::shared_ptr<vn::robotics::workcell::Device> device;
};

/**
 * @brief A workcell file path: the payload a caller opens a scene document from.
 */
struct WorkcellFilePayload : public vn::Object {
    VN_OBJECT_META_DECL;

    /// The file to read.
    std::filesystem::path path;
};

/**
 * @brief An already-read workcell plus the identity the read computed.
 */
struct LoadedWorkcellPayload : public vn::Object {
    VN_OBJECT_META_DECL;

    /// Display name for the document (the file name).
    vn::String display_name;
    /// Where the content came from; the document saves back through it.
    vn::appfw::DocumentSource source;
    /// The workcell the read produced; null means the read failed.
    std::shared_ptr<vn::robotics::workcell::Workcell> workcell;
};

} // namespace robotstudio
