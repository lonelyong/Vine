#pragma once

#include <vine/graphics/graphics_global.hpp>
#include <vine/Ptr.hpp>

VN_GRAPHICS_NS_BEGIN

class PresentTarget;
class RenderBackend;
class RenderPass;
class Scene;

namespace detail
{

/**
 * @brief Runs one pass through the one executor write, building the one-pass frame value and expanding it.
 *
 * @details
 * - INTERNAL TOOLING, NOT THE HOST API: a picture is declared as a `Plan` and driven by `RenderEngine::frame()`,
 *   which owns ordering, validation, publication and diagnostics. This helper exists for the low-level backend tests
 *   that exercise the frame value's single-pass shape directly; it deliberately stays out of the installed SDK headers.
 *
 * @param pass       Pass to describe and execute (its declaration is read, execution state is filled for this call).
 * @param scene      Scene content to draw (a scene pass uses it; a content-agnostic pass ignores it).
 * @param backend    Device + executor to render with (null does nothing).
 * @param present_to Target the pass' default framebuffer resolves to, or null for off-screen work.
 */
void executeSinglePass(RenderPass& pass, rptr<Scene> scene, rptr<RenderBackend> backend, rptr<PresentTarget> present_to = nullptr);

} // namespace detail

VN_GRAPHICS_NS_END
