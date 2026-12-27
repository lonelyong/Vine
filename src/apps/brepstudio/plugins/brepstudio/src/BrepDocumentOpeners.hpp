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
 * - Every payload opener and future reload path delegates here; the projection is validated against the source
 *   snapshot (`TessellatedAssembly::matches()`) before the document is built, so a payload from another model or
 *   revision is refused at one boundary.
 *
 * @param display_name Display title.
 * @param source       Document source; invalid means no origin.
 * @param assembly     Immutable source snapshot.
 * @param display      Derived projection paired with @p assembly.
 * @param options      Tessellation options @p display was projected with; pinned on the document.
 * @return The new document, or null when either half is missing or the projection does not fit its model.
 */
inline std::unique_ptr<vn::appfw::Document> openBrepDocument(
  vn::String display_name, vn::appfw::DocumentSource source,
  vn::sptr<const vn::brep::Assembly> assembly,
  vn::sptr<const vn::brep::TessellatedAssembly> display,
  vn::brep::TessellationOptions options = brepDisplayOptions())
{
    if (assembly == nullptr || display == nullptr || !display->matches(*assembly)) {
        VN_LOGW("brepstudio: the payload does not hold a source and matching display projection");
        return nullptr;
    }
    return std::make_unique<BrepDocument>(std::move(display_name), std::move(source), std::move(assembly),
                                          std::move(display), std::move(options));
}

/**
 * @brief Turns the kit's content payload into a `brep` document.
 *
 * @param payload Source, display projection and projection options; borrowed for the call.
 * @return The new document, or null when the payload is incomplete or mismatched.
 */
inline std::unique_ptr<vn::appfw::Document> openBrepDocumentPayload(const brepstudio::kit::BrepDocumentPayload& payload)
{
    return openBrepDocument(payload.display_name, {}, payload.assembly, payload.display,
                            payload.tessellation_options);
}

/**
 * @brief Turns a `brep` document into its content payload for a format writer.
 *
 * @details
 * - This is the inverse of the payload opener: the document's paired source and display handles are shared into one
 *   payload, so the document stays private to the plugin while the registered format can write the source. A
 *   document that is not a `brep` document or has no complete pair produces null (the framework refuses the save).
 *
 * @param document Document to pack; borrowed.
 * @return The content payload, or null when @p document is empty or not a B-rep document.
 */
inline std::unique_ptr<vn::Object> brepDocumentPayload(const vn::appfw::Document& document)
{
    const auto* brep_document = dynamic_cast<const BrepDocument*>(&document);
    if (brep_document == nullptr || brep_document->assembly() == nullptr || brep_document->display() == nullptr) {
        return nullptr;
    }
    auto payload                  = std::make_unique<brepstudio::kit::BrepDocumentPayload>();
    payload->display_name         = document.title();
    payload->assembly             = brep_document->sharedAssembly();
    payload->display              = brep_document->sharedDisplay();
    payload->tessellation_options = brep_document->tessellationOptions();
    return payload;
}

} // namespace brepstudio
