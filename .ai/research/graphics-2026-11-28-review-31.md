# Review 31 — the surface path, resolved once

> Date: 2026-11-28. Scope: `src/plugins/gfx_backend_vk/include/vine/backend_vk/internal/WindowTarget.hpp` and
> `src/plugins/gfx_backend_vk/src/internal/WindowTarget.cpp` (`surfaceSwapchain`, `SurfaceRefusal`,
> `WindowTarget::Impl::createSwapchain`'s format listing) plus the class note's lifecycle claim. Status: closed in the
> same session (code, cases, mutations, docs). Non-authoritative: the normative statements are `vk-backend.md` §2.28.

## 1. What the file said, and where each fact lived

| # | Claim | Where it was expressed | Verdict |
|---|---|---|---|
| W1 | which format pair wins: 8-bit sRGB, then any sRGB colour space, then the surface's first entry | TWO sequential scans in `surfaceSwapchain`; the priority existed only as loop order | one scan with the priority as a value (`formatRank`) - same answers, one statement |
| W2 | why a surface allows no chain, in words | `SurfaceRefusal` (values) + a `switch` in `createSwapchain` + an EARLIER sentence in the format listing for the same cause | one home: `surfaceRefusalSentence`; the listing call's FAILURE got its own sentence |
| W3 | the format list handed to the resolver | sized by the first count query, never resized to the count the second call wrote | the listing call is the authority on its count (`formats.resize(format_count)`) |
| W4 | the class' lifecycle: who builds the first chain | class note said "the first `acquire` builds the swapchain"; `attach` builds it and refuses the target if it cannot | class note corrected |
| W5 | `SurfaceSwapchain`: "every field is one the surface states" | struct note | false for three fields (the pair chosen out of the list, `min + 1` capped, the 64x64 fallback); note corrected |
| W6 | `WindowTarget::imageIndex()` | declaration + definition | zero consumers in the tree; deleted (`G8`) |

Severity: W2 and W3 are live defects of the error path (a read failure was reported as "offers no formats", and a list
that shrank between the two calls would hand the resolver entries the driver never wrote). W1/W5 are simplifications of
statements that were correct but scattered. W4/W6 are a false note and an unconsumed capability.

## 2. Grounding

### 2.1 Which pair wins

- **The engine's own rule decides it.** The transfer function is the TARGET FORMAT's: `RenderTarget::ColorFormat`'s note
  and `ADR-2026-11-26-linear-light-is-encoded-by-the-target-format` state that passes write linear, an off-screen 8-bit
  target is a linear (`*_UNORM`) image that encodes nothing, and the presenting target's `*_SRGB` format is where the
  encode happens. An `*_SRGB` pair is therefore the one that puts the same linear light on screen - the rank is a
  consequence of the shading rule, not a taste.
- **wgpu** (`wgpu-core/src/instance.rs`, `Surface::get_capabilities`): the surface's list is RE-SORTED with
  `hal_caps.formats.sort_by_key(|fc| !fc.format.has_srgb_suffix())`, `SurfaceCapabilities::formats` documents "The first
  format in the vector is preferred", and `Surface::get_default_config` takes `*caps.formats.first()?`. Same shape: rank
  by sRGB-ness, the first entry of the rank.
- **vk-bootstrap** (`VkBootstrap.cpp`, `add_desired_formats` / `find_best_surface_format`): the default desired pairs are
  `{B8G8R8A8_SRGB, SRGB_NONLINEAR}` then `{R8G8B8A8_SRGB, SRGB_NONLINEAR}`, and the fallback is `available_formats[0]`
  - the same three tiers, including "the surface's order breaks ties".

### 2.2 The composite fallback needs no fourth arm

- Vulkan states `supportedCompositeAlpha` "at least one bit will be set" (`VkSurfaceCapabilitiesKHR`), so the fallback's
  last arm (INHERIT) is only reached when INHERIT is the one supported mode. The comment now says that instead of
  leaving the reader to prove it.

### 2.3 The listing call's count

- `vkGetPhysicalDeviceSurfaceFormatsKHR` writes the number it actually wrote into the count. The vector is sized from
  the first query and then RESIZED to the second call's answer, so a list that shrank between the two calls cannot hand
  the resolver entries nobody listed; a list that is now empty reaches `SurfaceRefusal::NoFormats`, which is the one
  place that cause is spelt.

## 3. What changed

1. `formatRank(VkSurfaceFormatKHR)` (`constexpr`, file scope) and ONE scan in `surfaceSwapchain` replacing the two.
2. `surfaceRefusalSentence(SurfaceRefusal)` (header declaration, `.cpp` definition); `createSwapchain` prints it. The
   merged "query failed OR list empty" sentence is gone: a failed query says "the format list could not be read", and an
   empty list is `SurfaceRefusal::NoFormats`. `formats.resize(format_count)` after the second call.
3. `WindowTarget`'s class note: `attach` builds the first chain; a resize, an out-of-date acquire or a SUBOPTIMAL
   answer owes the rebuild the next `acquire` performs. `SurfaceSwapchain`'s note names the three choices.
   `imageIndex()` deleted; `acquire`'s `@return` names the calls that act on the image instead.

## 4. What deliberately stays

- **`SurfaceRefusal` vs `PresentationState`**: a CAUSE of a failed build vs WHERE the target is. `NoSwapchain` also
  arises from a refused `vkCreateSwapchainKHR` or a refused depth allocation, which are not surface refusals - merging
  them would make the enum answer two questions.
- **`ready()` vs `presentationState()`**: "does a chain exist right now" (the warm-up path asks it) vs "why can this
  not present". `presentationState()` is `handle/detached -> attached -> ready()`, so the chain test has one definition.
- **The pure unit stays in `WindowTarget.hpp`**: its one consumer is this class and the test drives it through the same
  header; a separate header would move the file, not the concept (`G5`).
- **`compatibility()`'s two `push_back`s**: by construction two small allocations per call, called once per window pass.
  The value is copied into `PassTarget`'s per-frame snapshot BY DESIGN (the snapshot is a value), so an optimisation
  belongs in that snapshot, not here (`G10` costed, not fixed).
- Composite alpha's preference order, the extent rules, the sentinel substitution, `FIFO`, `currentTransform`: unchanged.

## 5. Evidence

- `VkWindowSurfaceTest` 8 -> 11 cases: `TheFirstPairOfTheHighestRankWinsWhateverOrderTheSurfaceLists` (the 8-bit pair
  beats an earlier wider sRGB one; an sRGB space beats a non-sRGB first entry), `AtTheSameRankTheEarlierPairWins`, and
  `EveryRefusalHasItsOwnSentenceAndNoneHasNone` (None is empty; the three causes are non-empty and pairwise distinct).
- Mutations (each rebuilt, run, then restored by rewriting the file so ninja sees a new mtime; `/tmp/mut31.py`):
  - **M1** `rank > best_rank` -> `rank >= best_rank`: `AtTheSameRankTheEarlierPairWins` red - only that case.
  - **M2** `? 2 : 1` -> `return 1`: `TheFirstPairOfTheHighestRankWinsWhateverOrderTheSurfaceLists` and the earlier
    `ThePreferredSrgbPairWinsOverTheFirstEntryAndAFirstEntryStillWins` red.
  - **M3** `ZeroExtent` answering the `NoColorUsage` sentence: `EveryRefusalHasItsOwnSentenceAndNoneHasNone` red.
  - Restored: `restored-identical: True`, 11/11 green, suite 261/261.
- The W3 half (the resize) has no runtime witness on this machine: no desktop shrinks its format list between the two
  calls. Its evidence is the call's documented count semantics and the code shape; W2's VALUE half is pinned by the
  `NoFormats` case above, and its sentence half by the sentence case.

## 6. What stays open

- The memory-heap seam named by review 30 §6 (`memoryHeaps[].size` and `maxMemoryAllocationCount` are read by nobody)
  remains the next NEW seam. This round read no new device answer; it made one existing answer say what it means.
