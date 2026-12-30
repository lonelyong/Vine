#pragma once

#include <vine/meshio/meshio_global.hpp>

#include <filesystem>

#include <vine/io/IoError.hpp>

VN_MESHIO_NS_BEGIN

namespace detail
{

/**
 * @brief Adopts the buffer Assimp emitted for a glTF file as the `<file>.data` companion it belongs with.
 *
 * @details
 * - Assimp writes a non-binary glTF scene as `<prefix>.bin` and names that basename in `buffers[].uri`. This renames
 *   the buffer to the main file's full name plus `.data` (`model.gltf` + `model.gltf.data`) and rewrites only that
 *   buffer's `uri` token, leaving node, mesh and material names untouched.
 * - The new relative URI is percent-encoded through `percentEncodeUriPath()`, so spaces and non-ASCII companion names
 *   stay valid URI references; the loader percent-decodes the sibling path when resolving it.
 * - The buffer is renamed before the JSON is rewritten, and a JSON write failure restores its old path; a writer
 *   layout whose buffer URI does not match the derived `.bin` name fails instead of rewriting another string.
 *
 * @param gltf_path Export path of the `.gltf` JSON file and the companion it references.
 * @return IoError::Ok on success; IoFailure when the emitted companion or JSON cannot be updated.
 */
vn::io::IoError adoptGltfDataCompanion(const std::filesystem::path& gltf_path);

} // namespace detail

VN_MESHIO_NS_END
