#include <vine/appfw/gui/SelectionDomains.hpp>

VN_APPFWGUI_NS_BEGIN

// The interface's key function: defined here, this library emits SelectionDomains' typeinfo exactly once, which is
// what makes a cross-plugin dynamic_cast to the ability land on the same type.
SelectionDomains::~SelectionDomains() = default;

VN_APPFWGUI_NS_END
