#include <vine/appfw/gui/CommandInputForm.hpp>

#include "WindowData.hpp"

VN_APPFWGUI_NS_BEGIN

namespace
{

/**
 * @brief Data block of a form a product builds directly: the Window level carries nothing a form needs to add.
 *
 * A derived form may pass its own data block through the protected constructor; one that keeps its state in its own
 * implementation (a product form's widgets) uses this empty block, so `Window` is still complete underneath it.
 */
struct CommandInputFormData : WindowData {};

} // namespace

VN_OBJECT_META_IMPL(CommandInputForm, Window)

CommandInputForm::CommandInputForm(QWidget* native, bool owns)
  : Window(new CommandInputFormData(), native, owns)
{}

CommandInputForm::CommandInputForm(UIElementData* data, QWidget* native, bool owns)
  : Window(data, native, owns)
{}

CommandInputForm::~CommandInputForm() = default;

VN_APPFWGUI_NS_END
