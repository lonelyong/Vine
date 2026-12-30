#version 450
// The backend compiles this stage once per variant, and a variant's define is delivered
// ONLY when the source asks for it on this line: a name that is missing here is silently dropped (the
// branch that tests it stays dead, with no error from any layer). Keep the list in sync with the
// backend's variants — scripts/vn_shader_check.sh compiles every combination of these names.
#pragma import_defines (VN_VERTEX_COLOR, VN_TEXTURED, VN_TEXCOORD_UV, VN_TEXCOORD_CUBE, VN_INSTANCED, VN_BATCH_DRAW)
// The per-drawable block, read here for `params.y` (the point size). The vertex stage used to see only the push
// constants; the block's set is already visible to this stage, so the size costs one read, not a new binding.
#define VN_PARAM_DRAW
#include "vine_params.glsl"
#include "vine_normal.glsl"
layout(push_constant) uniform PushConstants
{
#ifdef VN_BATCH_DRAW
    mat4 clip_from_world;
    mat4 view;
#else
    mat4 projection;
    mat4 modelView;
#endif
} vn_pc;
layout(location = 0) in vec3 vn_Vertex;
layout(location = 1) in vec3 vn_Normal;
#ifdef VN_INSTANCED
// One instance's model matrix, applied in the drawable's local space: `vn_pc.modelView` already carries the
// scene node's world, and this is what places the instance relative to it.
layout(location = 12) in mat4 vn_InstanceModel;
#endif
#ifdef VN_VERTEX_COLOR
layout(location = 2) in vec4 vn_Color;
#endif
#ifdef VN_TEXTURED
// The slot's KIND is NAMED, never defaulted: the backend sets exactly ONE of the two names for every
// drawable, from the material's BaseColor slot kind (Cube is a direction sampled by a cube map, D2 is a UV pair -
// see ProgramVariant), so a variant that samples the slot without saying what the slot
// IS cannot be built at all. The fragment stage below declares the matching sampler.
#if defined(VN_TEXCOORD_CUBE)
// A cube map is sampled BY DIRECTION, so the same slot carries three scalars (xyz) instead of a UV
// pair (the program's variant declares the texcoord kind).
layout(location = 8) in vec3 vn_TexCoord0;
#elif defined(VN_TEXCOORD_UV)
layout(location = 8) in vec2 vn_TexCoord0;
#else
#error a sampled texcoord slot needs one kind: define VN_TEXCOORD_UV or VN_TEXCOORD_CUBE
#endif
#endif
layout(location = 0) out vec3 vn_view_pos;
layout(location = 1) out vec3 vn_view_normal;
#ifdef VN_BATCH_DRAW
// The batch fragment stages need the per-draw opacity, but a fragment stage cannot index the vertex-stage record
// buffer by gl_InstanceIndex; the vertex stage forwards the one value the coverage rule reads.
layout(location = 4) flat out float vn_draw_opacity;
#endif
#ifdef VN_VERTEX_COLOR
layout(location = 2) out vec4 vn_color;
#endif
#ifdef VN_TEXTURED
#if defined(VN_TEXCOORD_CUBE)
layout(location = 3) out vec3 vn_uv;
#elif defined(VN_TEXCOORD_UV)
layout(location = 3) out vec2 vn_uv;
#else
#error a sampled texcoord slot needs one kind: define VN_TEXCOORD_UV or VN_TEXCOORD_CUBE
#endif
#endif
void main()
{
#ifdef VN_BATCH_DRAW
    // The record for this draw is indexed by gl_InstanceIndex: an indirect batch command states firstInstance = the
    // record's global index, so every draw in one call reads its own model, opacity and view-space normal matrix.
    VineDrawRecord vn_draw_record = vn_draw_records[gl_InstanceIndex];
    vec4 vn_world_position = vn_draw_record.model * vec4(vn_Vertex, 1.0);
    vec4 vn_view_position  = vn_pc.view * vn_world_position;
    vn_view_pos            = vn_view_position.xyz;
    vn_view_normal         = vnTransformNormal(vn_draw_record.normal, vn_Normal);
#ifdef VN_VERTEX_COLOR
    vn_color = vn_Color;
#endif
#ifdef VN_TEXTURED
    vn_uv = vn_TexCoord0;
#endif
    vn_draw_opacity = vn_draw_record.params.x;
    // Reverse-Z: clip_from_world is the folded projection * view, so this maps near to 1 and far to 0.
    gl_Position = vn_pc.clip_from_world * vn_world_position;
    gl_PointSize = vn_draw_record.params.y;
#else
    // View space on purpose: the lights arrive in view space (VineLightsBlock),
    // so the fragment stage never needs the world matrix. An instanced draw multiplies
    // the instance's local matrix on the right, which is exactly the drawn node's placement
    // in the drawable's frame.
    mat4 vn_model_view = vn_pc.modelView;
#ifdef VN_INSTANCED
    vn_model_view = vn_model_view * vn_InstanceModel;
#endif
    vec4 vn_view_position = vn_model_view * vec4(vn_Vertex, 1.0);
    vn_view_pos = vn_view_position.xyz;
    // THE NORMAL IS NOT A POSITION: a placement that scales its axes unevenly turns a normal by the
    // inverse transpose, not by the matrix - and the one function that states that rule is vine_normal.glsl, which
    // the G-buffer writer includes too, so the two paths cannot disagree about one placement. The draw placement's
    // factor is packed once per draw (VineDrawBlock::normal); an instance matrix is per-instance vertex data and
    // never reaches that block, so its factor composes here FIRST:
    // (view * model * instance)^-T = (view * model)^-T * instance^-T.
    vec3 vn_object_normal = vn_Normal;
#ifdef VN_INSTANCED
    vn_object_normal = vnTransformInstanceNormal(mat3(vn_InstanceModel), vn_object_normal);
#endif
    vn_view_normal = vnTransformNormal(vn_draw.normal, vn_object_normal);
#ifdef VN_VERTEX_COLOR
    vn_color = vn_Color;
#endif
#ifdef VN_TEXTURED
    vn_uv = vn_TexCoord0;
#endif
    // Reverse-Z: the projection the push range carries is already folded, so it maps near to 1 and far to 0,
    // which is what this backend's depth compare (GREATER) expects. The convention is the ABI's
    // (ShaderAbi.hpp, kFarClipZ), not a stage's to apply.
    gl_Position = vn_pc.projection * vn_view_position;
    // A POINT_LIST pipeline needs a vertex stage that STATICALLY writes gl_PointSize: without
    // maintenance5 (and with no tessellation / geometry stage) a point draw from a stage that never
    // writes it is invalid, at pipeline creation and at every draw (VUID-...-topology-08773 and
    // VUID-...-primitiveTopology-10748). 1.0 is Vulkan's own default, so any geometry of this engine
    // may be drawn as points and nothing changes for triangles.
    //
    // THE SIZE COMES FROM THE DRAW BLOCK (`params.y`): a StateNode's setPointSize, or the pass'
    // point-size override, already resolved and floored at 1.0 by resolveRenderState. It is data, not
    // state, so changing it never recompiles this pipeline; triangles and lines ignore the value, and a
    // device wider than one pixel needs the largePoints feature (which the backend requires).
    gl_PointSize = vn_draw.params.y;
#endif
}
