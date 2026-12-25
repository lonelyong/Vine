find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)
# lrelease only (never lupdate at build time): optional, so a Qt install without LinguistTools still builds.
find_package(Qt6 CONFIG QUIET COMPONENTS LinguistTools)
qt_standard_project_setup()

# The meshstudio product's own content plugin: the domain is the directory (src/apps/meshstudio/plugins/, opened by
# vn_begin_product(meshstudio)), so it passes no PRODUCT and installs under plugins/vine/meshstudio.
vn_add_plugin(MESHSTUDIO_TARGET meshstudio)

# The plugin registers what makes this product a product - the document type, the openers, the view, the panels and
# the ribbon - and declares the commands (src/commands/) that give the GUI and meshstudio-cli the same entry points.
# The algorithms they call are meshstudio::Kit; the document those algorithms transform (ModelDocument) is this
# plugin's own header, because nothing outside the plugin needs a document type - so an algorithm exists once and the
# plugin states registration rather than geometry.

set_target_properties(${MESHSTUDIO_TARGET} PROPERTIES
    AUTOMOC ON
    AUTOUIC ON
    AUTORCC ON
)

# The product's own ribbon icons live in res/res.qrc under the product-owned prefix /meshstudio/icons (the display-mode
# icons and commands stay in app_shell: a shading mode is a base capability of any view with a 3D area, not a
# meshstudio feature).

# meshstudio::Kit: the algorithms the commands run; the document they transform is this plugin's own header.
# vn::Appfw: the plugin base, the document surface (Document / DocumentManager) and the dock panel API (Control).
# vn::Geom: the mesh a model document holds. TriangleMesh is where the two numbers the info panel shows
#               come from (vertexCount / triangleCount) - not a re-count of something we built ourselves.
# vn::Graphics: the view IS the renderer (ModelRenderView): its own render control and its own SceneView on it,
#               and the Geometry/Scene/Material a mesh becomes. Not a second render session - see the class note.
# vn::MeshIO: MeshLoader, for the opener that reads a mesh file (the "parsed from disk" half of the payload story).
# vn::Brep: the TessellationOptions precision the STEP format's reader hands the kit (`ModelStepFormat.hpp`).
# vn::BrepIO: BrepLoader::supportedExtensions(), which decides whether the STEP format is offered at all.
# vn::Logging: VN_LOGW for the "opener refused" paths.
# No ImageIO/System here, so the RPATH note in VinePluginHelper.cmake has nothing to catch.
target_link_libraries(${MESHSTUDIO_TARGET} PRIVATE meshstudio::Kit vn::Appfw vn::Geom vn::Models vn::Graphics
    vn::Logging vn::MeshIO vn::Brep vn::BrepIO Qt6::Core Qt6::Gui Qt6::Widgets)

# The plugin's own UI text: res/translations/meshstudio_<locale>.ts, compiled into :/i18n/meshstudio_<locale>.qm.
# The loader installs it before load() runs and removes it on unload; the id here is the tr() context and the
# file-name prefix (see .ai/design/appfw-translation.md §2.10).
vn_add_translations(${MESHSTUDIO_TARGET} CONTEXT meshstudio TS_FILES res/translations/meshstudio_zh_CN.ts)
