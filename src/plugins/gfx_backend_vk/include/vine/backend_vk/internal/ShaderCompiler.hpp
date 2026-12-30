#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <algorithm>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <vine/String.hpp>
#include <vine/graphics/ShaderProgram.hpp>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief One GLSL stage compiled to SPIR-V words, ready for `vkCreateShaderModule`.
 *
 * @details
 * - WHY A STRUCT AND NOT A `VkShaderModule`. The compilation half is what a test can run without a device: glslang
 *   needs no Vulkan object, so "GLSL -> SPIR-V" is testable on its own (and the module, which does need a device, is
 *   created by the content path that owns the device).
 * - The words are the module's whole input: `vkCreateShaderModule` takes exactly this and nothing else.
 */
struct SpirvModule {
    /// The SPIR-V words, as `vkCreateShaderModule` consumes them (empty when nothing was compiled).
    std::vector<std::uint32_t> words;

    /// Every vertex-input location the module DECLARES, sorted and unique (empty for a stage with no inputs).
    std::vector<std::uint32_t> input_locations;

    /// Whether @c input_locations is the module's own answer; false when the words could not be read as SPIR-V.
    bool input_locations_known{ false };

    /// Whether the module declares a storage-buffer descriptor at content set 1 binding 0 (`VineDrawRecords`).
    bool batch_draw_declared{ false };

    /**
     * @brief Answers whether the stage declares @p location as a vertex input.
     *
     * @details
     * - UNKNOWN MEANS YES: a module that could not be read is treated as declaring everything, so a caller that
     *   narrows a pipeline by this answer narrows only when narrowing is proven safe.
     *
     * @param location The location to ask about.
     * @return true when the stage reads that location, or when the answer is unknown.
     */
    bool declaresInput(std::uint32_t location) const
    {
        return !input_locations_known || std::binary_search(input_locations.begin(), input_locations.end(), location);
    }

    /**
     * @brief Answers whether the module holds no code.
     *
     * @return true when the words are empty.
     */
    bool empty() const noexcept
    {
        return words.empty();
    }
};

/**
 * @brief Compiles ONE GLSL stage to SPIR-V with glslang's own front end.
 *
 * @details
 * - THE DIRECT PATH. This backend calls glslang itself (supplied centrally by `cmake/VineGlslang.cmake`), because it
 *   exists to prove the seam does not need a scene graph between the engine and the driver
 *   (`.ai/design/vk-backend.md` 2.1).
 * - WHAT THE TEXT MUST BE. GLSL for Vulkan: the stage is parsed with `EShMsgVulkanRules | EShMsgSpvRules` and the
 *   SPIR-V target `1.0`, which is what `glslangValidator -V` does. The engine's programs are written for exactly that
 *   ("GLSL, compiled at run time"), and the stage's OWN text is compiled unchanged - the only addition is the
 *   variant's define names (see the overload below).
 * - THE OPTIMIZER IS OFF, and not because of a preference: this tree builds glslang with `ENABLE_OPT=OFF`
 *   (`cmake/VineGlslang.cmake` sets it), so asking SPIRV-Tools to optimize would fail to link. Unoptimized SPIR-V is
 *   valid input to every Vulkan driver.
 * - PROCESS-WIDE INITIALIZATION. glslang requires `InitializeProcess()` before the first `TShader`; it runs once per
 *   process (a `std::once_flag`), because every compilation in every device shares it.
 *
 * @param stage The stage to compile (its source and entry point; an empty source is refused).
 * @param out   Receives the SPIR-V words on success; cleared on failure (empty words, unknown input metadata),
 *              never left holding a previous module.
 * @param why   Receives glslang's own log (the reason phrase at the front) on failure, or an empty string on success.
 * @return true when the stage compiled and linked.
 */
[[nodiscard]] VN_BACKEND_VK_API bool compileStage(const vn::graphics::ShaderStage& stage, SpirvModule& out, vn::String& why);

/**
 * @brief Compiles ONE GLSL stage under a set of DEFINE names (a program VARIANT, see ProgramVariant).
 *
 * @details
 * - WHY THE NAMES ARE SEPARATE FROM THE TEXT. The engine's stages declare their switches in a
 *   `#pragma import_defines (...)` line and branch on them with `#ifdef`: the same program text is several programs,
 *   and which one it is IS the set of names handed in here. The names are delivered as a glslang PREAMBLE, which is
 *   processed before the source without disturbing its `#version` line.
 * - The names are stated as `#define <name> 1`: the engine's stages test presence (`#ifdef` / `#if defined`), and no
 *   stage reads a value.
 *
 * @param stage   The stage to compile (its source and entry point; an empty source is refused).
 * @param defines The names to define, in order (empty compiles the text as it stands).
 * @param out     Receives the SPIR-V words on success; cleared on failure (empty words, unknown input
 *                metadata), never left holding a previous module.
 * @param why     Receives glslang's own log on failure, or an empty string on success.
 * @return true when the stage compiled and linked.
 */
[[nodiscard]] VN_BACKEND_VK_API bool compileStage(const vn::graphics::ShaderStage& stage,
                                                  std::span<const std::string>     defines,
                                                  SpirvModule&                     out,
                                                  vn::String&                      why);

VN_BACKEND_VK_NS_END
