#pragma once

#include <QLocale>
#include <QString>

#include <vine/robotics/kinematics/DofInfo.hpp>

namespace robotstudio
{

/**
 * @brief One joint value's display unit: the scale from the model's unit, the suffix a surface shows, and its precision.
 *
 * @details
 * - THE MODEL STORES ITS OWN UNIT, THE USER READS A MACHINE UNIT: a revolute degree of freedom is radians in the model
 *   and degrees in every surface that states one; a prismatic one is millimetres on both sides, so its scale is one.
 *   `toDisplay()` / `toModel()` are the whole conversion and `text()` the whole formatting, so no surface multiplies by
 *   180/pi on its own and the teaching row and the link form cannot state one joint in two units (`G1`, `G4`, `G6`).
 * - THE SUFFIX CARRIES ITS OWN SEPARATOR (`" °"`, `" mm"`): a spin box appends it to a number and a label appends it to
 *   a formatted value, so the two never disagree about the spacing.
 * - ONE PRECISION FOR BOTH SIDES: `decimals` is what a field shows and what `text()` prints, so a value read out of a
 *   field is the value the label shows.
 */
struct UnitSpec {
    /// Display value = model value * scale.
    double scale{ 1.0 };
    /// Appended to a number, with its own leading separator: `" °"` or `" mm"`.
    QString suffix;
    /// Digits a field shows and `text()` prints.
    int decimals{ 3 };

    /// The model value as a surface states it.
    [[nodiscard]] double toDisplay(double model) const noexcept
    {
        return model * scale;
    }

    /// A stated value back in the model's unit.
    [[nodiscard]] double toModel(double display) const noexcept
    {
        return display / scale;
    }

    /**
     * @brief Formats one model value in this unit, suffix included.
     *
     * @param model The value in the model's unit.
     * @return The number and its suffix, locale formatted.
     */
    [[nodiscard]] QString text(double model) const
    {
        const QLocale locale;
        return locale.toString(toDisplay(model), 'f', decimals) + suffix;
    }
};

/**
 * @brief The unit a joint value is stated in: degrees for a revolute degree of freedom, millimetres for a prismatic one.
 *
 * @details
 * - ONE PRODUCT DEFAULT, NOT A PREFERENCE: two surfaces stating one joint in two units was the defect this answers,
 *   and no consumer has asked for a per-panel picker (`G8`, `D10`). When one does, the picker changes the `UnitSpec`
 *   this function answers and every surface follows, because none of them states a scale of its own.
 *
 * @param type The degree of freedom's motion type.
 * @return The unit the product states that value in.
 */
[[nodiscard]] inline UnitSpec jointUnits(vn::robotics::kinematics::DofType type)
{
    if (type == vn::robotics::kinematics::DofType::PrismaticJoint) {
        return UnitSpec{ .scale = 1.0, .suffix = QStringLiteral(" mm"), .decimals = 3 };
    }
    return UnitSpec{ .scale = 180.0 / 3.14159265358979323846, .suffix = QStringLiteral(" °"), .decimals = 3 };
}

} // namespace robotstudio
