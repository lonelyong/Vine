#include <robotstudio/kit/Load.hpp>

#include <exception>
#include <stop_token>
#include <utility>

#include <vine/progress/ProgressIndicator.hpp>
#include <vine/progress/ProgressScope.hpp>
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

/**
 * @brief The stop token a read observes: the one behind the range the command handed in.
 *
 * @param scope Range's stage scope for this read; inert when the command runs unobserved.
 * @return The token; empty when the range is empty.
 */
std::stop_token stopTokenOf(const vn::progress::ProgressScope& scope)
{
    const vn::progress::ProgressIndicator* indicator = scope.indicator();
    return indicator != nullptr ? indicator->token() : std::stop_token{};
}

} // namespace

std::vector<vn::String> deviceExtensions()
{
    return { vn::String(u8"rsdev") };
}

std::vector<vn::String> workcellExtensions()
{
    return { vn::String(u8"rscell") };
}

std::vector<vn::String> deviceSaveExtensions()
{
    return { vn::String(u8"rsdev") };
}

std::vector<vn::String> workcellSaveExtensions()
{
    return { vn::String(u8"rscell") };
}

DeviceReadResult readDeviceFile(const std::filesystem::path& path, vn::progress::ProgressRange progress)
{
    if (path.empty()) {
        return { {}, vn::String(u8"no file was named") };
    }
    vn::progress::ProgressScope scope(std::move(progress), {}, 1.0);
    if (scope.isCancelled()) {
        return { {}, vn::String(u8"the operation was cancelled") };
    }
    // The reader observes the token at its parse checkpoints; an aborted read throws, and the token above turns that
    // failure into the cancelled sentence instead of a file error.
    const std::stop_token stop = stopTokenOf(scope);

    try {
        vn::robotics::io::DeviceIO io;
        std::unique_ptr<vn::robotics::workcell::Device> device;
        const std::string extension = extensionOf(path);
        if (extension == ".rsdev") {
            device = io.loadPkg(path, vn::robotics::io::DeviceIO::LoadOptions{}, stop);
        }
        else {
            return { {}, vn::String(u8"unsupported device file type: ") + vn::String::fromLocal8Bit(extension.c_str()) };
        }
        if (scope.isCancelled()) {
            return { {}, vn::String(u8"the operation was cancelled") };
        }

        if (device == nullptr) {
            return { {}, vn::String(u8"the device file held no device") };
        }
        return { std::move(device), {} };
    }
    catch (const std::exception& e) {
        if (scope.isCancelled()) {
            return { {}, vn::String(u8"the operation was cancelled") };
        }
        return { {}, vn::String::fromUtf8(e.what()) };
    }
    catch (...) {
        if (scope.isCancelled()) {
            return { {}, vn::String(u8"the operation was cancelled") };
        }
        return { {}, vn::String(u8"the device file could not be read") };
    }
}

WorkcellReadResult readWorkcellFile(const std::filesystem::path& path, vn::progress::ProgressRange progress)
{
    if (path.empty()) {
        return { {}, vn::String(u8"no file was named") };
    }
    vn::progress::ProgressScope scope(std::move(progress), {}, 1.0);
    if (scope.isCancelled()) {
        return { {}, vn::String(u8"the operation was cancelled") };
    }
    const std::stop_token stop = stopTokenOf(scope);

    try {
        vn::robotics::io::WorkcellIO io;
        std::unique_ptr<vn::robotics::workcell::Workcell> cell;
        const std::string extension = extensionOf(path);
        if (extension == ".rscell") {
            cell = io.loadPkg(path, stop);
        }
        else {
            return { {}, vn::String(u8"unsupported workcell file type: ") + vn::String::fromLocal8Bit(extension.c_str()) };
        }
        if (scope.isCancelled()) {
            return { {}, vn::String(u8"the operation was cancelled") };
        }

        if (cell == nullptr) {
            return { {}, vn::String(u8"the workcell file held no workcell") };
        }
        return { std::move(cell), {} };
    }
    catch (const std::exception& e) {
        if (scope.isCancelled()) {
            return { {}, vn::String(u8"the operation was cancelled") };
        }
        return { {}, vn::String::fromUtf8(e.what()) };
    }
    catch (...) {
        if (scope.isCancelled()) {
            return { {}, vn::String(u8"the operation was cancelled") };
        }
        return { {}, vn::String(u8"the workcell file could not be read") };
    }
}

SaveResult saveDeviceFile(const vn::robotics::workcell::Device& device, const std::filesystem::path& path)
{
    if (!namesOneOf(path, deviceSaveExtensions())) {
        return { false, vn::String(u8"a device is saved as a .rsdev package") };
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
        return { false, vn::String(u8"a workcell is saved as a .rscell package") };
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
