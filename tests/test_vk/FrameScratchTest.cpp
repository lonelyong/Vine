/**
 * @brief The descriptor-set cache's capacity and eviction: a full cache evicts a set NOT used in the current frame,
 *        and never one the current command buffer already named.
 *
 * WHY THIS FILE EXISTS. The set cache used to be a `std::map` with a fixed pool and no eviction trigger (backlog T69):
 * a scene whose distinct resource sets exceeded the pool's capacity failed draws with `DescriptorSetMissing` while
 * stale entries sat in the cache. The capacity is one `FrameScratch::create` parameter that sizes the pool,
 * and a miss at capacity evicts the least-recently-used set whose `last_frame` is older than the current
 * frame. A set used in the current frame is never evicted because an earlier command of the same command buffer still
 * names it.
 */

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include <volk.h>

#include <vine/Ptr.hpp>
#include <vine/backend_vk/internal/ContentAbi.hpp>
#include <vine/backend_vk/internal/Device.hpp>
#include <vine/backend_vk/internal/FrameScratch.hpp>
#include <vine/backend_vk/internal/MemoryAllocator.hpp>
#include <vine/backend_vk/internal/ResourceTokens.hpp>
#include <vine/graphics/DrawAbi.hpp>
#include <vine/graphics/LightAbi.hpp>
#include <vine/graphics/RenderBackendRegistry.hpp>
#include <vine/graphics/ShaderAbi.hpp>

using vn::sptr;
using vn::backend_vk::Device;
using vn::backend_vk::FrameScratch;
using vn::backend_vk::Handles;
using vn::backend_vk::MemoryAllocator;
using vn::backend_vk::MemorySlice;
using vn::graphics::DeviceDesc;
using vn::graphics::DevicePresentation;
using vn::graphics::RenderBackend;
using vn::graphics::RenderBackendRegistry;

namespace
{

/**
 * @brief The real device a frame scratch needs: an allocator, one 1x1 image with four views, a sampler and the three
 *        descriptor-set layouts the scratch writes against.
 */
struct ScratchDevice {
    sptr<RenderBackend> backend;
    Handles             handles{};
    VolkDeviceTable     table{};
    MemoryAllocator     allocator;
    VkImage             image{ VK_NULL_HANDLE };
    MemorySlice         image_memory{};
    std::array<VkImageView, 4U> views{};
    VkSampler                   sampler{ VK_NULL_HANDLE };
    VkDescriptorSetLayout       content_layout{ VK_NULL_HANDLE };
    VkDescriptorSetLayout       draw_layout{ VK_NULL_HANDLE };
    VkDescriptorSetLayout       fullscreen_layout{ VK_NULL_HANDLE };
    vn::backend_vk::ResourceTokens tokens;
    bool                        ready{ false };

    ScratchDevice()
    {
        backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
        if (backend == nullptr || !backend->initialize()) {
            return;
        }
        auto* const device = dynamic_cast<Device*>(backend.get());
        if (device == nullptr) {
            return;
        }
        handles = device->handles();
        if (handles.device == VK_NULL_HANDLE || handles.physical == VK_NULL_HANDLE) {
            return;
        }
        volkLoadDeviceTable(&table, handles.device);
        VkPhysicalDeviceMemoryProperties memory{};
        vkGetPhysicalDeviceMemoryProperties(handles.physical, &memory);
        if (!allocator.open(table, handles.device, memory, 0U, 0U, 1U)) {
            return;
        }
        if (!createImage() || !createSampler() || !createLayouts()) {
            return;
        }
        ready = true;
    }

    ~ScratchDevice()
    {
        if (handles.device != VK_NULL_HANDLE) {
            for (const VkImageView view : views) {
                if (view != VK_NULL_HANDLE) {
                    table.vkDestroyImageView(handles.device, view, nullptr);
                }
            }
            if (sampler != VK_NULL_HANDLE) {
                table.vkDestroySampler(handles.device, sampler, nullptr);
            }
            for (VkDescriptorSetLayout* layout : { &content_layout, &draw_layout, &fullscreen_layout }) {
                if (*layout != VK_NULL_HANDLE) {
                    table.vkDestroyDescriptorSetLayout(handles.device, *layout, nullptr);
                }
            }
            if (image != VK_NULL_HANDLE) {
                table.vkDestroyImage(handles.device, image, nullptr);
            }
        }
        allocator.release(image_memory);
        allocator.close();
        if (backend != nullptr) {
            backend->shutdown();
        }
    }

    bool createImage()
    {
        VkImageCreateInfo info{};
        info.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        info.imageType     = VK_IMAGE_TYPE_2D;
        info.format        = VK_FORMAT_R8G8B8A8_UNORM;
        info.extent        = VkExtent3D{ 1U, 1U, 1U };
        info.mipLevels     = 1U;
        info.arrayLayers   = 1U;
        info.samples       = VK_SAMPLE_COUNT_1_BIT;
        info.tiling        = VK_IMAGE_TILING_OPTIMAL;
        info.usage         = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        info.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
        info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (table.vkCreateImage(handles.device, &info, nullptr, &image) != VK_SUCCESS) {
            image = VK_NULL_HANDLE;
            return false;
        }
        VkMemoryRequirements requirements{};
        table.vkGetImageMemoryRequirements(handles.device, image, &requirements);
        image_memory = allocator.allocate(requirements, vn::backend_vk::MemoryPurpose::DeviceLocal, vn::backend_vk::MemoryTiling::Optimal);
        if (!image_memory.valid() ||
            table.vkBindImageMemory(handles.device, image, image_memory.memory, image_memory.offset) != VK_SUCCESS) {
            return false;
        }
        for (VkImageView& view : views) {
            VkImageViewCreateInfo view_info{};
            view_info.sType                           = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            view_info.image                           = image;
            view_info.viewType                        = VK_IMAGE_VIEW_TYPE_2D;
            view_info.format                          = VK_FORMAT_R8G8B8A8_UNORM;
            view_info.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
            view_info.subresourceRange.levelCount     = 1U;
            view_info.subresourceRange.layerCount     = 1U;
            if (table.vkCreateImageView(handles.device, &view_info, nullptr, &view) != VK_SUCCESS) {
                view = VK_NULL_HANDLE;
                return false;
            }
        }
        return true;
    }

    bool createSampler()
    {
        VkSamplerCreateInfo info{};
        info.sType        = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        info.magFilter    = VK_FILTER_NEAREST;
        info.minFilter    = VK_FILTER_NEAREST;
        info.mipmapMode   = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (table.vkCreateSampler(handles.device, &info, nullptr, &sampler) != VK_SUCCESS) {
            sampler = VK_NULL_HANDLE;
            return false;
        }
        return true;
    }

    bool createLayouts()
    {
        const auto make_layout = [this](const std::vector<VkDescriptorSetLayoutBinding>& bindings, VkDescriptorSetLayout& layout) {
            VkDescriptorSetLayoutCreateInfo info{};
            info.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
            info.bindingCount = static_cast<std::uint32_t>(bindings.size());
            info.pBindings    = bindings.data();
            if (table.vkCreateDescriptorSetLayout(handles.device, &info, nullptr, &layout) != VK_SUCCESS) {
                layout = VK_NULL_HANDLE;
                return false;
            }
            return true;
        };
        const auto binding = [](const std::uint32_t number, const VkDescriptorType type) {
            VkDescriptorSetLayoutBinding out{};
            out.binding         = number;
            out.descriptorType  = type;
            out.descriptorCount = 1U;
            out.stageFlags      = VK_SHADER_STAGE_ALL;
            return out;
        };

        std::vector<VkDescriptorSetLayoutBinding> content;
        content.push_back(binding(vn::backend_vk::detail::kMaterialBinding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC));
        for (std::uint32_t slot = 0U; slot < vn::backend_vk::detail::kTextureSlots; ++slot) {
            content.push_back(binding(vn::backend_vk::detail::kTextureBindingBase + slot, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER));
        }
        content.push_back(binding(vn::backend_vk::detail::kLightsBinding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC));
        content.push_back(binding(vn::backend_vk::detail::kShadowMapBinding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER));
        content.push_back(binding(vn::backend_vk::detail::kShadowBlockBinding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC));

        std::vector<VkDescriptorSetLayoutBinding> fullscreen;
        for (std::uint32_t slot = 0U; slot < vn::backend_vk::detail::kFullscreenSamplerBindings; ++slot) {
            fullscreen.push_back(binding(vn::backend_vk::detail::kFullscreenSamplerBindingBase + slot, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER));
        }
        fullscreen.push_back(binding(vn::backend_vk::detail::kLightsBinding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC));
        fullscreen.push_back(binding(vn::backend_vk::detail::kShadowMapBinding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER));
        fullscreen.push_back(binding(vn::backend_vk::detail::kShadowBlockBinding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC));

        const std::vector<VkDescriptorSetLayoutBinding> draw{ binding(vn::backend_vk::detail::kDrawBinding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC) };
        return make_layout(content, content_layout) && make_layout(fullscreen, fullscreen_layout) && make_layout(draw, draw_layout);
    }
};

} // namespace

TEST(VkFrameScratchTest, AFrameThatOverflowsTheRingGrowsItToTheFramesWholeDemand)
{
    // After the ring filled, each rejected draw recorded only one slice of unmet demand (the cursor stopped
    // moving), so beginFrame grew by doubling once per frame instead of to what the rejected frame actually asked for.
    ScratchDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    FrameScratch scratch;
    ASSERT_TRUE(scratch.create(fixture.table,
                               fixture.handles.device,
                               fixture.allocator,
                               fixture.tokens,
                               256U,
                               fixture.content_layout,
                               fixture.draw_layout,
                               fixture.fullscreen_layout));

    scratch.beginFrame();
    VkDeviceSize first  = 0;
    VkDeviceSize second = 0;
    ASSERT_TRUE(scratch.reserveDrawSlice(first));
    ASSERT_TRUE(scratch.reserveDrawSlice(second));
    EXPECT_EQ(second, first + scratch.drawSliceSize());
    ASSERT_GT(second, first);

    std::size_t accepted = 2U;
    VkDeviceSize ignored = 0;
    while (scratch.reserveDrawSlice(ignored)) {
        ++accepted;
    }
    ASSERT_GT(accepted, 2U);
    const std::size_t extra_unmet = accepted * 2U;
    for (std::size_t index = 0U; index < extra_unmet; ++index) {
        EXPECT_FALSE(scratch.reserveDrawSlice(ignored));
    }

    const std::uint64_t builds_before = scratch.ringBuilds();
    scratch.beginFrame();
    EXPECT_EQ(scratch.ringBuilds(), builds_before + 1U) << "the demand did not trigger one ring rebuild";

    // THE NEXT FRAME CAN SERVE EVERY SLICE THE PREVIOUS ONE ASKED FOR.
    const std::size_t total = accepted + extra_unmet;
    for (std::size_t index = 0U; index < total; ++index) {
        VkDeviceSize slice = 0;
        ASSERT_TRUE(scratch.reserveDrawSlice(slice)) << "slice " << index << " of the grown ring was refused";
    }

    scratch.destroy();
}

TEST(VkFrameScratchTest, AStatedSliceCountGrowsTheRingBeforeRecording)
{
    // A FRAME THAT KNOWS ITS MATERIAL, DRAW AND PACKET COUNTS STATES THEM AT beginFrame (see FrameScratch::beginFrame):
    // the ring is grown for the whole frame BEFORE a slice is handed out, so no draw of that frame is skipped and the
    // fallback demand path is never reached. The three scopes keep their own aligned layouts: a material slice is one
    // material block, a draw slice only the draw block, and a packet slice only lights+shadow, so packet and material
    // constants are written once per packet/material rather than per draw.
    ScratchDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    FrameScratch scratch;
    ASSERT_TRUE(scratch.create(fixture.table,
                               fixture.handles.device,
                               fixture.allocator,
                               fixture.tokens,
                               256U,
                               fixture.content_layout,
                               fixture.draw_layout,
                               fixture.fullscreen_layout));

    const auto aligned = [](const VkDeviceSize value, const VkDeviceSize alignment) {
        return vn::backend_vk::detail::alignedUp(value, alignment);
    };
    const VkDeviceSize shadow_offset = aligned(sizeof(vn::graphics::VineLightsBlock), 256U);
    EXPECT_EQ(scratch.materialSliceSize(), aligned(sizeof(vn::graphics::VineMaterialBlock), 256U));
    EXPECT_EQ(scratch.drawSliceSize(), aligned(sizeof(vn::graphics::VineDrawBlock), 256U));
    EXPECT_EQ(scratch.shadowOffset(), shadow_offset);
    EXPECT_EQ(scratch.packetSliceSize(), aligned(shadow_offset + sizeof(vn::graphics::VineShadowBlock), 256U));

    const std::size_t  material_slices = 3U;
    const std::size_t  draw_slices     = 2U;
    const std::size_t  packet_slices =
        static_cast<std::size_t>(vn::backend_vk::detail::kInitialRingBytes / scratch.packetSliceSize()) + 2U;
    const VkDeviceSize frame_bytes = scratch.materialSliceSize() * static_cast<VkDeviceSize>(material_slices) +
                                     scratch.drawSliceSize() * static_cast<VkDeviceSize>(draw_slices) +
                                     scratch.packetSliceSize() * static_cast<VkDeviceSize>(packet_slices);
    const FrameScratch::SliceCounts counts{ material_slices, draw_slices, packet_slices };
    const std::uint64_t builds_before = scratch.ringBuilds();
    scratch.beginFrame(counts);
    EXPECT_EQ(scratch.ringBuilds(), builds_before + 1U) << "beginFrame did not grow the ring to the frame's stated counts";
    EXPECT_GT(frame_bytes, vn::backend_vk::detail::kInitialRingBytes);
    for (std::size_t index = 0U; index < material_slices; ++index) {
        VkDeviceSize slice_offset = 0;
        ASSERT_TRUE(scratch.reserveMaterialSlice(slice_offset)) << "material slice " << index << " of the stated count was refused";
        EXPECT_EQ(slice_offset % 256U, 0U);
    }
    for (std::size_t index = 0U; index < draw_slices; ++index) {
        VkDeviceSize slice_offset = 0;
        ASSERT_TRUE(scratch.reserveDrawSlice(slice_offset)) << "draw slice " << index << " of the stated count was refused";
        EXPECT_EQ(slice_offset % 256U, 0U);
    }
    for (std::size_t index = 0U; index < packet_slices; ++index) {
        VkDeviceSize slice_offset = 0;
        ASSERT_TRUE(scratch.reservePacketSlice(slice_offset)) << "packet slice " << index << " of the stated count was refused";
        EXPECT_EQ(slice_offset % 256U, 0U);
    }
    const std::uint64_t builds_after = scratch.ringBuilds();
    scratch.beginFrame(counts);
    EXPECT_EQ(scratch.ringBuilds(), builds_after) << "a steady frame of the same stated counts rebuilt the ring";
    scratch.destroy();
}

TEST(VkFrameScratchTest, APacketSliceOverflowGrowsTheRingToTheFramesWholeDemand)
{
    // THE PACKET SCOPE HAS ITS OWN FALLBACK DEMAND PATH: a frame that understated (or omitted) its packet count must
    // still grow the ring to the WHOLE unmet extent before the next frame records - the same grow-between-frames rule
    // a draw-slice overflow follows, and never an in-frame replacement.
    ScratchDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    FrameScratch scratch;
    ASSERT_TRUE(scratch.create(fixture.table,
                               fixture.handles.device,
                               fixture.allocator,
                               fixture.tokens,
                               256U,
                               fixture.content_layout,
                               fixture.draw_layout,
                               fixture.fullscreen_layout));
    scratch.beginFrame();
    std::size_t accepted = 0U;
    VkDeviceSize ignored = 0;
    while (scratch.reservePacketSlice(ignored)) {
        ++accepted;
    }
    ASSERT_GT(accepted, 0U);
    const std::size_t extra_unmet = 300U; // demand must be recorded as the WHOLE unmet extent, not one extra slice
    // The `while` condition already made one refused call: every refused slice advances the remembered demand
    // extent, so the grown ring must hold `accepted + 1 (the while's refusal) + extra_unmet` slices exactly.
    const std::size_t demand_slices = accepted + 1U + extra_unmet;
    for (std::size_t index = 0U; index < extra_unmet; ++index) {
        EXPECT_FALSE(scratch.reservePacketSlice(ignored));
    }
    const std::uint64_t builds_before = scratch.ringBuilds();
    scratch.beginFrame(); // no stated count: the fallback demand drives growth to the whole packet extent
    EXPECT_EQ(scratch.ringBuilds(), builds_before + 1U) << "a packet overflow did not grow the ring before the next frame";
    for (std::size_t index = 0U; index < demand_slices; ++index) {
        VkDeviceSize packet = 0;
        ASSERT_TRUE(scratch.reservePacketSlice(packet)) << "packet slice " << index << " of the grown ring was refused";
        EXPECT_EQ(packet % 256U, 0U);
    }
    EXPECT_FALSE(scratch.reservePacketSlice(ignored)) << "the grown ring admitted more packet slices than the demand";
    scratch.destroy();
}


TEST(VkFrameScratchTest, ASetKeyIncludesTheImageLayout)
{
    // THE KEY IS THE DESCRIPTOR VALUE: the same view and sampler read through a different image layout is a different
    // descriptor set. Before the layout entered the key, the second call returned the first set whose descriptors still
    // carried the old layout.
    ScratchDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    FrameScratch scratch;
    ASSERT_TRUE(scratch.create(fixture.table,
                               fixture.handles.device,
                               fixture.allocator,
                               fixture.tokens,
                               256U,
                               fixture.content_layout,
                               fixture.draw_layout,
                               fixture.fullscreen_layout,
                               4U));

    std::array<vn::backend_vk::SampledBinding, vn::backend_vk::detail::kFullscreenSamplerBindings> read_only{};
    for (vn::backend_vk::SampledBinding& slot : read_only) {
        slot.view   = fixture.views[0];
        slot.sampler = fixture.sampler;
        slot.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    std::array<vn::backend_vk::SampledBinding, vn::backend_vk::detail::kFullscreenSamplerBindings> general = read_only;
    for (vn::backend_vk::SampledBinding& slot : general) {
        slot.layout = VK_IMAGE_LAYOUT_GENERAL;
    }

    scratch.beginFrame();
    const VkDescriptorSet first = scratch.fullscreenSetFor(read_only, fixture.views[0], {}, fixture.sampler, {});
    const VkDescriptorSet second = scratch.fullscreenSetFor(general, fixture.views[0], {}, fixture.sampler, {});
    ASSERT_NE(first, VK_NULL_HANDLE);
    ASSERT_NE(second, VK_NULL_HANDLE);
    EXPECT_NE(first, second) << "a different image layout reused the cached descriptor set";
    EXPECT_EQ(scratch.setBuilds(), 2U);
    EXPECT_EQ(scratch.fullscreenSetFor(read_only, fixture.views[0], {}, fixture.sampler, {}), first);
    scratch.destroy();
}
TEST(VkFrameScratchTest, AFullSetCacheEvictsAStaleSetButNeverOneUsedThisFrame)
{
    ScratchDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    FrameScratch scratch;
    ASSERT_TRUE(scratch.create(fixture.table,
                               fixture.handles.device,
                               fixture.allocator,
                               fixture.tokens,
                               256U,
                               fixture.content_layout,
                               fixture.draw_layout,
                               fixture.fullscreen_layout,
                               2U));

    const auto slots_for = [&fixture](const std::size_t view_index) {
        std::array<vn::backend_vk::SampledBinding, vn::backend_vk::detail::kFullscreenSamplerBindings> slots{};
        for (vn::backend_vk::SampledBinding& slot : slots) {
            slot.view    = fixture.views[view_index];
            slot.sampler = fixture.sampler;
            slot.layout  = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
        return slots;
    };
    const auto slots_a = slots_for(0U);
    const auto slots_b = slots_for(1U);
    const auto slots_c = slots_for(2U);

    scratch.beginFrame();
    const VkDescriptorSet set_a = scratch.fullscreenSetFor(slots_a, fixture.views[0], {}, fixture.sampler, {});
    const VkDescriptorSet set_b = scratch.fullscreenSetFor(slots_b, fixture.views[0], {}, fixture.sampler, {});
    ASSERT_NE(set_a, VK_NULL_HANDLE);
    ASSERT_NE(set_b, VK_NULL_HANDLE);
    EXPECT_NE(set_a, set_b);
    EXPECT_EQ(scratch.setsLive(), 2U);
    EXPECT_EQ(scratch.setBuilds(), 2U);

    // BOTH CACHED SETS WERE USED THIS FRAME: a third distinct key must not evict either one (the command buffer already
    // names them), so the pool is genuinely exhausted for this frame.
    EXPECT_EQ(scratch.fullscreenSetFor(slots_c, fixture.views[0], {}, fixture.sampler, {}), VK_NULL_HANDLE);
    EXPECT_EQ(scratch.setsLive(), 2U);
    EXPECT_EQ(scratch.setBuilds(), 2U);

    // FRAME TWO: A is touched again (last_frame 2), B stays stale (last_frame 1). C's miss evicts the least-recently-used
    // stale entry, which is B, and builds C.
    scratch.beginFrame();
    EXPECT_EQ(scratch.fullscreenSetFor(slots_a, fixture.views[0], {}, fixture.sampler, {}), set_a);
    const VkDescriptorSet set_c = scratch.fullscreenSetFor(slots_c, fixture.views[0], {}, fixture.sampler, {});
    ASSERT_NE(set_c, VK_NULL_HANDLE);
    EXPECT_EQ(scratch.setsLive(), 2U);
    EXPECT_EQ(scratch.setBuilds(), 3U);

    // FRAME THREE: A is touched again (last_frame 3), C stays stale (last_frame 2). B's miss evicts C, not A.
    scratch.beginFrame();
    EXPECT_EQ(scratch.fullscreenSetFor(slots_a, fixture.views[0], {}, fixture.sampler, {}), set_a);
    const VkDescriptorSet set_b_again = scratch.fullscreenSetFor(slots_b, fixture.views[0], {}, fixture.sampler, {});
    ASSERT_NE(set_b_again, VK_NULL_HANDLE);
    EXPECT_EQ(scratch.setsLive(), 2U);
    EXPECT_EQ(scratch.setBuilds(), 4U);

    // A AND B WERE BOTH USED THIS FRAME, SO C CANNOT EVICT EITHER ONE.
    EXPECT_EQ(scratch.fullscreenSetFor(slots_c, fixture.views[0], {}, fixture.sampler, {}), VK_NULL_HANDLE);
    EXPECT_EQ(scratch.setBuilds(), 4U);

    scratch.destroy();
}
