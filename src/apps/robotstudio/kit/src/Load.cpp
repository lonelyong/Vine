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

/**
 * @brief Runs one package read: owns the progress scope, hands the reader its stop token, and maps the outcome.
 *
 * @details
 * - One place holds what both format doors share: the empty-path refusal, the already-cancelled answer, the token the
 *   reader observes, the cancelled sentence for an aborted read, and the failure sentence for a non-standard exception.
 *   The two doors differ only in their one extension, their load call and their wording.
 *
 * @tparam TResult Result struct (`DeviceReadResult` / `WorkcellReadResult`): `{ value, reason }`.
 * @tparam TLoad   Callable taking the stop token and returning `std::unique_ptr<TValue>`.
 * @param path              The file to read.
 * @param progress          Reporting and cancellation range for this read; may be empty.
 * @param expected_extension The one suffix this door accepts, with the dot.
 * @param unsupported_prefix Sentence prefix for another suffix.
 * @param nothing_loaded    Sentence when the reader produced nothing without an error.
 * @param failed_reason     Sentence for an exception that is not the cancellation.
 * @param load              Performs the read with the token.
 * @return The loaded object, or the reason there is none.
 */
template <typename TResult, typename TLoad>
TResult readPackageFile(const std::filesystem::path& path, vn::progress::ProgressRange progress, const char* expected_extension,
                        const vn::String& unsupported_prefix, const vn::String& nothing_loaded, const vn::String& failed_reason, TLoad load)
{
    if (path.empty()) {
        return { {}, vn::String(u8"no file was named") };
    }
    vn::progress::ProgressScope scope(std::move(progress), {}, 1.0);
    if (scope.isCancelled()) {
        return { {}, vn::String(u8"the operation was cancelled") };
    }

    const std::string found = extensionOf(path);
    if (found != expected_extension) {
        return { {}, unsupported_prefix + vn::String::fromLocal8Bit(found.c_str()) };
    }

    // The reader observes the token at its parse checkpoints; an aborted read throws, and the token turns that failure
    // into the cancelled sentence instead of a file error.
    const std::stop_token stop = stopTokenOf(scope);
    try {
        auto value = load(stop);
        if (scope.isCancelled()) {
            return { {}, vn::String(u8"the operation was cancelled") };
        }
        if (value == nullptr) {
            return { {}, nothing_loaded };
        }
        return { std::move(value), {} };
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
        return { {}, failed_reason };
    }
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
    return readPackageFile<DeviceReadResult>(
      path, std::move(progress), ".rsdev", vn::String(u8"unsupported device file type: "),
      vn::String(u8"the device file held no device"), vn::String(u8"the device file could not be read"),
      [&path](std::stop_token stop) {
          vn::robotics::io::DeviceIO io;
          return io.loadPkg(path, vn::robotics::io::DeviceIO::LoadOptions{}, stop);
      });
}

WorkcellReadResult readWorkcellFile(const std::filesystem::path& path, vn::progress::ProgressRange progress)
{
    return readPackageFile<WorkcellReadResult>(
      path, std::move(progress), ".rscell", vn::String(u8"unsupported workcell file type: "),
      vn::String(u8"the workcell file held no workcell"), vn::String(u8"the workcell file could not be read"),
      [&path](std::stop_token stop) {
          vn::robotics::io::WorkcellIO io;
          return io.loadPkg(path, stop);
      });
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
