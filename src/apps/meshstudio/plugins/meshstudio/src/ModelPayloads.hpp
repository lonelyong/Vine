#pragma once

#include <filesystem>

#include <vine/Ptr.hpp>
#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/brep/TopologyMap.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/TriangleMesh.hpp>

namespace meshstudio
{

/**
 * @brief A mesh already in memory, plus the name a person reads.
 *
 * @details
 * - A payload must derive `Object` and carry its own metadata (`VN_OBJECT_META_DECL` plus exactly one
 *   `VN_OBJECT_META_IMPL` somewhere): its `Type` is the key its opener is registered under
 *   (`appfw-document-model.md` 3.1.2). The framework neither interprets the payload nor copies it - a payload is
 *   borrowed for the duration of `open()`, and whatever must outlive that is copied by the document type.
 *
 * @note
 * - This is the door for content a program built: it never named a file, so the document it produces records no
 *   source.
 */
struct MeshPayload : public vn::Object {
    VN_OBJECT_META_DECL;

    /// Display name (the panels and the title use it).
    vn::String name;

    /// The parsed mesh; null means "this payload holds no model", and the opener refuses it.
    vn::sptr<vn::models::TriangleMesh> mesh;
};

/**
 * @brief A mesh FILE on disk, which the opener reads.
 *
 * @details
 * - This is how one viewer document type eats several payloads: two payload types, two openers, one document type.
 *   It sits beside the in-memory payload so that "who parses" stays visible - the OPENER parses (it calls
 *   `MeshLoader`), while whoever builds the payload only says where the file is.
 *
 * @note
 * - The location is a `std::filesystem::path` because that is what this payload means: a file on disk. Reading a
 *   model out of a Vfs is possible today - `MeshLoader::load(std::istream&, hint)` and `loadMerged(...)` exist, and
 *   `vn::io::DataSourceStream` can wrap a `VfsEntrySource` - but it needs ANOTHER payload (one carrying the Vfs or
 *   the bytes), not a change to this one (see `appfw-document-model.md` 5 and 12).
 */
struct MeshFilePayload : public vn::Object {
    VN_OBJECT_META_DECL;

    /// The model file to read.
    std::filesystem::path file_path;
};

/**
 * @brief An already-read model, plus the identity a document needs (display name and source).
 *
 * @details
 * - This payload splits "read" from "build the document": the open flow runs the slow half (read the file,
 *   validate it, author normals) on a worker and turns the model into a document back on the application thread.
 *   Parsing still has ONE implementation - the format `read` and the opener use `readModelFile()` - and the payload
 *   only carries the result; it never interprets the file (`G1`).
 * - The opener's duty is unchanged: only the opener builds a document, so "how does a model become a
 *   `ModelDocument`" has one answer. The opener also re-applies the SAME acceptance rule
 *   (`prepareModelForViewer()`, `ModelRead.hpp`): any producer can build this payload, so "is this model viewable"
 *   is the document door's answer, not the producer's declaration (`G1`, `G4`).
 * - `source` may be empty (empty scheme = no origin, therefore not reloadable): the producer states the origin, and
 *   the payload does not invent one.
 */
struct LoadedModelPayload : public vn::Object {
    VN_OBJECT_META_DECL;

    /// Display name (the panels and the title use it); a file read derives it from the path (the file name).
    vn::String display_name;

    /// The document's source; an empty scheme = no origin (the same as a document the `MeshPayload` door builds).
    vn::appfw::DocumentSource source;

    /// The already-read model; null means "this payload holds no model", and the opener refuses it.
    vn::sptr<vn::models::Model> model;

    /// Optional topology-map sidecar paired with @ref model (B-rep sources only).
    vn::sptr<const vn::brep::TopologyMap> topology_map;
};

} // namespace meshstudio
