#include <vine/appfw/gui/RibbonComboBox.hpp>

#include <QComboBox>
#include <QIcon>
#include <QSignalBlocker>
#include <QVariant>

#include "ControlData.hpp"

VN_APPFWGUI_NS_BEGIN

VN_OBJECT_META_IMPL(RibbonComboBox, Control)

struct RibbonComboBox::Impl : public ControlData {
    EventArgs selection_args;
};

RibbonComboBox::RibbonComboBox()
  : Control(new Impl(), new QComboBox(static_cast<QWidget*>(nullptr)))
{
    auto* combo = impl<QComboBox>();
    if (combo == nullptr) {
        return;
    }
    // The panel decides the row it occupies; the combo decides how wide its own content needs to be.
    combo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    QObject::connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), [this](int) {
        selectionChanged.trigger(*this, dptr()->selection_args);
    });
}

RibbonComboBox::~RibbonComboBox()
{
    // d is deleted by UIElement
}

void RibbonComboBox::addItem(const String& text, const String& id)
{
    addItem(Icon(), text, id);
}

void RibbonComboBox::addItem(const Icon& icon, const String& text, const String& id)
{
    auto* combo = impl<QComboBox>();
    if (combo == nullptr) {
        return;
    }
    const QSignalBlocker blocker(combo); // an item is content, not a user selection
    combo->addItem(icon.value(), QString::fromStdU16String(text.toUtf16()), QVariant(QString::fromStdU16String(id.toUtf16())));
}

void RibbonComboBox::clearItems()
{
    auto* combo = impl<QComboBox>();
    if (combo == nullptr) {
        return;
    }
    const QSignalBlocker blocker(combo);
    combo->clear();
}

int RibbonComboBox::itemCount() const
{
    const auto* combo = impl<QComboBox>();
    return combo != nullptr ? combo->count() : 0;
}

String RibbonComboBox::itemText(int index) const
{
    const auto* combo = impl<QComboBox>();
    if (combo == nullptr || index < 0 || index >= combo->count()) {
        return {};
    }
    const QString text = combo->itemText(index);
    return String::fromUtf16((const char16_t*)text.utf16(), text.size());
}

Icon RibbonComboBox::itemIcon(int index) const
{
    const auto* combo = impl<QComboBox>();
    if (combo == nullptr || index < 0 || index >= combo->count()) {
        return Icon();
    }
    return Icon(combo->itemIcon(index));
}

String RibbonComboBox::itemId(int index) const
{
    const auto* combo = impl<QComboBox>();
    if (combo == nullptr || index < 0 || index >= combo->count()) {
        return {};
    }
    const QString id = combo->itemData(index).toString();
    return String::fromUtf16((const char16_t*)id.utf16(), id.size());
}

int RibbonComboBox::findId(const String& id) const
{
    const auto* combo = impl<QComboBox>();
    if (combo == nullptr) {
        return -1;
    }
    return combo->findData(QString::fromStdU16String(id.toUtf16()));
}

int RibbonComboBox::currentIndex() const
{
    const auto* combo = impl<QComboBox>();
    return combo != nullptr ? combo->currentIndex() : -1;
}

void RibbonComboBox::setCurrentIndex(int index)
{
    auto* combo = impl<QComboBox>();
    if (combo == nullptr) {
        return;
    }
    const QSignalBlocker blocker(combo); // a mirror write is not a user choice
    combo->setCurrentIndex(index);
}

String RibbonComboBox::currentId() const
{
    const auto* combo = impl<QComboBox>();
    const int    index = combo != nullptr ? combo->currentIndex() : -1;
    return itemId(index);
}

void RibbonComboBox::setMinimumWidth(int px)
{
    if (auto* combo = impl<QComboBox>(); combo != nullptr) {
        combo->setMinimumWidth(px);
    }
}

int RibbonComboBox::minimumWidth() const
{
    const auto* combo = impl<QComboBox>();
    return combo != nullptr ? combo->minimumWidth() : 0;
}

inline auto RibbonComboBox::dptr() -> Impl*
{
    return static_cast<Impl*>(UIElement::d);
}

VN_APPFWGUI_NS_END
