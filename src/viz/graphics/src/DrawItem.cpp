#include <vine/graphics/DrawItem.hpp>

#include <optional>
#include <utility>

#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/ShaderProgram.hpp>

VN_GRAPHICS_NS_BEGIN

namespace
{

/**
 * @brief Applies a material's authored two-sided statement to the command's cull state when it names no explicit one.
 *
 * @param state The authored render state the material resolves into.
 * @param sides The material's statement: unset leaves the state untouched.
 */
void applyMaterialSidesTo(RenderState& state, const std::optional<bool>& sides) noexcept
{
    if (state.cullMode || !sides.has_value()) {
        return;
    }
    state.cullMode = *sides ? CullMode::None : CullMode::Back;
}

} // namespace

void applyMaterialSides(RenderState& authored_state, const MaterialDescription* const material) noexcept
{
    if (material == nullptr) {
        return;
    }
    applyMaterialSidesTo(authored_state, material->values().double_sided);
}

DrawItem::DrawItem(sptr<Geometry> g, MaterialBinding m, const Mat4d& model, std::uint32_t primitive_index)
  : geometry(std::move(g))
  , description(geometry != nullptr ? geometry->description() : sptr<const GeometryDescription>{})
  , primitive_index(primitive_index)
  , material(std::move(m))
  , model_matrix(model)
{
    // Opacity is folded by the scene collector from leaf and subtree opacity. A material contributes the MODE
    // (Blend says "sort me as transparent"), never the magnitude - see DrawItem::isTransparent().
    //
    // The shape is taken HERE, once, where the content lives: it is what a recording side reads, so a command that
    // crosses a thread carries no read of the object it came from (see DrawItem::geometryDescription). A
    // hand-built caller states the rest through setGeometry / setMaterial / setProgram.
    if (!material.empty()) {
        // The constructor does NOT freeze material_description here: a hand-built command whose material object is
        // edited afterwards keeps reading the live values until the host publishes a description (see
        // DrawItem::materialDescription and MaterialInstanceTest.TheTransparencySortReadsTheResolvedMode). It still
        // applies the material's two-sided statement to authored culling, when no StateNode stated one - through the
        // resolved accessor, so it mints no MaterialDescription the command does not keep.
        applyMaterialSidesTo(authored_state, material.resolved().double_sided);
    }
}

void DrawItem::applyMaterialSides() noexcept
{
    vn::graphics::applyMaterialSides(authored_state, material_description.get());
}

sptr<const MaterialDescription> DrawItem::materialDescription() const
{
    if (material_description != nullptr) {
        return material_description;
    }
    // A HAND-BUILT COMMAND (see setMaterial): the object's own cache answers, once per revision - the named
    // content-side conversion, made by the caller that built the command, never by the recording side.
    return !material.empty() ? material.description() : sptr<const MaterialDescription>{};
}

sptr<const GeometryDescription> DrawItem::geometryDescription() const
{
    if (description != nullptr) {
        return description;
    }
    // A hand-built command (see setGeometry): same door, same thread.
    return geometry != nullptr ? geometry->description() : sptr<const GeometryDescription>{};
}

sptr<const ShaderProgramDescription> DrawItem::programDescription() const
{
    if (program_description != nullptr) {
        return program_description;
    }
    // A hand-built command (see setProgram): same door, same thread.
    return program != nullptr ? program->description() : sptr<const ShaderProgramDescription>{};
}

VN_GRAPHICS_NS_END
