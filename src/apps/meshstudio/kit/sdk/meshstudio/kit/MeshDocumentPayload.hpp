#pragma once

#include <meshstudio/kit/kit_global.hpp>

#include <vine/Object.hpp>
#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/models/Model.hpp>

namespace meshstudio::kit
{

/**
 * @brief The `mesh` document type's one content payload: a model plus the display name its document gets.
 *
 * @details
 * - USED IN BOTH DIRECTIONS (`meshstudio.md` 2.20): the `mesh` type's opener accepts it (a plugin hands over a
 *   `Model`, and `readMeshFile()` turns a file into it) and its `content` callback returns it (a format's `write`
 *   receives it). A null model is refused by the opener and by every writer.
 * - Carries NO source: a format-opened document records its origin in `DocumentManager::openFormat()`, and a
 *   document built from this payload alone has no origin, so `reload_document` refuses it and a save-as names a
 *   writable format.
 * - The kit stays appfw-free: this is a plain `vn::Object` value; the open and format registration is appfw on the
 *   application thread. It is not a registry: no extension, no format id, no reader or writer.
 * - Its own metadata (`VN_OBJECT_META_DECL` here, `VN_OBJECT_META_IMPL` in one kit translation unit) supplies the
 *   payload `Type` that `DocumentManager::registerOpener<MeshDocumentPayload>()` keys the opener on.
 */
struct MESHSTUDIO_KIT_API MeshDocumentPayload : public vn::Object {
    VN_OBJECT_META_DECL;

    /// Display name (the panels and the title use it); a file read derives it from the path (the file name).
    vn::String display_name;

    /// The parsed model; null means "this payload holds no model", and the opener refuses it.
    vn::sptr<vn::models::Model> model;
};

} // namespace meshstudio::kit
