#include <vine/backend_vk/internal/Device.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

// volk is built with VOLK_NO_DEVICE_PROTOTYPES (see third_party/volk/CMakeLists.txt): device-level commands are not
// declared as free functions, and `VolkDeviceTable` is the supported way to reach them - one table filled per device.
#include <volk.h>

#include <vine/backend_vk/internal/ContentCaches.hpp>
#include <vine/backend_vk/internal/DeviceChoice.hpp>
#include <vine/backend_vk/internal/DeviceCore.hpp>
#include <vine/backend_vk/internal/FrameDriver.hpp>
#include <vine/backend_vk/internal/PipelineCacheFile.hpp>
#include <vine/backend_vk/internal/SampleCounts.hpp>
#include <vine/backend_vk/internal/TargetTable.hpp>
#include <vine/backend_vk/internal/WindowSystem.hpp>
#include <vine/backend_vk/internal/WindowTarget.hpp>
#include <vine/graphics/Capabilities.hpp>
#include <vine/graphics/DeviceClock.hpp>
#include <vine/graphics/FrameDescription.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/MaterialDescription.hpp>
#include <vine/graphics/PrepareReport.hpp>
#include <vine/graphics/PresentTarget.hpp>
#include <vine/graphics/RenderDiagnostic.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/ReportOnce.hpp>
#include <vine/graphics/RetirementQueue.hpp>
#include <vine/graphics/ShaderProgram.hpp>
#include <vine/graphics/Texture.hpp>
#include <vine/windowing/Window.hpp>

VN_BACKEND_VK_NS_BEGIN

using vn::graphics::Capabilities;
using vn::graphics::DeviceDesc;
using vn::graphics::DevicePresentation;
using vn::graphics::DiagnosticCategory;
using vn::graphics::DiagnosticSeverity;
using vn::graphics::FrameDescription;
using vn::graphics::PresentOutcome;
using vn::graphics::PresentTarget;
using vn::graphics::RenderTarget;
using vn::graphics::SurfaceTargetResult;
using vn::graphics::SurfaceTargetStatus;

namespace
{

/// @brief The layer this backend asks for whenever the loader has it (see Device::initialize).
constexpr const char* kValidationLayerName = "VK_LAYER_KHRONOS_validation";

/**
 * @brief How strongly a physical device is preferred, higher being better (see the device choice in initialize).
 *
 * @details
 * - THE FIRST DEVICE THAT CAN SERVE IS NOT THE BEST ONE: a machine lists its integrated GPU before the discrete
 *   one often enough that "take the first" quietly renders on the slower device, and nothing in a picture or a log
 *   says so.
 * - A virtual GPU outranks a CPU device (a virtualised desktop still has a GPU behind it); anything the loader
 *   reports as OTHER ranks last, and ties keep the earlier device, so the choice is deterministic.
 *
 * @param type The physical device's reported type.
 * @return The preference rank.
 */
int deviceTypeRank(const VkPhysicalDeviceType type) noexcept
{
    switch (type) {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return 4;
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return 3;
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return 2;
    case VK_PHYSICAL_DEVICE_TYPE_CPU: return 1;
    default: break; // OTHER, and the MAX_ENUM the loader never reports
    }
    return 0;
}

/**
 * @brief The debug-utils callback: forwards every layer message to the device that installed it.
 *
 * @param severity   The layer's severity flags.
 * @param types      The layer's message-type flags (unused: M0 keeps one channel).
 * @param data       The message.
 * @param user_data  The `Device*` the messenger was created with.
 * @return `VK_FALSE`, as the validation layer requires.
 */
VKAPI_ATTR VkBool32 VKAPI_CALL debugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT      severity,
                                             VkDebugUtilsMessageTypeFlagsEXT             types,
                                             const VkDebugUtilsMessengerCallbackDataEXT* data,
                                             void*                                       user_data)
{
    (void)types;
    auto* device = static_cast<Device*>(user_data);
    if (device != nullptr) {
        device->reportDriverMessage(static_cast<int>(severity), data != nullptr ? data->pMessage : nullptr);
    }
    return VK_FALSE;
}

} // namespace

Device::Device(const DeviceDesc& desc)
  : impl(std::make_unique<DeviceCore>())
{
    // THE DRIVER IS CREATED WITH THE DEVICE, not with the Vulkan session: it holds the bookkeeping a report reads
    // before `initialize()` and after `shutdown()`, and `create()` is what gives it objects.
    impl->session     = std::make_unique<FrameDriver>(*impl);
    impl->desc        = desc;
    // THE HOST'S DIAGNOSTIC SINK: how many drivers' frames report to one host sink is the host's contract, so the
    // core hands every report to this lambda - and `DeviceCore::report` serialises the calls.
    impl->report_sink = [this](const vn::graphics::RenderDiagnostic& diagnostic) { reportDiagnostic(diagnostic); };
    // THE HOST'S DIRECTORY, converted ONCE: vn::String carries UTF-8 bytes, and std::filesystem::path is what the file
    // work speaks, so the two meet here instead of at every use.
    if (!desc.cache_directory.empty()) {
        const std::u8string text = std::u8string(desc.cache_directory.c_str());
        impl->cache_directory    = std::filesystem::path(text);
    }
    // THE CREATION INTENT IS ANSWERED BEFORE ANY SESSION EXISTS: `capabilities().presentation` is "does this device
    // present" (see RenderDevice), and a host reads it before it drives a frame. A session that turns out to serve
    // nothing (no surface extension, a window that would not come up) says so when initialize() answers.
    impl->caps.presentation = desc.presentation != DevicePresentation::None;
}

Device::~Device()
{
    shutdown();
}

bool Device::initialize()
{
    if (impl->device_lost) {
        // A LOST SESSION CANNOT BE REUSED: the rebuild a host is asking for starts by letting the dead one go.
        // Vulkan allows a lost device's objects to be destroyed, which is what shutdown() does (and why the process
        // does not have to leak them to recover).
        shutdown();
    }
    if (impl->device != VK_NULL_HANDLE) {
        // A session that is already up is the "re-announced, unchanged" case: nothing is torn down, nothing rebuilt.
        return true;
    }

    if (volkInitialize() != VK_SUCCESS) {
        reportDiagnostic(deviceDiagnostic(DiagnosticSeverity::Error,
                                          DiagnosticCategory::InitFailed,
                                          u8"vk.init.loader_missing",
                                          u8"vk: no Vulkan loader (libvulkan / vulkan-1 could not be opened)"));
        return false;
    }

    // WHAT THE MACHINE HAS. Layers and instance extensions are asked BEFORE the instance exists, and the answers
    // decide what is asked for - the validation layer is a preference, not a requirement, so a machine without it
    // still comes up (running unvalidated beats not running: a missing layer is a warning, not a failure).
    bool          has_validation  = false;
    bool          has_debug_utils = false;
    std::uint32_t layer_count     = 0;
    if (vkEnumerateInstanceLayerProperties(&layer_count, nullptr) == VK_SUCCESS && layer_count > 0U) {
        std::vector<VkLayerProperties> layers(layer_count);
        if (vkEnumerateInstanceLayerProperties(&layer_count, layers.data()) == VK_SUCCESS) {
            for (const VkLayerProperties& layer : layers) {
                if (std::strcmp(layer.layerName, kValidationLayerName) == 0) {
                    has_validation = true;
                    break;
                }
            }
        }
    }
    std::uint32_t extension_count                          = 0;
    bool          has_surface_extension                    = false;
    // THE WINDOW API THIS BUILD SERVES needs its instance extensions: on X11 both are named (xcb for a Qt host, Xlib
    // for the window `windowing::createWindow()` creates). EVERY ONE THE LOADER OFFERS IS ENABLED, and an API whose
    // extension the loader does not offer is absent from the instance: a handle that needs it is refused by
    // `createArea` with that API's own sentence. Requiring the whole pair here would refuse a window the other half
    // can serve (review F6: one rule at the session, the precise answer at the handle).
    const std::span<const char* const> platform_extensions = WindowSystem::instanceExtensions();
    std::vector<const char*>           served_platform_extensions;
    if (vkEnumerateInstanceExtensionProperties(nullptr, &extension_count, nullptr) == VK_SUCCESS && extension_count > 0U) {
        std::vector<VkExtensionProperties> extensions(extension_count);
        if (vkEnumerateInstanceExtensionProperties(nullptr, &extension_count, extensions.data()) == VK_SUCCESS) {
            for (const VkExtensionProperties& extension : extensions) {
                if (std::strcmp(extension.extensionName, VK_EXT_DEBUG_UTILS_EXTENSION_NAME) == 0) {
                    has_debug_utils = true;
                }
                if (std::strcmp(extension.extensionName, VK_KHR_SURFACE_EXTENSION_NAME) == 0) {
                    has_surface_extension = true;
                }
                for (const char* platform_extension : platform_extensions) {
                    if (std::strcmp(extension.extensionName, platform_extension) == 0) {
                        served_platform_extensions.push_back(platform_extension);
                    }
                }
            }
        }
    }
    // AT LEAST ONE SURFACE API HAS TO EXIST: with none, no window can present and the session runs off-screen. A
    // missing half is not fatal - the handle that needs it is refused where it is named (see `createArea`).
    const bool has_platform_extensions = !served_platform_extensions.empty();

    // THE WINDOW HALF'S CREATION INTENT. Handle names the host's window (a wiring error otherwise); Probe's own
    // window is brought up HERE, before the instance exists, because the surface is created on it and the physical
    // device is judged against that surface (see DevicePresentation). No connection is opened yet: the window system
    // opens the one a handle's API needs when its surface is created (see WindowSystem), so a Probe session holds the
    // window's own display plus one surface connection, and a Win32 session holds none.
    impl->presentation_wanted = impl->desc.presentation != DevicePresentation::None;
    // A SESSION THAT CANNOT PRESENT ANSWERS BEFORE IT MAKES A WINDOW: the surface extensions are a fact about this
    // machine, known before anything is created. A Probe device PROMISED a window, so a missing one is a failed session
    // (the same answer as a window that would not come up) instead of a visible window that never presents; a Handle
    // device keeps its session and runs the off-screen frames (the host may fix its window and ask again).
    if (impl->presentation_wanted && (!has_surface_extension || !has_platform_extensions)) {
        const bool probe = impl->desc.presentation == DevicePresentation::Probe;
        reportDiagnostic(
            deviceDiagnostic(probe ? DiagnosticSeverity::Error : DiagnosticSeverity::Warning,
                             probe ? DiagnosticCategory::InitFailed : DiagnosticCategory::UnsupportedRequest,
                             u8"vk.window.present_unsupported",
                             probe ? vn::String(u8"vk: the instance does not offer a surface extension the window a Probe device promised needs")
                                   : vn::String(u8"vk: the instance does not offer a surface extension a window needs; this device presents nothing")));
        if (probe) {
            shutdown();
            return false;
        }
        impl->presentation_wanted = false;
    }
    if (impl->presentation_wanted && impl->desc.presentation == DevicePresentation::Probe && impl->surfaces.empty()) {
        vn::String why;
        if (!impl->ensureOwnWindow(&why)) {
            // A PROBE DEVICE PROMISED A WINDOW (it is what the creation input says), so not having one is a failed
            // session rather than a quiet degradation - a host that wants the off-screen form asks for None.
            reportDiagnostic(deviceDiagnostic(DiagnosticSeverity::Error,
                                              DiagnosticCategory::InitFailed,
                                              u8"vk.window.own_window_failed",
                                              why.empty() ? vn::String(u8"vk: the device-owned (Probe) window could not be brought up") : std::move(why)));
            shutdown();
            return false;
        }
        impl->surfaces.push_back(std::make_unique<WindowTarget>(impl->windowSystem(), impl->own_window->nativeHandle()));
    }
    if (impl->presentation_wanted && impl->desc.presentation == DevicePresentation::Handle && !impl->desc.native_handle.isValid() && impl->surfaces.empty()) {
        reportDiagnostic(deviceDiagnostic(DiagnosticSeverity::Error,
                                          DiagnosticCategory::UnsupportedRequest,
                                          u8"vk.window.handle_missing",
                                          u8"vk: DevicePresentation::Handle needs a valid native window handle; this device presents nothing"));
        impl->presentation_wanted = false;
    }
    if (impl->presentation_wanted && impl->desc.presentation == DevicePresentation::Handle && impl->surfaces.empty()) {
        // The SDK's Handle form names the window as a CREATION input; the target object exists before the instance so
        // the surface can be created as soon as it does.
        impl->surfaces.push_back(std::make_unique<WindowTarget>(impl->windowSystem(), impl->desc.native_handle));
    }

    const bool want_validation = has_validation;
    const bool want_debug      = want_validation && has_debug_utils;

    VkApplicationInfo application{};
    application.sType              = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    application.pApplicationName   = "vk";
    application.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
    application.pEngineName        = "Vine";
    application.engineVersion      = VK_MAKE_VERSION(0, 1, 0);
    application.apiVersion         = VK_API_VERSION_1_3;

    const char*   layer_names[1]{};
    std::uint32_t layer_name_count = 0;
    // The instance's extension list is built from what the loader reported above: debug utils when validation is on,
    // and the surface extension plus every platform half the loader offers when a window is to be presented.
    std::vector<const char*> extension_names;
    if (want_validation) {
        layer_names[layer_name_count++] = kValidationLayerName;
    }
    if (want_debug) {
        extension_names.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    }
    if (impl->presentation_wanted) {
        extension_names.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
        extension_names.insert(extension_names.end(), served_platform_extensions.begin(), served_platform_extensions.end());
    }

    VkInstanceCreateInfo instance_info{};
    instance_info.sType                   = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    instance_info.pApplicationInfo        = &application;
    instance_info.enabledLayerCount       = layer_name_count;
    instance_info.ppEnabledLayerNames     = layer_name_count > 0U ? layer_names : nullptr;
    instance_info.enabledExtensionCount   = static_cast<std::uint32_t>(extension_names.size());
    instance_info.ppEnabledExtensionNames = extension_names.empty() ? nullptr : extension_names.data();

    if (vkCreateInstance(&instance_info, nullptr, &impl->instance) != VK_SUCCESS) {
        reportDiagnostic(
            deviceDiagnostic(DiagnosticSeverity::Error, DiagnosticCategory::InitFailed, u8"vk.init.instance_failed", u8"vk: vkCreateInstance failed"));
        shutdown();
        return false;
    }
    // Instance-level commands exist only after this (volk resolves them per instance).
    volkLoadInstance(impl->instance);
    impl->validation = want_validation;

    // THE SURFACES, while the instance is the newest object: a Vulkan surface is created on the instance and is what
    // the physical device is judged against, which is why it exists before the device is picked.
    if (impl->presentation_wanted) {
        for (const auto& surface : impl->surfaces) {
            vn::String why;
            if (!surface->createArea(impl->instance, &why)) {
                reportDiagnostic(deviceDiagnostic(DiagnosticSeverity::Warning,
                                                  DiagnosticCategory::UnsupportedRequest,
                                                  u8"vk.window.surface_failed",
                                                  why.empty() ? vn::String(u8"vk: the host window's surface could not be created") : std::move(why)));
                impl->presentation_wanted = false;
                break;
            }
        }
    }

    if (want_debug) {
        VkDebugUtilsMessengerCreateInfoEXT messenger_info{};
        messenger_info.sType           = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
        messenger_info.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        messenger_info.messageType =
            VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        messenger_info.pfnUserCallback = &debugCallback;
        messenger_info.pUserData       = this;
        if (vkCreateDebugUtilsMessengerEXT(impl->instance, &messenger_info, nullptr, &impl->messenger) != VK_SUCCESS) {
            // Not fatal: the layers still report to the loader's own output.
            impl->messenger = VK_NULL_HANDLE;
        }
    }
    // THE LABEL ENTRY POINTS, resolved once when the extension is enabled (see Device::debugMarkers): the frame path
    // names every pass to whatever capture tool is attached, and a session without the extension names nothing rather
    // than guessing a function pointer.
    if (want_debug) {
        impl->debug_label_begin = reinterpret_cast<PFN_vkCmdBeginDebugUtilsLabelEXT>(vkGetInstanceProcAddr(impl->instance, "vkCmdBeginDebugUtilsLabelEXT"));
        impl->debug_label_end   = reinterpret_cast<PFN_vkCmdEndDebugUtilsLabelEXT>(vkGetInstanceProcAddr(impl->instance, "vkCmdEndDebugUtilsLabelEXT"));
        impl->debug_object_name = reinterpret_cast<PFN_vkSetDebugUtilsObjectNameEXT>(vkGetInstanceProcAddr(impl->instance, "vkSetDebugUtilsObjectNameEXT"));
    }

    // A TEST DOOR (see Device::refuseNextInitializeAfterInstance): the bring-up failure a healthy machine cannot
    // produce - after the instance and the surfaces created on it exist, before any device does - so the no-device
    // teardown order `shutdown()` owes is reachable from a test. Consumed by one call, like refuseNextSubmit().
    if (impl->refuse_initialize_after_instance) {
        impl->refuse_initialize_after_instance = false;
        shutdown();
        return false;
    }

    // THE DEVICE: the BEST one that can serve this session (a graphics queue, plus present support when a surface is
    // named) - see deviceTypeRank for why "first" is not the answer. M0 creates no surface, so no present support is
    // asked for there.
    std::uint32_t physical_count = 0;
    if (vkEnumeratePhysicalDevices(impl->instance, &physical_count, nullptr) != VK_SUCCESS || physical_count == 0U) {
        reportDiagnostic(deviceDiagnostic(DiagnosticSeverity::Error, DiagnosticCategory::InitFailed, u8"vk.init.no_device", u8"vk: no Vulkan physical device"));
        shutdown();
        return false;
    }
    std::vector<VkPhysicalDevice> physical_devices(physical_count);
    if (vkEnumeratePhysicalDevices(impl->instance, &physical_count, physical_devices.data()) != VK_SUCCESS) {
        reportDiagnostic(deviceDiagnostic(DiagnosticSeverity::Error,
                                          DiagnosticCategory::InitFailed,
                                          u8"vk.init.no_device",
                                          u8"vk: vkEnumeratePhysicalDevices failed on its second call"));
        shutdown();
        return false;
    }

    const VkSurfaceKHR presentation_surface = impl->presentation_wanted && !impl->surfaces.empty() ? impl->surfaces.front()->surfaceHandle() : VK_NULL_HANDLE;

    // A CANDIDATE IS CHOSEN IN TWO STEPS, IN THIS ORDER: FILTER, THEN RATE (`K3`, review 9). A device that cannot serve
    // this session's floor is dropped, and the SURVIVORS alone are ranked by type - so the answer is "the fastest device
    // that can run this backend", not "the fastest device this machine has". Ranking first made the second question
    // unaskable: a two-GPU machine whose top-ranked device was one driver revision behind lost the session while a
    // capable device sat in the list, and the refusal described the backend's choice instead of the machine. The peers
    // answer it the same way (`vk-bootstrap`'s `PhysicalDeviceSelector`, Diligent's adapter enumeration): see
    // DeviceChoice.hpp, which owns the predicate and is testable with fabricated offers.
    struct Candidate {
        VkPhysicalDevice device{ VK_NULL_HANDLE };
        std::uint32_t    queue_family{ 0 };
        std::uint32_t    timestamp_valid_bits{ 0 }; ///< The serving family's answer (`queueWritesTimestamps`).
        int              rank{ -1 };
        FloorRefusal     refusal{ FloorRefusal::None };
        bool             has_swapchain{ false };
        bool             has_creation_feedback{ false };
    };

    const auto report_floor = [this](const FloorRefusal refusal) {
        switch (refusal) {
        case FloorRefusal::ApiVersion:
            reportDiagnostic(deviceDiagnostic(DiagnosticSeverity::Error,
                                              DiagnosticCategory::InitFailed,
                                              u8"vk.init.api_version_low",
                                              u8"vk: this backend needs a Vulkan 1.3 device (dynamic rendering and "
                                              u8"synchronisation 2 are core there), and this device is older"));
            break;
        case FloorRefusal::CoreFeatures:
            reportDiagnostic(deviceDiagnostic(DiagnosticSeverity::Error,
                                              DiagnosticCategory::InitFailed,
                                              u8"vk.init.device_features_missing",
                                              u8"vk: this backend needs the Vulkan 1.3 synchronization2 and dynamicRendering "
                                              u8"features, and this device does not offer them"));
            break;
        case FloorRefusal::DynamicState3:
            reportDiagnostic(deviceDiagnostic(DiagnosticSeverity::Error,
                                              DiagnosticCategory::InitFailed,
                                              u8"vk.init.dynamic_state_missing",
                                              u8"vk: this backend needs VK_EXT_extended_dynamic_state3 with polygon mode and "
                                              u8"colour blend (cull / depth / polygon / blend are dynamic state), and this device "
                                              u8"does not offer them"));
            break;
        case FloorRefusal::None: break;
        }
    };

    std::uint32_t queue_candidates = 0U; ///< Devices a graphics (and, with a surface, presenting) queue family was found on.
    Candidate     chosen{};              ///< The best SURVIVOR (null until one is found).
    /// The highest-ranked device the floor turned away. It is assigned TOGETHER with `refused_rank`, which is why the
    /// one branch that reads it (`chosen` empty) always finds a real refusal in it.
    Candidate best_refused{};
    int       best_rank    = -1;
    int       refused_rank = -1;
    for (const VkPhysicalDevice candidate : physical_devices) {
        std::uint32_t family_count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &family_count, nullptr);
        if (family_count == 0U) {
            continue;
        }
        std::vector<VkQueueFamilyProperties> families(family_count);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &family_count, families.data());
        // THE FIRST FAMILY THAT DRAWS (and presents, when a window is named). THE BIT THAT QUALIFIES IT ALSO SETTLES ITS
        // TWO COPY ANSWERS (`G4`, review 30): a family that carries GRAPHICS_BIT must report (1,1,1)
        // `minImageTransferGranularity` and at least one queue (VkQueueFamilyProperties) - so every copy this backend
        // records (uploads and readbacks, in command pools of this family, at offset 0 with the image's own extent) is
        // inside the granularity, and queue index 0 exists without asking. A future transfer-only family would have to
        // read both answers; this is where that would go. The TIMESTAMP bits are not pinned that way and are read below.
        std::uint32_t serving_family = std::numeric_limits<std::uint32_t>::max();
        for (std::uint32_t index = 0; index < family_count; ++index) {
            if ((families[index].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0U) {
                continue;
            }
            if (presentation_surface != VK_NULL_HANDLE) {
                VkBool32 present_supported = VK_FALSE;
                if (vkGetPhysicalDeviceSurfaceSupportKHR(candidate, index, presentation_surface, &present_supported) != VK_SUCCESS ||
                    present_supported == VK_FALSE)
                {
                    continue;
                }
            }
            serving_family = index;
            break;
        }
        if (serving_family == std::numeric_limits<std::uint32_t>::max()) {
            continue;
        }
        ++queue_candidates;

        // WHAT THE CANDIDATE OFFERS, in the terms the floor is stated in (see DeviceChoice.hpp). Every query is per
        // DEVICE and happens before anything is created, so a rejected candidate costs three driver calls and no state.
        VkPhysicalDeviceProperties candidate_properties{};
        vkGetPhysicalDeviceProperties(candidate, &candidate_properties);
        Candidate facts;
        facts.device               = candidate;
        facts.queue_family         = serving_family;
        facts.timestamp_valid_bits = families[serving_family].timestampValidBits;
        facts.rank                 = deviceTypeRank(candidate_properties.deviceType);

        VkPhysicalDeviceVulkan13Features candidate_vk13{};
        candidate_vk13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
        VkPhysicalDeviceExtendedDynamicState3FeaturesEXT candidate_dynamic_state3{};
        candidate_dynamic_state3.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT;
        VkPhysicalDeviceFeatures2 candidate_features{};
        candidate_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        candidate_features.pNext = &candidate_vk13;
        candidate_vk13.pNext     = &candidate_dynamic_state3;
        vkGetPhysicalDeviceFeatures2(candidate, &candidate_features);

        DeviceOffer offer;
        offer.api_version          = candidate_properties.apiVersion;
        offer.synchronization2     = candidate_vk13.synchronization2 == VK_TRUE;
        offer.dynamic_rendering    = candidate_vk13.dynamicRendering == VK_TRUE;
        offer.polygon_mode         = candidate_dynamic_state3.extendedDynamicState3PolygonMode == VK_TRUE;
        offer.color_blend_enable   = candidate_dynamic_state3.extendedDynamicState3ColorBlendEnable == VK_TRUE;
        offer.color_blend_equation = candidate_dynamic_state3.extendedDynamicState3ColorBlendEquation == VK_TRUE;

        // THE EXTENSION LIST, scanned ONCE per candidate: it answers whether the EDS3 floor's extension exists AND which
        // of the two OPTIONAL extensions this device offers (the swap chain, and creation feedback on a device below
        // 1.3 - which the floor refuses anyway, so the flag is kept truthful rather than assumed).
        std::uint32_t                      available = 0;
        std::vector<VkExtensionProperties> extensions;
        if (vkEnumerateDeviceExtensionProperties(candidate, nullptr, &available, nullptr) == VK_SUCCESS && available > 0U) {
            extensions.resize(available);
            if (vkEnumerateDeviceExtensionProperties(candidate, nullptr, &available, extensions.data()) != VK_SUCCESS) {
                extensions.clear();
            }
        }
        bool creation_feedback_extension = false;
        for (const VkExtensionProperties& extension : extensions) {
            if (std::strcmp(extension.extensionName, "VK_KHR_swapchain") == 0) {
                facts.has_swapchain = true;
            }
            else if (std::strcmp(extension.extensionName, "VK_EXT_pipeline_creation_feedback") == 0) {
                creation_feedback_extension = true;
            }
            else if (std::strcmp(extension.extensionName, VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME) == 0) {
                offer.extended_dynamic_state3 = true;
            }
        }
        // CREATION FEEDBACK IS CORE 1.3 (`VkPipelineCreationFeedbackCreateInfo`): a device this backend accepts always
        // answers it, and the extension only exists for devices the floor refuses.
        facts.has_creation_feedback = candidate_properties.apiVersion >= VK_API_VERSION_1_3 || creation_feedback_extension;

        facts.refusal = candidateRefusal(offer);
        if (facts.refusal != FloorRefusal::None) {
            // FILTERED OUT, AND KEPT FOR THE SENTENCE BELOW: a refused candidate is not the machine's answer while
            // another may serve, so nothing is reported here - but if NOBODY serves, the refusal of the highest-ranked
            // device is what the host is told, because that is the device the session would have used.
            if (facts.rank > refused_rank) {
                refused_rank = facts.rank;
                best_refused = facts;
            }
            continue;
        }

        // THE BEST SURVIVOR, not the first one (see deviceTypeRank) and not the fastest device overall (see above): a
        // machine that lists its integrated GPU first must not be the reason the slower device draws every frame.
        if (facts.rank > best_rank) {
            best_rank = facts.rank;
            chosen    = facts;
        }
    }
    if (queue_candidates == 0U) {
        reportDiagnostic(deviceDiagnostic(DiagnosticSeverity::Error,
                                          DiagnosticCategory::InitFailed,
                                          u8"vk.init.no_queue",
                                          u8"vk: no physical device has a graphics queue family"));
        shutdown();
        return false;
    }
    if (chosen.device == VK_NULL_HANDLE) {
        // NO CANDIDATE SERVES: the diagnostic names the floor the BEST device missed - a fact about the machine - and
        // not "this device is older" about a device the backend picked. A machine with a capable second GPU never
        // reaches this branch any more; it is chosen.
        report_floor(best_refused.refusal);
        shutdown();
        return false;
    }
    impl->physical             = chosen.device;
    impl->queue_family         = chosen.queue_family;
    impl->timestamp_valid_bits = chosen.timestamp_valid_bits; // the family's answer, carried with the family (review 30)

    // THE CHOSEN DEVICE'S PROPERTIES, ONCE: the pipeline cache's key and the capabilities all describe the SAME device,
    // so they read one value (see PipelineCacheKey).
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(impl->physical, &properties);

    constexpr float         kQueuePriority = 1.0F;
    VkDeviceQueueCreateInfo queue_info{};
    queue_info.sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queue_info.queueFamilyIndex = impl->queue_family;
    queue_info.queueCount       = 1U;
    queue_info.pQueuePriorities = &kQueuePriority;

    // THE FEATURES THIS BACKEND ASKS FOR ARE THE ONES THE SDK CAN EXPRESS (see RenderState and PassRenderState): a
    // WIREFRAME view (`fillModeNonSolid`), a POINT SIZE (`largePoints`), a THICK LINE (`wideLines`), ANISOTROPIC
    // filtering (`samplerAnisotropy`) and MRT with per-attachment blends (`independentBlend`). Every one of those is a
    // switch a host may throw, and a switch that fails at pipeline creation is a feature this backend does not have -
    // so what the device offers is asked for, and what was asked for is what the capabilities below report.
    VkPhysicalDeviceFeatures available_features{};
    vkGetPhysicalDeviceFeatures(impl->physical, &available_features);
    VkPhysicalDeviceFeatures wanted_features{};
    wanted_features.fillModeNonSolid  = available_features.fillModeNonSolid;
    wanted_features.largePoints       = available_features.largePoints;
    wanted_features.wideLines         = available_features.wideLines;
    wanted_features.samplerAnisotropy = available_features.samplerAnisotropy;
    wanted_features.independentBlend  = available_features.independentBlend;

    VkDeviceCreateInfo device_info{};
    device_info.sType                = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    device_info.queueCreateInfoCount = 1U;
    device_info.pQueueCreateInfos    = &queue_info;
    device_info.pEnabledFeatures     = &wanted_features;

    // THE EXTENSIONS THE CHOSEN DEVICE IS ASKED FOR, from what the filter proved about it (see the candidate scan):
    //  - VK_KHR_swapchain, only when a window is to be served. A device that does not offer it cannot keep a Probe
    //    device's promise (its window would never show a picture), so a Probe session fails here; a Handle session is a
    //    warning and runs its off-screen frames.
    //  - VK_EXT_extended_dynamic_state3, which IS the raster floor's extension (`T54`).
    // Creation feedback needs no extension: it is core 1.3, and the floor is 1.3 - `impl->creation_feedback` carries
    // what the session can rely on, and a 1.3 device always can.
    std::vector<const char*> device_extension_names;
    if (impl->presentation_wanted) {
        if (chosen.has_swapchain) {
            device_extension_names.push_back("VK_KHR_swapchain");
        }
        else {
            const bool probe = impl->desc.presentation == DevicePresentation::Probe;
            reportDiagnostic(
                deviceDiagnostic(probe ? DiagnosticSeverity::Error : DiagnosticSeverity::Warning,
                                 probe ? DiagnosticCategory::InitFailed : DiagnosticCategory::UnsupportedRequest,
                                 u8"vk.window.present_unsupported",
                                 probe ? vn::String(u8"vk: the device does not offer VK_KHR_swapchain, so the window the Probe device promised cannot present")
                                       : vn::String(u8"vk: the device does not offer VK_KHR_swapchain; this device presents nothing")));
            if (probe) {
                shutdown();
                return false;
            }
            impl->presentation_wanted = false;
        }
    }
    impl->creation_feedback = chosen.has_creation_feedback;

    // WHAT THE FILTER PROVED IS WHAT GETS ENABLED (`G4`, see DeviceChoice.hpp): the 1.3 features the recording path uses
    // (`vkCmdPipelineBarrier2`, dynamic rendering) and the EDS3 switches the raster state commands. "Accepted" and
    // "enabled" are therefore one statement - a device cannot pass the filter and then be created without them, which
    // was a second chance for the two to disagree when the checks ran after selection.
    device_extension_names.push_back(VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME);
    VkPhysicalDeviceExtendedDynamicState3FeaturesEXT dynamic_state3_enable{};
    dynamic_state3_enable.sType                                   = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT;
    dynamic_state3_enable.extendedDynamicState3PolygonMode        = VK_TRUE;
    dynamic_state3_enable.extendedDynamicState3ColorBlendEnable   = VK_TRUE;
    dynamic_state3_enable.extendedDynamicState3ColorBlendEquation = VK_TRUE;
    VkPhysicalDeviceVulkan13Features vk13_enable{};
    vk13_enable.sType            = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    vk13_enable.synchronization2 = VK_TRUE;
    vk13_enable.dynamicRendering = VK_TRUE;
    vk13_enable.pNext            = &dynamic_state3_enable;
    device_info.pNext            = &vk13_enable;
    if (!device_extension_names.empty()) {
        device_info.enabledExtensionCount   = static_cast<std::uint32_t>(device_extension_names.size());
        device_info.ppEnabledExtensionNames = device_extension_names.data();
    }

    if (vkCreateDevice(impl->physical, &device_info, nullptr, &impl->device) != VK_SUCCESS) {
        reportDiagnostic(deviceDiagnostic(DiagnosticSeverity::Error, DiagnosticCategory::InitFailed, u8"vk.init.device_failed", u8"vk: vkCreateDevice failed"));
        shutdown();
        return false;
    }
    volkLoadDevice(impl->device);
    volkLoadDeviceTable(&impl->device_table, impl->device);
    impl->device_table.vkGetDeviceQueue(impl->device, impl->queue_family, 0U, &impl->queue);

    // THE FRAME DRIVER: a session owns the command machinery a frame needs, and this device drives its frames through
    // it (see FrameDriver). Its clock window is registered here too, which is what arms the park queue.
    impl->clock = vn::graphics::DeviceClock{};
    switch (impl->session->create()) {
    case FrameDriver::CreateRefusal::Ok: break;
    case FrameDriver::CreateRefusal::CommandPool:
        reportDiagnostic(deviceDiagnostic(DiagnosticSeverity::Error,
                                          DiagnosticCategory::InitFailed,
                                          u8"vk.init.command_machinery_failed",
                                          u8"vk: vkCreateCommandPool failed"));
        shutdown();
        return false;
    case FrameDriver::CreateRefusal::Fence:
        reportDiagnostic(
            deviceDiagnostic(DiagnosticSeverity::Error, DiagnosticCategory::InitFailed, u8"vk.init.command_machinery_failed", u8"vk: vkCreateFence failed"));
        shutdown();
        return false;
    case FrameDriver::CreateRefusal::CommandBuffer:
        reportDiagnostic(deviceDiagnostic(DiagnosticSeverity::Error,
                                          DiagnosticCategory::InitFailed,
                                          u8"vk.init.command_machinery_failed",
                                          u8"vk: vkAllocateCommandBuffers failed"));
        shutdown();
        return false;
    case FrameDriver::CreateRefusal::NoDevice: shutdown(); return false;
    }

    vkGetPhysicalDeviceMemoryProperties(impl->physical, &impl->memory);

    // THE DEVICE'S LARGEST SINGLE ALLOCATION IS ASKED WHERE THE POOL IS OPENED (see MemoryAllocator): the heap is the
    // other ceiling a block has, and `maxMemoryAllocationSize` can sit far below it (the spec's floor is 1 GiB), so a
    // resource above either can never exist here - and the pool refuses it BEFORE handing `vkAllocateMemory` a size that
    // breaks VUID-vkAllocateMemory-pAllocateInfo-01713. THE SAME CALL ANSWERS THE SINGLE-BUFFER CEILING
    // (`maxBufferSize`, the spec's floor is also 1 GiB): a buffer above it is an invalid `vkCreateBuffer`
    // (VUID-VkBufferCreateInfo-size-06409), so it is read here, once, beside the allocation ceiling.
    VkPhysicalDeviceMaintenance3Properties allocation_limits{};
    allocation_limits.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES;
    VkPhysicalDeviceMaintenance4Properties buffer_limits{};
    buffer_limits.sType     = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_4_PROPERTIES;
    allocation_limits.pNext = &buffer_limits;
    VkPhysicalDeviceProperties2 allocation_properties{};
    allocation_properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    allocation_properties.pNext = &allocation_limits;
    vkGetPhysicalDeviceProperties2(impl->physical, &allocation_properties);

    // THE MEMORY POOL COMES FIRST OF EVERYTHING THAT OWNS MEMORY: every resource below - the window's depth image, the
    // attachments, the textures, the streams and the ring - asks it for a slice, and it is the one place that answers
    // which memory type serves a purpose (see MemoryAllocator). `bufferImageGranularity` is the device's rule about
    // which slices may share a page, so it is a device fact, read here and nowhere else.
    if (!impl->allocator.open(impl->device_table,
                              impl->device,
                              impl->memory,
                              allocation_limits.maxMemoryAllocationSize,
                              buffer_limits.maxBufferSize,
                              properties.limits.bufferImageGranularity))
    {
        reportDiagnostic(deviceDiagnostic(DiagnosticSeverity::Error,
                                          DiagnosticCategory::InitFailed,
                                          u8"vk.init.memory_pool_failed",
                                          u8"vk: the device's memory pool could not be opened"));
        shutdown();
        return false;
    }

    // THE ONE PLACE AN ALLOCATION'S OUTCOME BECOMES AN ANSWER (see DeviceCore::noteMemoryRefusal): the pool reports
    // every allocation here, so no allocation site can drop the reason. That is the defect this wiring removes - five
    // of the six sites used to throw the reason away, so a lost device read as "out of memory" all the way to the host.
    impl->allocator.setFailureSink([this](const MemoryRefusalReport& report) { impl->noteMemoryRefusal(report); });

    // THE TIMESLICE WHERE EACH TARGET IS BOUND: the device (and therefore its tables) exist, so each window's surface
    // can be created and checked against the queue. THE FIRST CHAIN IS OWED TO THE FIRST FRAME (see WindowTarget), so
    // a window that is temporarily unpresentable does not fail the session here. A target whose surface cannot be
    // created stays not-attached: the host still holds the object it was given, and every later call answers the truth.
    if (impl->presentation_wanted) {
        const WindowDevice window_device{
            &impl->device_table, impl->instance, impl->physical, impl->device, impl->queue, impl->queue_family, &impl->allocator
        };
        for (const auto& surface : impl->surfaces) {
            vn::String why;
            if (!surface->attach(window_device, &why)) {
                reportDiagnostic(deviceDiagnostic(DiagnosticSeverity::Warning,
                                                  DiagnosticCategory::UnsupportedRequest,
                                                  u8"vk.window.attach_failed",
                                                  why.empty() ? vn::String(u8"vk: the host window's swapchain could not be created") : std::move(why)));
                impl->presentation_wanted = false;
                break;
            }
        }
    }

    // CAPABILITIES ARE WHAT THIS BACKEND CAN SERVE, not what the device can do: M1 builds off-screen colour targets and
    // reads them back, and still presents nothing (M5).

    // DEPTH RESOLVE IS ASKED OF THE DEVICE, NOT ASSUMED FROM THE FLOOR: the SHAPE is core in Vulkan 1.3 (one
    // `resolveMode` field on the depth attachment), but the MODE this backend states is `SAMPLE_ZERO` - the only one no
    // multisampled draw can change - and which modes a device supports is its own answer
    // (`VkPhysicalDeviceDepthStencilResolveProperties::supportedDepthResolveModes`). A device without that mode refuses
    // the one shape, once, instead of being handed a resolve the spec does not allow.
    {
        VkPhysicalDeviceDepthStencilResolveProperties depth_resolve{};
        depth_resolve.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_STENCIL_RESOLVE_PROPERTIES;
        VkPhysicalDeviceProperties2 properties2{};
        properties2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        properties2.pNext = &depth_resolve;
        vkGetPhysicalDeviceProperties2(impl->physical, &properties2);
        impl->depth_resolve_supported = (depth_resolve.supportedDepthResolveModes & VK_RESOLVE_MODE_SAMPLE_ZERO_BIT) != 0U;
    }

    // THE DEVICE CLOCK (see FrameTiming): the frame's own pair to start; the per-pass boundaries are added by the first
    // frame that needs them, between frames (see ensureTimestampQueries). THE QUESTION IS THE CHOSEN FAMILY'S (review
    // 30): `timestampComputeAndGraphics` is a device-wide floor, and `queueWritesTimestamps` reads the family's own
    // `timestampValidBits` beside the period - one rule, the same one `GpuTimings` below advertises.
    impl->timestamp_period = properties.limits.timestampPeriod;
    if (queueWritesTimestamps(impl->timestamp_valid_bits, impl->timestamp_period)) {
        // A pool that came up engages the driver's frame clock (see FrameDriver::ensureTimestampQueries).
        (void)impl->session->ensureTimestampQueries(2U);
    }

    impl->caps                = Capabilities{};
    impl->caps.render_targets = true;
    impl->caps.presentation   = impl->presentation_wanted;
    impl->caps.features.bits  = 0U;
    // THE FEATURE BITS ARE WHAT WAS ENABLED, not what the device might do: each one is set from the SAME value
    // `pEnabledFeatures` carried, so a switch a host sees advertised is a switch the driver will accept.
    // Anisotropy additionally requires a limit above 1: a bit saying "anisotropy is available" beside a factor of 1
    // would advertise a quality setting that cannot do anything.
    if (wanted_features.fillModeNonSolid == VK_TRUE) {
        impl->caps.features.bits |= vn::graphics::Features::bit(vn::graphics::Features::Feature::Wireframe);
    }
    if (wanted_features.samplerAnisotropy == VK_TRUE && properties.limits.maxSamplerAnisotropy > 1.0F) {
        impl->caps.features.bits |= vn::graphics::Features::bit(vn::graphics::Features::Feature::AnisotropicFiltering);
    }
    // GPU TIMINGS ANSWERS FOR THE QUEUE THIS BACKEND RUNS ON (review 30): the same `queueWritesTimestamps` the clock
    // above engages, so the advertised feature and the report that carries the timings can never disagree.
    if (queueWritesTimestamps(impl->timestamp_valid_bits, impl->timestamp_period)) {
        impl->caps.features.bits |= vn::graphics::Features::bit(vn::graphics::Features::Feature::GpuTimings);
    }
    // THE POOL ACCOUNTS FOR ITSELF (see Feature::MemoryUsage): every block it reserves and every slice it hands out is
    // this backend's own bookkeeping, so "how much memory does this device hold for me" is a measurement rather than
    // an estimate, and the numbers reach the host through `FrameReport::memory`.
    impl->caps.features.bits |= vn::graphics::Features::bit(vn::graphics::Features::Feature::MemoryUsage);
    // ONE target has ONE sample count, and its colour and depth attachments must both support it, so the set this
    // device offers is the INTERSECTION of the two (a device whose depth tops out lower is the binding side). That
    // intersection is a `VkSampleCountFlags` BIT SET, while `Capabilities::limits.max_samples` states the largest COUNT a
    // target may ask for - the number a host hands to `RenderTarget::setSamples` - so the limit is read OUT of the
    // set rather than being the set. The same set is what `TargetTable::ensure` clamps a request against.
    impl->supported_sample_counts = static_cast<std::uint32_t>(properties.limits.framebufferColorSampleCounts & properties.limits.framebufferDepthSampleCounts);
    impl->caps.limits.max_samples = largestSampleCount(impl->supported_sample_counts);
    // THE LIMITS TRAVEL BESIDE THE BITS, and each is the device's own answer: "anisotropy exists" and "how much of
    // it" are different facts, and so are "wide lines are allowed" and "how wide".
    impl->caps.limits.max_anisotropy =
        impl->caps.features.supports(vn::graphics::Features::Feature::AnisotropicFiltering) ? properties.limits.maxSamplerAnisotropy : 1.0F;
    // THE BIAS HAS THE SAME SHAPE ONE FIELD OVER: `|mipLodBias|` above `maxSamplerLodBias` is a spec-invalid sampler
    // (`VUID-VkSamplerCreateInfo-mipLodBias-01069`), so the device answers the number, the host can bound a slider
    // with it, and the image cache clamps the request to it (see 2.27).
    impl->caps.limits.max_sampler_lod_bias = properties.limits.maxSamplerLodBias;
    // THE RANGE IS ONLY USABLE WITH THE FEATURE THAT LEGALISES IT (`wideLines`): a device without it draws 1-pixel
    // lines whatever `lineWidthRange` says, so the limit is the same gate `max_anisotropy` states above - a limit
    // earns its number only when the switch beside it is on (review 25 `B2`).
    impl->caps.limits.max_line_width =
        (wanted_features.wideLines == VK_TRUE && properties.limits.lineWidthRange[1] > 0.0F) ? properties.limits.lineWidthRange[1] : 1.0F;
    // THE DEVICE'S OWN COUNT: an off-full-screen pass here can reference as many colour attachments as the device
    // takes, and capping that below what the device offers would be an amputation nothing in this backend needs.
    impl->caps.limits.max_color_attachments = properties.limits.maxColorAttachments;
    // ONE DEVICE SAMPLER PER DISTINCT `Sampler` is what the image cache creates, and the spec's note on
    // `maxSamplerAllocationCount` says exceeding the count is undefined behaviour - so the number is stated to the host
    // and the cache refuses the state that would be the (N+1)th instead of creating it (see 2.27).
    impl->caps.limits.max_sampler_count     = properties.limits.maxSamplerAllocationCount;
    // THE EXTENT A TARGET MAY DECLARE IS THE SMALLEST OF FIVE ANSWERS (review 28): an attachment is an image
    // (`maxImageDimension2D`), the pass states a framebuffer extent (`maxFramebufferWidth` / `maxFramebufferHeight`)
    // and a viewport (`maxViewportDimensions`), and one target must fit all of them - so the ceiling is their minimum,
    // read once here and refused by the table that builds the target, never handed to `vkCreateImage` as an extent
    // whose failure shape is the driver's. Vulkan guarantees 4096 for each, so a conformant device answers at least
    // that.
    impl->caps.limits.max_target_extent     = std::min({ properties.limits.maxImageDimension2D,
                                                         properties.limits.maxFramebufferWidth,
                                                         properties.limits.maxFramebufferHeight,
                                                         properties.limits.maxViewportDimensions[0],
                                                         properties.limits.maxViewportDimensions[1] });

    // THE TEXTURE CEILING (see Capabilities::limits.max_texture_extent): a texture is the OTHER image this backend
    // creates, and it creates either a 2-D image or a cube - so the answer is the smaller of the two shapes'
    // dimensions, one number that has to hold for both.
    impl->caps.limits.max_texture_extent = std::min(properties.limits.maxImageDimension2D, properties.limits.maxImageDimensionCube);

    // THE PIPELINE CACHE FILE (see PipelineCacheFile): a cache is valid for ONE device and driver identity, so the key
    // is read here and the file is refused unless it states the same one. A refused file is a slower start, never a
    // failed session - the next shutdown overwrites it with this session's.
    impl->cache_books = DeviceCore::CacheBooks{};
    impl->cache_key   = PipelineCacheKey::of(properties);
    std::vector<std::byte> initial_pipeline_cache;
    if (!impl->cache_directory.empty()) {
        PipelineCacheRefusal refusal   = PipelineCacheRefusal::Missing;
        initial_pipeline_cache         = PipelineCacheFile::read(impl->cache_directory, impl->cache_key, refusal);
        impl->cache_books.persisted    = true;
        impl->cache_books.loaded_bytes = initial_pipeline_cache.size();
        impl->cache_books.discarded    = refusal != PipelineCacheRefusal::Ok && refusal != PipelineCacheRefusal::Missing;
    }

    // M2'S CONTENT PATH: the layouts, the descriptor pool and the caches every draw uses. A device that cannot build
    // them is not a device that can draw, so it refuses to come up rather than answering frames with nothing.
    if (!impl->caches.create(impl->device_table, impl->device, impl->allocator, properties.limits.minUniformBufferOffsetAlignment, initial_pipeline_cache)) {
        reportDiagnostic(deviceDiagnostic(DiagnosticSeverity::Error,
                                          DiagnosticCategory::InitFailed,
                                          u8"vk.init.content_pool_failed",
                                          u8"vk: the content layout / descriptor pool could not be created"));
        shutdown();
        return false;
    }
    // THE TWO RASTERISATION LIMITS THE RECORDERS HAVE TO KNOW: a line wider than the device's range is an invalid
    // command, and an anisotropy factor past the device's maximum is an invalid sampler - both are clamped to the
    // numbers the capabilities just reported, so a host asking for more gets the device's best answer instead of a
    // validation error.
    impl->caches.setLineWidthLimit(impl->caps.limits.max_line_width);
    impl->caches.setMaxAnisotropy(impl->caps.limits.max_anisotropy);
    impl->caches.setMaxSamplerLodBias(impl->caps.limits.max_sampler_lod_bias);
    impl->caches.setMaxSamplerCount(impl->caps.limits.max_sampler_count);
    // AND THE TEXTURE CEILING: the image cache refuses a texture above it by name, before vkCreateImage could
    // receive a spec-invalid extent (see ContentImages::setMaxTextureExtent).
    impl->caches.setMaxTextureExtent(impl->caps.limits.max_texture_extent);
    impl->caches.setCreationFeedback(impl->creation_feedback);

    // EVERY DRIVER COMES UP WITH THE DEVICE, not only the device's own: a session borrowed before initialize()
    // (R1 - an engine attaches first) gets its command machinery and its frame scratch HERE, where the layouts
    // exist. A driver that cannot hold its constants is not a driver that can draw, so the device refuses to
    // come up rather than answer frames with nothing.
    const auto bring_up = [this](FrameDriver& driver) -> bool {
        if (driver.create() != FrameDriver::CreateRefusal::Ok) {
            reportDiagnostic(deviceDiagnostic(DiagnosticSeverity::Error,
                                              DiagnosticCategory::InitFailed,
                                              u8"vk.init.command_machinery_failed",
                                              u8"vk: a frame driver's command pool / fence could not be created"));
            return false;
        }
        if (!driver.createScratch()) {
            reportDiagnostic(deviceDiagnostic(DiagnosticSeverity::Error,
                                              DiagnosticCategory::InitFailed,
                                              u8"vk.init.content_pool_failed",
                                              u8"vk: a frame driver's uniform ring / descriptor pool could not be created"));
            return false;
        }
        return true;
    };
    if (!bring_up(*impl->session)) {
        shutdown();
        return false;
    }
    for (std::unique_ptr<FrameDriver>& extra : impl->extra_sessions) {
        if (!bring_up(*extra)) {
            shutdown();
            return false;
        }
    }

    // THE PARK QUEUE'S WINDOW: a parked object must outlive the slot that could still name it, so the queue needs the
    // number of frames this device may have in flight. No driver has to exist for that - the watermark counts the
    // device's own submissions (see DeviceClock).
    impl->retirement.setSlots(DeviceCore::kFramesInFlight);
    // THE PARK SEAM, not the queue itself: the caches ask the DEVICE "when may this go?", and the device answers with
    // its clock and its queue (see DeviceCore::releaseLater). That is what lets two drivers share one clock safely.
    impl->caches.setRetirement(
        [impl = impl.get()](std::weak_ptr<const void> named, std::function<void()> destroy) { impl->releaseLater(std::move(named), std::move(destroy)); });

    // THE TARGET TABLE'S SESSION (see TargetTable::open): the same park seam the caches got, plus the device facts a
    // build compares against - the sample counts, whether a multisampled depth resolves, and WHICH COLOUR FORMATS this
    // device backs as targets. The format answer is asked ONCE here (`vkGetPhysicalDeviceFormatProperties` per value),
    // so a build's check is an AND against the mask rather than a driver call on the frame path. A release parks
    // THROUGH the table, so "the entry left the map" and "the images wait for the watermark" are one call and no
    // caller can do half of it.
    impl->target_table.open(
        TargetTable::Device{ impl->device, &impl->device_table, &impl->allocator },
        TargetTable::Limits{ impl->supported_sample_counts,
                             impl->depth_resolve_supported,
                             buildableColorFormats(impl->physical),
                             impl->caps.limits.max_color_attachments,
                             impl->caps.limits.max_target_extent },
        [this](const vn::graphics::RenderDiagnostic& diagnostic) { reportDiagnostic(diagnostic); },
        [impl = impl.get()](std::shared_ptr<TargetObjects> doomed) {
            // THE RECORD IS THE SUBJECT OF THE RELEASE (see DeviceCore::releaseLater): a pass handle or a
            // record some frame is reading may still name it, so the parked act asks before it
            // destroys - a release removes the target from the table, it does not pull the images
            // out from under a frame that already resolved them.
            const std::weak_ptr<const void> named = doomed;
            impl->releaseLater(named, [table = impl->device_table, device = impl->device, allocator = &impl->allocator, doomed = std::move(doomed)]() mutable {
                destroyTarget(table, device, *allocator, *doomed);
            });
        });

    // WHAT THE RECORDER DID WITH THE FILE, recorded where it will outlive the session (see pipelineCacheReport): the
    // hand-over and any refusal happen ONCE, at creation, and `content.destroy()` is what would erase them.
    impl->cache_books.hits_measured   = impl->creation_feedback;
    impl->cache_books.preload_handed  = impl->caches.pipelineCachePreloadHanded();
    impl->cache_books.preload_refused = impl->caches.pipelineCachePreloadRefused();

    return true;
}

void Device::shutdown()
{
    // SHUTDOWN IS THE ONE HOST VERB THAT OWNS THE WHOLE DEVICE: every frame in flight must be over before anything is
    // destroyed, so it takes the gate exclusively (see DeviceCore::body_gate). Called from inside a frame body it does
    // nothing: the device keeps what it has, which is the only safe answer (see reportHostReentry).
    const vn::graphics::FrameGate::Exclusive device_lock = impl->body_gate.enterExclusive();
    if (!device_lock) {
        impl->reportHostReentry(u8"shutdown()");
        return;
    }
    if (impl->device != VK_NULL_HANDLE) {
        // A counted stop: every queue is idle before the objects it recorded against go.
        (void)impl->device_table.vkDeviceWaitIdle(impl->device);

        // WHAT THE RELEASES PARKED NOW GOES: the idle above IS the evidence every parked release was waiting for, so
        // the queue runs out of turn and the objects die while their device is still alive. A device that skipped this
        // would leak every object a release had parked - and the pool below would keep the blocks alive.
        impl->releaseAllParked();

        // THE SESSION'S PIPELINE CACHE GOES TO THE HOST'S DIRECTORY FIRST: `vkGetPipelineCacheData` needs the cache
        // object, which `content.destroy()` below is about to destroy. A write that fails is a cold start next time,
        // never a failed shutdown (the file is an optimisation).
        impl->cache_books.cache_hits = impl->caches.pipelineCacheHits();
        if (!impl->cache_directory.empty()) {
            const std::vector<std::byte> pipeline_cache = impl->caches.pipelineCacheBytes();
            if (PipelineCacheFile::write(impl->cache_directory, impl->cache_key, pipeline_cache)) {
                impl->cache_books.saved_bytes = pipeline_cache.size();
            }
        }

        // EVERY OTHER DRIVER GOES FIRST for the same reason the device's own scratch does: its pool holds cached
        // sets and its ring is a slice, while the layouts belong to the caches below.
        for (std::unique_ptr<FrameDriver>& extra : impl->extra_sessions) {
            extra->destroy();
        }
        impl->extra_sessions.clear();

        // THE FRAME SCRATCH GOES BEFORE THE CACHES: its pool holds the cached sets and its ring is a slice of the
        // allocator, while the layouts it allocated against belong to the caches - so the borrowed half goes first.
        impl->session->destroyScratch();

        // Pipelines are keyed by the attachment-set COMPATIBILITY, so they hold no render-pass handle; destroying the content
        // caches first is still the order that keeps teardown simple (the queue is idle, nothing names them).
        impl->caches.destroy();

        // THE TARGETS' RECORDS GO BEFORE THE POOL THEY SLICED: the queue was idle above, so nothing names
        // them. `drain()` takes the map AND the claims: "the targets are gone" and "nobody holds them" are one
        // fact, which is the reason they live in one table.
        for (const std::shared_ptr<TargetObjects>& images : impl->target_table.drain()) {
            destroyTarget(impl->device_table, impl->device, impl->allocator, *images);
        }
        impl->target_table.close();

        // The window targets first: their destructors use the device table/instance this block is about to destroy.
        impl->surfaces.clear();
        impl->presentation_wanted = false;

        // THE DRIVER'S OBJECTS GO AFTER THE RESOURCES THEY RECORDED AGAINST and before the device they borrowed: the
        // queue was idle above, so nothing names them.
        // THE DRIVER STAYS (its objects go): a report read after `shutdown()` must answer "this device measured
        // nothing", not crash - the same reason the content recorder outlives its own `destroy()`.
        impl->session->destroy();

        // THE POOL GOES AFTER THE RESOURCES IT SERVED, BEFORE THE DEVICE IT BORROWED: every slice above has been
        // released by now, so this unmaps and frees the blocks while the entry points still exist.
        impl->allocator.close();

        impl->device_table.vkDestroyDevice(impl->device, nullptr);
        impl->device       = VK_NULL_HANDLE;
        impl->queue        = VK_NULL_HANDLE;
        impl->device_table = VolkDeviceTable{};
        impl->memory       = VkPhysicalDeviceMemoryProperties{};
    }
    // A SESSION THAT NEVER GOT A DEVICE STILL CREATED SURFACES ON THE INSTANCE: `initialize()` creates the device's
    // surfaces right after the instance (the physical device is judged against them), so a failure in the selection
    // or in `vkCreateDevice` leaves a live `VkSurfaceKHR` whose parent is about to go. A surface is a CHILD of the
    // instance it was created on (`VUID-vkDestroyInstance-instance-00629`), so the no-device path clears them HERE,
    // while the instance is valid - the device path above already did, before the device went, because their
    // destructors wait for its queue.
    impl->surfaces.clear();
    impl->presentation_wanted = false;
    if (impl->messenger != VK_NULL_HANDLE) {
        vkDestroyDebugUtilsMessengerEXT(impl->instance, impl->messenger, nullptr);
        impl->messenger = VK_NULL_HANDLE;
    }
    if (impl->instance != VK_NULL_HANDLE) {
        vkDestroyInstance(impl->instance, nullptr);
        impl->instance = VK_NULL_HANDLE;
    }
    // THE INSTANCE'S ENTRY POINTS DIE WITH THE INSTANCE they were resolved on: leaving them non-null would make
    // `debugMarkers()` answer true for a session that is gone, and a later initialize() that came up without
    // `VK_EXT_debug_utils` would hand the frame path a function pointer from the destroyed instance's dispatch.
    impl->debug_label_begin = nullptr;
    impl->debug_label_end   = nullptr;
    impl->debug_object_name = nullptr;
    impl->physical          = VK_NULL_HANDLE;
    impl->queue_family      = 0U;
    impl->validation        = false;
    impl->caps              = Capabilities{};
    // The creation intent survives the session (see the constructor): a shut-down Probe device still intends to
    // present when it is brought up again.
    impl->caps.presentation = impl->desc.presentation != DevicePresentation::None;
    // THE NEXT SESSION STARTS WITH NOTHING REPORTED: these episodes are about one session's wiring and one session's
    // answers, so the rebuild a lost device needs must be able to tell its own story (see ReportOnce). The target
    // table's six episodes are re-armed by its own `open()`.
    impl->prepare_target_report.rearm();
    impl->window_reports.rearmAll();
    impl->depth_resolve_supported = false;
    impl->device_lost             = false;
    impl->device_lost_report.rearm();
    // THE WINDOW SYSTEM GOES LAST, and whether or not a Vulkan session came up: its connection is older than the
    // session and every surface created through it was destroyed above (see WindowSystem's lifetime warning).
    // THE WINDOW GOES AFTER THE SURFACES AND BEFORE THE CONNECTIONS: a VkSurfaceKHR still names the native window
    // while it exists, and the windowing module's own display is independent of the surface connections (see
    // WindowSystem's lifetime warning). Whether or not a Vulkan session came up: a window created before a failed
    // instance must not outlive it.
    impl->releaseOwnWindow();
    if (impl->window_system != nullptr) {
        impl->window_system->close();
        impl->window_system.reset();
    }
    // The frame's books went with the driver (see FrameDriver::destroy): the next initialize() starts a device that
    // measured nothing yet.
}

bool Device::initialized() const noexcept
{
    // A LOST DEVICE IS NOT UP, even though its handle is still there: that is the answer a host rebuilds on (see
    // noteDeviceLost). The handle survives until shutdown()/initialize() so the objects can be destroyed in order.
    return impl->device != VK_NULL_HANDLE && !impl->device_lost;
}

void Device::refuseNextSubmit() noexcept
{
    impl->refuse_submit.store(true, std::memory_order_relaxed);
}

void Device::refuseNextInitializeAfterInstance() noexcept
{
    impl->refuse_initialize_after_instance = true;
}

void Device::limitSamplerCountForTest(const std::uint32_t max_samplers) noexcept
{
    // A NUMBER, NOT A VULKAN OBJECT, under the cache's own lock (see the header): a test sets it between frames and the
    // next sampler state resolved by the frame head is refused past it.
    impl->caches.setMaxSamplerCount(max_samplers);
}

void Device::setMemoryBlockCreator(MemoryBlockCreator creator)
{
    // A HOST VERB OWNS THE GATE (see DeviceCore::body_gate): it waits for the frames in flight instead of racing them.
    // Called from a frame body's thread it does nothing instead of waiting for itself (see reportHostReentry).
    const vn::graphics::FrameGate::Exclusive device_lock = impl->body_gate.enterExclusive();
    if (!device_lock) {
        impl->reportHostReentry(u8"setMemoryBlockCreator()");
        return;
    }
    // A TEST SEAM, NOT A POLICY (see the header): blocks are created lazily, so this is read by the first target or
    // texture that needs one, and empty means the device table's own `vkAllocateMemory`.
    impl->allocator.setBlockCreator(std::move(creator));
}

void Device::setDefaultContentProgram(vn::sptr<const vn::graphics::ShaderProgram> program)
{
    // A HOST VERB OWNS THE GATE (see DeviceCore::body_gate): it waits for the frames in flight instead of racing them.
    // Called from a frame body's thread it does nothing instead of waiting for itself (see reportHostReentry).
    const vn::graphics::FrameGate::Exclusive device_lock = impl->body_gate.enterExclusive();
    if (!device_lock) {
        impl->reportHostReentry(u8"setDefaultContentProgram()");
        return;
    }
    // THE DRIVER'S SETTING (see RenderFrameExecutor::setDefaultContentProgram): this device runs its own frames through
    // its own session, so a caller that drives the device directly keeps the shape it had - and a real second driver
    // would be told its own program, not this one's.
    impl->session->setDefaultContentProgram(std::move(program));
}

vn::graphics::RenderFrameExecutor* Device::createFrameDriver()
{
    if (impl->device_lost) {
        return nullptr;
    }
    // A DRIVER BORROWED BEFORE initialize() IS BUILT BY IT (R1: an engine attaches first); one borrowed from a device
    // that is ALREADY up must come up here, or it would answer frames with no command pool. A HOST VERB, so it owns
    // the gate; from a frame body's thread it answers null (creating drivers from a sink is wiring this layer cannot
    // serve).
    const vn::graphics::FrameGate::Exclusive guard = impl->body_gate.enterExclusive();
    if (!guard) {
        impl->reportHostReentry(u8"createFrameDriver()");
        return nullptr;
    }
    std::unique_ptr<FrameDriver> session = std::make_unique<FrameDriver>(*impl);
    if (impl->device != VK_NULL_HANDLE) {
        if (session->create() != FrameDriver::CreateRefusal::Ok) {
            session->destroy();
            impl->report(deviceDiagnostic(DiagnosticSeverity::Error,
                                          DiagnosticCategory::InitFailed,
                                          u8"vk.init.command_machinery_failed",
                                          u8"vk: a borrowed frame driver could not create its command pool / fence"));
            return nullptr;
        }
        if (!session->createScratch()) {
            session->destroy();
            impl->report(deviceDiagnostic(DiagnosticSeverity::Error,
                                          DiagnosticCategory::InitFailed,
                                          u8"vk.init.content_pool_failed",
                                          u8"vk: a borrowed frame driver's uniform ring / descriptor pool could not be created"));
            return nullptr;
        }
    }
    impl->extra_sessions.push_back(std::move(session));
    return impl->extra_sessions.back().get();
}

void Device::releaseFrameDriver(vn::graphics::RenderFrameExecutor& session)
{
    if (&session == impl->session.get()) {
        return; // the device's own driver is not a host's to return (see the header)
    }
    const vn::graphics::FrameGate::Exclusive guard = impl->body_gate.enterExclusive();
    if (!guard) {
        // From a frame body's thread the answer is "nothing was released": destroying a driver a frame is running on
        // would be a use-after-free, and waiting would be the thread waiting for itself.
        impl->reportHostReentry(u8"releaseFrameDriver()");
        return;
    }
    const auto found = std::find_if(impl->extra_sessions.begin(), impl->extra_sessions.end(), [&session](const std::unique_ptr<FrameDriver>& candidate) {
        return candidate.get() == &session;
    });
    if (found == impl->extra_sessions.end()) {
        return; // not one this device handed out
    }
    // THE CALLER GUARANTEES NOTHING IS DRIVING IT (see the header): the body lock above is what makes that
    // guarantee cheap to honour - no frame body can be in flight while these objects go.
    if (impl->device != VK_NULL_HANDLE) {
        (*found)->destroy();
    }
    impl->extra_sessions.erase(found);
}

vn::graphics::RenderFrameExecutor& Device::executor()
{
    // THE DEVICE'S OWN DRIVER (see FrameDriver): the frames a host drives through the device are this object's
    // frames, and `createFrameDriver()` hands out the others.
    return *impl->session;
}

void Device::setRenderTarget(RenderTarget* target)
{
    // A HOST VERB OWNS THE GATE (see DeviceCore::body_gate): it waits for the frames in flight instead of racing them.
    // Called from a frame body's thread it does nothing instead of waiting for itself (see reportHostReentry).
    const vn::graphics::FrameGate::Exclusive device_lock = impl->body_gate.enterExclusive();
    if (!device_lock) {
        impl->reportHostReentry(u8"setRenderTarget()");
        return;
    }
    // THIS VERB BUILDS WHAT IT ANNOUNCES (BC-09, see RenderDevice::setRenderTarget and the reference backend):
    // "a target can be built without a frame" is one ability in both backends, so a later frame that names this
    // target finds its attachments built and builds nothing. The table reports its own refusal once and answers no
    // record; the announcement is then not taken (the host learns at the call site, not on the first frame).
    if (target != nullptr) {
        (void)impl->target_table.ensure(*target);
    }
}

void Device::releaseRenderTarget(RenderTarget* target)
{
    // NO BODY GATE (R6, S6c-2b): this verb does not wait for the frames in flight, it removes the entry and PARKS the
    // images. A frame that had already resolved this target keeps a pointer into the entry, and the park keeps the
    // object alive until the watermark has passed that frame - so the release is safe without stopping anything.
    // THE PARK IS THE TABLE'S OWN SEAM (see TargetTable::open): "the entry leaves the map" and "the images wait for
    // the watermark" are one call, so no caller can do half of it.
    if (target == nullptr) {
        return;
    }
    (void)impl->target_table.release(target);
}

vn::graphics::SurfaceTargetResult Device::createSurfaceTarget(const vn::windowing::NativeWindowHandle native_handle)
{
    // A HOST VERB OWNS THE GATE (see DeviceCore::body_gate): it appends to the device's window list, which every frame
    // body reads - so it waits for the frames in flight. Called from a frame body's thread it answers UnsupportedSurface
    // rather than waiting for itself.
    const vn::graphics::FrameGate::Exclusive device_lock = impl->body_gate.enterExclusive();
    if (!device_lock) {
        impl->reportHostReentry(u8"createSurfaceTarget()");
        return SurfaceTargetResult(SurfaceTargetStatus::UnsupportedSurface, nullptr);
    }

    // A DISPLAY-LESS DEVICE ANSWERS SILENTLY: that is a first-class state, not a failure (see SurfaceTargetStatus).
    if (impl->desc.presentation == DevicePresentation::None) {
        return SurfaceTargetResult(SurfaceTargetStatus::NoPresentation, nullptr);
    }

    // A HANDLE THAT NAMES NOTHING IS THE DEVICE'S OWN WINDOW on a Probe device (see DevicePresentation): created here
    // when the host asks before initialize() - the SDK's documented order - or when the device came up. A Handle
    // device has no window of its own, so an invalid handle there is wiring this device cannot repair.
    vn::windowing::NativeWindowHandle window_handle = native_handle;
    if (!window_handle.isValid()) {
        if (impl->desc.presentation != DevicePresentation::Probe) {
            if (impl->window_reports.handle_missing.shouldReport()) {
                reportDiagnostic(deviceDiagnostic(DiagnosticSeverity::Warning,
                                                  DiagnosticCategory::UnsupportedRequest,
                                                  u8"vk.window.handle_missing",
                                                  u8"vk: DevicePresentation::Handle needs a valid native window handle; this device brings up none"));
            }
            return SurfaceTargetResult(SurfaceTargetStatus::UnsupportedSurface, nullptr);
        }
        vn::String why_window;
        if (!impl->ensureOwnWindow(&why_window)) {
            if (impl->window_reports.own_window.shouldReport()) {
                reportDiagnostic(
                    deviceDiagnostic(DiagnosticSeverity::Warning,
                                     DiagnosticCategory::UnsupportedRequest,
                                     u8"vk.window.own_window_failed",
                                     why_window.empty() ? vn::String(u8"vk: the device-owned window could not be brought up") : std::move(why_window)));
            }
            return SurfaceTargetResult(SurfaceTargetStatus::UnsupportedSurface, nullptr);
        }
        window_handle = impl->own_window->nativeHandle();
    }
    else if (impl->desc.presentation == DevicePresentation::Probe) {
        // A PROBE DEVICE SERVES THE WINDOW IT MADE (see DevicePresentation): a host window is the Handle mode's
        // creation input, so a valid handle here is a mode this device did not choose - refused by name, once, instead
        // of leaving the surface creation to fail with a message about a window nobody asked this device to serve.
        if (impl->own_window == nullptr || !(impl->own_window->nativeHandle() == window_handle)) {
            if (impl->window_reports.foreign_window.shouldReport()) {
                reportDiagnostic(deviceDiagnostic(DiagnosticSeverity::Warning,
                                                  DiagnosticCategory::UnsupportedRequest,
                                                  u8"vk.window.foreign_window",
                                                  u8"vk: this device owns its window (DevicePresentation::Probe); a host that brings its own states Handle"));
            }
            return SurfaceTargetResult(SurfaceTargetStatus::UnsupportedSurface, nullptr);
        }
    }
    for (const auto& surface : impl->surfaces) {
        if (surface->nativeHandle() == window_handle) {
            // THE ASK IS REFUSED, and the host already holds the target the first ask answered (see RenderDevice):
            // one window carries one live swapchain, so a second target would be a second owner of the same surface.
            // AND THE HOST HAS TO HEAR IT: createSurfaceTarget promises that the two refusals which are not "this
            // device presents nothing" are said once per episode, and a host that asked has to learn why the picture
            // it expected never appears.
            if (impl->window_reports.occupied.shouldReport()) {
                reportDiagnostic(deviceDiagnostic(
                    DiagnosticSeverity::Warning,
                    DiagnosticCategory::UnsupportedRequest,
                    u8"vk.window.occupied",
                    u8"vk: this device already serves that window - one window carries one live swapchain, so the second ask hands out no target"));
            }
            return SurfaceTargetResult(SurfaceTargetStatus::WindowOccupied, nullptr);
        }
    }

    auto target = std::make_unique<WindowTarget>(impl->windowSystem(), window_handle);
    if (initialized()) {
        const WindowDevice window_device{
            &impl->device_table, impl->instance, impl->physical, impl->device, impl->queue, impl->queue_family, &impl->allocator
        };
        vn::String reason;
        if (!target->attach(window_device, &reason)) {
            if (impl->window_reports.attach.shouldReport()) {
                reportDiagnostic(deviceDiagnostic(DiagnosticSeverity::Warning,
                                                  DiagnosticCategory::UnsupportedRequest,
                                                  u8"vk.window.attach_failed",
                                                  reason.empty() ? vn::String(u8"vk: the window target could not be created") : std::move(reason)));
            }
            return SurfaceTargetResult(SurfaceTargetStatus::UnsupportedSurface, nullptr);
        }
        impl->window_reports.attach.rearm(); // the surface and swapchain exist: this episode is over
        // A target accepted after initialize() still means this session presents.
        impl->presentation_wanted = true;
        impl->caps.presentation   = true;
    }
    // Before initialize(): the target only remembers the handle; the surface and swapchain are created when the
    // instance and the device exist (see initialize).
    WindowTarget* raw = target.get();
    impl->surfaces.push_back(std::move(target));
    // A TARGET IS BEING HANDED OUT: every creation episode is over, so the next refusal is a new one (see
    // WindowReports).
    impl->window_reports.rearmCreation();
    return SurfaceTargetResult(SurfaceTargetStatus::Ok, raw);
}

Capabilities Device::capabilities() const noexcept
{
    return impl->caps;
}

PresentOutcome Device::executeFrame(const FrameDescription& frame, PresentTarget* present_to)
{
    // THE FRAME IS THE DRIVER'S (see FrameDriver): this verb exists because a device is also a RenderFrameExecutor
    // (RenderBackend is the aggregate), so it answers the driver `executor()` hands out.
    return impl->session->executeFrame(frame, present_to);
}

bool Device::releaseContent(const vn::graphics::Material& material)
{
    (void)material;
    // MATERIALS KEEP NO PER-MATERIAL GPU STATE: their values are packed into each draw's uniform buffer. The
    // object is content, so a live device accepts the release; a shut-down device has nothing to answer for.
    return initialized();
}

bool Device::releaseContent(const vn::graphics::MaterialInstance& instance)
{
    (void)instance;
    return initialized();
}

bool Device::releaseContent(vn::rptr<const vn::Object> content)
{
    // NO BODY GATE (R6, S6c-2b): a release does not wait for the frames in flight. What makes it safe is the cache
    // lock (a frame head resolves under it, so the tables are never read mid-erase) plus the park (a frame that
    // already resolved these objects keeps them alive until the watermark). It waits at most for ONE cache
    // operation, never for a whole frame.
    if (content == nullptr || !initialized()) {
        return false;
    }

    // ONE TYPE DISPATCH: the SDK names the entry with Object because the four content types have no common narrower
    // base (see graphics-content-lifecycle.md). No two of them are related, and a Texture2D / CubeMap answers through
    // Texture.
    if (const auto* geometry = vn::obj_cast<const vn::graphics::Geometry>(content)) {
        // THE CACHED VALUE, NEVER A BUILD (`F5`): the entry a release can name is the one this object already left, and
        // `description()` would BUILD the shape the object moved on to - an allocation, a value nobody asked to keep, and
        // a cache slot replaced under the reader's feet. A revision nobody has described has nothing resident, so null is
        // the truthful answer here; a SUPERSEDED revision stays until the value that keys it ends, which is the frame-end
        // sweep's (see sweepUnheldGeometries).
        const vn::sptr<const vn::graphics::GeometryDescription> description = geometry->cachedDescription();
        const std::size_t                                       dropped     = description != nullptr ? impl->caches.releaseGeometry(description) : 0U;
        if (dropped > 0U) {
            ++impl->released_nodes;
        }
        return true;
    }
    if (const auto* program = vn::obj_cast<const vn::graphics::ShaderProgram>(content)) {
        // THE SAME READ (`F5`): the compiled halves of the revision nobody can name any more end at the frame end that
        // finds the text ended, not here.
        const vn::sptr<const vn::graphics::ShaderProgramDescription> description = program->cachedDescription();
        const std::size_t                                            dropped     = description != nullptr ? impl->caches.releaseProgram(description) : 0U;
        if (dropped > 0U) {
            ++impl->released_nodes;
        }
        return true;
    }
    if (const auto* texture = vn::obj_cast<const vn::graphics::Texture>(content)) {
        if (impl->caches.releaseTexture(*texture) > 0U) {
            ++impl->released_nodes;
        }
        return true;
    }
    return false;
}

bool Device::releaseContent(const vn::Buffer<float>& buffer)
{
    // NO BODY GATE (R6, S6c-2b): a release does not wait for the frames in flight. What makes it safe is the cache
    // lock (a frame head resolves under it, so the tables are never read mid-erase) plus the park (a frame that
    // already resolved these objects keeps them alive until the watermark). It waits at most for ONE cache
    // operation, never for a whole frame.
    if (!initialized()) {
        return false;
    }
    // The element type is the caller's way of saying WHICH stream; the residency keys on the buffer's ADDRESS (see
    // ContentDraw::releaseStreams), so the two overloads share one rule and one body would.
    const std::size_t dropped = impl->caches.releaseStreams(&buffer);
    if (dropped > 0U) {
        ++impl->released_nodes;
    }
    return true;
}

bool Device::releaseContent(const vn::Buffer<std::uint32_t>& buffer)
{
    // NO BODY GATE (R6, S6c-2b): a release does not wait for the frames in flight. What makes it safe is the cache
    // lock (a frame head resolves under it, so the tables are never read mid-erase) plus the park (a frame that
    // already resolved these objects keeps them alive until the watermark). It waits at most for ONE cache
    // operation, never for a whole frame.
    if (!initialized()) {
        return false;
    }
    const std::size_t dropped = impl->caches.releaseStreams(&buffer);
    if (dropped > 0U) {
        ++impl->released_nodes;
    }
    return true;
}

vn::graphics::PrepareReport Device::prepareFrame(const FrameDescription& frame, PresentTarget* present_to)
{
    // The same forward the frame takes: a warm-up submits a transfer batch of its own, so it is a driver verb too.
    return impl->session->prepareFrame(frame, present_to);
}

VN_BACKEND_VK_NS_END
