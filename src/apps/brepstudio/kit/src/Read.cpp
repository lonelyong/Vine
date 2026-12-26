#include <brepstudio/kit/Operations.hpp>

#include <cstddef>
#include <exception>
#include <filesystem>
#include <utility>

#include <vine/brepio/BrepLoader.hpp>
#include <vine/io/IoError.hpp>
#include <vine/progress/ProgressScope.hpp>

namespace brepstudio::kit
{

namespace
{

/// Share of the read's scale the file reader owns; the source projection owns the rest.
constexpr double kReadShare = 0.4;

/// File name text for the display name.
vn::String fileNameText(const std::filesystem::path& path)
{
    return vn::String(path.filename().u8string());
}

} // namespace

BrepFileReadResult readBrepFile(const std::filesystem::path& file_path, const vn::brep::TessellationOptions& options,
                                vn::progress::ProgressRange progress)
{
    BrepFileReadResult result;
    if (file_path.empty()) {
        result.reason = vn::String::fromUtf8("no file was named");
        return result;
    }

    vn::progress::ProgressScope scope(std::move(progress), {}, 1.0);
    if (scope.isCancelled()) {
        result.reason = vn::String::fromUtf8("the operation was cancelled");
        return result;
    }

    try {
        vn::brepio::BrepLoader loader;
        auto                  loaded = loader.loadAssembly(file_path, scope.next(kReadShare));
        if (!loaded) {
            loader.clearCache();
            if (loaded.error() == vn::io::IoError::Cancelled) {
                result.reason = vn::String::fromUtf8("the operation was cancelled");
                return result;
            }
            result.reason = vn::String::fromUtf8("could not read the B-rep file (") +
                            vn::String::fromUtf8(vn::io::ioErrorName(loaded.error())) + vn::String::fromUtf8(")");
            return result;
        }
        vn::sptr<const vn::brep::Assembly> assembly = loaded.take();
        if (scope.isCancelled()) {
            loader.clearCache();
            result.reason = vn::String::fromUtf8("the operation was cancelled");
            return result;
        }

        vn::progress::ProgressScope projection_stage(scope.next(1.0 - kReadShare), {}, 1.0);
        vn::sptr<vn::brep::TessellatedAssembly> projected = vn::brep::tessellateToAssembly(*assembly, options);
        loader.clearCache();
        projection_stage.complete();
        if (scope.isCancelled()) {
            result.reason = vn::String::fromUtf8("the operation was cancelled");
            return result;
        }
        if (projected == nullptr) {
            result.reason = vn::String::fromUtf8("the file produced no drawable B-rep geometry");
            return result;
        }
        if (!projected->matches(*assembly)) {
            result.reason = vn::String::fromUtf8("the projected display does not match its source assembly");
            return result;
        }

        result.assembly     = std::move(assembly);
        result.display      = vn::sptr<const vn::brep::TessellatedAssembly>(std::move(projected));
        result.display_name = fileNameText(file_path);
        return result;
    }
    catch (const std::exception&) {
        result.reason = vn::String::fromUtf8("the B-rep read failed");
        return result;
    }
}

} // namespace brepstudio::kit
