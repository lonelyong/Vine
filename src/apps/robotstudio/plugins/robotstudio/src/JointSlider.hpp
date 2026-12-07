#pragma once

#include <algorithm>
#include <cmath>
#include <functional>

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

/**
 * @brief One degree of freedom's row: its name, its limits, a slider, an exact number and a step either way (3.8).
 *
 * @details
 * - TWO SURFACES, ONE VALUE: the slider is the coarse surface a hand moves, the number field is the exact surface a
 *   scripted or a measured pose is typed into. Both read the same `value()`, so a drag and an entry write the same
 *   thing, and a range that a slider step cannot express is still reachable (`G3`, `G4`, `G10`).
 * - ONE WRITE PER GESTURE: a slider writes on release, an entry writes when its field is finished, a step button
 *   writes once per click. A keyboard step on a slider has no release, so it is coalesced by a short timer: holding an
 *   arrow key writes once per burst instead of once per repeat, which matters because a scene write is content (`G10`).
 * - THE ROW IS SILENT WHEN IT FOLLOWS: `setValue()` is what a document's answer uses - it moves both surfaces, writes
 *   nothing and drops a pending write, so a row always states what the document holds, even after a refused write
 *   (`G11`).
 * - THE UNIT IS A PARAMETER, NOT A CONSTANT OF THE ROW: `JointUnits.hpp` decides degrees or millimetres, so a row
 *   cannot spell a second unit vocabulary (`G1`, `G6`).
 * - THE ROW OWNS NO MODEL: it answers a number and fires one callback; the panel turns that into the document's write
 *   (`C8`).
 */
class JointSlider final : public QWidget {
  public:
    /**
     * @brief Builds an empty row; `setJoint()` states what it stands for.
     *
     * @param parent Passed to the widget.
     */
    explicit JointSlider(QWidget* parent = nullptr)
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

  public:
    /// Fired with the model value when a gesture ends; the panel turns it into the document's write.
    std::function<void(double)> on_commit;

    /**
     * @brief States which degree of freedom the row shows, and in which unit.
     *
     * @param label The joint's caption.
     * @param units The unit and precision every number is stated in.
     * @param lower The lowest model value the row accepts.
     * @param upper The highest model value the row accepts; a value below @p lower is read as equal to it.
     */
    void setJoint(const QString& label, const UnitSpec& units, double lower, double upper)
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

    /// The model value the row stands for.
    [[nodiscard]] double value() const
    {
        return value_;
    }

    /// What the number field reads, unit included.
    [[nodiscard]] QString valueText() const
    {
        return number_->text();
    }

    /// The slider handle: what a case sends the events a hand and a wheel would.
    [[nodiscard]] QSlider* sliderHandle() const
    {
        return slider_;
    }

    /**
     * @brief Moves the row to a value without writing it.
     *
     * @details
     * - This is the document's answer: the row moves both surfaces, never fires `on_commit`, and drops a write that
     *   was still coalescing, so a refresh cannot be followed by the stale gesture.
     *
     * @param model The model value; clamped to the row's range.
     */
    void setValue(double model)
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

    /// Writes the row's value now, once: the end of a gesture.
    void commit()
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

  private:
    /// The slider's resolution: a coarse surface by design, the number field is the exact one.
    static constexpr int kSteps = 10000;
    /// What a step button and an arrow key take, in the display unit.
    static constexpr double kStepSize = 1.0;
    /// How long a keyboard burst may last before it is written, in milliseconds.
    static constexpr int kCoalesceMs = 150;

    /**
     * @brief Follows the slider: the number moves, the write waits for the end of the gesture.
     *
     * @param position The slider's new position.
     */
    void onSliderMoved(int position)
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

    /**
     * @brief Follows a finished entry: the slider moves to it, and the value is written.
     *
     * @param display The field's value, in the display unit.
     */
    void onNumberChanged(double display)
    {
        value_ = clamp(units_.toModel(display));
        {
            const QSignalBlocker blocker(slider_);
            slider_->setValue(positionOf(value_));
        }
        commit();
    }

    /**
     * @brief Takes one step, as a ± button does.
     *
     * @param direction -1 for the row's lower side, +1 for its upper side.
     */
    void step(int direction)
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

    /// Keeps a value inside the row's range.
    [[nodiscard]] double clamp(double model) const
    {
        return std::clamp(model, lower_, upper_);
    }

    /// The slider position one model value stands for.
    [[nodiscard]] int positionOf(double model) const
    {
        if (!(upper_ > lower_)) {
            return 0;
        }
        const double fraction = std::clamp((model - lower_) / (upper_ - lower_), 0.0, 1.0);
        return static_cast<int>(std::lround(fraction * static_cast<double>(kSteps)));
    }

    /// The model value one slider position stands for.
    [[nodiscard]] double modelOf(int position) const
    {
        return lower_ + (upper_ - lower_) * (static_cast<double>(position) / static_cast<double>(kSteps));
    }

  private:
    UnitSpec units_;
    double   lower_{ 0.0 };
    double   upper_{ 1.0 };
    /// The value the row stands for, in the model's unit; exact, because an entry must not be quantized by the slider.
    double value_{ 0.0 };
    /// The value last handed to `on_commit`: writing it again is not an edit.
    double written_{ 0.0 };

    QLabel*         name_{ nullptr };
    QLabel*         lower_label_{ nullptr };
    QLabel*         upper_label_{ nullptr };
    QSlider*        slider_{ nullptr };
    QDoubleSpinBox* number_{ nullptr };
    QTimer          commit_timer_;
    WheelGuard      guard_;
};

} // namespace robotstudio
