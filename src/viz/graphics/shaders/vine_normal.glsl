// HOW A PLACEMENT TURNS A NORMAL: the inverse transpose of the placement, stated once for every vertex stage that
// hands a normal to the shading.
//
// WHY THE INVERSE TRANSPOSE. Two built-in vertex stages transform an authored normal - the forward stage and the
// G-buffer writer - and both paths' shading reads the same view-space direction. Two copies of the transform is how
// the forward picture and the G-buffer would come to disagree about one placement, and the obvious spelling is wrong
// for a LEGAL placement: a placement whose axes are scaled unevenly (a PositionAttitudeTransform's scale VECTOR, a
// shear left by a non-uniform parent scale, an instance matrix that carries one) turns a normal by the INVERSE
// TRANSPOSE. Multiplying the normal by the matrix itself keeps the direction only while the placement is rigid or
// uniformly scaled; under a non-uniform scale it sends the normal toward the stretched axis instead of away from it,
// and the surface is lit from a direction it does not have, with nothing reported (review 11 V2, review 18 Y8).
//
// THE TWO FACTORS, AND WHERE EACH LIVES (ADR-2026-12-21, graphics-shader-params.md 2.9):
//   - the DRAW factor - transpose(inverse(mat3(view * model))) - is constant per draw, so the backend packs it once
//     per recorded command into VineDrawBlock::normal (`packDrawBlock`) and the vertex stage only multiplies by it;
//   - the INSTANCE factor - transpose(inverse(mat3(vn_InstanceModel))) - cannot travel there: the instance matrix is
//     per-instance vertex data and never reaches the per-draw packing, so an INSTANCED draw composes it in the vertex
//     stage, instance factor first:
//         (view * model * instance)^-T = (view * model)^-T * instance^-T
//     and a non-uniform instance scale is handled by the same rule as a placed draw.
//
// THE DEGENERATE CASE. A placement with a zero scale on an axis collapses its subtree (see PositionAttitudeTransform),
// and the normal along the collapsed axis already had no defined direction: the matrix's upper 3x3 maps it to zero
// and the inverse transpose has no inverse to take. `Matrix3x3::inverted()` keeps the original matrix on a zero
// determinant, so the packed draw factor is deterministic (the raw upper 3x3) and the picture of a collapsed draw is
// stated by the transform, not by this function.

/**
 * @brief Transforms an authored normal into view space by a packed normal matrix (VineDrawBlock::normal).
 *
 * @param vn_normal_matrix The draw placement's inverse transpose, `transpose(inverse(mat3(view * model)))`.
 * @param vn_normal        The authored normal in object space; it does not have to be unit length.
 * @return The normal in view space, NOT normalised: the fragment stage normalises the interpolated value.
 */
vec3 vnTransformNormal(mat3 vn_normal_matrix, vec3 vn_normal)
{
    return vn_normal_matrix * vn_normal;
}

#ifdef VN_INSTANCED
/**
 * @brief Transforms a local-space normal by the inverse transpose of ONE instance's placement.
 *
 * @details
 * - The instance factor of the rule above: composed BEFORE the draw factor, because
 *   `(view * model * instance)^-T = (view * model)^-T * instance^-T`. The instance matrix is per-instance vertex
 *   data, so this is the one part of the normal transform that cannot be packed per draw.
 *
 * @param vn_instance_model The instance's placement, `mat3(vn_InstanceModel)`.
 * @param vn_normal         The authored normal in the instance's local space; it does not have to be unit length.
 * @return The normal in the draw's local space, NOT normalised.
 */
vec3 vnTransformInstanceNormal(mat3 vn_instance_model, vec3 vn_normal)
{
    return transpose(inverse(vn_instance_model)) * vn_normal;
}
#endif
