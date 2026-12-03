#include <vine/graphics/BuiltinShaders.hpp>

#include <map>
#include <mutex>
#include <string_view>
#include <utility>

#include <vine/graphics/EmbeddedShaders.hpp>

VN_GRAPHICS_NS_BEGIN

namespace
{

/**
 * @brief Adds @p define to @p source just after its `#version` directive.
 *
 * NOT a plain prepend: GLSL requires the version directive to come first, so a `#define` put in
 * front of it is a parse error — and a parse error here is quiet, because the backend treats
 * "no compiled stage" as "this preset has no SDK program" and shades with its fallback instead.
 * That is exactly how the flat preset first came out unlit-but-bright (the old flat set drew the
 * material colour): the define never took effect.
 *
 * @param source GLSL source whose first line is the version directive.
 * @param define Define to insert (without a trailing newline).
 * @return The source with the define on its own line, after the version directive.
 */
std::u8string withDefine(std::u8string_view source, std::u8string_view define)
{
    const auto newline = source.find(u8'\n');
    if (newline == std::u8string_view::npos) {
        return std::u8string(source) + u8"\n" + std::u8string(define) + u8"\n";
    }
    std::u8string out(source.substr(0, newline));
    out += u8"\n";
    out += define;
    out += u8"\n";
    out += source.substr(newline + 1u);
    return out;
}

/**
 * @brief Builds a two-stage (vertex + fragment) program from generated sources.
 *
 * @param name Program name, used by backend diagnostics.
 * @param vertex_source Vertex stage source.
 * @param fragment_source Fragment stage source.
 * @return The program.
 */
intrusive_ptr<ShaderProgram> makeProgram(const char8_t* name, std::u8string_view vertex_source, std::u8string_view fragment_source)
{
    auto program = make_intrusive<ShaderProgram>();
    program->setName(String(name));
    ShaderStage vertex;
    vertex.type   = ShaderStageType::Vertex;
    vertex.source = String(vertex_source);
    program->addStage(vertex);
    ShaderStage fragment;
    fragment.type   = ShaderStageType::Fragment;
    fragment.source = String(fragment_source);
    program->addStage(fragment);
    return program;
}

/**
 * @brief The GLSL the shadow ABI inserts at a source's declarations marker.
 *
 * Two paths declare it, in DIFFERENT places, because each spends its low bindings on what it reads
 * first: a fullscreen program's source occupies 0..color_count-1, its depth takes color_count, and the
 * light block takes 6, so the map and its block follow at 7 / 8 for the canonical four-colour G-buffer; a content
 * program declares the material (0), the five texture slots (1-5) and the shadow pair (7 / 8) in its own set,
 * and the lights live at 6 (the one binding both paths share, see vine_params.glsl). The ORDER is fixed rather
 * than "appended in declaration order" so that a shader text can name its bindings at all: a slot number that
 * depends on how many other things a pipeline happens to have cannot be written down (see
 * .ai/design/graphics-architecture.md §9).
 *
 * @note
 * - `vn_shadow_map` is an ABI KEY, not a local: the backend decides what a declared sampler gets BY NAME
 *   (ContentImages::imageOriginOf keys on this exact spelling), so this declaration is that contract's other
 *   half - renaming one side alone rebinds the slot to a pass input instead.
 *
 * @param set_index     Descriptor set both bindings live in.
 * @param map_binding   Binding the map takes (the block follows it).
 * @param qualify_set   Whether to spell the set out. A fullscreen program's source declares set 0
 *                      implicitly, so it does not; a content program spells every set.
 * @return The declarations, without a trailing newline.
 */
std::u8string shadowBindings(std::uint32_t set_index, std::uint32_t map_binding, bool qualify_set)
{
    const auto digits = [](std::uint32_t value) {
        const std::string text = std::to_string(value);
        return std::u8string(text.begin(), text.end());
    };
    const auto layout = [&](std::uint32_t binding) {
        return qualify_set ? std::u8string(u8"layout(set = ") + digits(set_index) + u8", binding = " + digits(binding) + u8")"
                           : std::u8string(u8"layout(binding = ") + digits(binding) + u8")";
    };
    std::u8string text = layout(map_binding) + u8" uniform sampler2D vn_shadow_map;\n";
    text += (qualify_set ? std::u8string(u8"layout(set = ") + digits(set_index) + u8", binding = " + digits(map_binding + 1u) +
                               u8", std140) uniform VineShadowBlock\n{\n"
                         : std::u8string(u8"layout(binding = ") + digits(map_binding + 1u) + u8", std140) uniform VineShadowBlock\n{\n");
    text += u8"    mat4 viewToLight;   // view space -> light clip\n";
    text += u8"    vec4 params;        // x = enabled, y = depth bias, z = strength, w = the light it belongs to\n";
    text += u8"} vn_shadow;";
    return text;
}

/**
 * @brief The GLSL term the shadow ABI inserts where a light's diffuse term is summed.
 *
 * Deliberately identical for every path that shades a shadow (the deferred lighting program and the
 * forward content program): the two differ in how they obtain the fragment's view position, not in
 * what a shadow does to a light, so the text is written once and inserted twice.
 *
 * THE EDGE IS SMOOTHED HERE, NOT BY MSAA: the term averages a 3 x 3 grid of taps one texel apart, because a shadow
 * edge is COMPUTED by this shader - a multisampled colour attachment resolves geometry edges, never this one. The
 * tap spacing comes from `textureSize(vn_shadow_map, 0)`, so the ABI block states nothing extra for it. Nine hard
 * comparisons put nine steps across the edge and nothing wider than three texels: this removes a STAIRCASE, it is not
 * a soft shadow (N16).
 *
 * THE BIAS HAS TWO HALVES, and the second one is why a constant is not enough: `params.y` is the light's own constant
 * (what a flat, orthographic receiver needs), and the depth this fragment SWEEPS from one pixel to the next is the
 * projection's term. A perspective map's reverse-Z depth is z^2-nonlinear, so one constant is metres at its far plane
 * and micrometres at its near one - acne at one end, a detached shadow at the other. The gradient is the RECEIVER's
 * (continuous across the surface, unlike the caster's depth), and the branch is uniform per draw (`params` is a
 * uniform block, `vn_i` a loop constant), so the derivative is well defined.
 *
 * The insertion points are INSIDE the loop over the block's directional lights, so the term has to name
 * the light its map belongs to (params.w): a map is produced by ONE light, and scaling every light's
 * term by it makes lights that do not cast lose their contribution wherever that one light is blocked.
 * The demo's fill light lit the faces the sun cannot reach; with the term unconditional, those faces
 * went to ambient-only in the shape of the sun's shadow, and a term that ignored the light's identity
 * moves exactly those faces - which is why the parity shadow case asserts they do not move.
 */
constexpr char8_t shadow_term[] =
    u8"        if (vn_shadow.params.x > 0.5 && vn_i == int(vn_shadow.params.w))\n"
    u8"        {\n"
    u8"            // Where this fragment lands in the LIGHT's map, and how deep the nearest caster\n"
    u8"            // the map found is. Outside the map's rectangle nothing casts, so the fragment\n"
    u8"            // stays lit: the map only covers what the light camera framed.\n"
    u8"            //\n"
    u8"            // The block's matrix is the SDK's clip convention: x to the right, y UP, z -1 at\n"
    u8"            // the near plane to +1 at the far one (ShaderAbi's clip contract). The MAP is a Vulkan image this renderer\n"
    u8"            // rasterised with the backend's clip fold: v = 0 is the TOP row (world up -\n"
    u8"            // the same fact that makes the G-buffer upright), and the depth is REVERSE-Z\n"
    u8"            // (near = 1, far = 0 - the depth range the pass declared, see DepthRange).\n"
    u8"            // Getting the conversion wrong is not an error anywhere: the picture simply loses\n"
    u8"            // the sun (a z that never matches) or samples a mirrored texel (a v that lands\n"
    u8"            // somewhere else). Each sign has been got wrong once; nothing but a pixel read\n"
    u8"            // can tell, so keep the conversion as the block states it.\n"
    u8"            vec4  vn_light_clip = vn_shadow.viewToLight * vec4(vn_pos, 1.0);\n"
    u8"            vec3  vn_light_uv   = vn_light_clip.xyz / vn_light_clip.w;\n"
    u8"            vec2  vn_map_uv     = vn_light_uv.xy * vec2(0.5, -0.5) + 0.5;\n"
    u8"            float vn_frag       = 1.0 - (vn_light_uv.z * 0.5 + 0.5);\n"
    u8"            // The bias is the light's constant PLUS two pixels' worth of the depth the\n"
    u8"            // receiver sweeps (see the block's note): one constant cannot cover both an\n"
    u8"            // orthographic fit and a perspective cone's reverse-Z depth. It is computed\n"
    u8"            // HERE and not inside the map-rectangle test below, because a derivative in\n"
    u8"            // non-uniform control flow is undefined - this branch is uniform per draw\n"
    u8"            // (the block is uniform, vn_i is a loop constant), that one is per fragment.\n"
    u8"            float vn_bias       = vn_shadow.params.y + 2.0 * max(abs(dFdx(vn_frag)), abs(dFdy(vn_frag)));\n"
    u8"            if (all(greaterThan(vn_map_uv, vec2(0.0))) && all(lessThan(vn_map_uv, vec2(1.0))))\n"
    u8"            {\n"
    u8"                // 3 x 3 PCF: nine taps one texel apart, averaged. ONE compare draws a stepped\n"
    u8"                // edge, and no amount of multisampling smooths it - the edge is COMPUTED here,\n"
    u8"                // not resolved with the colour attachment (a multisampled picture smooths\n"
    u8"                // geometry edges, not shadow edges).\n"
    u8"                vec2  vn_texel = 1.0 / vec2(textureSize(vn_shadow_map, 0));\n"
    u8"                float vn_lit   = 0.0;\n"
    u8"                for (int vn_dy = -1; vn_dy <= 1; ++vn_dy)\n"
    u8"                {\n"
    u8"                    for (int vn_dx = -1; vn_dx <= 1; ++vn_dx)\n"
    u8"                    {\n"
    u8"                        float vn_caster = texture(vn_shadow_map, vn_map_uv + vec2(float(vn_dx), float(vn_dy)) * vn_texel).r;\n"
    u8"                        // Reverse-Z: being in FRONT of the caster is a LARGER value, so the bias\n"
    u8"                        // that keeps a surface out of its own shadow leans the same way.\n"
    u8"                        vn_lit += (vn_frag + vn_bias) >= vn_caster ? 1.0 : 0.0;\n"
    u8"                    }\n"
    u8"                }\n"
    u8"                vn_lit /= 9.0;\n"
    u8"                // params.z is the light's strength (ShadowSettings::strength): 1 hides it\n"
    u8"                // completely where the map says occluded, 0 leaves the map without effect.\n"
    u8"                vn_ndl *= mix(1.0, vn_lit, clamp(vn_shadow.params.z, 0.0, 1.0));\n"
    u8"            }\n"
    u8"        }";

constexpr char8_t shadow_bindings_marker[] = u8"// VN_SHADOW_BINDINGS";
constexpr char8_t shadow_term_marker[]     = u8"// VN_SHADOW_TERM";

/**
 * @brief Inserts the shadow ABI at a shipped source's two markers.
 *
 * Each marker stands alone on its own line and is REPLACED by its text (or removed, for a variant
 * that declares nothing), so the program text carries no scaffolding: a program is a text the host
 * can read, and a text with the insertion points left in it reads as somebody's template.
 *
 * @param source       Source to rewrite in place.
 * @param declarations Text to put at the declarations marker (empty: remove it).
 * @param term_text    Text to put at the term marker (empty: remove it).
 * @return true when BOTH markers were found; false means the source lost one (the caller decides
 *         whether that is a refusal or a report - see forwardProgram / deferredLightProgram).
 */
bool insertShadowAbi(std::u8string& source, std::u8string_view declarations, std::u8string_view term_text)
{
    const auto replace_marker = [&source](std::u8string_view marker, std::u8string_view text) {
        const std::size_t at = source.find(marker);
        if (at == std::u8string::npos) {
            return false; // refused below: a program nobody can build is better than one that lies
        }
        // The marker line goes away with its text: it is a comment, but the program NAME and the
        // program TEXT are what the host sees, and a program carrying scaffolding reads as one.
        const std::size_t line_end = source.find(u8'\n', at);
        source.replace(at, (line_end == std::u8string::npos ? source.size() : line_end + 1u) - at, text);
        return true;
    };
    const bool declarations_ok = replace_marker(shadow_bindings_marker, declarations);
    const bool term_ok         = replace_marker(shadow_term_marker, term_text);
    return declarations_ok && term_ok;
}

} // namespace

/**
 * @brief One object per built-in program text, for the process (backlog `T93`).
 *
 * @details
 * - WHY ONE OBJECT. The backend keys its compiled-program cache by the program's DESCRIPTION pointer
 *   (`ContentCaches::ProgramKey`), and a description belongs to one object per (identity, revision) - so a factory
 *   that built a new object per call made every chain build and every shading-mode switch compile identical text
 *   again. The identity is process-wide on purpose: two engines drawing with one built-in text must name one
 *   compiled program.
 * - EACH FACTORY HOLDS ITS OWN `static const` HANDLE, so the object outlives every device that compiled it (the
 *   content registry behind its id is never destroyed either, see ContentRegistry::instance).
 * - TREAT IT AS IMMUTABLE: a chain, an engine and every thread of the process hold the same object; mutating it
 *   would move the revision under the backend's cache and a published frame's value at once.
 */

/**
 * @brief The forward fragment source: the shipped file with the shadow ABI at its markers.
 *
 * Both forward programs (smooth and flat) are built from THIS text, which is what keeps the flat
 * preset from becoming a second copy of the shading: it differs by one define and by nothing else.
 * A source that LOST a marker is not refused here, unlike the deferred lighting program: this is the
 * engine's default content program, and taking every drawable in the session down over a comment
 * would be a wild overreaction. The consequence of a lost marker is "no shadow reaches this text",
 * and that is not silent: the backend reports a drawable whose program declares no vn_shadow_map while
 * its pass declared a shadow input (see SceneBridge), and EmbeddedShadersTest asserts both markers
 * against the shipped source.
 *
 * The declarations are the CONTENT path's bindings, not the fullscreen path's: set 0, the map at 7 and the block
 * at 8, after the material (0) and the five texture slots (1-5) that share the set (the lights take 6 on both
 * paths - see vine_params.glsl).
 *
 * @return The fragment source every forward program is derived from.
 */
std::u8string forwardFragmentSource()
{
    std::u8string source(shaders::kBuiltinForwardFrag);
    insertShadowAbi(source, shadowBindings(0u, 7u, /*qualify_set*/ true), std::u8string_view(shadow_term));
    return source;
}

intrusive_ptr<ShaderProgram> forwardProgram()
{
    // The forward content program carries the shadow ABI UNCONDITIONALLY (see the .frag: the content
    // set is shared per (target, depth policy) and a session picks the content program once, so a
    // shadowed variant would double that cache for every target and a host's own program would still
    // have no shadowed twin to pick). `vn_shadow.params.x` is the switch the one text takes both paths
    // with, which is what the ABI's params block is for (ShaderAbi.hpp).
    //
    // ONE OBJECT FOR THE PROCESS (T93): a per-call object gave the backend a new description pointer on every build,
    // so "rebuild the chain" and "switch the mode twice" recompiled this same text every time.
    static const intrusive_ptr<ShaderProgram> kProgram = makeProgram(u8"builtin_forward", shaders::kBuiltinForwardVert, forwardFragmentSource());
    return kProgram;
}

intrusive_ptr<ShaderProgram> flatForwardProgram()
{
    // Flat shading is the SAME program with one define: the face normal comes from the screen-space
    // derivatives of the view position instead of the interpolated vertex normal (see the fragment
    // source). Injecting the define here keeps ONE lighting source for both programs — the alternative,
    // a second copy of the lighting, is exactly the kind of duplication that drifts.
    //
    // The define goes into the SOURCE (withDefine) rather than through a backend's compile settings:
    // it is a different program text, which is what a program IS, and it keeps this program's identity
    // independent of any backend's define plumbing.
    static const intrusive_ptr<ShaderProgram> kProgram = makeProgram(u8"builtin_forward_flat", shaders::kBuiltinForwardVert, withDefine(forwardFragmentSource(), u8"#define VN_FLAT 1"));
    return kProgram;
}

intrusive_ptr<ShaderProgram> gbufferGeometryProgram()
{
    static const intrusive_ptr<ShaderProgram> kProgram = makeProgram(u8"builtin_gbuffer", shaders::kBuiltinGbufferVert, shaders::kBuiltinGbufferFrag);
    return kProgram;
}

intrusive_ptr<ShaderProgram> unlitForwardProgram()
{
    // One define on the same text, like the flat preset: the material / map / vertex-colour inputs are the same
    // expressions, so "unlit" cannot drift from "lit" about what the surface COLOUR is - it only skips the sum.
    static const intrusive_ptr<ShaderProgram> kProgram = makeProgram(u8"builtin_forward_unlit", shaders::kBuiltinForwardVert, withDefine(forwardFragmentSource(), u8"#define VN_UNLIT 1"));
    return kProgram;
}

intrusive_ptr<ShaderProgram> normalsForwardProgram()
{
    // Same text again: the normal this writes is the very one the lit path shades with, which is what makes the
    // readout trustworthy (a separate normal pass could disagree with the lighting and nobody would notice).
    static const intrusive_ptr<ShaderProgram> kProgram = makeProgram(u8"builtin_forward_normals", shaders::kBuiltinForwardVert, withDefine(forwardFragmentSource(), u8"#define VN_NORMALS 1"));
    return kProgram;
}

intrusive_ptr<ShaderProgram> skyboxProgram()
{
    static const intrusive_ptr<ShaderProgram> kProgram = makeProgram(u8"builtin_skybox", shaders::kBuiltinSkyboxVert, shaders::kBuiltinSkyboxFrag);
    return kProgram;
}

RenderState skyboxRenderState()
{
    // The state is the program's other half, not a suggestion: the vertex stage writes the FAR plane as its clip z
    // (kFarClipZ), so a background that wrote depth would stamp that value over every pixel it covers, and the near
    // shell of the box has to be culled or an orthographic view samples the hemisphere facing away from the eye
    // (both shells sit at the far plane, so the depth test cannot choose). `LessEqual`, because the sky's depth IS
    // the cleared value - "equally far" is exactly what an untouched pixel holds.
    RenderState state;
    state.depth    = DepthState{ true, false, CompareOp::LessEqual };
    state.cullMode = CullMode::Front;
    return state;
}

intrusive_ptr<ShaderProgram> depthOnlyProgram()
{
    // A pass with no colour attachment still needs a fragment stage to rasterise, and the only one that tells the truth
    // about such a pass declares no output (see the shipped fragment). It applies the material's alpha rule there,
    // because a depth map that ignored a Mask material's cut-out would shadow the shape of the quad instead of the
    // leaf. The vertex stage is the content's, so this program places geometry exactly where every colour pass of the
    // same drawable places it - the reason it is not a position-only stage is in the header: that one would declare
    // inputs the geometry need not carry.
    static const intrusive_ptr<ShaderProgram> kProgram = makeProgram(u8"builtin_depth", shaders::kBuiltinForwardVert, shaders::kBuiltinDepthFrag);
    return kProgram;
}

intrusive_ptr<ShaderProgram> fullscreenVertexProgram()
{
    // ONE OBJECT FOR THE PROCESS (T93): every fullscreen program composes this stage, so a fresh vertex program per
    // call would give the backend a new identity for text that never changes.
    static const intrusive_ptr<ShaderProgram> kVertex = [] {
        auto program = make_intrusive<ShaderProgram>();
        program->setName(u8"builtin_fullscreen");
        ShaderStage vertex;
        vertex.type   = ShaderStageType::Vertex;
        vertex.source = String(shaders::kBuiltinFullscreenVert);
        program->addStage(vertex);
        return program;
    }();
    return kVertex;
}

intrusive_ptr<ShaderProgram> fullscreenCopyProgram(int attachment, FullscreenCopyChannels channels)
{
    // ONE OBJECT PER (attachment, channels) FOR THE PROCESS (T93): a chain that presents a baked picture asks for
    // this program on every build, so a fresh object per call meant a compile per build.
    static std::mutex                                                                   s_lock;
    static std::map<std::pair<int, int>, intrusive_ptr<ShaderProgram>>                  s_programs;
    const auto                                                                          key = std::make_pair(attachment, static_cast<int>(channels));
    {
        const std::lock_guard lock(s_lock);
        if (const auto it = s_programs.find(key); it != s_programs.end()) {
            return it->second;
        }
    }

    // The attachment is the sampler's BINDING in the fragment text (see the header): rewrite the one
    // line that states it. The marker below is asserted against the shipped source by
    // EmbeddedShadersTest, so an edit to the .frag cannot silently turn every copy into a copy of
    // attachment 0 — the failure mode this substitution would otherwise hide.
    constexpr char8_t marker[] = u8"layout(binding = 0) uniform sampler2D vn_copy_tex;";
    std::u8string     source(shaders::kBuiltinFullscreenCopyFrag);
    // The integer goes in as ASCII digits; the digits are the same in char8_t.
    const std::string   digits = std::to_string(attachment);
    const std::u8string attachment_text(digits.begin(), digits.end());
    if (attachment != 0) {
        const std::size_t at = source.find(marker);
        if (at != std::u8string::npos) {
            const std::u8string line = std::u8string(u8"layout(binding = ") + attachment_text + u8") uniform sampler2D vn_copy_tex;";
            source.replace(at, sizeof(marker) - 1u, line);
        }
    }
    // WHICH CHANNELS are written is a second rewrite of the same text, and its marker is asserted the
    // same way: a row whose content rides in its alpha (a G-buffer's emission + occlusion - emission is
    // HDR and usually zero, the alpha is the occlusion AND the row's write evidence) is otherwise an
    // empty tile that reads as "the pass wrote nothing" (graphics-material.md 2.8).
    constexpr char8_t output_marker[] = u8"vn_out_color = texture(vn_copy_tex, vn_uv);";
    if (channels == FullscreenCopyChannels::Alpha) {
        const std::size_t at = source.find(output_marker);
        if (at != std::u8string::npos) {
            source.replace(at, sizeof(output_marker) - 1u, std::u8string(u8"vn_out_color = vec4(vec3(texture(vn_copy_tex, vn_uv).a), 1.0);"));
        }
    }

    const String suffix  = channels == FullscreenCopyChannels::Alpha ? String(u8"_alpha") : String(u8"");
    auto         program = make_intrusive<ShaderProgram>();
    program->setName(attachment == 0 ? String(u8"builtin_fullscreen_copy") + suffix
                                     : String(u8"builtin_fullscreen_copy") + suffix + String(u8"_") + String(attachment_text));
    ShaderStage fragment;
    fragment.type   = ShaderStageType::Fragment;
    fragment.source = String(source);
    program->addStage(fragment);

    const std::lock_guard lock(s_lock);
    // Under a race two threads may have built the text; the first one published is the identity every caller gets.
    const auto [it, inserted] = s_programs.try_emplace(key, std::move(program));
    return it->second;
}

namespace
{

/** @brief The deferred lighting program's one implementation.
 *
 * The two public factories differ only in this argument, and both go through the same substitution: keeping
 * the switch here means neither public name can drift from the other (see BuiltinShaders.hpp for why the two
 * are named separately rather than selected by a boolean at the call site).
 */
intrusive_ptr<ShaderProgram> makeDeferredLightingProgram(bool with_shadow)
{
    auto program = make_intrusive<ShaderProgram>();
    program->setName(with_shadow ? u8"builtin_deferred_lighting_shadowed" : u8"builtin_deferred_lighting");
    // The unshadowed variant inserts NOTHING where the shadowed one inserts its bindings and its
    // term: both go through the same substitution, so neither program text carries scaffolding —
    // and a source that lost a marker is refused for both instead of only for one.
    // The shadowed variant differs in TWO places of the source, each marked by a comment the
    // shipped text carries (see the .frag): the declarations, and the factor that scales the
    // light's diffuse term. Both are ASSERTED against the source by EmbeddedShadersTest, so an
    // edit to the .frag that moves or renames a marker fails a test instead of silently
    // producing a program whose shadow terms are somebody else's code.
    //
    // The binding numbers are the shadow ABI (see .ai/design/graphics-architecture.md §9): a fullscreen
    // program's source occupies 0..color_count-1, its source's depth takes color_count when that
    // one is sampleable, the light block takes 6 (the binding both paths share), and the shadow map and its
    // block follow at 7 and 8 for the canonical 4-colour G-buffer this program is written against.
    std::u8string       source(shaders::kBuiltinDeferredLightingFrag);
    const std::u8string declarations = with_shadow ? shadowBindings(0u, 7u, /*qualify_set*/ false) : std::u8string{};
    if (!insertShadowAbi(source, declarations, with_shadow ? std::u8string_view(shadow_term) : std::u8string_view{})) {
        return {}; // declined: the caller reports and draws nothing (no silent stand-in)
    }

    ShaderStage fragment;
    fragment.type   = ShaderStageType::Fragment;
    fragment.source = String(source);
    program->addStage(fragment);
    return program;
}

} // namespace

intrusive_ptr<ShaderProgram> deferredLightProgram()
{
    static const intrusive_ptr<ShaderProgram> kProgram = makeDeferredLightingProgram(false);
    return kProgram;
}

intrusive_ptr<ShaderProgram> shadowedDeferredLightProgram()
{
    static const intrusive_ptr<ShaderProgram> kProgram = makeDeferredLightingProgram(true);
    return kProgram;
}

VN_GRAPHICS_NS_END
