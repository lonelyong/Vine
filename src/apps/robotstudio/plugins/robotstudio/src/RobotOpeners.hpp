#pragma once

#include <memory>
#include <utility>

#include <vine/String.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/logging/Log.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Workcell.hpp>
#include <robotstudio/kit/Load.hpp>

#include "DeviceDocument.hpp"
#include "RobotDocumentSupport.hpp"
#include "RobotPayloads.hpp"
#include "SceneDocument.hpp"

namespace robotstudio
{

namespace detail
{

/// The display name one file gives a document: its file name.
inline vn::String displayNameOf(const std::filesystem::path& path)
{
    return vn::String::fromLocal8Bit(path.filename().string().c_str());
}

/// The source one file gives a document: the `file` scheme and the path it was read from.
inline vn::appfw::DocumentSource sourceOf(const std::filesystem::path& path)
{
    return { vn::String(u8"file"), pathText(path) };
}

} // namespace detail

/**
 * @brief Builds a device document from a file path (the opener registered for `DeviceFilePayload`).
 *
 * @param payload The borrowed payload; only its path is read here.
 * @return The new document, or null when the read refused (the reason is logged).
 */
inline vn::appfw::Document* openDeviceFilePayload(const DeviceFilePayload& payload)
{
    robotstudio::kit::DeviceRead read = robotstudio::kit::readDeviceFile(payload.path);
    if (read.device == nullptr) {
        VN_LOGW("robotstudio: could not open a device: {}", read.reason.as_std_str());
        return nullptr;
    }
    return new DeviceDocument(detail::displayNameOf(payload.path), detail::sourceOf(payload.path),
                              std::shared_ptr<vn::robotics::workcell::Device>(std::move(read.device)));
}

/**
 * @brief Builds a device document from an already-read device (the worker/install split's opener).
 *
 * @param payload The borrowed payload; its device is copied into the new document.
 * @return The new document, or null when the payload carries no device.
 */
inline vn::appfw::Document* openLoadedDevicePayload(const LoadedDevicePayload& payload)
{
    if (payload.device == nullptr) {
        return nullptr;
    }
    return new DeviceDocument(payload.display_name, payload.source, payload.device);
}

/**
 * @brief Builds a scene document from a file path.
 *
 * @param payload The borrowed payload; only its path is read here.
 * @return The new document, or null when the read refused (the reason is logged).
 */
inline vn::appfw::Document* openWorkcellFilePayload(const WorkcellFilePayload& payload)
{
    robotstudio::kit::WorkcellRead read = robotstudio::kit::readWorkcellFile(payload.path);
    if (read.workcell == nullptr) {
        VN_LOGW("robotstudio: could not open a workcell: {}", read.reason.as_std_str());
        return nullptr;
    }
    return new SceneDocument(detail::displayNameOf(payload.path), detail::sourceOf(payload.path),
                             std::shared_ptr<vn::robotics::workcell::Workcell>(std::move(read.workcell)));
}

/**
 * @brief Builds a scene document from an already-read workcell.
 *
 * @param payload The borrowed payload; its workcell is copied into the new document.
 * @return The new document, or null when the payload carries no workcell.
 */
inline vn::appfw::Document* openLoadedWorkcellPayload(const LoadedWorkcellPayload& payload)
{
    if (payload.workcell == nullptr) {
        return nullptr;
    }
    return new SceneDocument(payload.display_name, payload.source, payload.workcell);
}

} // namespace robotstudio
