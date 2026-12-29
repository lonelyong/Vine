/**
 * @brief The 1x1 stand-ins are PUBLISHED only when their upload copy is proven, and each driver gets its own pending
 *        copy until then.
 *
 * WHY THIS FILE EXISTS. The stand-in entries are shared constants, but an image whose `vkCmdCopyBufferToImage` was only
 * recorded into ANOTHER driver's command buffer is not filled yet - that driver may still be recording or may not have
 * submitted at all. Publishing the entry when the copy was recorded let the second driver bind the view without
 * recording a copy of its own, so it could sample UNDEFINED contents (and lay out an image another command buffer was
 * still transitioning). One pending entry per driver batch and one published entry on the first completion is the
 * same publication rule textures and streams already follow (`ContentImages::batchCompleted`).
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <volk.h>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/backend_vk/internal/ContentImages.hpp>
#include <vine/backend_vk/internal/ContentLock.hpp>
#include <vine/backend_vk/internal/DeviceFacts.hpp>
#include <vine/backend_vk/internal/ResourceTokens.hpp>
#include <vine/backend_vk/internal/Device.hpp>
#include <vine/backend_vk/internal/MemoryAllocator.hpp>
#include <vine/graphics/RenderBackendRegistry.hpp>

using vn::sptr;
using vn::String;
using vn::backend_vk::ContentImages;
using vn::backend_vk::ContentLock;
using vn::backend_vk::Device;
using vn::backend_vk::Handles;
using vn::backend_vk::MemoryAllocator;
using vn::graphics::DeviceDesc;
using vn::graphics::DevicePresentation;
using vn::graphics::RenderBackend;
using vn::graphics::RenderBackendRegistry;

namespace
{

/**
 * @brief Mints a batch id for this standalone cache test; production ids come from `ContentUploadBatches`.
 *
 * @return A fresh non-zero batch id.
 */
ContentImages::BatchId nextBatchId() noexcept
{
    static ContentImages::BatchId next = 1U;
    return next++;
}

/**
 * @brief The real device a stand-in cache needs: an allocator over its pool and a command pool to record into.
 */
struct ImagesDevice {
    sptr<RenderBackend> backend;
    Handles             handles{};
    VolkDeviceTable     table{};
    MemoryAllocator     allocator;
    vn::backend_vk::DeviceFacts facts{};
    vn::backend_vk::ResourceTokens tokens;
    VkCommandPool       pool{ VK_NULL_HANDLE };
    bool                ready{ false };

    ImagesDevice()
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
        facts.max_texture_extent = 16384U;
        vn::backend_vk::fillDeviceFormatFacts(handles.physical, facts);
        VkCommandPoolCreateInfo pool_info{};
        pool_info.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pool_info.queueFamilyIndex = handles.graphics_family;
        if (table.vkCreateCommandPool(handles.device, &pool_info, nullptr, &pool) != VK_SUCCESS) {
            pool = VK_NULL_HANDLE;
            return;
        }
        ready = true;
    }

    ~ImagesDevice()
    {
        if (pool != VK_NULL_HANDLE && handles.device != VK_NULL_HANDLE) {
            table.vkDestroyCommandPool(handles.device, pool, nullptr);
        }
        allocator.close();
        if (backend != nullptr) {
            backend->shutdown();
        }
    }

    /** @brief Allocates and begins one primary command buffer from @ref pool, or null on failure. */
    VkCommandBuffer beginCommand() const
    {
        VkCommandBufferAllocateInfo allocate{};
        allocate.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocate.commandPool        = pool;
        allocate.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate.commandBufferCount = 1U;
        VkCommandBuffer commands    = VK_NULL_HANDLE;
        if (table.vkAllocateCommandBuffers(handles.device, &allocate, &commands) != VK_SUCCESS) {
            return VK_NULL_HANDLE;
        }
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (table.vkBeginCommandBuffer(commands, &begin) != VK_SUCCESS) {
            return VK_NULL_HANDLE;
        }
        return commands;
    }

    void endCommand(const VkCommandBuffer commands) const
    {
        (void)table.vkEndCommandBuffer(commands);
    }
};

} // namespace

TEST(VkStandInTest, ADriverGetsItsOwnPendingStandInUntilTheFirstCopyCompletes)
{
    ImagesDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    std::vector<vn::graphics::RenderDiagnostic> driver_messages;
    fixture.backend->setDiagnosticSink([&driver_messages](const vn::graphics::RenderDiagnostic& diagnostic) {
        driver_messages.push_back(diagnostic);
    });

    ContentLock content_lock;
    ContentImages images;
    const VkCommandBuffer commands_a = fixture.beginCommand();
    const VkCommandBuffer commands_b = fixture.beginCommand();
    ASSERT_NE(commands_a, VK_NULL_HANDLE);
    ASSERT_NE(commands_b, VK_NULL_HANDLE);

    {
        const ContentLock::Lock held = content_lock.lock();
        ASSERT_TRUE(images.create(fixture.table, fixture.handles.device, fixture.allocator, fixture.facts, fixture.tokens, held));

        const ContentImages::BatchId batch_a = nextBatchId();
        const ContentImages::BatchId batch_b = nextBatchId();
        const ContentImages::BatchId batch_c = nextBatchId();

        String                          why;
        const ContentImages::StandInViews first = images.ensureStandIns(commands_a, batch_a, held, &why, nullptr);
        ASSERT_NE(first.two_d.view, VK_NULL_HANDLE) << std::string(reinterpret_cast<const char*>(why.data()), why.size());
        ASSERT_NE(first.cube.view, VK_NULL_HANDLE) << "the cube stand-in is created with the 2D one";

        // THE SAME DRIVER SEES ITS OWN PENDING COPY: its commands are earlier in this same command buffer.
        const ContentImages::StandInViews first_again = images.ensureStandIns(commands_a, batch_a, held, &why, nullptr);
        EXPECT_EQ(first_again.two_d.owner.get(), first.two_d.owner.get());
        EXPECT_EQ(first_again.cube.owner.get(), first.cube.owner.get());

        // A SECOND DRIVER MUST NOT SEE IT YET: its frame could submit before batch A's command buffer runs, so it gets
        // its own entry + copy (the owner differs, hence the view handle too).
        const ContentImages::StandInViews second = images.ensureStandIns(commands_b, batch_b, held, &why, nullptr);
        ASSERT_NE(second.two_d.view, VK_NULL_HANDLE) << std::string(reinterpret_cast<const char*>(why.data()), why.size());
        ASSERT_NE(second.cube.view, VK_NULL_HANDLE);
        EXPECT_NE(second.two_d.owner.get(), first.two_d.owner.get())
            << "the second driver was served a stand-in whose copy was only recorded in the first driver's command buffer";
        EXPECT_NE(second.two_d.view, first.two_d.view);
        EXPECT_NE(second.cube.owner.get(), first.cube.owner.get());
        EXPECT_NE(second.cube.view, first.cube.view);

        // Close both recordings before the batch books release their staging buffers / images (a command buffer in the
        // recording state treats a referenced object's destruction as invalidating it).
        fixture.endCommand(commands_a);
        fixture.endCommand(commands_b);

        // THE FIRST COMPLETION PUBLISHES ITS COPY AS THE SHARED CONSTANT: a later batch sees it before recording anything.
        images.batchCompleted(batch_a, held);
        const ContentImages::StandInViews published = images.ensureStandIns(VK_NULL_HANDLE, batch_c, held, &why, nullptr);
        EXPECT_EQ(published.two_d.owner.get(), first.two_d.owner.get());
        EXPECT_EQ(published.two_d.view, first.two_d.view);
        EXPECT_EQ(published.cube.owner.get(), first.cube.owner.get());
        EXPECT_EQ(published.cube.view, first.cube.view);

        // THE ABANDONED SECOND COPY LEAVES NOTHING BEHIND: the published constant is still what the next ask answers.
        images.batchAbandoned(batch_b, held);
        const ContentImages::StandInViews after = images.ensureStandIns(VK_NULL_HANDLE, batch_c, held, &why, nullptr);
        EXPECT_EQ(after.two_d.owner.get(), first.two_d.owner.get());
        EXPECT_EQ(after.cube.owner.get(), first.cube.owner.get());

        // Drop the recorded command buffers before the cache releases the images they named.
        fixture.table.vkDestroyCommandPool(fixture.handles.device, fixture.pool, nullptr);
        fixture.pool = VK_NULL_HANDLE;
        images.destroy();
    }
    for (const vn::graphics::RenderDiagnostic& message : driver_messages) {
        EXPECT_NE(message.severity, vn::graphics::DiagnosticSeverity::Error)
            << std::string(reinterpret_cast<const char*>(message.message.data()), message.message.size());
    }
}
