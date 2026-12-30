#include <vine/graphics/StateResolution.hpp>

#include <algorithm>

VN_GRAPHICS_NS_BEGIN

namespace
{

/// @brief The smallest point the engine will ask for.
///
/// A point is at least one sample, and the floor is what keeps "0" from becoming a second way to hide
/// geometry (opacity is the one transparency channel - see BlendState). It also sits at the bottom of every
/// implementation's `pointSizeRange`, so the value the shader writes is always one the device accepts.
constexpr float kMinimumPointSize = 1.0F;

/// @brief The narrowest line the engine will ask for.
///
/// One pixel is the floor the API guarantees and the only width a device MAY reject for being too small; a
/// non-positive request is raised to it instead of becoming "invisible".
constexpr float kMinimumLineWidth = 1.0F;

/**
 * @brief Takes @p authored into @p resolved when it is stated.
 *
 * @details
 * - The shape every item of the priority table has (see resolveRenderState): "the authored value wins" was
 *   spelled out once per item; stating it once is what makes the table read as a table.
 *
 * @param authored The value a layer states, if any.
 * @param resolved Receives the value when it is stated.
 */
template <typename T>
void take(const std::optional<T>& authored, T& resolved)
{
    if (authored) {
        resolved = *authored;
    }
}

/**
 * @brief The floor-carrying form of take() (see kMinimumPointSize / kMinimumLineWidth).
 *
 * @param authored The value a layer states, if any.
 * @param resolved Receives the value raised to @p floor when it is stated.
 * @param floor    The smallest value the item may resolve to.
 */
void takeFloor(const std::optional<float>& authored, float& resolved, float floor)
{
    if (authored) {
        resolved = std::max(*authored, floor);
    }
}

} // namespace

ResolvedRenderState applyStateDefaults(const RenderState& state, bool transparent)
{
    // THE SAME PRIORITY TABLE, NOT A SECOND COPY OF IT (see StateResolution.hpp): a pass that overrides nothing is
    // the identity context, and the assembly is the one data fact this content-only spelling has no layer for - it
    // is not part of the returned state. Delegating keeps every default, floor and transparent-blend rule in one
    // place, so adding an item to RenderState cannot leave one spelling behind.
    return resolveRenderState(state, PassRenderState{}, Topology::Triangles, transparent).state;
}

ResolvedCommandState resolveRenderState(const RenderState& authored, const PassRenderState& pass, Topology data_topology, bool transparent)
{
    ResolvedCommandState resolved;

    // The content's word first, item by item: what a StateNode authored is kept; everything it did not author
    // is still the "nobody said" case the defaults below answer.
    take(authored.cullMode, resolved.state.cullMode);
    // Blending has a SECOND source, merged here because this is the one place holding both halves:
    // the sort puts a command in the transparent queue by `transparent` (DrawItem::isTransparent - material alpha
    // mode and effective opacity), and a command there that authored NO blend is drawn with the default pair ON.
    // An authored blend keeps its word either way, so an explicit disable stays an opaque draw.
    if (authored.blend) {
        resolved.state.blend = *authored.blend;
    }
    else if (transparent) {
        resolved.state.blend.enabled = true;
    }
    take(authored.polygonMode, resolved.state.polygonMode);
    // A depth bias is something the CONTENT says about its own surfaces (this decal sits on that panel), so it
    // has no pass layer: nothing a view chooses can make two coplanar faces stop fighting without also changing
    // what the content means.
    take(authored.polygonOffset, resolved.state.polygonOffset);
    // The point size is content-authored state like the rest, and it is the one item whose destination is the
    // DRAW BLOCK rather than a pipeline or its dynamic state (see ResolvedRenderState::pointSize). The floor
    // applies wherever the value comes from, so a pass cannot ask for a zero-size point either.
    takeFloor(authored.pointSize, resolved.state.pointSize, kMinimumPointSize);
    // The line width is API state (dynamic), so it carries no draw-block comment: same fold, same floor.
    takeFloor(authored.lineWidth, resolved.state.lineWidth, kMinimumLineWidth);
    // Topology: the DATA's own word (a primitive's topology) - no StateNode layer exists for it, because a
    // subtree cannot reinterpret another object's vertex/index data. The pass may override it below, which is
    // the "show me this scene as points" view switch. It travels BESIDE the state (see ResolvedCommandState).
    resolved.topology = data_topology;

    // Depth: the pass states a POLICY, the content may state an intent. An authored depth wins (finer-grained
    // intent over the pass default); where the content authored none, the pass decides whether depth is used at
    // all - and the COMPARE stays whatever the content resolved to (the pass has no opinion about it, see
    // PassRenderState).
    if (authored.depth) {
        resolved.state.depth = *authored.depth;
    }
    else {
        resolved.state.depth.test  = pass.depth != DepthPolicy::Disabled;
        resolved.state.depth.write = pass.depth == DepthPolicy::TestAndWrite;
    }

    // Rasterisation is an OVERRIDE, so it comes last and wins even over a content-authored mode: it is the
    // "show me the edges" switch, and a switch a content-authored Line could veto would never take the picture
    // back to Fill (see PassRenderState).
    take(pass.polygonMode, resolved.state.polygonMode);

    // Same rule for the more drastic view switch: a pass that says "assemble everything as points" wins over
    // what the data states (and the pipeline is then compiled for that topology - see PipelineKey).
    take(pass.topology, resolved.topology);

    // And the size those points are drawn at: the same viewing-switch rule as the topology above, because
    // "show me this scene as points" is useless at one pixel (see PassRenderState::pointSize).
    takeFloor(pass.pointSize, resolved.state.pointSize, kMinimumPointSize);
    takeFloor(pass.lineWidth, resolved.state.lineWidth, kMinimumLineWidth);

    // Culling is the pass' viewing switch too (see PassRenderState::cullMode): set, it beats both a StateNode's
    // override and the material's two-sided statement - the viewport's "backface culling" switch is how a view looks
    // at the content; unset leaves the content's authored word (DrawItem::applyMaterialSides, or the engine default).
    take(pass.cullMode, resolved.state.cullMode);

    return resolved;
}

bool isOpaqueOrderIndependent(const RenderState& authored,
                              const PassRenderState& pass,
                              const Topology data_topology,
                              const bool transparent)
{
    if (transparent) {
        return false;
    }
    const ResolvedCommandState resolved = resolveRenderState(authored, pass, data_topology, false);
    const ResolvedRenderState& state    = resolved.state;
    return state.depth.test && state.depth.write && state.depth.compare == CompareOp::Less && !state.blend.enabled;
}

VN_GRAPHICS_NS_END
