#include <vine/backend_vk/internal/ShaderCompiler.hpp>

#include <map>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include <glslang/Public/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>
#include <glslang/SPIRV/GlslangToSpv.h>

VN_BACKEND_VK_NS_BEGIN

namespace
{

/// @brief glslang's process-wide initialization, run once before the first stage is parsed.
std::once_flag s_glslangInit;

/**
 * @brief Maps an SDK stage kind to glslang's language enum.
 *
 * @param type The SDK stage kind.
 * @return The glslang language, or `EShLangCount` for a stage this backend does not compile.
 */
EShLanguage languageOf(vn::graphics::ShaderStageType type) noexcept
{
    switch (type) {
    case vn::graphics::ShaderStageType::Vertex: return EShLangVertex;
    case vn::graphics::ShaderStageType::Fragment: return EShLangFragment;
    case vn::graphics::ShaderStageType::Compute: return EShLangCompute;
    }
    return EShLangCount;
}

/**
 * @brief Builds the message a failed compilation reports: glslang's log, or a statement that there was none.
 *
 * @param log glslang's info log (may be null).
 * @return The diagnostic text.
 */
vn::String messageOf(const char* log)
{
    if (log == nullptr || *log == '\0') {
        return vn::String(u8"glslang refused the stage without a message");
    }
    return vn::String(reinterpret_cast<const char8_t*>(log));
}

/**
 * @brief Reads back from the compiled words WHICH vertex-input locations the stage declares.
 *
 * @details
 * - WHY THE BACKEND READS ITS OWN OUTPUT. A pipeline may declare fewer vertex attributes than the geometry carries,
 *   and the honest set is the one the VERTEX STAGE reads: declaring the others costs a validation warning ("attribute
 *   at location N not consumed by vertex shader") and describes a pipeline nobody wrote. The compiled module is the
 *   only authority on what the stage reads - the source is conditional, so it cannot be asked directly.
 * - WHAT IT READS: every `OpVariable` in the Input storage class, its `Location` decoration, and its TYPE - the
 *   decoration answers the FIRST location and the type answers how far the value reaches (a matrix owns one location
 *   per column, the instance stream being the case that matters). Where a type cannot be resolved the answer is left
 *   UNKNOWN, which callers treat as "declares everything" (`G10`: narrowing on a guess would drop real data).
 *
 * @param module The compiled stage; its words are read, its input_locations answered (known when they could be).
 */
void describeInputLocations(SpirvModule& module)
{
    module.input_locations.clear();
    module.input_locations_known = false;

    // SPIR-V's first five words are the header (magic, version, generator, bound, reserved).
    constexpr std::uint32_t kHeaderWords = 5U;
    constexpr std::uint32_t kMagicNumber = 0x07230203U;
    constexpr std::uint32_t kOpTypeBool   = 20U;
    constexpr std::uint32_t kOpTypeInt    = 21U;
    constexpr std::uint32_t kOpTypeFloat  = 22U;
    constexpr std::uint32_t kOpTypeVector = 23U;
    constexpr std::uint32_t kOpTypeMatrix = 24U;
    constexpr std::uint32_t kOpTypePointer = 32U;
    constexpr std::uint32_t kOpVariable  = 59U;
    constexpr std::uint32_t kOpDecorate  = 71U;
    constexpr std::uint32_t kDecorationLocation = 30U;
    constexpr std::uint32_t kStorageClassInput  = 1U;

    const std::vector<std::uint32_t>& words = module.words;
    if (words.size() <= kHeaderWords || words[0] != kMagicNumber) {
        return;
    }

    // The declarations of one module, collected first and joined afterwards: a decoration is not required to sit next
    // to the variable it decorates, and a variable names a POINTER to its type rather than the type itself.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> decorated; // (id, first location)
    std::vector<std::uint32_t>                          inputs;    // the Input-class variables' ids
    std::map<std::uint32_t, std::uint32_t>              pointee;   // pointer type id -> pointee type id
    std::map<std::uint32_t, std::uint32_t>              locations; // type id -> locations it occupies
    std::map<std::uint32_t, std::uint32_t>              input_type; // variable id -> its pointer type id

    for (std::size_t offset = kHeaderWords; offset < words.size();) {
        const std::uint32_t instruction = words[offset];
        const std::uint32_t count       = instruction >> 16U;
        const std::uint32_t opcode      = instruction & 0xffffU;
        if (count == 0U || offset + count > words.size()) {
            module.input_locations.clear(); // truncated module: the answer stays unknown rather than half-read
            return;
        }
        switch (opcode) {
        case kOpDecorate:
            if (count >= 4U && words[offset + 2U] == kDecorationLocation) {
                decorated.emplace_back(words[offset + 1U], words[offset + 3U]);
            }
            break;
        case kOpVariable:
            if (count >= 4U && words[offset + 3U] == kStorageClassInput) {
                inputs.push_back(words[offset + 2U]);
                input_type[words[offset + 2U]] = words[offset + 1U];
            }
            break;
        case kOpTypePointer:
            // [result id, storage class, type id]
            pointee[words[offset + 1U]] = words[offset + 3U];
            break;
        case kOpTypeFloat:
        case kOpTypeInt:
        case kOpTypeBool:
        case kOpTypeVector:
            // A scalar and a vector each occupy exactly one location.
            locations[words[offset + 1U]] = 1U;
            break;
        case kOpTypeMatrix:
            // [result id, column type, column count]: one location PER COLUMN, which is what the instance stream is.
            locations[words[offset + 1U]] = words[offset + 3U];
            break;
        default:
            break;
        }
        offset += count;
    }

    for (const std::uint32_t id : inputs) {
        std::uint32_t first_location = 0U;
        bool          has_location   = false;
        for (const auto& [decorated_id, location] : decorated) {
            if (decorated_id == id) {
                first_location = location;
                has_location   = true;
                break;
            }
        }
        if (!has_location) {
            continue; // a built-in input (gl_VertexIndex and friends): not a vertex attribute, nothing to declare
        }

        const auto  pointer = input_type.find(id);
        const auto  target  = pointer != input_type.end() ? pointee.find(pointer->second) : pointee.end();
        const auto  width   = pointee.end() != target ? locations.find(target->second) : locations.end();
        if (width == locations.end()) {
            module.input_locations.clear(); // an input whose type this function does not size: leave every channel declared
            return;
        }
        for (std::uint32_t step = 0U; step < width->second; ++step) {
            module.input_locations.push_back(first_location + step);
        }
    }

    std::sort(module.input_locations.begin(), module.input_locations.end());
    module.input_locations.erase(std::unique(module.input_locations.begin(), module.input_locations.end()), module.input_locations.end());
    module.input_locations_known = true;
}

/**
 * @brief Records whether the compiled module declares the batch draw-record storage buffer at set 1 binding 0.
 *
 * @details
 * - THE REFLECTION FACT THE BATCH ABI OPTS IN WITH: a program compiled with `VN_BATCH_DRAW` that still keeps the
 *   legacy set 1 uniform block does not declare this binding and stays on the legacy recording path. SPIR-V 1.0
 *   encodes storage buffers as `Uniform` variables whose struct carries `BufferBlock`; newer targets use the
 *   `StorageBuffer` storage class, so both forms are accepted.
 *
 * @param module The compiled stage; its flag is written from the declarations found.
 */
void describeBatchDrawDeclaration(SpirvModule& module)
{
    module.batch_draw_declared = false;
    constexpr std::uint32_t kHeaderWords = 5U;
    constexpr std::uint32_t kMagicNumber = 0x07230203U;
    constexpr std::uint32_t kOpDecorate          = 71U;
    constexpr std::uint32_t kOpVariable          = 59U;
    constexpr std::uint32_t kOpTypePointer       = 32U;
    constexpr std::uint32_t kDecorationBlock     = 2U;
    constexpr std::uint32_t kDecorationBufferBlock = 3U;
    constexpr std::uint32_t kDecorationBinding   = 33U;
    constexpr std::uint32_t kDecorationDescriptorSet = 34U;
    constexpr std::uint32_t kStorageClassUniform = 2U;
    constexpr std::uint32_t kStorageClassStorageBuffer = 12U;

    const std::vector<std::uint32_t>& words = module.words;
    if (words.size() <= kHeaderWords || words[0] != kMagicNumber) {
        return;
    }
    std::map<std::uint32_t, std::uint32_t> descriptor_sets;
    std::map<std::uint32_t, std::uint32_t> bindings;
    std::map<std::uint32_t, std::uint32_t> pointer_pointee;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> uniform_variables; // (pointee type, variable id)
    std::vector<std::pair<std::uint32_t, std::uint32_t>> storage_variables; // (pointee type, variable id)
    std::map<std::uint32_t, bool> buffer_blocks;

    for (std::size_t offset = kHeaderWords; offset < words.size();) {
        const std::uint32_t instruction = words[offset];
        const std::uint32_t count       = instruction >> 16U;
        const std::uint32_t opcode      = instruction & 0xffffU;
        if (count == 0U || offset + count > words.size()) {
            return;
        }
        switch (opcode) {
        case kOpDecorate:
            if (count >= 3U) {
                const std::uint32_t target     = words[offset + 1U];
                const std::uint32_t decoration = words[offset + 2U];
                if (decoration == kDecorationBufferBlock) {
                    buffer_blocks[target] = true;
                }
                else if (decoration == kDecorationBlock) {
                    buffer_blocks[target] = false;
                }
                else if (count >= 4U && decoration == kDecorationDescriptorSet) {
                    descriptor_sets[target] = words[offset + 3U];
                }
                else if (count >= 4U && decoration == kDecorationBinding) {
                    bindings[target] = words[offset + 3U];
                }
            }
            break;
        case kOpTypePointer:
            if (count >= 4U) {
                pointer_pointee[words[offset + 1U]] = words[offset + 3U];
            }
            break;
        case kOpVariable:
            if (count >= 4U) {
                const std::uint32_t pointer_type = words[offset + 1U];
                const std::uint32_t variable     = words[offset + 2U];
                const std::uint32_t storage      = words[offset + 3U];
                const std::uint32_t pointee      = pointer_pointee.count(pointer_type) != 0U ? pointer_pointee[pointer_type] : 0U;
                if (storage == kStorageClassStorageBuffer) {
                    storage_variables.emplace_back(pointee, variable);
                }
                else if (storage == kStorageClassUniform) {
                    uniform_variables.emplace_back(pointee, variable);
                }
            }
            break;
        default:
            break;
        }
        offset += count;
    }

    const auto is_set_one_binding_zero = [&descriptor_sets, &bindings](const std::uint32_t id) {
        const auto set = descriptor_sets.find(id);
        const auto binding = bindings.find(id);
        return set != descriptor_sets.end() && binding != bindings.end() && set->second == 1U && binding->second == 0U;
    };
    for (const auto& [pointee, variable] : storage_variables) {
        (void)pointee;
        if (is_set_one_binding_zero(variable)) {
            module.batch_draw_declared = true;
            return;
        }
    }
    for (const auto& [pointee, variable] : uniform_variables) {
        if (is_set_one_binding_zero(variable) && buffer_blocks[pointee]) {
            module.batch_draw_declared = true;
            return;
        }
    }
}

} // namespace

namespace
{

/**
 * @brief The stage's compilation, under @p defines (see the header's two entries).
 *
 * @param stage   The stage to compile.
 * @param defines The names to define before the source, in order.
 * @param out     Receives the SPIR-V words.
 * @param why     Receives the failure's reason.
 * @return true when the stage compiled and linked.
 */
bool compileWithDefines(const vn::graphics::ShaderStage& stage,
                                      const std::span<const std::string> defines,
                                      SpirvModule&                       out,
                                      vn::String&                        why)
{
    why = vn::String();
    out.words.clear();
    // METADATA IS THE MODULE'S, NOT A PREVIOUS MODULE'S: a reused `SpirvModule` must not keep the vertex
    // input locations of an earlier compilation when this one fails before `describeInputLocations` can replace them.
    out.input_locations.clear();
    out.input_locations_known = false;
    out.batch_draw_declared   = false;

    if (stage.source.empty()) {
        why = vn::String(u8"the stage carries no GLSL source");
        return false;
    }

    const EShLanguage language = languageOf(stage.type);
    if (language == EShLangCount) {
        why = vn::String(u8"vk: only vertex, fragment and compute stages are compiled");
        return false;
    }

    std::call_once(s_glslangInit, []() { glslang::InitializeProcess(); });

    // THE TEXT IS HANDED OVER AS BYTES: String stores UTF-8 and std_str_view() aliases that storage, so nothing is
    // converted. The length is passed too, because a shader source is not required to be terminated.
    const std::string_view text = stage.source.std_str_view();

    glslang::TShader shader(language);
    const char* const strings[1]{ text.data() };
    const int         lengths[1]{ static_cast<int>(text.size()) };
    shader.setStringsWithLengths(strings, lengths, 1);
    shader.setEntryPoint(stage.entryPoint.empty() ? "main" : stage.entryPoint.as_std_str().c_str());

    // THE VARIANT'S NAMES, as a preamble: glslang processes it before the source and without disturbing the
    // `#version` line, which is exactly what a `#define` set has to be. No stage reads a value, so each name is
    // defined as 1 (see the header).
    std::string preamble;
    if (!defines.empty()) {
        for (const std::string& name : defines) {
            preamble += "#define ";
            preamble += name;
            preamble += " 1\n";
        }
        shader.setPreamble(preamble.c_str());
    }

    // THE VULKAN TARGET, exactly what `glslangValidator -V` states: SPIR-V 1.0 for Vulkan 1.0. A stage written for a
    // higher Vulkan version still parses (the text's own #version governs the language), and the device this backend
    // creates asks for no feature that a higher SPIR-V version would be needed for.
    shader.setEnvInput(glslang::EShSourceGlsl, language, glslang::EShClientVulkan, 100);
    shader.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_0);
    shader.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_0);

    const EShMessages messages = static_cast<EShMessages>(EShMsgSpvRules | EShMsgVulkanRules);
    if (!shader.parse(GetDefaultResources(), 100, false, messages)) {
        why = messageOf(shader.getInfoLog());
        return false;
    }

    glslang::TProgram program;
    program.addShader(&shader);
    if (!program.link(messages)) {
        why = messageOf(program.getInfoLog());
        return false;
    }

    glslang::SpvOptions options;
    options.generateDebugInfo = false;
    // THE OPTIMIZER STAYS OFF: an in-tree glslang may be built with ENABLE_OPT=OFF (see cmake/VineGlslang.cmake), and
    // SPIRV-Tools would then be a symbol nobody links. Unoptimized SPIR-V is valid driver input.
    options.disableOptimizer = true;
    options.validate         = false;
    glslang::GlslangToSpv(*program.getIntermediate(language), out.words, &options);

    if (out.words.empty()) {
        why = vn::String(u8"glslang produced no SPIR-V for the stage");
        return false;
    }
    // ONLY A VERTEX STAGE DECLARES VERTEX INPUTS: reading every stage's `Input` variables reported a
    // fragment stage's location-5 varying as a vertex-input location; a non-vertex stage owns none, known and empty.
    describeBatchDrawDeclaration(out);
    if (stage.type == vn::graphics::ShaderStageType::Vertex) {
        describeInputLocations(out);
    }
    else {
        out.input_locations.clear();
        out.input_locations_known = true;
    }
    return true;
}

} // namespace

bool compileStage(const vn::graphics::ShaderStage& stage, SpirvModule& out, vn::String& why)
{
    return compileWithDefines(stage, {}, out, why);
}

bool compileStage(const vn::graphics::ShaderStage& stage, const std::span<const std::string> defines, SpirvModule& out, vn::String& why)
{
    return compileWithDefines(stage, defines, out, why);
}

VN_BACKEND_VK_NS_END
