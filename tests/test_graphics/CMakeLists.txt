set(TEST_NAME test_graphics)
set(SRC_FILE_LIST
	# The SDK backend seam's device-free facts: ONE source compiled into every binary that links the seam (see
	# tests/BackendSeamTest.cpp for why it is not repeated per backend).
	${CMAKE_CURRENT_SOURCE_DIR}/../BackendSeamTest.cpp
	ChainRegistrationTest.cpp
	PassScheduleTest.cpp
	AttachmentPolicyTest.cpp	# A pass' attachment state is ONE value: the declared policy is the carried one
	PassStateTest.cpp	# A pass' content state is ONE value: the declared state is the carried one
	GraphicsTest.cpp
	HeadlessBackendTest.cpp
	PlanTest.cpp
	RenderAreaTest.cpp
	ChannelSliceTest.cpp
	EmbeddedShadersTest.cpp
	MaterialInstanceTest.cpp
	ShaderAbiTest.cpp
	LightBlockTest.cpp
	DrawBlockTest.cpp
	DrawBatchTest.cpp
	MaterialBlockTest.cpp
	SceneBuildTest.cpp
	MeshShapeTest.cpp
	ResidencyTest.cpp
	ContentRegistryTest.cpp
	RenderWorldTest.cpp
	ReportOnceTest.cpp
	DescriptionCacheTest.cpp
	FrameResourcesTest.cpp
	SelectTest.cpp
	SnapshotShadowTest.cpp
	PublicationStoreTest.cpp
        InputRouterTest.cpp         # the press protocol: one owner per press, one terminal per gesture
        PickerTest.cpp              # the one pointer-to-element query, in the events' own unit
        RegionPickerTest.cpp        # Picker::pickRegion geometry facts: clipping, containment and visible filters
        SceneViewToolTest.cpp       # the view's tool slot: activation, replacement and teardown
        ViewCubeTest.cpp            # ViewOrientation/orientTo, the ViewCube HUD + hit test, and view-control routing
	FrameExpandTest.cpp
	FrameRunnerTest.cpp
        FrameRunnerReentryTest.cpp
        ValueChannelTest.cpp        # The module guide's first example, compiled: the snippet a host copies must not be able to
        # rot between builds (see the file's header).
        ObjectFamilyTest.cpp        # graphics-architecture.md 2.24: Object only where the runtime type is queried
        GuideExample.cpp
        # The guide's three hand-built pass examples (3.3 / 3.4 / 3.5), compiled for the same reason.
        GuideExamplePasses.cpp)
add_executable(${TEST_NAME} ${SRC_FILE_LIST})
set_target_properties(${TEST_NAME} PROPERTIES FOLDER test)
# THE MODULE'S OBJECTS, NOT ITS DLL. This suite drives libGraphics' PRIVATE half - the draw-list table where both
# producers of a draw list meet, the publication store, the frame mechanisms, the scene rows - so it has to call
# those definitions, and those definitions may exist only ONCE in the process: here, in this binary. Linking the
# shared library while compiling its translation units in (the old, Windows-shaped workaround) defined every private
# class twice; AddressSanitizer reports that as an out-of-line ODR violation before the first case runs. The object
# set is the module's, built once for both images (src/viz/graphics/CMakeLists.txt), and it brings the module's own
# dependencies with it - so this target never loads libvnGraphics at all, on any platform. Its name is the helper's
# (`vnGraphicsObjects` - the owner leads, so two owners cannot collide) and carries no `::`: that namespace is the
# installed package, and this target is a build-tree fact.
target_link_libraries(${TEST_NAME} vnGraphicsObjects vn::Geom vn::Models vn::Brep)
# The render-world test drives the library's internal draw-list table (src/, not the SDK): that table is where both
# producers of a draw list meet, so the test has to see it.
target_include_directories(${TEST_NAME} PRIVATE ${CMAKE_SOURCE_DIR}/src/viz/graphics/src)
# The embedded-shader test includes the generated SDK shader header; wire the
# rule so the header exists before this target compiles (cmake/VineShaders.cmake).
vn_use_embedded_shaders(${TEST_NAME} OUTPUT vine/graphics/EmbeddedShaders.hpp SOURCES)
add_test(NAME ${TEST_NAME} COMMAND ${TEST_NAME})
