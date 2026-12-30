#include <vine/backend_vk/internal/ProgramStore.hpp>

#include <utility>

#include <vine/backend_vk/internal/ContentPark.hpp>
#include <vine/backend_vk/internal/ShaderCompiler.hpp>

VN_BACKEND_VK_NS_BEGIN

ProgramStore::ProgramStore() = default;

ProgramStore::~ProgramStore()
{
    destroy();
}

void ProgramStore::open(const VolkDeviceTable& table, const VkDevice device) noexcept
{
    table_  = &table;
    device_ = device;
}

void ProgramStore::destroy() noexcept
{
    for (auto& [description, entry] : programs_) {
        (void)description;
        destroyModules(entry);
    }
    programs_.clear();
    program_variants_.clear();
    ended_programs_.clear();
    program_builds_ = 0U;
    table_          = nullptr;
    device_         = VK_NULL_HANDLE;
}

bool ProgramStore::ready() const noexcept
{
    return table_ != nullptr && device_ != VK_NULL_HANDLE;
}

const VolkDeviceTable& ProgramStore::table() const noexcept
{
    return table_ != nullptr ? *table_ : empty_table_;
}

void ProgramStore::destroyModules(ProgramEntry& entry) const noexcept
{
    if (table_ == nullptr || device_ == VK_NULL_HANDLE) {
        entry.vertex   = VK_NULL_HANDLE;
        entry.fragment = VK_NULL_HANDLE;
        return;
    }
    if (entry.vertex != VK_NULL_HANDLE) {
        table_->vkDestroyShaderModule(device_, entry.vertex, nullptr);
        entry.vertex = VK_NULL_HANDLE;
    }
    if (entry.fragment != VK_NULL_HANDLE) {
        table_->vkDestroyShaderModule(device_, entry.fragment, nullptr);
        entry.fragment = VK_NULL_HANDLE;
    }
}

ProgramEntry* ProgramStore::ensureProgram(const vn::sptr<const vn::graphics::ShaderProgramDescription>& description,
                                          const vn::graphics::ProgramVariant&                           variant,
                                          vn::String&                                                   why,
                                          const bool                                                    batch_draw)
{
    const ProgramKey key{ description->ref(), variant.bits(), batch_draw };
    const auto       found = programs_.find(key);
    if (found != programs_.end()) {
        // THE KEY IS THE IDENTITY: the entry named by this ref is this text's entry, whatever address the value that
        // built it lived at. The lease is re-stated for the live value so the frame-end sweep does not end a row this
        // frame just used when the host re-described one identity.
        found->second.source = description;
        if (found->second.failed) {
            why = found->second.failure;
            return nullptr;
        }
        return &found->second;
    }

    ProgramEntry entry;
    entry.source = description;

    std::vector<std::string> defines = variant.defines();
    if (batch_draw) {
        defines.emplace_back("VN_BATCH_DRAW");
    }
    bool                           has_vertex{ false };
    bool                           has_fragment{ false };
    for (const vn::graphics::ShaderStage& stage : description->stages()) {
        if (stage.type == vn::graphics::ShaderStageType::Compute) {
            // NO STAGE IS DROPPED SILENTLY: this backend stages no compute program.
            entry.failed = true;
            why          = vn::String(u8"vk: this backend stages no compute program (the content path is graphics only)");
            break;
        }
        // ONE STAGE PER KIND: a graphics pipeline states one vertex and one fragment module.
        if (stage.type == vn::graphics::ShaderStageType::Vertex) {
            if (has_vertex) {
                entry.failed = true;
                why          = vn::String(u8"vk: a program declares more than one vertex stage; a graphics pipeline states one vertex stage");
                break;
            }
            has_vertex = true;
        }
        else {
            if (has_fragment) {
                entry.failed = true;
                why          = vn::String(u8"vk: a program declares more than one fragment stage; a graphics pipeline states one fragment stage");
                break;
            }
            has_fragment = true;
        }
        SpirvModule spirv;
        if (!compileStage(stage, defines, spirv, why)) {
            entry.failed = true;
            break;
        }

        VkShaderModuleCreateInfo info{};
        info.sType            = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        info.codeSize         = spirv.words.size() * sizeof(std::uint32_t);
        info.pCode            = spirv.words.data();
        VkShaderModule module = VK_NULL_HANDLE;
        if (table_->vkCreateShaderModule(device_, &info, nullptr, &module) != VK_SUCCESS) {
            entry.failed = true;
            why          = vn::String(u8"vk: vkCreateShaderModule refused the compiled stage");
            break;
        }
        if (stage.type == vn::graphics::ShaderStageType::Vertex) {
            // THE VERTEX STAGE OWNS THE BATCH RECORD DECLARATION: it is the stage the backend recompiles against the
            // batch push/record ABI (VineBatchView + set 1 binding 0 storage buffer). A fragment that happens to
            // declare the binding cannot opt the vertex stage into a layout its built-in push range does not use.
            entry.batch_abi              = spirv.batch_draw_declared;
            entry.vertex                 = module;
            entry.vertex_entry           = stage.entryPoint.as_std_str();
            entry.vertex_locations       = std::move(spirv.input_locations);
            entry.vertex_locations_known = spirv.input_locations_known;
        }
        else {
            entry.fragment       = module;
            entry.fragment_entry = stage.entryPoint.as_std_str();
        }
    }

    if (entry.failed) {
        // A REFUSED COMPILE KEEPS NO MODULE: a stage that compiled before a later refusal would otherwise stay in the
        // remembered failed row until the frame-end sweep.
        destroyModules(entry);
        entry.failure = why;
    }
    if (entry.vertex_entry.empty()) {
        entry.vertex_entry = "main";
    }
    if (entry.fragment_entry.empty()) {
        entry.fragment_entry = "main";
    }

    // TWO INDEXES, ONE OWNERSHIP: the program table holds the row and `program_variants_` is the reverse index
    // `withdrawProgram`/`collectUnheld` walk. A failure between the two inserts must roll the first back (and
    // destroy any modules it already holds), or that row would never be found by a release or the frame-end sweep.
    std::pair<std::unordered_map<ProgramKey, ProgramEntry, ProgramKeyHash>::iterator, bool> inserted;
    try {
        inserted = programs_.emplace(key, std::move(entry));
    }
    catch (...) {
        // `emplace` did not install the row; the local entry still owns the compiled modules.
        destroyModules(entry);
        throw;
    }
    if (inserted.second) {
        try {
            program_variants_[key.program].push_back(key);
        }
        catch (...) {
            ProgramEntry removed = std::move(inserted.first->second);
            programs_.erase(inserted.first);
            destroyModules(removed);
            throw;
        }
    }
    if (inserted.first->second.failed) {
        return nullptr;
    }
    ++program_builds_;
    return &inserted.first->second;
}

const std::vector<vn::graphics::ContentRef>& ProgramStore::collectUnheld()
{
    ended_programs_.clear();
    for (const auto& [identity, variants] : program_variants_) {
        for (const ProgramKey& variant : variants) {
            const auto entry = programs_.find(variant);
            if (entry != programs_.end() && entry->second.source.expired()) {
                ended_programs_.push_back(identity);
                break;
            }
        }
    }
    return ended_programs_;
}

std::size_t ProgramStore::withdrawProgram(const vn::graphics::ContentRef& program, ContentRetirement& retirement)
{
    std::size_t dropped = 0;
    std::vector<VkShaderModule> modules;
    if (const auto listed = program_variants_.find(program); listed != program_variants_.end()) {
        for (const ProgramKey& variant : listed->second) {
            const auto found = programs_.find(variant);
            if (found == programs_.end()) {
                continue;
            }
            if (found->second.vertex != VK_NULL_HANDLE) {
                modules.push_back(found->second.vertex);
            }
            if (found->second.fragment != VK_NULL_HANDLE) {
                modules.push_back(found->second.fragment);
            }
            programs_.erase(found);
            ++dropped;
        }
        program_variants_.erase(listed);
    }
    if (!modules.empty()) {
        // MODULE DESTRUCTION PARKS BEHIND THE COORDINATOR'S SEAM: a frame may still be recording with these modules.
        retirement.releaseLater(std::weak_ptr<const void>{},
                                [table = table_, device = device_, modules = std::move(modules)]() {
                                    if (table == nullptr || device == VK_NULL_HANDLE) {
                                        return;
                                    }
                                    for (const VkShaderModule module : modules) {
                                        table->vkDestroyShaderModule(device, module, nullptr);
                                    }
                                });
    }
    return dropped;
}

void ProgramStore::filterVertexLayoutForProgram(const ProgramEntry& program, VertexLayoutKey& layout) noexcept
{
    layout.active_attributes = 0U;
    for (std::size_t index = 0; index < layout.attributes.size() && index < 64U; ++index) {
        if (program.vertexStageReads(layout.attributes[index].location)) {
            layout.active_attributes |= std::uint64_t{ 1U } << index;
        }
    }
}

VN_BACKEND_VK_NS_END
