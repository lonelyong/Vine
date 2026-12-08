#include "JointSlider.hpp"

#include <algorithm>
#include <cmath>

#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QString>
#include <QTimer>
#include <QWidget>

#include "JointUnits.hpp"
#include "WheelGuard.hpp"

namespace robotstudio
{

JointSlider::JointSlider(QWidget* parent)
  : QWidget(parent)
{
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);

    name_ = new QLabel(this);
    name_->setMinimumWidth(140);
    layout->addWidget(name_);

    lower_label_ = new QLabel(this);
    lower_label_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    layout->addWidget(lower_label_);

    slider_ = new QSlider(Qt::Horizontal, this);
    slider_->setRange(0, kSteps);
    layout->addWidget(slider_, 1);

    upper_label_ = new QLabel(this);
    upper_label_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    layout->addWidget(upper_label_);

    number_ = new QDoubleSpinBox(this);
    number_->setAlignment(Qt::AlignRight);
    number_->setMinimumWidth(110);
    number_->setAccelerated(true);
    // An entry is written when its field is finished (Return or focus out), not per keystroke: one edit is one
    // content change, and a half-typed "-" or "12" is not a value to write.
    number_->setKeyboardTracking(false);
    layout->addWidget(number_);

    auto* minus = new QPushButton(QStringLiteral("−"), this);
    minus->setAutoRepeat(true);
    minus->setFixedWidth(28);
    layout->addWidget(minus);

    auto* plus = new QPushButton(QStringLiteral("+"), this);
    plus->setAutoRepeat(true);
    plus->setFixedWidth(28);
    layout->addWidget(plus);

    // A wheel over a row is a scroll meant for the dock, never an edit: the row listens to drags and keys only.
    guard_.install(slider_);
    guard_.install(number_);

    commit_timer_.setSingleShot(true);
    commit_timer_.setInterval(kCoalesceMs);
    QObject::connect(&commit_timer_, &QTimer::timeout, this, [this]() { commit(); });

    QObject::connect(slider_, &QSlider::valueChanged, this, [this](int position) { onSliderMoved(position); });
    QObject::connect(slider_, &QSlider::sliderReleased, this, [this]() { commit(); });
    QObject::connect(number_, &QDoubleSpinBox::valueChanged, this, [this](double display) { onNumberChanged(display); });
    QObject::connect(minus, &QPushButton::clicked, this, [this]() { step(-1); });
    QObject::connect(plus, &QPushButton::clicked, this, [this]() { step(1); });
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
        return; // a drag writes on release, once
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
