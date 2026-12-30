#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include <volk.h>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/backend_vk/internal/DrawState.hpp>
#include <vine/graphics/ProgramVariant.hpp>
#include <vine/graphics/ShaderProgram.hpp>

VN_BACKEND_VK_NS_BEGIN

class ContentRetirement;

/**
 * @brief One compiled program revision: its modules, entry points and vertex-input declarations.
 *
 * @details
 * - THE ROW NAMES ITS SOURCE, IT DOES NOT HOLD IT: `source` is a weak handle, so a description the host let go is
 *   visible to the frame-end sweep instead of being kept alive by this row.
 * - THE KEY IS THE IDENTITY (`ContentRef`), not the address: a pipeline keyed by the same identity never reads a dead
 *   value, and the registry never hands one identity out twice.
 * - A STAGE MAY BE ABSENT: the SDK allows any stage list, so this value answers what the text resolved and leaves
 *   whether that is enough to the pipeline layer.
 */
struct ProgramEntry {
    vn::wptr<const vn::graphics::ShaderProgramDescription> source;
    VkShaderModule                                         vertex{ VK_NULL_HANDLE };
    VkShaderModule                                         fragment{ VK_NULL_HANDLE };
    std::string                                            vertex_entry{ "main" };
    std::string                                            fragment_entry{ "main" };
    /// The vertex-input locations the compiled vertex stage declares (see SpirvModule::input_locations).
    std::vector<std::uint32_t> vertex_locations;
    /// Whether @c vertex_locations is the module's own answer; false keeps every geometry channel declared.
    bool vertex_locations_known{ false };
    /// Whether the compiled VERTEX stage declares the batch draw-record storage buffer (set 1 binding 0).
    bool batch_abi{ false };
    bool failed{ false };
    /// The first failure's sentence; non-empty exactly when @c failed is true.
    vn::String failure{};

    /**
     * @brief Answers whether the vertex stage reads @p location.
     *
     * @details
     * - UNKNOWN MEANS YES: a pipeline narrows its vertex input only when the stage's own answer says it may.
     *
     * @param location The geometry channel's location.
     * @return true when the stage reads it, or when that is unknown.
     */
    bool vertexStageReads(std::uint32_t location) const
    {
        return !vertex_locations_known || std::binary_search(vertex_locations.begin(), vertex_locations.end(), location);
    }
};

/**
 * @brief THE COMPILED PROGRAMS: compilation, module ownership, compile refusals and program release.
 *
 * @details
 * - PATH: `ContentPrograms` coordinates this store with `PipelineStore` under one content-lock proof and one
 *   retirement seam. This store never creates graphics pipelines; `PipelineStore` does.
 * - THE KEY IS `(ContentRef, variant)`: a failed compile is remembered per revision and variant, and a later revision
 *   is a new key that retries.
 * - RELEASE PARKS MODULES behind the coordinator's retirement seam: a submitted frame may still name them, and a
 *   recording frame may hold a share of a pipeline built from them.
 * - Not thread-safe on its own: every verb is called by `ContentPrograms` on the thread that holds the content lock.
 */
class ProgramStore final {
  public:
    ProgramStore();
    ~ProgramStore();

    ProgramStore(const ProgramStore&)            = delete;
    ProgramStore& operator=(const ProgramStore&) = delete;

  public:
    /**
     * @brief Wires the store to a device and prepares it for compilation.
     *
     * @param table  The device's entry points (borrowed).
     * @param device The logical device (borrowed).
     */
    void open(const VolkDeviceTable& table, VkDevice device) noexcept;

    /** @brief Destroys every compiled module and forgets every row (teardown only). */
    void destroy() noexcept;

    /** @brief Answers whether a device is wired and the store is usable. */
    bool ready() const noexcept;

    /**
     * @brief Gets the device's entry points.
     *
     * @return The table `open` was given, or an empty table before `open`.
     */
    const VolkDeviceTable& table() const noexcept;

    /**
     * @brief Gets (or compiles) one program text under one variant.
     *
     * @param description The program's text as a value (the entry only names it).
     * @param variant     The defines the text is compiled under.
     * @param why         Receives the first failure's reason (also on a remembered refusal).
     * @return The entry, or null when the program could not be compiled.
     */
    [[nodiscard]] ProgramEntry* ensureProgram(const vn::sptr<const vn::graphics::ShaderProgramDescription>& description,
                                              const vn::graphics::ProgramVariant&                           variant,
                                              vn::String&                                                   why,
                                              bool                                                          batch_draw = false);

    /**
     * @brief Ends every program revision whose last non-cache holder went.
     *
     * @details
     * - The returned working vector is reused across calls; `ContentPrograms` withdraws each identity through both
     *   stores so pipelines go before modules.
     *
     * @return The ended identities (borrowed; valid until the next call).
     */
    const std::vector<vn::graphics::ContentRef>& collectUnheld();

    /**
     * @brief Withdraws one program identity's compiled variants and destroys/park their modules.
     *
     * @param program   The identity to withdraw.
     * @param retirement The coordinator's park seam (empty destroys now).
     * @return How many program rows were dropped.
     */
    std::size_t withdrawProgram(const vn::graphics::ContentRef& program, ContentRetirement& retirement);

    /**
     * @brief Marks the vertex-input attributes the compiled program's vertex stage actually reads.
     *
     * @param program The compiled program whose vertex-stage input mask decides the effective inputs.
     * @param layout  The recipe layout to annotate in place (attributes and bindings stay in the key).
     */
    static void filterVertexLayoutForProgram(const ProgramEntry& program, VertexLayoutKey& layout) noexcept;

    /** @brief Gets how many program revisions were compiled, cumulative. */
    std::uint64_t programBuilds() const noexcept
    {
        return program_builds_;
    }

  private:
    /// One text identity under one variant: the complete cache key of a compiled program.
    struct ProgramKey {
        vn::graphics::ContentRef program{};
        std::uint32_t            variant{ 0 };
        bool                     batch_draw{ false };

        bool operator==(const ProgramKey& other) const noexcept
        {
            return program == other.program && variant == other.variant && batch_draw == other.batch_draw;
        }
    };

    /// The hash of a ProgramKey (the ref's two halves and the variant mixed once).
    struct ProgramKeyHash {
        std::size_t operator()(const ProgramKey& key) const noexcept
        {
            return std::hash<vn::graphics::ContentRef>{}(key.program) ^ (static_cast<std::size_t>(key.variant) << 4U) ^
                   (key.batch_draw ? static_cast<std::size_t>(0x9e3779b9U) : 0U);
        }
    };

    void destroyModules(ProgramEntry& entry) const noexcept;

    const VolkDeviceTable* table_{ nullptr };
    VolkDeviceTable        empty_table_{};
    VkDevice               device_{ VK_NULL_HANDLE };

    std::unordered_map<vn::graphics::ContentRef, std::vector<ProgramKey>> program_variants_{};
    std::unordered_map<ProgramKey, ProgramEntry, ProgramKeyHash>             programs_{};
    std::vector<vn::graphics::ContentRef>                                    ended_programs_{};
    std::uint64_t                                                            program_builds_{ 0 };
};

VN_BACKEND_VK_NS_END
