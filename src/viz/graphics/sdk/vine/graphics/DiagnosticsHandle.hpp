#pragma once
#include "graphics_global.hpp"

#include <cstddef>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>

#include "RenderDiagnostic.hpp"

VN_GRAPHICS_NS_BEGIN

class RenderEngine;

/**
 * @brief The engine's ONE diagnostic route as a narrow handle (counting, then the host's sink).
 *
 * @details
 * - WHY A HANDLE: a recipe has to say what it refused ("this chain cannot express that mode", "no such overlay"),
 *   and it must say it through the same route every other report uses - otherwise the host installs one sink and the
 *   count is half the truth. A chain therefore holds this handle, not the engine.
 * - REPORTING DURING A COMPILE goes through the engine's rule: what a compile finds is collected and said once per
 *   episode, and this handle forwards to the same route - it is a view, not a second route.
 * - The engine may be destroyed first and the handle knows it (a `wptr`): once it is gone a report is a
 *   no-op and the counts answer zero.
 * - THREAD [ANY-THREAD VALUE] / [ANY-THREAD LOCKED]: the weak handle itself is safe to hold and query after its
 *   engine dies; reads are `ANY-THREAD VALUE`, route mutations and reports are `ANY-THREAD LOCKED` (the sink runs on
 *   the caller's thread with no route lock held).
 */
class VN_GRAPHICS_API DiagnosticsHandle {
  public:
    /** @brief Constructs an empty handle that refers to no engine (see isValid). */
    DiagnosticsHandle() noexcept = default;

  public:
    /** @brief Gets whether the engine this handle reads is still alive.
     *
     *
     * @details
     * - THREAD [ANY-THREAD VALUE]: checks the weak lease without locking the engine.
     *
     * @return true when the engine is there and the calls below reach it.
     */
    bool isValid() const noexcept;

    /** @brief Installs the host's sink, or clears it with an empty one.
     *
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: swaps the route sink under its lock and destroys the replaced callback after releasing it.
     *
     * @param sink Callback invoked for every report; must only record and return.
     */
    void setDiagnosticSink(vn::graphics::DiagnosticSink sink);

    /** @brief Gets how many diagnostics the ENGINE and its DEVICE reported through the route.
     *
     *
     * @details
     * - THREAD [ANY-THREAD VALUE]: atomic count read; 0 when the engine is gone.
     *
     * @return The total count (0 when the engine is gone).
     */
    std::size_t diagnosticCount() const noexcept;

    /** @brief Gets how many diagnostics of @p origin the route has seen.
     *
     * @param origin Origin to count.
     *
     * @details
     * - THREAD [ANY-THREAD VALUE]: atomic count read; 0 when the engine is gone.
     *
     * @return The count for that origin (0 when the engine is gone).
     */
    std::size_t diagnosticCount(vn::graphics::DiagnosticOrigin origin) const noexcept;

    /** @brief Gets how many diagnostics of @p category the ENGINE and its DEVICE reported.
     *
     * @param category Category to count.
     *
     * @details
     * - THREAD [ANY-THREAD VALUE]: atomic count read; 0 when the engine is gone.
     *
     * @return The count for that category (0 when the engine is gone).
     */
    std::size_t diagnosticCount(vn::graphics::DiagnosticCategory category) const noexcept;

    /** @brief Gets whether nothing has been reported.
     *
     *
     * @details
     * - THREAD [ANY-THREAD VALUE]: atomic count read; true when the engine is gone.
     *
     * @return true when the count is zero (also true when the engine is gone).
     */
    bool diagnosticsClean() const noexcept;

    /** @brief Reports one diagnostic through the engine's route: the cause is the ENGINE's finding.
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: forwards through the engine route; the sink is copied under the route lock and invoked on the calling thread with no lock
     *   held.
     * - The call is counted and forwarded to the sink exactly as a report from the engine itself, when it is called.
     *   The compile's own findings are collected separately by the pass table and emitted once per episode (see
     *   `detail::PassTable::reportCompileProblems`); this handle is the immediate recipe/engine-door report. The
     *   origin is Engine, because the handle is how a RECIPE (a chain, a layout) reports what it could not express on
     *   the engine's behalf - a host's own findings go through RenderEngine::reportHostProblem, which marks them
     *   Host.
     * - NAMING NO CODE: the caller's sentence is all there is, so this is the migration form the diagnostic gate
     *   ratchets; the engine's own coded findings are built as RenderDiagnostic values by its internal route.
     *
     * @param severity How bad it is.
     * @param category Machine-matchable category the host can switch on.
     * @param message  Human-readable sentence.
     */
    void reportEngineProblem(vn::graphics::DiagnosticSeverity severity, vn::graphics::DiagnosticCategory category, const String& message);

    /**
     * @brief Reports one coded diagnostic through the engine's route, with the handle's Engine origin.
     *
     * @details
     * - THREAD [ANY-THREAD LOCKED]: forwards through the engine route; the sink is copied under the route lock and invoked on the calling thread with no lock
     *   held.
     * - THE FORM THAT CARRIES A CODE: a recipe that refuses a request names the cause in `diagnostic.code`, the
     *   subject in `diagnostic.subject`, and the sentence the host can read - through the same route and episode
     *   counters as a report from the engine itself.
     * - The origin is set to Engine: the handle is the engine-side door a recipe uses on the engine's behalf; a host
     *   reporting its own finding uses RenderEngine::reportHostProblem (origin Host).
     *
     * @param diagnostic The diagnostic to report.
     */
    void reportEngineProblem(const vn::graphics::RenderDiagnostic& diagnostic);

  private:
    friend class RenderEngine;

    /** @brief Mints a handle over @p engine's route (only the engine does this).
     *
     * @param engine Engine whose route this handle reads.
     */
    explicit DiagnosticsHandle(wptr<RenderEngine> engine) noexcept;

  private:
    wptr<RenderEngine> engine_;
};

VN_GRAPHICS_NS_END
