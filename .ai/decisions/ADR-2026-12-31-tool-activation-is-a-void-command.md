# ADR-2026-12-31: Tool activation is a void command with a context contract

- Status: accepted and implemented (2026-12-31)
- Date: 2026-12-31
- Related: `../design/graphics-interaction.md` 2.2 / 4.1 / 4.2 / T6,
  `../design/graphics-architecture.md` 2.7; `src/viz/graphics/sdk/vine/graphics/InputRouter.hpp`,
  `src/viz/graphics/src/InputRouter.cpp`, `SceneView.hpp`, `SceneView.cpp`,
  `tests/test_graphics/InputRouterTest.cpp`.

## Background

`InputRouter::activateTool(tool, context)` and `SceneView::activateTool(tool)` returned `bool` for a command whose
real contract has no runtime outcomes. A null `tool` is a supported request to deactivate (the same as
`deactivateTool()`), yet returned `false`; a null `context` for a non-null tool left the previous activation alive and
also returned `false`; activating the already-active pair returned `true`. The bool mixed "the requested activation
holds afterwards" with "the request was refused", and a direct router caller could get `false` while the old tool
was still active. A null context is a caller contract violation (the tool cannot read camera, scene or size, `N7`), not
a runtime state with a recovery branch.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Keep `bool` | No client changes | Null-tool deactivation (`false`), null-context refusal (`false`) and already-active success (`true`) stay one value; a refused context activation appears to report no active tool while the old one still is (`G4`) |
| B. Make a null context an outcome | Every cause named | The only "refusal" is a host bug with one fix (supply the live context); no caller has a branch for it |
| C. **`void` command: null tool deactivates, non-null tool with null context throws `std::invalid_argument`** | The command states only what it does; successful activation and deactivation have no answer to interpret; the context contract fails loudly and leaves the previous activation untouched | `InputRouter` / `SceneView` source signatures change; tests that asserted `true`/`false` become plain calls / `EXPECT_THROW` |

## Decision

Chose **C**.

1. `InputRouter::activateTool(rptr<Tool> tool, rptr<ToolContext> context)` returns `void`. A null `tool` calls
   `deactivateTool()`; a non-null `tool` with a null `context` throws `std::invalid_argument` without changing the
   active tool or context. The same `(tool, context)` pair is a no-op; otherwise the old gesture is cancelled with
   `Replaced`, the old tool is deactivated, and the new tool is activated with the live context.
2. `SceneView::activateTool(rptr<Tool> tool)` returns `void` and delegates: a null tool deactivates, a non-null tool
   uses the private live `ToolAdapter`, so a view caller has no context parameter to violate.
3. `deactivateTool()` / `cancelGesture()` remain the explicit lifecycle doors; no outcome type is added for activation.

## Consequences

- Callers that ignored the result are source-compatible; callers that branched on it use `tool()` for "which tool is
  active" and catch `std::invalid_argument` only if they drive `InputRouter` directly with a nullable context.
- A null-context attempt can no longer look like "no tool is active" while the old one still is.
- No backend ABI change (`InputRouter` / `SceneView` are not in the backend contract closure); the SDK source
  signatures change.

## Evidence

- `InputRouterTest.AContextIsRequiredForAnActivation` (throw, previous activation preserved, null tool deactivates),
  `InputRouterTest.ActivatingTheSameToolAgainReportsNothing` (no-op), `SceneViewToolTest.*` (view activation paths);
  `test_graphics`.
