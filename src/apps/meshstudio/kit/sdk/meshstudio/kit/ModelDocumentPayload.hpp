#pragma once

#include <meshstudio/kit/kit_global.hpp>

#include <vine/Object.hpp>
#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/brep/TopologyMap.hpp>
#include <vine/models/Model.hpp>

namespace meshstudio::kit
{

/**
 * @brief The `model` document type's one content payload: a model plus the display name its document gets.
 *
 * @details
 * - USED IN BOTH DIRECTIONS (`meshstudio.md` 2.20): the `model` type's opener accepts it (a plugin hands over a
 *   `Model`, and `readModelFile()` turns a file into it) and its `content` callback returns it (a format's `write`
 *   receives it). A null model is refused by the opener and by every writer.
 * - Carries NO source: a format-opened document records its source in DocumentManager::openFormat(), and a document
 *   built from this payload has no origin, so `reload_document` refuses it and a save-as names a writable format.
 * - The kit stays appfw-free: this is a plain `vn::Object` value; the open and format registration is appfw on the
 *   application thread. It is not a registry: no extension, no format id, no reader or writer.
 * - Its own metadata (`VN_OBJECT_META_DECL` here, `VN_OBJECT_META_IMPL` in one kit translation unit) is the key the
 *   opener is registered under (`DocumentPayload`).
 */
struct MESHSTUDIO_KIT_API ModelDocumentPayload : public vn::Object {
    VN_OBJECT_META_DECL;

    /// Display name (the panels and the title use it); a file read derives it from the path (the file name).
    vn::String display_name;

    /// The parsed model; null means "this payload holds no model", and the opener refuses it.
    vn::sptr<vn::models::Model> model;

    /// Optional topology-map sidecar paired with @ref model (B-rep sources only).
    vn::sptr<const vn::brep::TopologyMap> topology_map;
};

} // namespace meshstudio::kit
