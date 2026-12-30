#pragma once

#include <vine/graphics/View.hpp>
#include <vine/graphics/DrawListSource.hpp>
#include <vine/graphics/FrameDescription.hpp>

VN_GRAPHICS_NS_BEGIN

namespace detail
{

/**
 * @brief Points every unbound scene draw packet of @p pass at @p source.
 *
 * @details
 * - THE ONE BIND STEP: a description states a VIEW (see RenderPass::describe) and the frame boundary says WHOSE
 *   publication answers it. Binding it here, on the side that owns the content, is what keeps a live scene out of a
 *   frame value.
 * - A draw that already names a source, a full-screen draw, and a draw nothing published for all stay as they are: "a
 *   list I already have" is not collected twice, and a draw nothing was published for draws nothing.
 *
 * @param pass   The pass whose scene draws are bound in place.
 * @param source The publication's source to bind, or null when nothing was published for this pass' content.
 */
void bindSceneDraws(PassDraw& pass, const vn::graphics::DrawListSource* source);

/**
 * @brief Turns the VIEWS of @p pass into command lists: the one O(drawables) step of a frame.
 *
 * @details
 * - It reads values only: each scene draw names its source (`DrawPacket::content`) and the VIEW it was
 *   described with, and the source answers. A draw that already carries @ref commands, a full-screen draw, and a draw
 *   with no view are left exactly as they are - "a list I already have" is not collected twice.
 * - This is the step the threaded mode runs on the engine side: the request is O(passes), this is O(drawables), and
 *   between them there is nothing but values (see `.ai/design/graphics-threading.md`).
 *
 * - BATCH NEGOTIATION HAPPENS HERE, BEFORE COLLECTION: when @p prefer_batches is true and the pass' depth policy is
 *   TestAndWrite (the only policy under which batch derivation's opaque order-independence predicate holds), a
 *   source's `collectDrawBatches` answer fills `DrawPacket::batches`; a null answer (or an unsupported source/view)
 *   falls back to `collectDrawItems`. Exactly one payload is filled per packet.
 *
 * @param pass           The pass whose draws are expanded in place.
 * @param prefer_batches Whether the backend advertised `Features::Feature::BatchedDraws`.
 */
void expandPass(PassDraw& pass, bool prefer_batches = false);

/**
 * @brief Expands every pass of @p frame (the whole-frame form of @ref expandPass).
 *
 * @param frame          The frame whose draws are expanded in place.
 * @param prefer_batches Whether the backend advertised `Features::Feature::BatchedDraws`.
 */
void expandFrame(FrameDescription& frame, bool prefer_batches = false);

} // namespace detail

VN_GRAPHICS_NS_END
