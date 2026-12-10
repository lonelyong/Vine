#pragma once

#include <algorithm>
#include <cmath>
#include <functional>

#include <QDoubleSpinBox>
#include <QLabel>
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
 * @brief One degree of freedom's row: its caption, its limits over the slider, a step either side and an exact number (3.8).
 *
 * @details
 * - TWO LINES, ONE COLUMN: the limits sit on a line of their own - the lower one over the slider's left end, the upper
 *   one over its right end - one size smaller and in the secondary colour, because a limit is a note about the groove
 *   while the number field is the row's value. Below them a `−` and a `+` flank the groove as one control, and the
 *   exact value follows it; every row states its caption in the same column, so a device's rows line up instead of
 *   each finding its own indent (`G11`).
 * - TWO SURFACES, ONE VALUE: the slider is the coarse surface a hand moves, the number field is the exact surface a
 *   scripted or a measured pose is typed into. Both read the same `value()`, so a drag and an entry write the same
 *   thing, and a range that a slider step cannot express is still reachable (`G3`, `G4`, `G10`).
 * - ONE CONTENT WRITE PER GESTURE, ONE POSE PER MOVE: a drag fires `on_preview` on every move - the panel poses the
 *   picture live, which for a scene is a re-pose and no write at all - and `on_commit` once when the hand lets go; an
 *   entry writes when its field is finished, a step button writes once per click. A keyboard step on a slider has no
 *   release, so it is coalesced by a short timer: holding an arrow key writes once per burst instead of once per
 *   repeat, which matters because a scene write is content (`2.30`, `G10`).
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
    explicit JointSlider(QWidget* parent = nullptr);

  public:
    /// Fired with the model value when a gesture ends; the panel turns it into the document's write.
    std::function<void(double)> on_commit;

    /// Fired with the model value on every drag move: the panel poses the picture without writing the document (2.30).
    std::function<void(double)> on_preview;

    /**
     * @brief States which degree of freedom the row shows, and in which unit.
     *
     * @param label The degree of freedom's caption.
     * @param units The unit and precision every number is stated in.
     * @param lower The lowest model value the row accepts.
     * @param upper The highest model value the row accepts; a value below @p lower is read as equal to it.
     */
    void setJoint(const QString& label, const UnitSpec& units, double lower, double upper);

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

    /// The caption the row states: its degree of freedom's name.
    [[nodiscard]] QString caption() const
    {
        return name_->text();
    }

    /// The slider handle: what a case sends the events a hand and a wheel would.
    [[nodiscard]] QSlider* sliderHandle() const
    {
        return slider_;
    }

    /// Whether the hand still holds the groove: the row states its own value until it is released.
    [[nodiscard]] bool isDragging() const
    {
        return slider_->isSliderDown();
    }

    /// The width the value field occupies: what its own range needs, or the wider column the panel shares.
    [[nodiscard]] int valueWidth() const;

    /**
     * @brief Widens the value field to the width every row of the panel states its value in.
     *
     * @details
     * - A field sized by its own range is as wide as its own unit needs, which differs between a pose group's
     *   millimetres and its degrees - and a column that changed width per row would misalign the grooves and the
     *   readouts above and below it. The panel measures the widest row it shows and every row follows, so the column
     *   is one fact for the whole list (`G11`).
     * - The field never becomes narrower than the value it states, so a @p width below that row's own need is ignored.
     *
     * @param width The shared column's width in pixels.
     */
    void setValueWidth(int width);

    /**
     * @brief Moves the row to a value without writing it.
     *
     * @details
     * - This is the document's answer: the row moves both surfaces, never fires `on_commit`, and drops a write that
     *   was still coalescing, so a refresh cannot be followed by the stale gesture.
     *
     * @param model The model value; clamped to the row's range.
     */
    void setValue(double model);

    /// Writes the row's value now, once: the end of a gesture.
    void commit();

  private:
    /// The slider's resolution: a coarse surface by design, the number field is the exact one.
    static constexpr int kSteps = 10000;
    /// What a step button and an arrow key take, in the display unit.
    static constexpr double kStepSize = 1.0;
    /// How long a keyboard burst may last before it is written, in milliseconds.
    static constexpr int kCoalesceMs = 150;
    /// The caption column's width: every row's slider starts at the same x, whatever its caption reads. It fits the
    /// ordinal captions the panel builds (`DoF 1`, `自由度1`) with room to spare.
    static constexpr int kTitleWidth = 48;
    /// How much smaller the limit labels are than the value, in points (in pixels when the font states no point size).
    static constexpr double kLimitFontStep = 1.0;

    /**
     * @brief Follows the slider: the number moves, the write waits for the end of the gesture.
     *
     * @param position The slider's new position.
     */
    void onSliderMoved(int position);

    /**
     * @brief Follows a finished entry: the slider moves to it, and the value is written.
     *
     * @param display The field's value, in the display unit.
     */
    void onNumberChanged(double display);

    /**
     * @brief Takes one step, as a ± button does.
     *
     * @param direction -1 for the row's lower side, +1 for its upper side.
     */
    void step(int direction);

    /// Keeps a value inside the row's range.
    [[nodiscard]] double clamp(double model) const
    {
        return std::clamp(model, lower_, upper_);
    }

    /// The slider position one model value stands for.
    [[nodiscard]] int positionOf(double model) const;

    /// The model value one slider position stands for.
    [[nodiscard]] double modelOf(int position) const;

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
