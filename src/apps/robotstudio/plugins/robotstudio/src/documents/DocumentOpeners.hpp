#pragma once

#include <vine/appfw/Document.hpp>

#include "DocumentPayloads.hpp"

namespace robotstudio
{

/**
 * @brief Builds a device document from a file path (the opener registered for `DeviceFilePayload`).
 *
 * @param payload The borrowed payload; only its path is read here.
 * @return The new document (the caller owns it), or an empty pointer when the read refused (the reason is logged).
 */
std::unique_ptr<vn::appfw::Document> openDeviceFilePayload(const DeviceFilePayload& payload);

/**
 * @brief Builds a device document from an already-read device (the worker/install split's opener).
 *
 * @param payload The borrowed payload; its device is copied into the new document.
 * @return The new document (the caller owns it), or an empty pointer when the payload carries no device.
 */
std::unique_ptr<vn::appfw::Document> openLoadedDevicePayload(const LoadedDevicePayload& payload);

/**
 * @brief Builds a scene document from a file path.
 *
 * @param payload The borrowed payload; only its path is read here.
 * @return The new document (the caller owns it), or an empty pointer when the read refused (the reason is logged).
 */
std::unique_ptr<vn::appfw::Document> openWorkcellFilePayload(const WorkcellFilePayload& payload);

/**
 * @brief Builds a scene document from an already-read workcell.
 *
 * @param payload The borrowed payload; its workcell is copied into the new document.
 * @return The new document (the caller owns it), or an empty pointer when the payload carries no workcell.
 */
std::unique_ptr<vn::appfw::Document> openLoadedWorkcellPayload(const LoadedWorkcellPayload& payload);

} // namespace robotstudio
