#include <vine/graphics/ProgramVariant.hpp>

#include <algorithm>
#include <string>
#include <vector>

#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/MaterialDescription.hpp>
#include <vine/graphics/ShaderAbi.hpp>

VN_GRAPHICS_NS_BEGIN

std::vector<std::string> ProgramVariant::defines() const
{
    std::vector<std::string> names;
    names.reserve(4U);
    // The KIND is not optional (see the struct note): it is the one name every variant states, because an engine
    // stage that samples the texcoord slot refuses to build without it.
    names.emplace_back(cube_texcoord ? "VN_TEXCOORD_CUBE" : "VN_TEXCOORD_UV");
    if (textured) {
        names.emplace_back("VN_TEXTURED");
    }
    if (vertex_color) {
        names.emplace_back("VN_VERTEX_COLOR");
    }
    if (instanced) {
        names.emplace_back("VN_INSTANCED");
    }
    return names;
}

std::string ProgramVariant::describe() const
{
    // THE DEFINITION LIST IS THE ONE SOURCE: describing a variant through a second copy of these switches is how the
    // compiled defines and the reported description would come to disagree.
    const std::vector<std::string> names = defines();
    std::string                    text;
    for (const std::string& name : names) {
        if (!text.empty()) {
            text += ", ";
        }
        text += name;
    }
    return text;
}

bool operator==(const ProgramVariant& left, const ProgramVariant& right) noexcept
{
    return left.textured == right.textured && left.vertex_color == right.vertex_color &&
           left.cube_texcoord == right.cube_texcoord && left.instanced == right.instanced;
}

bool operator!=(const ProgramVariant& left, const ProgramVariant& right) noexcept
{
    return !(left == right);
}

ProgramVariant variantOf(const GeometryDescription& geometry, const MaterialDescription* material, const bool instanced) noexcept
{
    using vn::graphics::attributeLocation;
    using vn::graphics::VertexAttribute;

    ProgramVariant variant;

    // ANY present slot asks for the textured variant: the switch is "has a texture set", not "which slots" (see the
    // struct note on why per-slot bits would multiply the cache).
    if (material != nullptr) {
        const MaterialParameters& values = material->values();
        variant.textured = std::any_of(values.textures.begin(), values.textures.end(),
                                       [](const TextureSlotBinding& slot) { return slot.texture != nullptr; });
        // THE MATERIAL SLOT OWNS THE SAMPLER KIND: only BaseColor may be Cube, and a Cube slot is
        // sampled by direction while every D2 slot is sampled by the UV pair. Deriving this from the
        // geometry's texcoord width would pair a sampler2D with a cube view (or the reverse) when the
        // two disagree - an unbindable descriptor the backend could only refuse after compilation.
        const TextureSlotBinding& base_color = values.textures[static_cast<std::size_t>(TextureSlot::BaseColor)];
        variant.cube_texcoord = base_color.texture != nullptr && base_color.texture->kind() == Texture::Kind::Cube;
    }

    for (const GeometryChannel& channel : geometry.channels()) {
        if (channel.channel.empty()) {
            continue;
        }
        if (channel.location == attributeLocation(VertexAttribute::Color)) {
            variant.vertex_color = true; // no backend derives a channel of its own, so a fed colour is an authored one
        }
    }

    variant.instanced = instanced;
    return variant;
}

VN_GRAPHICS_NS_END
