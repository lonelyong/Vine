#include <vine/backend_vk/internal/DeviceCore.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <volk.h>

#include <vine/backend_vk/internal/ContentCaches.hpp>
#include <vine/backend_vk/internal/DeviceChoice.hpp>
#include <vine/backend_vk/internal/FrameDriver.hpp>
#include <vine/backend_vk/internal/FrameGate.hpp>
#include <vine/backend_vk/internal/PipelineCacheFile.hpp>
#include <vine/backend_vk/internal/RetirementQueue.hpp>
#include <vine/backend_vk/internal/SampleCounts.hpp>
#include <vine/backend_vk/internal/SubmissionTimeline.hpp>
#include <vine/backend_vk/internal/TargetObjects.hpp>
#include <vine/backend_vk/internal/TargetTable.hpp>
#include <vine/backend_vk/internal/WindowSystem.hpp>
#include <vine/graphics/Capabilities.hpp>
#include <vine/graphics/RenderDiagnostic.hpp>
#include <vine/graphics/ReportOnce.hpp>

VN_BACKEND_VK_NS_BEGIN

using vn::graphics::Capabilities;
using vn::graphics::DiagnosticCategory;
using vn::graphics::DiagnosticSeverity;

namespace
{

/// @brief The layer this backend asks for whenever the loader has it (see DeviceCore::SessionOpen::probeLoader).
constexpr const char* kValidationLayerName = "VK_LAYER_KHRONOS_validation";

/**
 * @brief How strongly a physical device is preferred, higher being better (see the device choice in choosePhysicalDevice).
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
 * @brief The debug-utils callback: forwards every layer message to the device core that installed it.
 *
 * @param severity   The layer's severity flags.
 * @param types      The layer's message-type flags (unused: every message goes through the one `vk.driver.message` code).
 * @param data       The message.
 * @param user_data  The `DeviceCore*` the messenger was created with.
 * @return `VK_FALSE`, as the validation layer requires.
 */
VKAPI_ATTR VkBool32 VKAPI_CALL debugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT      severity,
                                             VkDebugUtilsMessageTypeFlagsEXT             types,
                                             const VkDebugUtilsMessengerCallbackDataEXT* data,
                                             void*                                       user_data)
{
    (void)types;
    auto* core = static_cast<DeviceCore*>(user_data);
    if (core != nullptr) {
        core->reportDriverMessage(static_cast<int>(severity), data != nullptr ? data->pMessage : nullptr);
    }
    return VK_FALSE;
}

/**
 * @brief One physical device candidate as the floor filter and the ranker see it.
 */
struct Candidate {
    VkPhysicalDevice device{ VK_NULL_HANDLE };
    std::uint32_t    queue_family{ 0 };
    std::uint32_t    timestamp_valid_bits{ 0 }; ///< The serving family's answer (`queueWritesTimestamps`).
    int              rank{ -1 };
    FloorRefusal     refusal{ FloorRefusal::None };
    bool             has_swapchain{ false };
    bool             has_creation_feedback{ false };
    bool             has_mirror_clamp_to_edge{ false };
};

/// @brief What probing one candidate answered: the candidate and the device properties it was read from.
struct CandidateProbe {
    Candidate                 candidate;
    VkPhysicalDeviceProperties properties{};
};

/**
 * @brief Reads ONE candidate's queue family, features, extensions and properties, and classifies it against the floor.
 *
 * @details
 * - A candidate with no graphics (and, with a surface, presenting) queue family answers nothing: it is not in the
 *   device list this session can use, so the caller never counts it.
 * - THE FILTER IS PER CANDIDATE (`DeviceChoice::candidateRefusal`), and the rank is only filled for the survivors the
 *   caller compares: the caller decides whether a refused candidate is the one whose floor it reports when no device
 *   survives.
 *
 * @param candidate            The physical device to probe.
 * @param presentation_surface The surface a window session presents to, or `VK_NULL_HANDLE` for an off-screen one.
 * @return The candidate and its properties, or nullopt when it has no serving queue family.
 */
[[nodiscard]] std::optional<CandidateProbe> probeCandidate(const VkPhysicalDevice candidate, const VkSurfaceKHR presentation_surface)
{
    std::uint32_t family_count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(candidate, &family_count, nullptr);
    if (family_count == 0U) {
        return std::nullopt;
    }
    std::vector<VkQueueFamilyProperties> families(family_count);
    vkGetPhysicalDeviceQueueFamilyProperties(candidate, &family_count, families.data());
    // THE FIRST FAMILY THAT DRAWS (and presents, when a window is named). THE BIT THAT QUALIFIES IT ALSO SETTLES ITS
    // TWO COPY ANSWERS (`G4`): a family that carries GRAPHICS_BIT must report (1,1,1)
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
        return std::nullopt;
    }

    // WHAT THE CANDIDATE OFFERS, in the terms the floor is stated in (see DeviceChoice.hpp). Every query is per
    // DEVICE and happens before anything is created, so a rejected candidate costs three driver calls and no state.
    CandidateProbe       probe;
    Candidate&           facts = probe.candidate;
    VkPhysicalDeviceProperties candidate_properties{};
    vkGetPhysicalDeviceProperties(candidate, &candidate_properties);
    probe.properties           = candidate_properties;
    facts.device               = candidate;
    facts.queue_family         = serving_family;
    facts.timestamp_valid_bits = families[serving_family].timestampValidBits;
    facts.rank                 = deviceTypeRank(candidate_properties.deviceType);

    VkPhysicalDeviceVulkan13Features candidate_vk13{};
    candidate_vk13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    VkPhysicalDeviceVulkan12Features candidate_vk12{};
    candidate_vk12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    VkPhysicalDeviceExtendedDynamicState3FeaturesEXT candidate_dynamic_state3{};
    candidate_dynamic_state3.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT;
    VkPhysicalDeviceFeatures2 candidate_features{};
    candidate_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    candidate_features.pNext = &candidate_vk13;
    candidate_vk13.pNext     = &candidate_vk12;
    candidate_vk12.pNext     = &candidate_dynamic_state3;
    vkGetPhysicalDeviceFeatures2(candidate, &candidate_features);
    facts.has_mirror_clamp_to_edge = candidate_vk12.samplerMirrorClampToEdge == VK_TRUE;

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
    facts.refusal               = candidateRefusal(offer);
    return probe;
}

/**
 * @brief Reports the floor refusal of the highest-ranked device when NO candidate could serve the session.
 *
 * @param owner   The device whose diagnostic route receives the sentence.
 * @param refusal The floor that stopped the best device the machine lists.
 */
void reportFloorRefusal(DeviceCore& owner, const FloorRefusal refusal)
{
    switch (refusal) {
    case FloorRefusal::ApiVersion:
        owner.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                      DiagnosticCategory::InitFailed,
                                      u8"vk.init.api_version_low",
                                      u8"vk: this backend needs a Vulkan 1.3 device (dynamic rendering and "
                                      u8"synchronisation 2 are core there), and this device is older"));
        break;
    case FloorRefusal::CoreFeatures:
        owner.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                      DiagnosticCategory::InitFailed,
                                      u8"vk.init.device_features_missing",
                                      u8"vk: this backend needs the Vulkan 1.3 synchronization2 and dynamicRendering "
                                      u8"features, and this device does not offer them"));
        break;
    case FloorRefusal::DynamicState3:
        owner.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                      DiagnosticCategory::InitFailed,
                                      u8"vk.init.dynamic_state_missing",
                                      u8"vk: this backend needs VK_EXT_extended_dynamic_state3 with polygon mode and "
                                      u8"colour blend (cull / depth / polygon / blend are dynamic state), and this device "
                                      u8"does not offer them"));
        break;
    case FloorRefusal::None: break;
    }
}

/**
 * @brief One session's bring-up: the transient facts and the ordered steps of `.ai/design/vk-backend.md` §2.2.
 *
 * @details
 * - NOTHING HERE OUTLIVES `open()` except what it writes into `DeviceCore`: the properties, the features, the chosen
 *   candidate's two extension flags and the cache blob are facts one bring-up asked, so they are values here and not
 *   `DeviceCore` fields (`G1` / `G14`).
 * - EACH STEP OWNS ITS OWN REFUSAL: it reports the diagnostic and answers false; the caller's `close()` (`DeviceCore`
 *   via `Device::initialize()`'s one failure exit) releases whatever the earlier steps built.
 */
} // namespace

class DeviceCore::SessionOpen
{
  public:
    explicit SessionOpen(DeviceCore& core) noexcept
      : core_(core)
    {
    }

    /**
     * @brief Runs the ordered steps and returns false at the first step answering false.
     *
     * @return true when the session is up; false at the first refusal.
     */
    [[nodiscard]] bool run()
    {
        if (!probeLoader()) {
            return false;
        }
        if (!openPresentation()) {
            return false;
        }
        if (!createInstance()) {
            return false;
        }
        if (!createSurfaces()) {
            return false;
        }
        installDebugSupport();
        if (!consumeInitializeDoor()) {
            return false;
        }
        if (!choosePhysicalDevice()) {
            return false;
        }
        if (!createDevice()) {
            return false;
        }
        if (!createSessionDriver()) {
            return false;
        }
        if (!openMemoryPool()) {
            return false;
        }
        if (!attachWindows()) {
            return false;
        }
        probeCapabilities();
        loadPipelineCache();
        if (!openContentCaches()) {
            return false;
        }
        if (!createDriverScratch()) {
            return false;
        }
        armRetirement();
        openTargetTable();
        finishBooks();
        return true;
    }

  private:
    [[nodiscard]] bool probeLoader();
    [[nodiscard]] bool openPresentation();
    [[nodiscard]] bool createInstance();
    [[nodiscard]] bool createSurfaces();
    void               installDebugSupport();
    [[nodiscard]] bool consumeInitializeDoor();
    [[nodiscard]] bool choosePhysicalDevice();
    [[nodiscard]] bool createDevice();
    [[nodiscard]] bool createSessionDriver();
    [[nodiscard]] bool openMemoryPool();
    [[nodiscard]] bool attachWindows();
    void               probeCapabilities();
    void               loadPipelineCache();
    [[nodiscard]] bool openContentCaches();
    [[nodiscard]] bool createDriverScratch();
    void               armRetirement();
    void               openTargetTable();
    void               finishBooks();

  private:
    DeviceCore& core_;

    /// What the loader reported before the instance existed (see probeLoader / createInstance).
    bool                     has_validation_{ false };
    bool                     has_debug_utils_{ false };
    bool                     has_surface_extension_{ false };
    bool                     want_debug_{ false };
    std::vector<const char*> served_platform_extensions_{};

    /// The chosen candidate's facts a later step still needs (see choosePhysicalDevice / createDevice).
    bool has_swapchain_{ false };
    bool has_creation_feedback_{ false };
    bool has_mirror_clamp_to_edge_{ false };

    /// The chosen device's properties and the features the session asks for (see choosePhysicalDevice).
    VkPhysicalDeviceProperties properties_{};
    VkPhysicalDeviceFeatures   wanted_features_{};

    /// What the persisted pipeline cache file became, handed to `caches.create` (see loadPipelineCache).
    std::vector<std::byte> initial_pipeline_cache_{};
};

bool DeviceCore::SessionOpen::probeLoader()
{
    if (volkInitialize() != VK_SUCCESS) {
        core_.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                      DiagnosticCategory::InitFailed,
                                      u8"vk.init.loader_missing",
                                      u8"vk: no Vulkan loader (libvulkan / vulkan-1 could not be opened)"));
        return false;
    }

    // WHAT THE MACHINE HAS. Layers and instance extensions are asked BEFORE the instance exists, and the answers
    // decide what is asked for - the validation layer is a preference, not a requirement, so a machine without it
    // still comes up (running unvalidated beats not running: a missing layer is a warning, not a failure).
    std::uint32_t layer_count = 0;
    if (vkEnumerateInstanceLayerProperties(&layer_count, nullptr) == VK_SUCCESS && layer_count > 0U) {
        std::vector<VkLayerProperties> layers(layer_count);
        if (vkEnumerateInstanceLayerProperties(&layer_count, layers.data()) == VK_SUCCESS) {
            for (const VkLayerProperties& layer : layers) {
                if (std::strcmp(layer.layerName, kValidationLayerName) == 0) {
                    has_validation_ = true;
                    break;
                }
            }
        }
    }
    std::uint32_t extension_count = 0;
    // THE WINDOW API THIS BUILD SERVES needs its instance extensions: on X11 both are named (xcb for a Qt host, Xlib
    // for the window `windowing::createWindow()` creates). EVERY ONE THE LOADER OFFERS IS ENABLED, and an API whose
    // extension the loader does not offer is absent from the instance: a handle that needs it is refused by
    // `createSurface` with that API's own sentence. Requiring the whole pair here would refuse a window the other half
    // can serve (one rule at the session, the precise answer at the handle).
    const std::span<const char* const> platform_extensions = WindowSystem::instanceExtensions();
    if (vkEnumerateInstanceExtensionProperties(nullptr, &extension_count, nullptr) == VK_SUCCESS && extension_count > 0U) {
        std::vector<VkExtensionProperties> extensions(extension_count);
        if (vkEnumerateInstanceExtensionProperties(nullptr, &extension_count, extensions.data()) == VK_SUCCESS) {
            for (const VkExtensionProperties& extension : extensions) {
                if (std::strcmp(extension.extensionName, VK_EXT_DEBUG_UTILS_EXTENSION_NAME) == 0) {
                    has_debug_utils_ = true;
                }
                if (std::strcmp(extension.extensionName, VK_KHR_SURFACE_EXTENSION_NAME) == 0) {
                    has_surface_extension_ = true;
                }
                for (const char* platform_extension : platform_extensions) {
                    if (std::strcmp(extension.extensionName, platform_extension) == 0) {
                        served_platform_extensions_.push_back(platform_extension);
                    }
                }
            }
        }
    }
    return true;
}

bool DeviceCore::SessionOpen::openPresentation()
{
    // AT LEAST ONE SURFACE API HAS TO EXIST: with none, no window can present and the session runs off-screen. A
    // missing half is not fatal - the handle that needs it is refused where it is named (see `createSurface`).
    const bool has_platform_extensions = !served_platform_extensions_.empty();

    // THE WINDOW HALF: its early refusals, the Probe own window and the creation-input Handle target live in
    // DeviceWindows::prepare (see DeviceWindows). A Probe session that cannot present fails here; a Handle session
    // was warned there and runs its off-screen frames.
    return core_.windows.prepare(core_.desc.native_handle, has_surface_extension_ && has_platform_extensions);
}

bool DeviceCore::SessionOpen::createInstance()
{
    const bool want_validation = has_validation_;
    const bool want_debug      = want_validation && has_debug_utils_;
    want_debug_                = want_debug;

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
    if (core_.windows.surfacesEnabled()) {
        extension_names.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
        extension_names.insert(extension_names.end(), served_platform_extensions_.begin(), served_platform_extensions_.end());
    }

    VkInstanceCreateInfo instance_info{};
    instance_info.sType                   = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    instance_info.pApplicationInfo        = &application;
    instance_info.enabledLayerCount       = layer_name_count;
    instance_info.ppEnabledLayerNames     = layer_name_count > 0U ? layer_names : nullptr;
    instance_info.enabledExtensionCount   = static_cast<std::uint32_t>(extension_names.size());
    instance_info.ppEnabledExtensionNames = extension_names.empty() ? nullptr : extension_names.data();

    if (vkCreateInstance(&instance_info, nullptr, &core_.instance) != VK_SUCCESS) {
        core_.report(
            deviceDiagnostic(DiagnosticSeverity::Error, DiagnosticCategory::InitFailed, u8"vk.init.instance_failed", u8"vk: vkCreateInstance failed"));
        return false;
    }
    // Instance-level commands exist only after this (volk resolves them per instance).
    volkLoadInstance(core_.instance);
    core_.validation = want_validation;
    return true;
}

bool DeviceCore::SessionOpen::createSurfaces()
{
    // THE SURFACES, while the instance is the newest object: a Vulkan surface is created on the instance and is what
    // the physical device is judged against, which is why it exists before the device is picked.
    return core_.windows.createSurfaces(core_.instance);
}

void DeviceCore::SessionOpen::installDebugSupport()
{
    if (!want_debug_) {
        return;
    }
    VkDebugUtilsMessengerCreateInfoEXT messenger_info{};
    messenger_info.sType           = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
    messenger_info.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    messenger_info.messageType =
        VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    messenger_info.pfnUserCallback = &debugCallback;
    messenger_info.pUserData       = &core_;
    if (vkCreateDebugUtilsMessengerEXT(core_.instance, &messenger_info, nullptr, &core_.messenger) != VK_SUCCESS) {
        // Not fatal: the layers still report to the loader's own output.
        core_.messenger = VK_NULL_HANDLE;
    }
    // THE LABEL ENTRY POINTS, resolved once when the extension is enabled (see Device::debugMarkers): the frame path
    // names every pass to whatever capture tool is attached, and a session without the extension names nothing rather
    // than guessing a function pointer.
    core_.debug_label_begin = reinterpret_cast<PFN_vkCmdBeginDebugUtilsLabelEXT>(vkGetInstanceProcAddr(core_.instance, "vkCmdBeginDebugUtilsLabelEXT"));
    core_.debug_label_end   = reinterpret_cast<PFN_vkCmdEndDebugUtilsLabelEXT>(vkGetInstanceProcAddr(core_.instance, "vkCmdEndDebugUtilsLabelEXT"));
    core_.debug_object_name = reinterpret_cast<PFN_vkSetDebugUtilsObjectNameEXT>(vkGetInstanceProcAddr(core_.instance, "vkSetDebugUtilsObjectNameEXT"));
}

bool DeviceCore::SessionOpen::consumeInitializeDoor()
{
    // A TEST DOOR (see Device::refuseNextInitializeAfterInstance): the bring-up failure a healthy machine cannot
    // produce - after the instance and the surfaces created on it exist, before any device does - so the no-device
    // teardown order `shutdown()` owes is reachable from a test. Consumed by one call, like refuseNextSubmit().
    if (core_.refuse_initialize_after_instance) {
        core_.refuse_initialize_after_instance = false;
        return false;
    }
    return true;
}

bool DeviceCore::SessionOpen::choosePhysicalDevice()
{
    // THE DEVICE: the BEST one that can serve this session (a graphics queue, plus present support when a surface is
    // named) - see deviceTypeRank for why "first" is not the answer. A surface exists only when the session presents
    // (see `presentationSurface()` below), so an off-screen session asks for no present support.
    std::uint32_t physical_count = 0;
    if (vkEnumeratePhysicalDevices(core_.instance, &physical_count, nullptr) != VK_SUCCESS || physical_count == 0U) {
        core_.report(deviceDiagnostic(DiagnosticSeverity::Error, DiagnosticCategory::InitFailed, u8"vk.init.no_device", u8"vk: no Vulkan physical device"));
        return false;
    }
    std::vector<VkPhysicalDevice> physical_devices(physical_count);
    if (vkEnumeratePhysicalDevices(core_.instance, &physical_count, physical_devices.data()) != VK_SUCCESS) {
        core_.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                      DiagnosticCategory::InitFailed,
                                      u8"vk.init.no_device",
                                      u8"vk: vkEnumeratePhysicalDevices failed on its second call"));
        return false;
    }

    const VkSurfaceKHR presentation_surface = core_.windows.presentationSurface();

    // A CANDIDATE IS CHOSEN IN TWO STEPS, IN THIS ORDER: FILTER, THEN RATE. A device that cannot serve
    // this session's floor is dropped, and the SURVIVORS alone are ranked by type - so the answer is "the fastest device
    // that can run this backend", not "the fastest device this machine has". Ranking first made the second question
    // unaskable: a two-GPU machine whose top-ranked device was one driver revision behind lost the session while a
    // capable device sat in the list, and the refusal described the backend's choice instead of the machine. The peers
    // answer it the same way (`vk-bootstrap`'s `PhysicalDeviceSelector`, Diligent's adapter enumeration): see
    // DeviceChoice.hpp, which owns the predicate and is testable with fabricated offers.
    std::uint32_t             queue_candidates = 0U; ///< Devices a graphics (and, with a surface, presenting) queue family was found on.
    Candidate                 chosen{};              ///< The best SURVIVOR (null until one is found).
    VkPhysicalDeviceProperties chosen_properties{};  ///< The properties the probe read for @ref chosen.
    /// The highest-ranked device the floor turned away. It is assigned TOGETHER with `refused_rank`, which is why the
    /// one branch that reads it (`chosen` empty) always finds a real refusal in it.
    Candidate best_refused{};
    int       best_rank    = -1;
    int       refused_rank = -1;
    for (const VkPhysicalDevice candidate : physical_devices) {
        const std::optional<CandidateProbe> probe = probeCandidate(candidate, presentation_surface);
        if (!probe.has_value()) {
            continue;
        }
        ++queue_candidates;
        const Candidate& facts = probe->candidate;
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
            best_rank         = facts.rank;
            chosen            = facts;
            chosen_properties = probe->properties;
        }
    }
    if (queue_candidates == 0U) {
        core_.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                      DiagnosticCategory::InitFailed,
                                      u8"vk.init.no_queue",
                                      u8"vk: no physical device has a graphics queue family"));
        return false;
    }
    if (chosen.device == VK_NULL_HANDLE) {
        // NO CANDIDATE SERVES: the diagnostic names the floor the BEST device missed - a fact about the machine - and
        // not "this device is older" about a device the backend picked. A machine with a capable second GPU never
        // reaches this branch any more; it is chosen.
        reportFloorRefusal(core_, best_refused.refusal);
        return false;
    }
    core_.physical             = chosen.device;
    core_.queue_family         = chosen.queue_family;
    core_.timestamp_valid_bits = chosen.timestamp_valid_bits; // the family's answer, carried with the family

    // THE CHOSEN DEVICE'S PROPERTIES, ONCE: the pipeline cache's key and the capabilities all describe the SAME device,
    // so they read one value (see PipelineCacheKey). The probe already read this exact struct for @ref chosen.
    properties_ = chosen_properties;

    // THE FEATURES THIS BACKEND ASKS FOR ARE THE ONES THE SDK CAN EXPRESS (see RenderState and PassRenderState): a
    // WIREFRAME view (`fillModeNonSolid`), a POINT SIZE (`largePoints`), a THICK LINE (`wideLines`), ANISOTROPIC
    // filtering (`samplerAnisotropy`) and MRT with per-attachment blends (`independentBlend`). Every one of those is a
    // switch a host may throw, and a switch that fails at pipeline creation is a feature this backend does not have -
    // so what the device offers is asked for, and what was asked for is what the capabilities below report.
    VkPhysicalDeviceFeatures available_features{};
    vkGetPhysicalDeviceFeatures(core_.physical, &available_features);
    wanted_features_.fillModeNonSolid  = available_features.fillModeNonSolid;
    wanted_features_.largePoints       = available_features.largePoints;
    wanted_features_.wideLines         = available_features.wideLines;
    wanted_features_.samplerAnisotropy = available_features.samplerAnisotropy;
    wanted_features_.independentBlend  = available_features.independentBlend;

    has_swapchain_              = chosen.has_swapchain;
    has_creation_feedback_      = chosen.has_creation_feedback;
    has_mirror_clamp_to_edge_   = chosen.has_mirror_clamp_to_edge;
    return true;
}

bool DeviceCore::SessionOpen::createDevice()
{
    constexpr float         kQueuePriority = 1.0F;
    VkDeviceQueueCreateInfo queue_info{};
    queue_info.sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queue_info.queueFamilyIndex = core_.queue_family;
    queue_info.queueCount       = 1U;
    queue_info.pQueuePriorities = &kQueuePriority;

    VkDeviceCreateInfo device_info{};
    device_info.sType                = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    device_info.queueCreateInfoCount = 1U;
    device_info.pQueueCreateInfos    = &queue_info;
    device_info.pEnabledFeatures     = &wanted_features_;

    // THE EXTENSIONS THE CHOSEN DEVICE IS ASKED FOR, from what the filter proved about it (see the candidate scan):
    //  - VK_KHR_swapchain, only when a window is to be served. A device that does not offer it cannot keep a Probe
    //    device's promise (its window would never show a picture), so a Probe session fails here; a Handle session is a
    //    warning and runs its off-screen frames.
    //  - VK_EXT_extended_dynamic_state3, which IS the raster floor's extension (`T54`).
    // Creation feedback needs no extension: it is core 1.3, and the floor is 1.3 - `core_.creation_feedback` carries
    // what the session can rely on, and a 1.3 device always can.
    std::vector<const char*> device_extension_names;
    core_.windows.setSwapchainEnabled(false);
    if (core_.windows.surfacesEnabled()) {
        if (has_swapchain_) {
            device_extension_names.push_back("VK_KHR_swapchain");
            core_.windows.setSwapchainEnabled(true);
        }
        else {
            const bool probe = core_.windows.ownsWindow();
            core_.report(
                deviceDiagnostic(core_.windows.presenting() ? (probe ? DiagnosticSeverity::Error : DiagnosticSeverity::Warning)
                                                            : DiagnosticSeverity::Warning,
                                 core_.windows.presenting() ? (probe ? DiagnosticCategory::InitFailed : DiagnosticCategory::UnsupportedRequest)
                                                            : DiagnosticCategory::UnsupportedRequest,
                                 u8"vk.window.present_unsupported",
                                 probe ? vn::String(u8"vk: the device does not offer VK_KHR_swapchain, so the window the Probe device promised cannot present")
                                       : vn::String(u8"vk: the device does not offer VK_KHR_swapchain; this device presents nothing")));
            if (probe && core_.windows.presenting()) {
                return false;
            }
            core_.windows.stopPresenting();
        }
    }
    core_.creation_feedback = has_creation_feedback_;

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
    // SAMPLER MIRROR CLAMP TO EDGE is optional in 1.2: the feature is enabled only when the chosen device offers it,
    // and `ContentImages::samplerFor` refuses a sampler that asks for it otherwise (VUID-VkSamplerCreateInfo-addressModeU-01079).
    VkPhysicalDeviceVulkan12Features vk12_enable{};
    vk12_enable.sType                    = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    vk12_enable.samplerMirrorClampToEdge = has_mirror_clamp_to_edge_ ? VK_TRUE : VK_FALSE;
    vk13_enable.pNext                    = &vk12_enable;
    vk12_enable.pNext                    = &dynamic_state3_enable;
    device_info.pNext                    = &vk13_enable;
    if (!device_extension_names.empty()) {
        device_info.enabledExtensionCount   = static_cast<std::uint32_t>(device_extension_names.size());
        device_info.ppEnabledExtensionNames = device_extension_names.data();
    }

    if (vkCreateDevice(core_.physical, &device_info, nullptr, &core_.device) != VK_SUCCESS) {
        core_.report(deviceDiagnostic(DiagnosticSeverity::Error, DiagnosticCategory::InitFailed, u8"vk.init.device_failed", u8"vk: vkCreateDevice failed"));
        return false;
    }
    volkLoadDevice(core_.device);
    volkLoadDeviceTable(&core_.device_table, core_.device);
    core_.device_table.vkGetDeviceQueue(core_.device, core_.queue_family, 0U, &core_.queue);
    return true;
}

bool DeviceCore::SessionOpen::createSessionDriver()
{
    // THE FRAME DRIVER: a session owns the command machinery a frame needs, and this device drives its frames through
    // it (see FrameDriver). Its submission timeline is reset here too, which is what arms the park queue.
    core_.timeline = SubmissionTimeline{};
    switch (core_.session->create()) {
    case FrameDriver::CreateRefusal::Ok: break;
    case FrameDriver::CreateRefusal::CommandPool:
        core_.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                      DiagnosticCategory::InitFailed,
                                      u8"vk.init.command_machinery_failed",
                                      u8"vk: vkCreateCommandPool failed"));
        return false;
    case FrameDriver::CreateRefusal::Fence:
        core_.report(
            deviceDiagnostic(DiagnosticSeverity::Error, DiagnosticCategory::InitFailed, u8"vk.init.command_machinery_failed", u8"vk: vkCreateFence failed"));
        return false;
    case FrameDriver::CreateRefusal::CommandBuffer:
        core_.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                      DiagnosticCategory::InitFailed,
                                      u8"vk.init.command_machinery_failed",
                                      u8"vk: vkAllocateCommandBuffers failed"));
        return false;
    case FrameDriver::CreateRefusal::NoDevice: return false;
    }
    return true;
}

bool DeviceCore::SessionOpen::openMemoryPool()
{
    vkGetPhysicalDeviceMemoryProperties(core_.physical, &core_.memory);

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
    vkGetPhysicalDeviceProperties2(core_.physical, &allocation_properties);

    // THE MEMORY POOL COMES FIRST OF EVERYTHING THAT OWNS MEMORY: every resource below - the window's depth image, the
    // attachments, the textures, the streams and the ring - asks it for a slice, and it is the one place that answers
    // which memory type serves a purpose (see MemoryAllocator). `bufferImageGranularity` is the device's rule about
    // which slices may share a page, so it is a device fact, read here and nowhere else.
    const VkPhysicalDeviceProperties& properties = properties_;
    if (!core_.allocator.open(core_.device_table,
                              core_.device,
                              core_.memory,
                              allocation_limits.maxMemoryAllocationSize,
                              buffer_limits.maxBufferSize,
                              properties.limits.bufferImageGranularity))
    {
        core_.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                      DiagnosticCategory::InitFailed,
                                      u8"vk.init.memory_pool_failed",
                                      u8"vk: the device's memory pool could not be opened"));
        return false;
    }

    // THE ONE PLACE AN ALLOCATION'S OUTCOME BECOMES AN ANSWER (see DeviceCore::noteMemoryRefusal): the pool reports
    // every allocation here, so no allocation site can drop the reason. That is the defect this wiring removes - five
    // of the six sites used to throw the reason away, so a lost device read as "out of memory" all the way to the host.
    core_.allocator.setFailureSink([core = &core_](const MemoryRefusalReport& report) { core->noteMemoryRefusal(report); });
    return true;
}

bool DeviceCore::SessionOpen::attachWindows()
{
    // THE TIMESLICE WHERE EACH TARGET IS BOUND: the device (and therefore its tables) exist, so each window's surface
    // can be created and checked against the queue (see DeviceWindows::attachSurfaces).
    return core_.windows.attachSurfaces(core_.windowDevice());
}

void DeviceCore::SessionOpen::probeCapabilities()
{
    const VkPhysicalDeviceProperties& properties = properties_;

    // CAPABILITIES ARE WHAT THIS BACKEND CAN SERVE, not what the device can do: off-screen colour targets and their
    // readback are always served, and the presentation bit answers from `DeviceWindows::presenting()` (merged in
    // `Device::capabilities()`).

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
        vkGetPhysicalDeviceProperties2(core_.physical, &properties2);
        core_.depth_resolve_supported = (depth_resolve.supportedDepthResolveModes & VK_RESOLVE_MODE_SAMPLE_ZERO_BIT) != 0U;
    }

    // THE DEVICE CLOCK (see FrameTiming): the frame's own pair to start; the per-pass boundaries are added by the first
    // frame that needs them, between frames (see ensureTimestampQueries). THE QUESTION IS THE CHOSEN FAMILY'S:
    // `timestampComputeAndGraphics` is a device-wide floor, and `queueWritesTimestamps` reads the family's own
    // `timestampValidBits` beside the period - one rule, the same one `GpuTimings` below advertises.
    core_.timestamp_period = properties.limits.timestampPeriod;
    if (queueWritesTimestamps(core_.timestamp_valid_bits, core_.timestamp_period)) {
        // A pool that came up engages the driver's timestamp clock (see FrameDriver::ensureTimestampQueries).
        (void)core_.session->ensureTimestampQueries(2U);
    }

    Capabilities caps{};
    caps.render_targets = true;
    caps.features.bits  = 0U;
    // THE FEATURE BITS ARE WHAT WAS ENABLED, not what the device might do: each one is set from the SAME value
    // `pEnabledFeatures` carried, so a switch a host sees advertised is a switch the driver will accept.
    // Anisotropy additionally requires a limit above 1: a bit saying "anisotropy is available" beside a factor of 1
    // would advertise a quality setting that cannot do anything.
    if (wanted_features_.fillModeNonSolid == VK_TRUE) {
        caps.features.bits |= vn::graphics::Features::bit(vn::graphics::Features::Feature::Wireframe);
    }
    if (wanted_features_.samplerAnisotropy == VK_TRUE && properties.limits.maxSamplerAnisotropy > 1.0F) {
        caps.features.bits |= vn::graphics::Features::bit(vn::graphics::Features::Feature::AnisotropicFiltering);
    }
    // GPU TIMINGS ANSWERS FOR THE QUEUE THIS BACKEND RUNS ON: the same `queueWritesTimestamps` the frame timing
    // above engages, so the advertised feature and the report that carries the timings can never disagree.
    if (queueWritesTimestamps(core_.timestamp_valid_bits, core_.timestamp_period)) {
        caps.features.bits |= vn::graphics::Features::bit(vn::graphics::Features::Feature::GpuTimings);
    }
    // THE POOL ACCOUNTS FOR ITSELF (see Feature::MemoryUsage): every block it reserves and every slice it hands out is
    // this backend's own bookkeeping, so "how much memory does this device hold for me" is a measurement rather than
    // an estimate, and the numbers reach the host through `FrameReport::memory`.
    caps.features.bits |= vn::graphics::Features::bit(vn::graphics::Features::Feature::MemoryUsage);
    // ONE target has ONE sample count, and its colour and depth attachments must both support it, so the set this
    // device offers is the INTERSECTION of the two (a device whose depth tops out lower is the binding side). That
    // intersection is a `VkSampleCountFlags` BIT SET, while `Capabilities::limits.max_samples` states the largest COUNT a
    // target may ask for - the number a host hands to `RenderTarget::setSamples` - so the limit is read OUT of the
    // set rather than being the set. The same set is what `TargetTable::ensure` clamps a request against.
    core_.supported_sample_counts = static_cast<std::uint32_t>(properties.limits.framebufferColorSampleCounts & properties.limits.framebufferDepthSampleCounts);
    caps.limits.max_samples       = largestSampleCount(core_.supported_sample_counts);
    // THE LIMITS TRAVEL BESIDE THE BITS, and each is the device's own answer: "anisotropy exists" and "how much of
    // it" are different facts, and so are "wide lines are allowed" and "how wide".
    caps.limits.max_anisotropy = caps.features.supports(vn::graphics::Features::Feature::AnisotropicFiltering) ? properties.limits.maxSamplerAnisotropy : 1.0F;
    // THE BIAS HAS THE SAME SHAPE ONE FIELD OVER: `|mipLodBias|` above `maxSamplerLodBias` is a spec-invalid sampler
    // (`VUID-VkSamplerCreateInfo-mipLodBias-01069`), so the device answers the number, the host can bound a slider
    // with it, and the image cache clamps the request to it (see 2.27).
    caps.limits.max_sampler_lod_bias = properties.limits.maxSamplerLodBias;
    // THE RANGE IS ONLY USABLE WITH THE FEATURE THAT LEGALISES IT (`wideLines`): a device without it draws 1-pixel
    // lines whatever `lineWidthRange` says, so the limit is the same gate `max_anisotropy` states above - a limit
    // earns its number only when the switch beside it is on.
    caps.limits.max_line_width =
        (wanted_features_.wideLines == VK_TRUE && properties.limits.lineWidthRange[1] > 0.0F) ? properties.limits.lineWidthRange[1] : 1.0F;
    // THE DEVICE'S OWN COUNT: an off-full-screen pass here can reference as many colour attachments as the device
    // takes, and capping that below what the device offers would be an amputation nothing in this backend needs.
    caps.limits.max_color_attachments = properties.limits.maxColorAttachments;
    // ONE DEVICE SAMPLER PER DISTINCT `Sampler` is what the image cache creates, and the spec's note on
    // `maxSamplerAllocationCount` says exceeding the count is undefined behaviour - so the number is stated to the host
    // and the cache refuses the state that would be the (N+1)th instead of creating it (see 2.27).
    caps.limits.max_sampler_count     = properties.limits.maxSamplerAllocationCount;
    // THE EXTENT A TARGET MAY DECLARE IS THE SMALLEST OF FIVE ANSWERS: an attachment is an image
    // (`maxImageDimension2D`), the rendering instance covers an extent (`maxFramebufferWidth` / `maxFramebufferHeight`)
    // and a viewport (`maxViewportDimensions`), and one target must fit all of them - so the ceiling is their minimum,
    // read once here and refused by the table that builds the target, never handed to `vkCreateImage` as an extent
    // whose failure shape is the driver's. Vulkan guarantees 4096 for each, so a conformant device answers at least
    // that.
    caps.limits.max_target_extent     = std::min({ properties.limits.maxImageDimension2D,
                                                   properties.limits.maxFramebufferWidth,
                                                   properties.limits.maxFramebufferHeight,
                                                   properties.limits.maxViewportDimensions[0],
                                                   properties.limits.maxViewportDimensions[1] });

    // THE TEXTURE CEILING (see Capabilities::limits.max_texture_extent): a texture is the OTHER image this backend
    // creates, and it creates either a 2-D image or a cube - so the answer is the smaller of the two shapes'
    // dimensions, one number that has to hold for both.
    caps.limits.max_texture_extent = std::min(properties.limits.maxImageDimension2D, properties.limits.maxImageDimensionCube);
    // ONE PUBLICATION: until this store every reader sees the previous whole value, never the half-filled struct
    // assembled above (`Device::capabilities()` is askable from any thread, N6).
    core_.publishCapabilities(caps);
}

void DeviceCore::SessionOpen::loadPipelineCache()
{
    const VkPhysicalDeviceProperties& properties = properties_;

    // THE PIPELINE CACHE FILE (see PipelineCacheFile): a cache is valid for ONE device and driver identity, so the key
    // is read here and the file is refused unless it states the same one. A refused file is a slower start, never a
    // failed session - the next shutdown overwrites it with this session's.
    core_.cache_books = {};
    core_.cache_key   = PipelineCacheKey::of(properties);
    if (!core_.cache_directory.empty()) {
        PipelineCacheRefusal refusal = PipelineCacheRefusal::Missing;
        initial_pipeline_cache_      = PipelineCacheFile::read(core_.cache_directory, core_.cache_key, refusal);
        core_.cache_books.persisted  = true;
        core_.cache_books.discarded  = refusal != PipelineCacheRefusal::Ok && refusal != PipelineCacheRefusal::Missing;
    }
}

bool DeviceCore::SessionOpen::openContentCaches()
{
    const VkPhysicalDeviceProperties& properties = properties_;

    // THE CONTENT PATH: the layouts, the descriptor pool and the caches every draw uses. A device that cannot build
    // them is not a device that can draw, so it refuses to come up rather than answering frames with nothing.
    if (!core_.caches.create(core_.device_table,
                             core_.device,
                             core_.physical,
                             core_.allocator,
                             properties.limits.minUniformBufferOffsetAlignment,
                             initial_pipeline_cache_)) {
        core_.report(deviceDiagnostic(DiagnosticSeverity::Error,
                                      DiagnosticCategory::InitFailed,
                                      u8"vk.init.content_pool_failed",
                                      u8"vk: the content layout / descriptor pool could not be created"));
        return false;
    }
    // THE TWO RASTERISATION LIMITS THE RECORDERS HAVE TO KNOW: a line wider than the device's range is an invalid
    // command, and an anisotropy factor past the device's maximum is an invalid sampler - both are clamped to the
    // numbers the capabilities just reported, so a host asking for more gets the device's best answer instead of a
    // validation error.
    const Capabilities caps = core_.capabilities();
    core_.caches.setLineWidthLimit(caps.limits.max_line_width);
    core_.caches.setMaxAnisotropy(caps.limits.max_anisotropy);
    core_.caches.setMaxSamplerLodBias(caps.limits.max_sampler_lod_bias);
    core_.caches.setMaxSamplerCount(caps.limits.max_sampler_count);
    // AND THE TEXTURE CEILING: the image cache refuses a texture above it by name, before vkCreateImage could
    // receive a spec-invalid extent (see ContentImages::setMaxTextureExtent).
    core_.caches.setMaxTextureExtent(caps.limits.max_texture_extent);
    core_.caches.setCreationFeedback(core_.creation_feedback);
    core_.caches.setSamplerMirrorClampToEdge(has_mirror_clamp_to_edge_);
    core_.caches.setFillModeNonSolid(caps.features.supports(vn::graphics::Features::Feature::Wireframe));
    return true;
}

bool DeviceCore::SessionOpen::createDriverScratch()
{
    // EVERY DRIVER COMES UP WITH THE DEVICE, not only the device's own: a session borrowed before initialize()
    // (R1 - an engine attaches first) gets its command machinery and its frame scratch HERE, where the layouts
    // exist. A driver that cannot hold its constants is not a driver that can draw, so the device refuses to
    // come up rather than answer frames with nothing.
    const auto bring_up = [core = &core_](FrameDriver& driver) -> bool {
        if (driver.create() != FrameDriver::CreateRefusal::Ok) {
            core->report(deviceDiagnostic(DiagnosticSeverity::Error,
                                          DiagnosticCategory::InitFailed,
                                          u8"vk.init.command_machinery_failed",
                                          u8"vk: a frame driver's command pool / fence could not be created"));
            return false;
        }
        if (!driver.createScratch()) {
            core->report(deviceDiagnostic(DiagnosticSeverity::Error,
                                          DiagnosticCategory::InitFailed,
                                          u8"vk.init.content_pool_failed",
                                          u8"vk: a frame driver's uniform ring / descriptor pool could not be created"));
            return false;
        }
        return true;
    };
    if (!bring_up(*core_.session)) {
        return false;
    }
    for (std::unique_ptr<FrameDriver>& extra : core_.extra_sessions) {
        if (!bring_up(*extra)) {
            return false;
        }
    }
    return true;
}

void DeviceCore::SessionOpen::armRetirement()
{
    // THE PARK QUEUE'S WINDOW: a parked object must outlive the slot that could still name it, so the queue needs the
    // number of frames this device may have in flight. No driver has to exist for that - the watermark counts the
    // device's own submissions (see SubmissionTimeline).
    core_.retirement.setSlots(DeviceCore::kFramesInFlight);
    // THE PARK SEAM, not the queue itself: the caches ask the DEVICE "when may this go?", and the device answers with
    // its timeline and its queue (see DeviceCore::releaseLater). That is what lets two drivers share one timeline safely.
    core_.caches.setRetirement(
        [core = &core_](std::weak_ptr<const void> named, std::function<void()> destroy) { core->releaseLater(std::move(named), std::move(destroy)); });
}

void DeviceCore::SessionOpen::openTargetTable()
{
    // THE TARGET TABLE'S SESSION (see TargetTable::open): the same park seam the caches got, plus the device facts a
    // build compares against - the sample counts, whether a multisampled depth resolves, and WHICH COLOUR FORMATS this
    // device backs as targets. The format answer is asked ONCE here (`vkGetPhysicalDeviceFormatProperties` per value),
    // so a build's check is an AND against the mask rather than a driver call on the frame path. A release parks
    // THROUGH the table, so "the entry left the map" and "the images wait for the watermark" are one call and no
    // caller can do half of it.
    const Capabilities caps = core_.capabilities();
    core_.target_table.open(
        TargetTable::Device{ core_.device, &core_.device_table, &core_.allocator },
        TargetTable::Limits{ core_.supported_sample_counts,
                             core_.depth_resolve_supported,
                             buildableColorFormats(core_.physical),
                             caps.limits.max_color_attachments,
                             caps.limits.max_target_extent },
        [core = &core_](const vn::graphics::RenderDiagnostic& diagnostic) { core->report(diagnostic); },
        [core = &core_](std::shared_ptr<TargetObjects> doomed) {
            // THE RECORD IS THE SUBJECT OF THE RELEASE (see DeviceCore::releaseLater): a pass handle or a
            // record some frame is reading may still name it, so the parked act asks before it
            // destroys - a release removes the target from the table, it does not pull the images
            // out from under a frame that already resolved them.
            const std::weak_ptr<const void> named = doomed;
            core->releaseLater(named,
                               [table = core->device_table, device = core->device, allocator = &core->allocator, doomed = std::move(doomed)]() mutable {
                                   destroyTarget(table, device, *allocator, *doomed);
                               });
        });
}

void DeviceCore::SessionOpen::finishBooks()
{
    // WHAT THE RECORDER DID WITH THE FILE, recorded where it will outlive the session (see pipelineCacheReport): the
    // hand-over and any refusal happen ONCE, at creation, and `content.destroy()` is what would erase them.
    core_.cache_books.hits_measured   = core_.creation_feedback;
    core_.cache_books.preload_handed  = core_.caches.pipelineCachePreloadHanded();
    core_.cache_books.preload_refused = core_.caches.pipelineCachePreloadRefused();
    // ONLY A HANDED-OVER BLOB COUNTS AS LOADED: reading the file is not a hand-over, and a session that failed before
    // `vkCreatePipelineCache` received it must not report loaded bytes beside `preload_handed == false`.
    core_.cache_books.loaded_bytes    = core_.cache_books.preload_handed ? initial_pipeline_cache_.size() : 0U;
}

bool DeviceCore::open()
{
    return SessionOpen{ *this }.run();
}

void DeviceCore::close()
{
    // SHUTDOWN IS THE ONE HOST VERB THAT OWNS THE WHOLE DEVICE: every frame in flight must be over before anything is
    // destroyed, so it takes the gate exclusively (see DeviceCore::enterHostVerb). Called from inside a frame body it
    // does nothing: the device keeps what it has, which is the only safe answer.
    const FrameGate::Exclusive device_lock = enterHostVerb(u8"shutdown()");
    if (!device_lock) {
        return;
    }
    if (device != VK_NULL_HANDLE) {
        // A counted stop: every queue is idle before the objects it recorded against go.
        (void)device_table.vkDeviceWaitIdle(device);

        // WHAT THE RELEASES PARKED NOW GOES: the idle above IS the evidence every parked release was waiting for, so
        // the queue runs out of turn and the objects die while their device is still alive. A device that skipped this
        // would leak every object a release had parked - and the pool below would keep the blocks alive.
        releaseAllParked();

        // THE SESSION'S PIPELINE CACHE GOES TO THE HOST'S DIRECTORY FIRST: `vkGetPipelineCacheData` needs the cache
        // object, which `content.destroy()` below is about to destroy. A write that fails is a cold start next time,
        // never a failed shutdown (the file is an optimisation).
        cache_books.cache_hits = caches.pipelineCacheHits();
        if (!cache_directory.empty()) {
            const std::vector<std::byte> pipeline_cache = caches.pipelineCacheBytes();
            if (PipelineCacheFile::write(cache_directory, cache_key, pipeline_cache)) {
                cache_books.saved_bytes = pipeline_cache.size();
            }
        }

        // EVERY OTHER DRIVER GOES FIRST for the same reason the device's own scratch does: its pool holds cached
        // sets and its ring is a slice, while the layouts belong to the caches below.
        for (std::unique_ptr<FrameDriver>& extra : extra_sessions) {
            extra->destroy();
        }
        extra_sessions.clear();

        // THE FRAME SCRATCH GOES BEFORE THE CACHES: its pool holds the cached sets and its ring is a slice of the
        // allocator, while the layouts it allocated against belong to the caches - so the borrowed half goes first.
        session->destroyScratch();

        // Pipelines are keyed by the attachment-set COMPATIBILITY, so they hold no render-pass handle; destroying the content
        // caches first is still the order that keeps teardown simple (the queue is idle, nothing names them).
        caches.destroy();

        // THE TARGETS' RECORDS GO BEFORE THE POOL THEY SLICED: the queue was idle above, so nothing names
        // them. `drain()` takes the map AND the claims: "the targets are gone" and "nobody holds them" are one
        // fact, which is the reason they live in one table.
        for (const std::shared_ptr<TargetObjects>& images : target_table.drain()) {
            destroyTarget(device_table, device, allocator, *images);
        }
        target_table.close();

        // The window targets first: their destructors use the device table/instance this block is about to destroy.
        windows.releaseTargets();

        // THE DRIVER'S OBJECTS GO AFTER THE RESOURCES THEY RECORDED AGAINST and before the device they borrowed: the
        // queue was idle above, so nothing names them.
        // THE DRIVER STAYS (its objects go): a report read after `shutdown()` must answer "this device measured
        // nothing", not crash - the same reason the content recorder outlives its own `destroy()`.
        session->destroy();

        // THE POOL GOES AFTER THE RESOURCES IT SERVED, BEFORE THE DEVICE IT BORROWED: every slice above has been
        // released by now, so this unmaps and frees the blocks while the entry points still exist.
        allocator.close();

        device_table.vkDestroyDevice(device, nullptr);
        device       = VK_NULL_HANDLE;
        queue        = VK_NULL_HANDLE;
        device_table = VolkDeviceTable{};
        memory       = VkPhysicalDeviceMemoryProperties{};
    }
    // A SESSION THAT NEVER GOT A DEVICE STILL CREATED SURFACES ON THE INSTANCE: `initialize()` creates the device's
    // surfaces right after the instance (the physical device is judged against them), so a failure in the selection
    // or in `vkCreateDevice` leaves a live `VkSurfaceKHR` whose parent is about to go. A surface is a CHILD of the
    // instance it was created on (`VUID-vkDestroyInstance-instance-00629`), so the no-device path clears them HERE,
    // while the instance is valid - the device path above already did, before the device went, because their
    // destructors wait for its queue.
    windows.close();
    if (messenger != VK_NULL_HANDLE) {
        vkDestroyDebugUtilsMessengerEXT(instance, messenger, nullptr);
        messenger = VK_NULL_HANDLE;
    }
    if (instance != VK_NULL_HANDLE) {
        vkDestroyInstance(instance, nullptr);
        instance = VK_NULL_HANDLE;
    }
    // THE INSTANCE'S ENTRY POINTS DIE WITH THE INSTANCE they were resolved on: leaving them non-null would make
    // `debugMarkers()` answer true for a session that is gone, and a later initialize() that came up without
    // `VK_EXT_debug_utils` would hand the frame path a function pointer from the destroyed instance's dispatch.
    debug_label_begin = nullptr;
    debug_label_end   = nullptr;
    debug_object_name = nullptr;
    physical          = VK_NULL_HANDLE;
    queue_family      = 0U;
    validation        = false;
    publishCapabilities(Capabilities{});
    // THE NEXT SESSION STARTS WITH NOTHING REPORTED: these episodes are about one session's wiring and one session's
    // answers, so the rebuild a lost device needs must be able to tell its own story (see ReportOnce). The target
    // table's build-refusal episodes are re-armed by its own `open()`.
    prepare_target_report.rearm();
    depth_resolve_supported = false;
    device_lost             = false;
    device_lost_report.rearm();
    // The frame's books went with the driver (see FrameDriver::destroy): the next initialize() starts a device that
    // measured nothing yet.
}

VN_BACKEND_VK_NS_END
