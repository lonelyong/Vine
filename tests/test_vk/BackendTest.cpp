/**
 * @brief M0 of the direct-Vulkan backend: the seam works before anything is drawn.
 *
 * What M0 claims (`.ai/design/vk-backend.md` 2.1 for the two halves, 2.10 for the test contract): the factory registers
 * under its own name, the device comes up and goes down cleanly and idempotently, and its answers describe what it can
 * really serve rather than what the GPU could do. Two of those are device-free (registration, the closed escape door);
 * the lifecycle case skips on a machine with no Vulkan device, which is how every device case in this repository
 * behaves.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <vector>

#include <vine/graphics/RenderBackendRegistry.hpp>
#include <vine/backend_vk/internal/ContentImages.hpp>
#include <vine/backend_vk/internal/Device.hpp>
#include <vine/backend_vk/internal/TargetObjects.hpp>
#include <vine/backend_vk/shell/BackendFactory.hpp>

using vn::graphics::DeviceDesc;
using vn::graphics::DevicePresentation;
using vn::graphics::RenderBackendRegistry;
using vn::backend_vk::Device;
using vn::backend_vk::Handles;

// This test compiles the backend's sources into its own module rather than loading the plugin, so it states its build
// identity exactly as the plugin does (see VN_RENDER_BACKEND_ABI_VERSION) and registers the factory with a Registrar
// (the plugin's own registration is Plugin::load; the registry checks the revision like any other module's).
VN_DECLARE_RENDER_BACKEND_ABI()

namespace
{

const vn::graphics::RenderBackendRegistry::Registrar<vn::backend_vk::BackendFactory> s_test_vk_registrar;

} // namespace

TEST(VkBackendTest, TheFactoryRegistersItselfByName)
{
    // WHAT THIS PINS. "A backend is created by NAME" is the whole reason the seam exists: a host (and the plugin
    // manager) must be able to ask for "vk" without a compile-time dependency on this module.
    const RenderBackendRegistry& registry = RenderBackendRegistry::instance();
    EXPECT_TRUE(registry.has(u8"vk"));

    auto backend = registry.create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr) << "the registered factory must answer a device";

    const std::vector<RenderBackendRegistry::Entry> entries = registry.entries();
    const auto factory = std::find_if(entries.begin(), entries.end(), [](const auto& entry) {
        return entry.info.name == u8"vk";
    });
    ASSERT_NE(factory, entries.end());
    EXPECT_EQ(factory->info.api_flags, vn::graphics::RenderApi::Vulkan);
    EXPECT_NE(factory->info.display_name.find(u8"vk"), vn::String::npos) << "a host shows this name in a menu";
}

TEST(VkBackendTest, TheEscapeDoorIsClosedBeforeInitialize)
{
    // The handles are the one place Vulkan may leave this plugin (`.ai/design/vk-backend.md` 2.1): they answer the
    // truth - nothing exists before the device is brought up - instead of dangling.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    auto* device = dynamic_cast<Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    const Handles handles = device->handles();
    EXPECT_EQ(handles.instance, VK_NULL_HANDLE);
    EXPECT_EQ(handles.physical, VK_NULL_HANDLE);
    EXPECT_EQ(handles.device, VK_NULL_HANDLE);
    EXPECT_EQ(handles.graphics, VK_NULL_HANDLE);
    EXPECT_EQ(handles.graphics_family, 0U);
    EXPECT_FALSE(handles.validation);
    EXPECT_FALSE(backend->initialized());
}

TEST(VkBackendTest, TheDeviceComesUpAndGoesDownCleanly)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);

    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    EXPECT_TRUE(backend->initialized());

    auto* device = dynamic_cast<Device*>(backend.get());
    ASSERT_NE(device, nullptr);
    const Handles handles = device->handles();
    EXPECT_NE(handles.instance, VK_NULL_HANDLE);
    EXPECT_NE(handles.physical, VK_NULL_HANDLE);
    EXPECT_NE(handles.device, VK_NULL_HANDLE);
    EXPECT_NE(handles.graphics, VK_NULL_HANDLE);
    std::printf("[vk] device=%p queue_family=%u validation=%s\n",
                static_cast<const void*>(handles.device),
                handles.graphics_family,
                handles.validation ? "on" : "off (layer not installed)");
    std::fflush(stdout);

    // M0'S EVIDENCE LINE: coming up is not enough, it has to come up CLEAN. Every message the validation layer emits is
    // reported through this device's route (category InitFailed at M0, see DeviceCore::reportDriverMessage), so a non-zero
    // count here is the layer saying something about the instance or the device we just built.
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U)
        << "the validation layer reported something while the instance and device were built";

    // WHAT IT ADVERTISES IS WHAT IT SERVES. M1 builds off-screen colour targets and still presents nothing, so a host
    // must not plan a window against it - the capability value, not the device's abilities, is the contract.
    const vn::graphics::Capabilities capabilities = backend->capabilities();
    EXPECT_TRUE(capabilities.render_targets) << "M1 builds the off-screen half";
    EXPECT_FALSE(capabilities.presentation) << "M5 brings up the window half";
    // THE SAMPLE LIMIT IS THE DEVICE'S ANSWER (see Capabilities::limits.max_samples): M11 builds multisampled targets, so the
    // number is what the colour and depth attachments both support, and a device that offers none answers 1.
    EXPECT_GE(capabilities.limits.max_samples, 1U);

    // THE FEATURE BITS ARE ANSWERS ABOUT THIS SESSION, and each is checked against the limit that has to travel beside
    // it: "anisotropy is available" next to a factor of 1 would advertise a quality setting that cannot do anything,
    // and a line-width range below 1 would be no range at all.
    EXPECT_EQ(capabilities.features.supports(vn::graphics::Features::Feature::AnisotropicFiltering), capabilities.limits.max_anisotropy > 1.0F);
    EXPECT_GE(capabilities.limits.max_anisotropy, 1.0F);
    EXPECT_GE(capabilities.limits.max_line_width, 1.0F);
    // THE POOL TELLS ITS OWN STORY (see Feature::MemoryUsage): this backend allocates the device memory itself, so the
    // figure a host reads is a measurement rather than an estimate.
    EXPECT_TRUE(capabilities.features.supports(vn::graphics::Features::Feature::MemoryUsage))
        << "the pool's bookkeeping is this backend's own";
    // THE DEVICE'S OWN COLOUR SLOT COUNT: Vulkan guarantees at least 4, and an MRT pass may use every one.
    EXPECT_GE(capabilities.limits.max_color_attachments, 4U);
    // THE EXTENT CEILING IS THE SMALLEST OF THE DEVICE'S FIVE DIMENSION ANSWERS (see
    // Capabilities::limits.max_target_extent): Vulkan guarantees 4096 for each, so no conformant device answers less.
    EXPECT_GE(capabilities.limits.max_target_extent, 4096U);
    // THE TEXTURE CEILING IS THE SMALLER OF THE 2-D AND CUBE DIMENSIONS (see
    // Capabilities::limits.max_texture_extent): a texture is created as either shape, and Vulkan guarantees 4096 for
    // both, so the answer is at least the floor.
    EXPECT_GE(capabilities.limits.max_texture_extent, 4096U);

    // THE SAMPLER LIMITS ARE THE DEVICE'S OWN ANSWERS (review 42 F2): the LOD-bias the image cache clamps against and
    // the count it refuses past. Vulkan guarantees both floor values on every conformant device, so a smaller answer
    // would mean the number never came from the device.
    EXPECT_GE(capabilities.limits.max_sampler_lod_bias, 2.0F);
    EXPECT_GE(capabilities.limits.max_sampler_count, 4000U);

    // IDEMPOTENT, and back to a fresh object: the SDK requires a device whose surface is recreated to take this path.
    backend->shutdown();
    EXPECT_FALSE(backend->initialized());
    backend->shutdown();
    EXPECT_FALSE(backend->initialized());
    EXPECT_EQ(device->handles().device, VK_NULL_HANDLE) << "shutdown releases the handles, not only the flag";

    EXPECT_TRUE(backend->initialize()) << "a shut-down device must be initializable again";
    EXPECT_TRUE(backend->initialized());
    backend->shutdown();
    EXPECT_FALSE(backend->initialized());
    EXPECT_FALSE(device->debugMarkers()) << "the label entry points belonged to the destroyed instance";
}

TEST(VkBackendTest, AFailedInitializationReleasesItsSurfacesBeforeTheInstance)
{
    // INITIALIZATION CAN FAIL BETWEEN THE INSTANCE AND THE DEVICE: the surfaces are created on the instance right after
    // it exists (the physical device is judged against them), so a machine with no suitable device - or a refused
    // `vkCreateDevice` - leaves live `VkSurfaceKHR` children whose parent is about to be destroyed. The no-device
    // shutdown path must clear them while the instance still exists (`VUID-vkDestroyInstance-instance-00629`), clear
    // the instance's entry points with it, and leave a device that can still be brought up afterwards.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::Probe, nullptr });
    ASSERT_NE(backend, nullptr);
    auto* device = dynamic_cast<Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    // A machine without a display cannot build the window the door needs: skip on the condition the Probe cases use.
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no display a Probe window can be brought up on";
    }
    backend->shutdown();

    // THE DOOR FAILS THE NEXT initialize() after the instance and the surface created on it exist, before a device.
    device->refuseNextInitializeAfterInstance();
    EXPECT_FALSE(backend->initialize());
    EXPECT_FALSE(backend->initialized());
    const Handles failed = device->handles();
    EXPECT_EQ(failed.instance, VK_NULL_HANDLE);
    EXPECT_EQ(failed.physical, VK_NULL_HANDLE);
    EXPECT_EQ(failed.device, VK_NULL_HANDLE);
    EXPECT_EQ(failed.graphics, VK_NULL_HANDLE);
    EXPECT_FALSE(failed.validation);
    EXPECT_FALSE(device->debugMarkers()) << "the label entry points belonged to the destroyed instance";

    // THE FAILED TEARDOWN LEFT NOTHING HALF-OWNED BEHIND: a fresh session comes up and goes down cleanly.
    ASSERT_TRUE(backend->initialize());
    EXPECT_TRUE(backend->initialized());
    backend->shutdown();
    EXPECT_EQ(device->handles().device, VK_NULL_HANDLE);
}

TEST(VkBackendTest, AColourFormatIsATargetOnlyWhenTheDeviceBacksEveryUse)
{
    // THE THREE USES `buildTarget` GIVES A COLOUR IMAGE - drawn into, sampled by a later pass, copied by a readback -
    // are the three bits a format must offer, so the answer is all-or-nothing: extra support is never a refusal, one
    // missing bit always is.
    const std::uint32_t every_use = vn::backend_vk::colorTargetFeatures();
    EXPECT_TRUE(vn::backend_vk::supportsColorTarget(every_use));
    EXPECT_TRUE(vn::backend_vk::supportsColorTarget(every_use | VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT));
    EXPECT_FALSE(vn::backend_vk::supportsColorTarget(every_use & ~VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT));
    EXPECT_FALSE(vn::backend_vk::supportsColorTarget(every_use & ~VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT));
    EXPECT_FALSE(vn::backend_vk::supportsColorTarget(every_use & ~VK_FORMAT_FEATURE_TRANSFER_SRC_BIT));
    EXPECT_FALSE(vn::backend_vk::supportsColorTarget(0U));

    // NO DEVICE, NOTHING BUILDABLE (the mask answers 0 rather than throwing or guessing).
    EXPECT_EQ(vn::backend_vk::buildableColorFormats(VK_NULL_HANDLE), 0U);

    // THE MAPPING IS THE VOCABULARY'S RULE, value by value: the channel count and the family are the Vulkan format's.
    using ColorFormat = vn::graphics::RenderTarget::ColorFormat;
    EXPECT_EQ(vn::backend_vk::colorFormatOf(ColorFormat::R8), VK_FORMAT_R8_UNORM);
    EXPECT_EQ(vn::backend_vk::colorFormatOf(ColorFormat::RG8), VK_FORMAT_R8G8_UNORM);
    EXPECT_EQ(vn::backend_vk::colorFormatOf(ColorFormat::R16F), VK_FORMAT_R16_SFLOAT);
    EXPECT_EQ(vn::backend_vk::colorFormatOf(ColorFormat::RG16F), VK_FORMAT_R16G16_SFLOAT);
    EXPECT_EQ(vn::backend_vk::colorFormatOf(ColorFormat::R32F), VK_FORMAT_R32_SFLOAT);
    EXPECT_EQ(vn::backend_vk::colorFormatOf(ColorFormat::RG32F), VK_FORMAT_R32G32_SFLOAT);
    // ... and EVERY value has a defined format, which is what lets a cleared bit in `buildableColorFormats` mean "this
    // device does not back it" rather than hidden behind an unmapped value.
    for (const ColorFormat format : vn::backend_vk::kColorFormats) {
        EXPECT_NE(vn::backend_vk::colorFormatOf(format), VK_FORMAT_UNDEFINED) << vn::backend_vk::colorFormatName(format);
    }

    // THE NAMES ARE THE HEADER'S SPELLINGS: a diagnostic a host reads names the value it writes.
    EXPECT_EQ(vn::backend_vk::colorFormatName(ColorFormat::RGBA8), "RGBA8");
    EXPECT_EQ(vn::backend_vk::colorFormatName(ColorFormat::R8), "R8");
    EXPECT_EQ(vn::backend_vk::colorFormatName(ColorFormat::RG16F), "RG16F");
    EXPECT_EQ(vn::backend_vk::colorFormatName(ColorFormat::RG32F), "RG32F");
}

TEST(VkBackendTest, ATextureFormatIsUploadableOnlyWhenTheDeviceBacksSamplingAndTransfer)
{
    // A texture image is created with SAMPLED and TRANSFER_DST usages, so the format must offer both
    // (VUID-vkCmdCopyBufferToImage-dstImage-01997 and VUID-VkImageViewCreateInfo-usage-02274); one missing bit makes
    // the upload a validation error, so the cache refuses the format before vkCreateImage.
    const std::uint32_t every_use = vn::backend_vk::textureFormatFeatures();
    EXPECT_EQ(every_use, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT);
    EXPECT_TRUE(vn::backend_vk::supportsTextureFormat(every_use));
    EXPECT_TRUE(vn::backend_vk::supportsTextureFormat(every_use | VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT));
    EXPECT_FALSE(vn::backend_vk::supportsTextureFormat(every_use & ~VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT));
    EXPECT_FALSE(vn::backend_vk::supportsTextureFormat(every_use & ~VK_FORMAT_FEATURE_TRANSFER_DST_BIT));
    EXPECT_FALSE(vn::backend_vk::supportsTextureFormat(0U));
}
