#include <vine/appfw/gui/View3D.hpp>

VN_APPFWGUI_NS_BEGIN

// The interface's key function: defined here, this library emits View3D's typeinfo exactly once, which is what makes
// the cross-plugin dynamic_cast in a command land on the same type.
View3D::~View3D() = default;

VN_APPFWGUI_NS_END
