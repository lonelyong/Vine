#include <robotstudio/kit/Load.hpp>

#include <exception>
#include <utility>

#include <vine/robotics/io/DeviceIO.hpp>
#include <vine/robotics/io/WorkcellIO.hpp>

namespace robotstudio::kit
{

namespace
{

/// The lower-case extension the file carries, as the door selector compares it.
std::string extensionOf(const std::filesystem::path& path)
{
    std::string extension = path.extension().string();
    for (char& c : extension) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return extension;
}

/**
 * @brief Whether `path` carries one of `extensions` (without the dot).
 *
 * The save doors' rule: a write produces a format the kit NAMES, never a suffix the caller happened to type.
 *
 * @param path       Path to test.
 * @param extensions Accepted suffixes, without the dot.
 * @return true when the path's extension is one of them, compared case-insensitively.
 */
bool namesOneOf(const std::filesystem::path& path, const std::vector<vn::String>& extensions)
{
    const std::string extension = extensionOf(path);
    for (const vn::String& candidate : extensions) {
        if (extension == "." + candidate.as_std_str()) {
            return true;
        }
    }
    return false;
}

} // namespace

std::vector<vn::String> deviceExtensions()
{
    return { vn::String(u8"vdevpkg"), vn::String(u8"vdev") };
}

std::vector<vn::String> workcellExtensions()
{
    return { vn::String(u8"vwspkg"), vn::String(u8"vcell") };
}

std::vector<vn::String> deviceSaveExtensions()
{
    return { vn::String(u8"vdevpkg") };
}

std::vector<vn::String> workcellSaveExtensions()
{
    return { vn::String(u8"vwspkg") };
}

DeviceRead readDeviceFile(const std::filesystem::path& path, vn::progress::ProgressRange progress)
{
    if (path.empty()) {
        return { {}, vn::String(u8"no file was named") };
    }
    if (progress.isCancelled()) {
        return { {}, vn::String(u8"the operation was cancelled") };
    }

    try {
        vn::robotics::io::DeviceIO io;
        std::unique_ptr<vn::robotics::workcell::Device> device;
        const std::string extension = extensionOf(path);
        if (extension == ".vdevpkg") {
            device = io.loadPkg(path);
        }
        else if (extension == ".vdev") {
            device = io.loadXml(path);
        }
        else {
            return { {}, vn::String(u8"unsupported device file type: ") + vn::String::fromLocal8Bit(extension.c_str()) };
        }

        if (device == nullptr) {
            return { {}, vn::String(u8"the device file held no device") };
        }
        return { std::move(device), {} };
    }
    catch (const std::exception& e) {
        return { {}, vn::String::fromUtf8(e.what()) };
    }
    catch (...) {
        return { {}, vn::String(u8"the device file could not be read") };
    }
}

WorkcellRead readWorkcellFile(const std::filesystem::path& path, vn::progress::ProgressRange progress)
{
    if (path.empty()) {
        return { {}, vn::String(u8"no file was named") };
    }
    if (progress.isCancelled()) {
        return { {}, vn::String(u8"the operation was cancelled") };
    }

    try {
        vn::robotics::io::WorkcellIO io;
        std::unique_ptr<vn::robotics::workcell::Workcell> cell;
        const std::string extension = extensionOf(path);
        if (extension == ".vwspkg") {
            cell = io.loadPkg(path);
        }
        else if (extension == ".vcell") {
            cell = io.loadXml(path);
        }
        else {
            return { {}, vn::String(u8"unsupported workcell file type: ") + vn::String::fromLocal8Bit(extension.c_str()) };
        }

        if (cell == nullptr) {
            return { {}, vn::String(u8"the workcell file held no workcell") };
        }
        return { std::move(cell), {} };
    }
    catch (const std::exception& e) {
        return { {}, vn::String::fromUtf8(e.what()) };
    }
    catch (...) {
        return { {}, vn::String(u8"the workcell file could not be read") };
    }
}

SaveResult saveDeviceFile(const vn::robotics::workcell::Device& device, const std::filesystem::path& path)
{
    if (!namesOneOf(path, deviceSaveExtensions())) {
        return { false, vn::String(u8"a device is saved as a .vdevpkg package; a loose .vdev file cannot be written") };
    }

    try {
        vn::robotics::io::DeviceIO io;
        io.savePkg(device, path);
        return { true, {} };
    }
    catch (const std::exception& e) {
        return { false, vn::String::fromUtf8(e.what()) };
    }
    catch (...) {
        return { false, vn::String(u8"the device package could not be written") };
    }
}

SaveResult saveWorkcellFile(const vn::robotics::workcell::Workcell& cell, const std::filesystem::path& path)
{
    if (!namesOneOf(path, workcellSaveExtensions())) {
        return { false, vn::String(u8"a workcell is saved as a .vwspkg package; a loose .vcell file cannot be written") };
    }

    try {
        vn::robotics::io::WorkcellIO io;
        io.savePkg(cell, path);
        return { true, {} };
    }
    catch (const std::exception& e) {
        return { false, vn::String::fromUtf8(e.what()) };
    }
    catch (...) {
        return { false, vn::String(u8"the workcell package could not be written") };
    }
}

} // namespace robotstudio::kit
