#pragma once

#include <memory>
#include <utility>

#include <brepstudio/kit/BrepDocumentPayload.hpp>
#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/logging/Log.hpp>

#include "BrepDocument.hpp"

namespace brepstudio
{

/**
 * @brief The one door that turns a source/projection pair into a `BrepDocument`.
 *
 * @details
 * - Every payload opener and future reload path delegates here; the paired projection is validated structurally
 *   before the document is built, so a payload from another model or revision is refused at one boundary.
 *
 * @param display_name Display title.
 * @param source       Document source; invalid means no origin.
 * @param assembly     Immutable source snapshot.
 * @param display      Derived projection paired with @p assembly.
 * @return The new document, or null when either half is missing or the projection does not fit its model.
 */
inline std::unique_ptr<vn::appfw::Document> openBrepDocument(
  vn::String display_name, vn::appfw::DocumentSource source,
  vn::sptr<const vn::brep::Assembly> assembly,
  vn::sptr<const vn::brep::TessellatedAssembly> display)
{
    if (assembly == nullptr || display == nullptr || display->model == nullptr || display->topology == nullptr ||
        !display->topology->matchesModel(*display->model)) {
        VN_LOGW("brepstudio: the payload does not hold a source and matching display projection");
        return nullptr;
    }
    return std::make_unique<BrepDocument>(std::move(display_name), std::move(source), std::move(assembly),
                                          std::move(display));
}

/**
 * @brief Turns the kit's content payload into a `brep` document.
 *
 * @param payload Source and display projection; borrowed for the call.
 * @return The new document, or null when the payload is incomplete or mismatched.
 */
inline std::unique_ptr<vn::appfw::Document> openBrepDocumentPayload(const brepstudio::kit::BrepDocumentPayload& payload)
{
    return openBrepDocument(payload.display_name, {}, payload.assembly, payload.display);
}

} // namespace brepstudio
