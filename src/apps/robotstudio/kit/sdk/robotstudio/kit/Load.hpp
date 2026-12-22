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
 * - `.rsdev` is the product's device package and `.rscell` the workcell package; each is the only door for its document
 *   type. Both are the zip containers `robotics::io` reads and writes, under the product's own names, so the suffix
 *   names the object a file stores and never the container it is stored in.
 */
namespace robotstudio::kit
{

/**
 * @brief Result of reading a device file: the device, or the sentence that says why there is none.
 */
struct ROBOTSTUDIO_KIT_API DeviceReadResult {
    /// The loaded device; null when the read failed.
    std::unique_ptr<vn::robotics::workcell::Device> device;
    /// Why the read produced no device; empty on success.
    vn::String reason;
};

/**
 * @brief Result of reading a workcell file: the workcell, or the sentence that says why there is none.
 */
struct ROBOTSTUDIO_KIT_API WorkcellReadResult {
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
 * - `.rsdev` is the only device door, and a save writes the same format, so the open list and the save list agree.
 *
 * @return The extensions, as the file picker takes them.
 */
ROBOTSTUDIO_KIT_API std::vector<vn::String> deviceExtensions();

/**
 * @brief The workcell file extensions the opener accepts, without the dot.
 *
 * @details
 * - `.rscell` is the only workcell door, and a save writes the same format.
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
 * - It is `.rsdev`, the product's device package.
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
 * @brief Reads a device from its `.rsdev` package.
 *
 * @details
 * - `.rsdev` is the only accepted extension; any other extension is refused with a sentence rather than guessed.
 * - Cancellation travels into the reader's parse checkpoints (materials, links and mesh chunks), so a requested stop
 *   ends the read with the "the operation was cancelled" reason instead of loading to the end. The read reports its
 *   completion as one step of @p progress.
 *
 * @param path     The file to read.
 * @param progress Reporting and cancellation range for this read; may be empty.
 * @return The device, or the reason there is none.
 */
ROBOTSTUDIO_KIT_API DeviceReadResult readDeviceFile(const std::filesystem::path& path, vn::progress::ProgressRange progress = {});

/**
 * @brief Reads a workcell from its `.rscell` package.
 *
 * @details
 * - Cancellation travels into the reader's parse checkpoints (objects, nested devices and mesh chunks), so a requested
 *   stop ends the read with the "the operation was cancelled" reason instead of loading to the end. The read reports
 *   its completion as one step of @p progress.
 *
 * @param path     The file to read.
 * @param progress Reporting and cancellation range for this read; may be empty.
 * @return The workcell, or the reason there is none.
 */
ROBOTSTUDIO_KIT_API WorkcellReadResult readWorkcellFile(const std::filesystem::path& path, vn::progress::ProgressRange progress = {});

/**
 * @brief Writes a device as a device package.
 *
 * @param device The device to write.
 * @param path   The output `.rsdev` path.
 * @return Whether the write succeeded and, when it did not, why.
 */
ROBOTSTUDIO_KIT_API SaveResult saveDeviceFile(const vn::robotics::workcell::Device& device, const std::filesystem::path& path);

/**
 * @brief Writes a workcell as a workcell package.
 *
 * @param cell The workcell to write.
 * @param path The output `.rscell` path.
 * @return Whether the write succeeded and, when it did not, why.
 */
ROBOTSTUDIO_KIT_API SaveResult saveWorkcellFile(const vn::robotics::workcell::Workcell& cell, const std::filesystem::path& path);

} // namespace robotstudio::kit
