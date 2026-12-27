#include <vine/appfw/gui/SelectionSummary.hpp>

VN_APPFWGUI_NS_BEGIN

// The interface's key function: defined here, this library emits SelectionSummary's typeinfo exactly once, which is
// what makes a cross-plugin dynamic_cast to the ability land on the same type.
SelectionSummary::~SelectionSummary() = default;

VN_APPFWGUI_NS_END
