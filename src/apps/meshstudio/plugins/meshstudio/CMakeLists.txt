find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)
# lrelease only (never lupdate at build time): optional, so a Qt install without LinguistTools still builds.
find_package(Qt6 CONFIG QUIET COMPONENTS LinguistTools)
qt_standard_project_setup()

# The meshstudio product's own content plugin: the domain is the directory (src/apps/meshstudio/plugins/, opened by
# vn_begin_product(meshstudio)), so it passes no PRODUCT and installs under plugins/vine/meshstudio.
vn_add_plugin(MESHSTUDIO_TARGET meshstudio)

# The plugin's identity mark is the product's application artwork: embedded from gui/res/meshstudio.svg so there is one
# mark in the tree (the plugin does not copy the SVG into a source literal).
vn_product_mark_header(${MESHSTUDIO_TARGET} MeshStudioMark)

# The plugin registers what makes this product a product - the document type, the openers, the view, the panels and
# the ribbon - and declares the commands (src/commands/) that give the GUI and meshstudio-cli the same entry points.
# The algorithms they call are meshstudio::Kit; the document those algorithms transform (MeshDocument) is this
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
# vn::Geom: the mesh a mesh document holds. TriangleMesh is where the two numbers the info panel shows
#               come from (vertexCount / triangleCount) - not a re-count of something we built ourselves.
# vn::Graphics: the view IS the renderer (MeshRenderView): its own render control and its own SceneView on it,
#               and the Geometry/Scene/Material a mesh becomes. Not a second render session - see the class note.
# vn::MeshIO: MeshLoader, for the opener that reads a mesh file (the "parsed from disk" half of the payload story).
# vn::Logging: VN_LOGW for the "opener refused" paths.
# No B-rep, ImageIO or System dependency here: MeshStudio is a mesh product and the plugin imports no B-rep reader
# or viewer module.
target_link_libraries(${MESHSTUDIO_TARGET} PRIVATE meshstudio::Kit ProductSession vn::Appfw vn::Geom vn::Models vn::Graphics
    vn::Logging vn::MeshIO Qt6::Core Qt6::Gui Qt6::Widgets)

# The plugin's own UI text: res/translations/meshstudio_<locale>.ts, compiled into :/i18n/meshstudio_<locale>.qm.
# The loader installs it before load() runs and removes it on unload; the id here is the tr() context and the
# file-name prefix (see .ai/design/appfw-translation.md §2.10).
vn_add_translations(${MESHSTUDIO_TARGET} CONTEXT meshstudio TS_FILES res/translations/meshstudio_zh_CN.ts)
