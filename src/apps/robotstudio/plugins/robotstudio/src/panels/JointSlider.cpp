#include "JointSlider.hpp"

#include <algorithm>
#include <cmath>

#include <QDoubleSpinBox>
#include <QFont>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QSignalBlocker>
#include <QSlider>
#include <QString>
#include <QTimer>
#include <QToolButton>
#include <QWidget>

#include "JointUnits.hpp"
#include "WheelGuard.hpp"

namespace robotstudio
{

namespace
{

/// The grid's columns: the caption, the two steps that flank the slider, the slider, and the exact value after them.
constexpr int kTitleColumn = 0;
constexpr int kMinusColumn = 1;
constexpr int kSliderColumn = 2;
constexpr int kPlusColumn = 3;
constexpr int kNumberColumn = 4;

} // namespace

JointSlider::JointSlider(QWidget* parent)
  : QWidget(parent)
{
    auto* layout = new QGridLayout(this);
    // A row starts a little below the one above it, so a limits line belongs to the slider under it rather than to the
    // controls over it.
    layout->setContentsMargins(0, 4, 0, 0);
    layout->setHorizontalSpacing(4);
    layout->setVerticalSpacing(0);

    name_ = new QLabel(this);
    name_->setFixedWidth(kTitleWidth);
    layout->addWidget(name_, 1, kTitleColumn);

    // The limits state what the two ends of the groove mean, not what the current value is: one size smaller than the
    // value and in the framework's secondary colour (`appfw`'s `secondaryStyle()`), so the eye reads the number field
    // as the row's value. The lower label sits over the left end and the upper one over the right end.
    const QString secondary = QStringLiteral("color: palette(mid);");
    lower_label_ = new QLabel(this);
    lower_label_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    upper_label_ = new QLabel(this);
    upper_label_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    lower_label_->setStyleSheet(secondary);
    upper_label_->setStyleSheet(secondary);
    QFont limit_font = lower_label_->font();
    if (limit_font.pointSizeF() > 0.0) {
        limit_font.setPointSizeF(std::max(1.0, limit_font.pointSizeF() - kLimitFontStep));
    }
    else {
        limit_font.setPixelSize(std::max(1, limit_font.pixelSize() - static_cast<int>(kLimitFontStep)));
    }
    lower_label_->setFont(limit_font);
    upper_label_->setFont(limit_font);

    auto* limits = new QHBoxLayout();
    limits->setContentsMargins(0, 0, 0, 0);
    limits->setSpacing(0);
    limits->addWidget(lower_label_);
    limits->addStretch(1);
    limits->addWidget(upper_label_);
    layout->addLayout(limits, 0, kSliderColumn);

    // A step sits on either side of the groove, so the direction a click moves is where the button is; the two steps and
    // the groove are one control, and the exact value follows it.
    auto* minus = new QToolButton(this);
    minus->setText(QStringLiteral("−"));
    minus->setAutoRepeat(true);
    layout->addWidget(minus, 1, kMinusColumn);

    slider_ = new QSlider(Qt::Horizontal, this);
    slider_->setRange(0, kSteps);
    layout->addWidget(slider_, 1, kSliderColumn);

    auto* plus = new QToolButton(this);
    plus->setText(QStringLiteral("+"));
    plus->setAutoRepeat(true);
    layout->addWidget(plus, 1, kPlusColumn);

    number_ = new QDoubleSpinBox(this);
    number_->setAlignment(Qt::AlignRight);
    number_->setAccelerated(true);
    // The field is as wide as the widest value its own range can state, because its size hint is measured from the
    // range's two ends: a joint row stays compact in degrees while a pose row still fits millimetres. The steps stand
    // beside the slider, so the field carries no arrows of its own; an entry is written when its field is finished
    // (Return or focus out), not per keystroke: one edit is one content change, and a half-typed "-" is not a value to
    // write.
    number_->setButtonSymbols(QAbstractSpinBox::NoButtons);
    number_->setKeyboardTracking(false);
    layout->addWidget(number_, 1, kNumberColumn);

    // The slider is the row's elastic part: the caption, the steps and the field keep the width they need.
    layout->setColumnStretch(kSliderColumn, 1);

    // A wheel over a row is a scroll meant for the dock, never an edit: the row listens to drags and keys only.
    guard_.install(slider_);
    guard_.install(number_);

    commit_timer_.setSingleShot(true);
    commit_timer_.setInterval(kCoalesceMs);
    QObject::connect(&commit_timer_, &QTimer::timeout, this, [this]() { commit(); });

    QObject::connect(slider_, &QSlider::valueChanged, this, [this](int position) { onSliderMoved(position); });
    QObject::connect(slider_, &QSlider::sliderReleased, this, [this]() { commit(); });
    QObject::connect(number_, &QDoubleSpinBox::valueChanged, this, [this](double display) { onNumberChanged(display); });
    QObject::connect(minus, &QToolButton::clicked, this, [this]() { step(-1); });
    QObject::connect(plus, &QToolButton::clicked, this, [this]() { step(1); });
}

void JointSlider::setJoint(const QString& label, const UnitSpec& units, double lower, double upper)
{
    units_ = units;
    lower_ = lower;
    upper_ = upper > lower ? upper : lower;

    name_->setText(label);
    lower_label_->setText(units_.text(lower_));
    upper_label_->setText(units_.text(upper_));
    {
        const QSignalBlocker blocker(number_);
        number_->setDecimals(units_.decimals);
        number_->setSuffix(units_.suffix);
        number_->setRange(units_.toDisplay(lower_), units_.toDisplay(upper_));
        number_->setSingleStep(kStepSize);
    }
    setValue(lower_);
}

int JointSlider::valueWidth() const
{
    return std::max(number_->sizeHint().width(), number_->minimumWidth());
}

void JointSlider::setValueWidth(int width)
{
    number_->setMinimumWidth(width);
}

void JointSlider::setValue(double model)
{
    commit_timer_.stop();
    value_ = clamp(model);
    {
        const QSignalBlocker blocker(slider_);
        slider_->setValue(positionOf(value_));
    }
    {
        const QSignalBlocker blocker(number_);
        number_->setValue(units_.toDisplay(value_));
    }
}

void JointSlider::commit()
{
    commit_timer_.stop();
    if (value_ == written_) {
        return; // the document already holds this value; a second write of it is not an edit
    }
    written_ = value_;
    if (on_commit) {
        on_commit(value_);
    }
}

void JointSlider::onSliderMoved(int position)
{
    value_ = modelOf(position);
    {
        const QSignalBlocker blocker(number_);
        number_->setValue(units_.toDisplay(value_));
    }
    if (slider_->isSliderDown()) {
        // The hand is still on the groove: every move poses the picture live, and the release is the one write.
        if (on_preview) {
            on_preview(value_);
        }
        return;
    }
    commit_timer_.start(); // a groove click or a key step: one write per burst, never one per repeat
}

void JointSlider::onNumberChanged(double display)
{
    value_ = clamp(units_.toModel(display));
    {
        const QSignalBlocker blocker(slider_);
        slider_->setValue(positionOf(value_));
    }
    commit();
}

void JointSlider::step(int direction)
{
    const double next = clamp(value_ + static_cast<double>(direction) * units_.toModel(kStepSize));
    {
        const QSignalBlocker blocker(slider_);
        slider_->setValue(positionOf(next));
    }
    {
        const QSignalBlocker blocker(number_);
        number_->setValue(units_.toDisplay(next));
    }
    value_ = next;
    commit();
}

int JointSlider::positionOf(double model) const
{
    if (!(upper_ > lower_)) {
        return 0;
    }
    const double fraction = std::clamp((model - lower_) / (upper_ - lower_), 0.0, 1.0);
    return static_cast<int>(std::lround(fraction * static_cast<double>(kSteps)));
}

double JointSlider::modelOf(int position) const
{
    return lower_ + (upper_ - lower_) * (static_cast<double>(position) / static_cast<double>(kSteps));
}

} // namespace robotstudio
