#pragma once

#include "kit_global.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

#include <vine/String.hpp>
#include <vine/progress/ProgressRange.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Workcell.hpp>

/**
 * @brief The product's reading and writing rules for the two robotics formats.
 *
 * @details
 * - A location is a file path here and nowhere else in the kit: the commands and the openers hand one in, and every
 *   other operation works on an in-memory object (`G2`).
 * - Reading never throws for a user-caused failure: the result carries the reason, and the command layer shows it.
 * - `.vdevpkg` / `.vwspkg` are the save formats (`deviceSaveExtensions()` / `workcellSaveExtensions()` own that list,
 *   and both save functions check a path against it). The loose `.vdev` / `.vcell` forms are read-only doors: the
 *   `robotics::io` layer exposes a package writer only, and a save that wrote a zip under a `.vdev` name would lie
 *   about the file's shape.
 */
namespace robotstudio::kit
{

/**
 * @brief Result of reading a device file: the device, or the sentence that says why there is none.
 */
struct ROBOTSTUDIO_KIT_API DeviceRead {
    /// The loaded device; null when the read failed.
    std::unique_ptr<vn::robotics::workcell::Device> device;
    /// Why the read produced no device; empty on success.
    vn::String reason;
};

/**
 * @brief Result of reading a workcell file: the workcell, or the sentence that says why there is none.
 */
struct ROBOTSTUDIO_KIT_API WorkcellRead {
    /// The loaded workcell; null when the read failed.
    std::unique_ptr<vn::robotics::workcell::Workcell> workcell;
    /// Why the read produced no workcell; empty on success.
    vn::String reason;
};

/**
 * @brief Result of writing a package.
 */
struct ROBOTSTUDIO_KIT_API SaveResult {
    /// true when the package was written.
    bool ok{ false };
    /// Why the write failed; empty on success.
    vn::String reason;
};

/**
 * @brief The device file extensions the opener accepts, without the dot.
 *
 * @details
 * - It is the OPEN list: a package and the loose XML beside its mesh bins. A save is narrower (`deviceSaveExtensions()`)
 *   because the writer produces a package only.
 *
 * @return The extensions, as the file picker takes them.
 */
ROBOTSTUDIO_KIT_API std::vector<vn::String> deviceExtensions();

/**
 * @brief The workcell file extensions the opener accepts, without the dot.
 *
 * @details
 * - The open list, exactly like deviceExtensions(): package and loose XML.
 *
 * @return The extensions, as the file picker takes them.
 */
ROBOTSTUDIO_KIT_API std::vector<vn::String> workcellExtensions();

/**
 * @brief The device file extensions a save writes, without the dot.
 *
 * @details
 * - ONE HOME FOR "WHAT A SAVE PRODUCES": saveDeviceFile() checks a path against this list, and a document type hands
 *   it to the save-as picker, so the two cannot disagree about the format a device is written as (`G1`, `G6`).
 * - It is a subset of deviceExtensions(): the loose `.vdev` form is a read-only door, and a save that wrote a package
 *   under that name would lie about the file's shape.
 *
 * @return The extensions, most preferred first; as the file picker takes them.
 */
ROBOTSTUDIO_KIT_API std::vector<vn::String> deviceSaveExtensions();

/**
 * @brief The workcell file extensions a save writes, without the dot.
 *
 * @details
 * - The workcell counterpart of deviceSaveExtensions(): one package form, checked by saveWorkcellFile() and offered
 *   by the scene document's save-as.
 *
 * @return The extensions, most preferred first; as the file picker takes them.
 */
ROBOTSTUDIO_KIT_API std::vector<vn::String> workcellSaveExtensions();

/**
 * @brief Reads a device from a package or a loose XML file.
 *
 * @details
 * - The extension picks the door: `.vdevpkg` is a package, `.vdev` a loose XML beside its mesh bins. Any other
 *   extension is refused with a sentence rather than guessed.
 * - The progress range is accepted for the command layer's uniform shape; the robotics reader has no finer seam yet,
 *   so the whole read is one step.
 *
 * @param path     The file to read.
 * @param progress Reporting range for this read; may be empty.
 * @return The device, or the reason there is none.
 */
ROBOTSTUDIO_KIT_API DeviceRead readDeviceFile(const std::filesystem::path& path, vn::progress::ProgressRange progress = {});

/**
 * @brief Reads a workcell from a package or a loose XML file.
 *
 * @param path     The file to read.
 * @param progress Reporting range for this read; may be empty.
 * @return The workcell, or the reason there is none.
 */
ROBOTSTUDIO_KIT_API WorkcellRead readWorkcellFile(const std::filesystem::path& path, vn::progress::ProgressRange progress = {});

/**
 * @brief Writes a device as a device package.
 *
 * @param device The device to write.
 * @param path   The output `.vdevpkg` path.
 * @return Whether the write succeeded and, when it did not, why.
 */
ROBOTSTUDIO_KIT_API SaveResult saveDeviceFile(const vn::robotics::workcell::Device& device, const std::filesystem::path& path);

/**
 * @brief Writes a workcell as a workcell package.
 *
 * @param cell The workcell to write.
 * @param path The output `.vwspkg` path.
 * @return Whether the write succeeded and, when it did not, why.
 */
ROBOTSTUDIO_KIT_API SaveResult saveWorkcellFile(const vn::robotics::workcell::Workcell& cell, const std::filesystem::path& path);

} // namespace robotstudio::kit
