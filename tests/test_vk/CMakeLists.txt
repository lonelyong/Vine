set(TEST_NAME test_vk)

# The plugin is a MODULE library and cannot be linked, so this target compiles its implementation sources directly.
# No VulkanSceneGraph is linked: this backend reaches Vulkan through volk (tp::volk carries the Vulkan headers).
add_executable(${TEST_NAME}
        BackendMechanismTest.cpp
        BackendTest.cpp
        BackgroundTest.cpp
        BarrierPlanTest.cpp
        BuiltinProgramTest.cpp
        ContentDrawTest.cpp
        ContentImagesTest.cpp
        ContentPlannerTest.cpp
        ContentProgramsTest.cpp
        ContentTargetTest.cpp
        ContentUploadBatchesTest.cpp
        ConcurrentFrameTest.cpp
        DeferredTest.cpp
        DeviceChoiceTest.cpp
        FrameRecordTest.cpp
        FrameScratchTest.cpp
        HandlesTest.cpp
        HostWindowReadTest.cpp
        MemoryTest.cpp
        MsaaTest.cpp
        MultiSessionTest.cpp
        OffscreenClearTest.cpp
        AttachmentOpsTest.cpp
        PassTimingTest.cpp
        PipelineCacheTest.cpp
        PrepareUploadTest.cpp
        ProbeTest.cpp
        ResidencyTest.cpp
        ResidencyClaimsTest.cpp
        ResidenceWireTest.cpp
        RingTest.cpp
        SessionShapeTest.cpp
        ShadowTest.cpp
        StandInTest.cpp
        StateMappingTest.cpp
        StreamKeyTest.cpp
        StreamSharingTest.cpp
        TargetClaimFrameTest.cpp
        TargetPolicyTest.cpp
        TargetTableTest.cpp
        VariantTest.cpp
        VertexInputTest.cpp
        WindowPresentTest.cpp
        WindowSurfaceTest.cpp

        # The SDK backend seam's device-free facts (the frame gate among them): ONE source compiled into every
        # binary that links the seam, not a copy per backend.
        ${CMAKE_CURRENT_SOURCE_DIR}/../BackendSeamTest.cpp

        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/BarrierPlan.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/ContentCaches.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/ContentDraw.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/ContentGeometry.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/ContentImages.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/ContentPlanner.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/ContentPrograms.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/ContentRefusal.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/Device.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/DeviceCore.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/DeviceLifecycle.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/DeviceReadback.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/DeviceReport.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/DescriptorSetCache.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/DeviceWindows.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/DiagnosticDraft.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/DrawState.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/DynamicRendering.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/FrameAdmissions.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/FrameDriver.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/FrameClock.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/FrameScratch.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/FrameTimeline.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/MemoryAllocator.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/PassTarget.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/PipelineBuilder.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/PipelineStore.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/ProgramStore.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/PipelineCacheFile.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/ReadbackStaging.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/ResidencyClaims.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/RetirementQueue.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/SamplerCache.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/ShaderCompiler.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/StreamArena.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/StreamCache.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/SubmissionTimeline.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/TargetObjects.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/TargetPlan.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/TargetPolicy.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/TargetTable.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/WindowSurface.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/WindowTarget.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/DeviceQueue.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/DeviceFacts.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/ContentUploadBatches.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/PresentationDevice.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/Swapchain.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/WindowConnection.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/internal/WindowSystem.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/support/Handles.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/src/shell/BackendFactory.cpp)

target_include_directories(${TEST_NAME} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/plugins/gfx_backend_vk/include)

# THE MODULE'S OWN EXPORT MACRO. This target compiles the plugin's sources instead of linking the MODULE, so it HAS to
# define them the way the module does: `VN_BACKEND_VK_API` is dllexport under `VN_BACKEND_VK_LIB` and dllimport without
# it, and a target that declares dllimport for symbols it compiles itself fails to link on Windows (on Linux the
# attribute is visibility and the omission goes unnoticed).
target_compile_definitions(${TEST_NAME} PRIVATE VN_BACKEND_VK_LIB)

target_link_libraries(${TEST_NAME} PRIVATE vn::Appfw vn::Graphics tp::volk glslang::glslang glslang::SPIRV glslang::glslang-default-resource-limits)

# THE WINDOW INSTRUMENT. WindowPresentTest and HostWindowReadTest read a presented window back through
# tests/test_vk/TestHostWindow.hpp, the fixture T12 gave both halves: an XGetImage through xcb on X11 and a PrintWindow
# compositor read on Win32. The Win32 half waits for a composition pass, so it needs dwmapi. On Linux the xcb block
# below is what makes the fixture compilable at all; without it the window cases compile out and skip.
if(WIN32)
    target_link_libraries(${TEST_NAME} PRIVATE dwmapi)
endif()

# THE WINDOW TEST creates a real X11 window with xcb when the development package is present (the shared
# TestHostWindow fixture includes <xcb/xcb.h> on that platform). The PLUGIN never links xcb (it resolves
# xcb_connect/xcb_disconnect with dlopen); this is the TEST's own measuring instrument, and a machine without xcb
# simply runs the other cases (the window cases compile out).
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(VK_TEST_XCB QUIET IMPORTED_TARGET xcb)
endif()
if(VK_TEST_XCB_FOUND)
    target_link_libraries(${TEST_NAME} PRIVATE PkgConfig::VK_TEST_XCB)
    target_compile_definitions(${TEST_NAME} PRIVATE VN_TEST_HAVE_XCB)
endif()

add_test(NAME ${TEST_NAME} COMMAND ${TEST_NAME})

# 暴露边界：SDK 的两个面不许提 Vulkan，插件 shell 只露 RenderBackend，vk 自己的帧路径不许走逃生门，
# 低层单元（池/缓存文件/窗口/读回/Handles）不许 include vine/graphics
# （见 .ai/research/graphics-2026-11-13-vk-exposure-boundary.md 5.1 / 6.1 的 V2、V4 与 5.2 的纪律；
#   E2 见 .ai/design/vk-backend.md C10）。
# 跟着 ctest 跑，所以"下一次有人把 vulkan 头写进 backend/"会在测试里红，而不是在下一次移植时才发现。
# 脚本用仓库相对路径、工作目录设在仓库根：find_package(Python3) 在这台机器上找到的是 Cygwin 的 python，
# 它把 "I:/..." 当作相对路径打不开（同一个原因让 check_translations 在这里也是红的）；--root 仍给绝对路径，
# 由脚本自己翻译成它能用的形式。
add_test(NAME vk_exposure
	COMMAND ${Python3_EXECUTABLE} scripts/check_vk_exposure.py --root ${CMAKE_SOURCE_DIR})
set_tests_properties(vk_exposure PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# THE LAYOUT SPELLING LIVES IN ONE TABLE (.ai/design/vk-backend.md 2.7): the rendering instance, descriptors, copies
# and image creation read BarrierPlan's rows instead of spelling VK_IMAGE_LAYOUT_* again. A new literal outside the
# table is how a barrier and the command after it start disagreeing about where an image is, so the check runs with
# ctest beside the exposure gate.
add_test(NAME vk_layout_literals
	COMMAND ${Python3_EXECUTABLE} scripts/check_vk_layout_literals.py --root ${CMAKE_SOURCE_DIR})
set_tests_properties(vk_layout_literals PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# THE BUFFER IS CREATED IN ONE PLACE (.ai/design/vk-backend.md 2.13): `detail::createHostBuffer` applies the device's
# `maxBufferSize` and the zero-size rule before `vkCreateBuffer`, and every stream / staging buffer / ring / readback
# goes through it. A second `VkBufferCreateInfo` is a creation that skipped those rules, so the check
# runs with ctest beside the other vk gates.
add_test(NAME vk_buffer_creation
	COMMAND ${Python3_EXECUTABLE} scripts/check_vk_buffer_creation.py --root ${CMAKE_SOURCE_DIR})
set_tests_properties(vk_buffer_creation PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# THE IMAGE AND VIEW ARE CREATED IN ONE PLACE (.ai/design/vk-backend.md 2.32): `detail::createImage` /
# `createImageView` own the common birth rules and failure cleanup so target attachments, textures and the window
# depth image cannot drift. A second `VkImageCreateInfo` / `VkImageViewCreateInfo` is a creation that skipped
# those rules, so the check runs with ctest beside the buffer gate.
add_test(NAME vk_image_creation
	COMMAND ${Python3_EXECUTABLE} scripts/check_vk_image_creation.py --root ${CMAKE_SOURCE_DIR})
set_tests_properties(vk_image_creation PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# THE BINDING NUMBERS HAVE ONE C++ HOME AND THE GLSL SIDE IS CHECKED AGAINST IT (.ai/design/vk-backend.md 2.26): the
# set layouts and the descriptor writes are built from `ContentAbi.hpp`, and the shader texts / the engine's shadow
# generator cannot include it - a mismatch is a VUID at pipeline creation rather than a compile error.
add_test(NAME vk_bindings
	COMMAND ${Python3_EXECUTABLE} scripts/check_vk_bindings.py --root ${CMAKE_SOURCE_DIR})
set_tests_properties(vk_bindings PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# THE DYNAMIC STATE LIST HAS TWO FACES (.ai/design/graphics-rendering.md 2.8): the pipeline declares one list
# (`ContentPrograms.cpp`'s `dynamic_states`) and the recorder writes one set of commands (`ContentDraw::recordCallState`).
# The test that pinned the pair for the retired reference backend went with its deletion (`ADR-2026-11-23` D4), and a
# Vulkan pipeline's declared list cannot be read back from the driver - so the gate reads both faces from the tree: a
# state a command writes without a declaration is a validation error whose write is silently ignored, and a declared
# state nothing writes trusts a neutral create-info default the draw meant to replace.
add_test(NAME vk_dynamic_states
	COMMAND ${Python3_EXECUTABLE} scripts/check_vk_dynamic_states.py --root ${CMAKE_SOURCE_DIR})
set_tests_properties(vk_dynamic_states PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
