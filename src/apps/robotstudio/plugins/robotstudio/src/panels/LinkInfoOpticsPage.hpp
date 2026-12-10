#pragma once

#include <array>
#include <cstddef>
#include <functional>

#include <vine/String.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Link.hpp>
#include <robotstudio/kit/ScannerEdit.hpp>

class QComboBox;
class QDoubleSpinBox;
class QGroupBox;
class QLabel;
class QSpinBox;
class QWidget;

namespace robotstudio
{

/**
 * @brief The Optics page of the link information panel: what one scanner link IS, and the pinhole numbers it sees with.
 *
 * @details
 * - ONE PAGE, ONE SUBJECT: a link of a scanner definition has a role (an ordinary mount, a camera or a projector) and,
 *   when it has one, the resolution, clip planes and design intrinsics of the part that carries it. Both are the same
 *   subject - this link's optics - so the role choice sits above the numbers it unlocks instead of on a third page
 *   (`G1`, `2.46`).
 * - IT OWNS NO DOCUMENT AND NO VERB: the page states widgets and answers what they say (`role()`, `spec()`); the panel
 *   owns the document, calls `setLinkRole` / `setPinhole` and restates the page (`C8`, the geometry pages' rule).
 * - THE BASE LINK TAKES NO ROLE: it hangs on the device base frame, which a part cannot name, so the choice is
 *   disabled there and the sentence below the numbers says why (`2.46`).
 * - WHAT THE PAGE OFFERS FOLLOWS EVERY CALL; ITS VALUES FOLLOW A CHANGE: the choice, the hint and the numbers'
 *   enabled state are derived from the subject on every `state()`, so a document that stops owning the definition
 *   cannot leave a field that still dispatches an edit (`G11`). Only the VALUES are compared, so a pose refresh
 *   keeps the number a user is mid-way through (`P16`'s rule for a page of fields).
 */
class LinkInfoOpticsPage {
  public:
    /**
     * @brief Builds the page, its widget parented to the panel's tab widget.
     *
     * @param parent The widget that owns the page's widget.
     */
    explicit LinkInfoOpticsPage(QWidget* parent);

  public:
    /// The page's widget, which the panel adds as a tab.
    [[nodiscard]] QWidget* widget() const
    {
        return widget_;
    }

    /// Fired when the user picks a role; the panel dispatches the edit.
    std::function<void(kit::LinkRole)> on_role_changed;

    /// Fired when one of the pinhole numbers is finished; the panel dispatches the edit.
    std::function<void()> on_edited;

  public:
    /**
     * @brief States the page from one link of one definition.
     *
     * @param device   The device the link belongs to; its definition is what the role and the numbers are read from.
     * @param link     The shown link.
     * @param editable Whether the shown document owns the definition.
     */
    void state(const vn::robotics::workcell::Device& device, const vn::robotics::workcell::Link& link, bool editable);

    /// States the page with nothing to show (no document, or no selection).
    void clear();

    /// The pinhole numbers the fields state right now.
    [[nodiscard]] kit::PinholeSpec spec() const;

    /// The role the role choice shows.
    [[nodiscard]] kit::LinkRole role() const;

    /// How many role entries the choice offers.
    [[nodiscard]] int roleCount() const;

    /// The role entry the choice shows.
    [[nodiscard]] int roleIndex() const;

    /**
     * @brief Selects one role and commits, the way picking an entry does.
     *
     * @param index The entry's index in the choice.
     */
    void selectRole(int index);

    /// Whether the pinhole fields may be written (a part exists and the document owns the definition).
    [[nodiscard]] bool numbersEnabled() const;

    /**
     * @brief One pinhole number, in the order `spec()` states them.
     *
     * @param index The number's index.
     * @return The value; 0 for an index the page does not hold.
     */
    [[nodiscard]] double number(int index) const;

    /**
     * @brief Writes one pinhole number and commits, the way a finished field does.
     *
     * @param index The number's index.
     * @param value The value to show.
     */
    void putNumber(int index, double value);

    /// Commits the pinhole numbers the way a finished field edit does.
    void commitNumbers();

  private:
    /// Every pinhole number, in the order `spec()` states them.
    enum class Number : std::size_t
    {
        Width = 0,
        Height,
        FocalX,
        FocalY,
        CenterX,
        CenterY,
        NearPlane,
        FarPlane,
        Count,
    };

    /// What the page currently states: a changed subject or a changed stored value is what a VALUE restate is for.
    struct Stated {
        /// The device the values were read from.
        const vn::robotics::workcell::Device* device{ nullptr };
        /// The link's name.
        vn::String link_name;
        /// The role the link has.
        kit::LinkRole role{ kit::LinkRole::None };
        /// Whether the numbers were stated at all (a link with no part states none).
        bool has_spec{ false };
        /// The numbers, when `has_spec`.
        kit::PinholeSpec spec;

        /**
         * @brief Whether two statements describe the same page.
         *
         * @param other The statement to compare with.
         * @return true when restating would write the same values into the same fields.
         */
        [[nodiscard]] bool operator==(const Stated& other) const;
    };

    /**
     * @brief Builds the page's widget and its fields.
     */
    void build();

    /**
     * @brief The value one number field states.
     *
     * @param number The number to read.
     * @return Its value; 0 for `Number::Count`, which no field states.
     */
    [[nodiscard]] double value(Number number) const;

    /**
     * @brief Writes one number field.
     *
     * @param number The number to write.
     * @param stated The value to show.
     */
    void setValue(Number number, double stated);

    QWidget*    widget_{ nullptr };
    QComboBox*  role_{ nullptr };
    QLabel*     role_hint_{ nullptr };
    QLabel*     empty_{ nullptr };
    QGroupBox*  pinhole_group_{ nullptr };

    /// The two pixel counts and the six numbers, in `Number` order; a resolution is a whole number of pixels.
    std::array<QSpinBox*, 2>       pixels_{};
    std::array<QDoubleSpinBox*, 6> numbers_{};

    /// Whether the pinhole fields may be written: the link has a part and the document owns the definition.
    bool numbers_enabled_{ false };
    /// True while the page is filled, so restating a field is not taken as an edit.
    bool updating_{ false };

    Stated stated_;
};

} // namespace robotstudio
