#include <vine/backend_vk/internal/DrawState.hpp>

#include <array>

#include <vine/graphics/ShaderAbi.hpp>

VN_BACKEND_VK_NS_BEGIN

void fillVertexLayout(const vn::graphics::GeometryDescription& geometry, const bool instanced, VertexLayoutKey& out)
{
    out.bindings.clear();
    out.attributes.clear();
    out.active_attributes = 0U;
    std::uint32_t binding_index = 0U;
    for (const vn::graphics::GeometryChannel& channel : geometry.channels()) {
        if (channel.channel.empty()) {
            continue;
        }
        const std::uint32_t components = channel.channel.components;
        out.bindings.push_back(VertexLayoutBinding{ binding_index, components * static_cast<std::uint32_t>(sizeof(float)), VertexInputRate::Vertex });
        out.attributes.push_back(VertexLayoutSlot{ channel.location, components, binding_index, 0U });
        ++binding_index;
    }
    if (!instanced) {
        out.active_attributes = out.attributes.size() >= 64U ? ~std::uint64_t{ 0U } : ((std::uint64_t{ 1U } << out.attributes.size()) - 1U);
        return;
    }
    // THE INSTANCE MATRIX IS ONE STRIDE-64 INSTANCE-RATE BINDING THAT GROUPS FOUR vec4 COLUMNS at locations 12-15
    // (see ShaderAbi's InstanceModel), with column byte offsets 0/16/32/48. Encoding the binding AND its attribute
    // offsets in the key is what makes the pipeline's declared input equal the draw's binding.
    const std::uint32_t first = vn::graphics::attributeLocation(vn::graphics::VertexAttribute::InstanceModel);
    out.bindings.push_back(VertexLayoutBinding{ binding_index,
                                                vn::graphics::kInstanceMatrixColumns * 4U * static_cast<std::uint32_t>(sizeof(float)),
                                                VertexInputRate::Instance });
    for (std::uint32_t column = 0; column < vn::graphics::kInstanceMatrixColumns; ++column) {
        out.attributes.push_back(VertexLayoutSlot{ first + column, 4U, binding_index, column * 4U * static_cast<std::uint32_t>(sizeof(float)) });
    }
    out.active_attributes = out.attributes.size() >= 64U ? ~std::uint64_t{ 0U } : ((std::uint64_t{ 1U } << out.attributes.size()) - 1U);
}

bool VertexLayoutKey::operator==(const VertexLayoutKey& other) const noexcept
{
    return bindings == other.bindings && attributes == other.attributes && active_attributes == other.active_attributes;
}

std::size_t VertexLayoutKeyHash::operator()(const VertexLayoutKey& key) const noexcept
{
    std::size_t hash = 0;
    const auto  mix  = [&hash](std::uint64_t value) noexcept { hash ^= static_cast<std::size_t>(value) + 0x9e3779b97f4a7c15ULL + (hash << 6) + (hash >> 2); };
    for (const VertexLayoutBinding& binding : key.bindings) {
        mix(binding.binding);
        mix(binding.stride);
        mix(static_cast<std::uint64_t>(binding.input_rate));
    }
    for (const VertexLayoutSlot& slot : key.attributes) {
        mix(slot.location);
        mix(slot.components);
        mix(slot.binding);
        mix(slot.offset);
    }
    mix(key.active_attributes);
    return hash;
}

bool DeviceFormat::operator==(const DeviceFormat& other) const noexcept
{
    return code == other.code;
}

bool DeviceFormat::operator<(const DeviceFormat& other) const noexcept
{
    return code < other.code;
}

bool RenderPassCompatibility::operator==(const RenderPassCompatibility& other) const noexcept
{
    return color_formats == other.color_formats && depth_format == other.depth_format && device_color_formats == other.device_color_formats &&
           device_depth_format == other.device_depth_format && samples == other.samples;
}

bool PipelineKey::operator==(const PipelineKey& other) const noexcept
{
    return kind == other.kind && program == other.program && vertex_layout == other.vertex_layout &&
           compatibility == other.compatibility && variant == other.variant && topology == other.topology &&
           batch_draw == other.batch_draw;
}

bool DynamicState::operator==(const DynamicState& other) const noexcept
{
    return depth == other.depth && cull_mode == other.cull_mode && polygon_mode == other.polygon_mode &&
           polygon_offset == other.polygon_offset && line_width == other.line_width && blend == other.blend;
}

DynamicState resolveDynamicState(const vn::graphics::ResolvedCommandState& command) noexcept
{
    const vn::graphics::ResolvedRenderState& state = command.state;
    DynamicState                             resolved;
    resolved.depth          = state.depth;
    resolved.cull_mode      = state.cullMode;
    resolved.polygon_mode   = state.polygonMode;
    resolved.polygon_offset = state.polygonOffset;
    resolved.line_width     = state.lineWidth;
    resolved.blend          = state.blend;
    return resolved;
}

std::size_t PipelineKeyHash::operator()(const PipelineKey& key) const noexcept
{
    // The same combine the stream registry uses, over exactly the fields PipelineKey::operator== reads.
    std::size_t hash = 0;
    const auto  mix  = [&hash](std::uint64_t value) noexcept { hash ^= static_cast<std::size_t>(value) + 0x9e3779b97f4a7c15ULL + (hash << 6) + (hash >> 2); };
    mix(key.program.id.bits());
    mix(key.program.revision);
    mix(static_cast<std::uint64_t>(key.kind));
    for (const VertexLayoutBinding& binding : key.vertex_layout.bindings) {
        mix(binding.binding);
        mix(binding.stride);
        mix(static_cast<std::uint64_t>(binding.input_rate));
    }
    for (const VertexLayoutSlot& slot : key.vertex_layout.attributes) {
        mix(slot.location);
        mix(slot.components);
        mix(slot.binding);
        mix(slot.offset);
    }
    mix(key.vertex_layout.active_attributes);
    for (const auto format : key.compatibility.color_formats) {
        mix(static_cast<std::uint64_t>(format));
    }
    mix(key.compatibility.depth_format.has_value() ? static_cast<std::uint64_t>(*key.compatibility.depth_format) + 1U : 0U);
    for (const DeviceFormat format : key.compatibility.device_color_formats) {
        mix(format.code);
    }
    mix(key.compatibility.device_depth_format.code);
    mix(key.compatibility.samples);
    mix(key.variant);
    mix(static_cast<std::uint64_t>(key.topology));
    mix(key.batch_draw ? 1U : 0U);
    return hash;
}

namespace detail
{

std::span<const KeyAuditEntry> keyAuditTable() noexcept
{
    // The audit, as data. Each line answers "what may enter this key?" - and the answer for anything
    // that can be delivered with a set command, or written into a buffer, is "nothing".
    static constexpr std::array<KeyAuditEntry, 6> kAudit{
        {
         { "VertexLayoutKey", "complete vertex-input state: one binding per declared binding (index, stride, input rate), one attribute per declared input in binding order (location, component count/format, binding index, byte offset) - including the grouped stride-64 instance-matrix binding and its column offsets" },
         { "RenderPassCompatibility",
            "colour formats + depth format (or none) + the same attachments as OPAQUE DEVICE format codes + samples" },
         { "PipelineKey",
            "program IDENTITY + revision + draw kind (content or full-screen) + vertex layout + compatibility + the "
            "program VARIANT (the defines that change what its text means - the built-in shaders' "
            "`#pragma import_defines` line) + the primitive TOPOLOGY (a Vulkan dynamic topology may move only within "
            "the pipeline's topology class, and this engine keeps one pipeline per enum value, so the exact value "
            "is compiled in) + the draw-record ABI mode (legacy uniform block or batch storage buffer)" },
         { "DynamicState",
            "depth test/write/compare + cull + polygon mode + polygon offset + line width + blend - delivered per "
            "draw with set commands" },
         { "InstanceRecord", "model matrix + opacity + material identity + revision - per frame data" },
         { "TargetDesc.shape",
            "attachment formats (the engine's spelling AND the device's opaque codes) + depth format + samples - "
            "NEVER an extent" },
         }
    };
    return kAudit;
}

} // namespace detail

VN_BACKEND_VK_NS_END
