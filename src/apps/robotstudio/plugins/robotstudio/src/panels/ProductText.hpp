#pragma once

#include <QString>

#include <vine/String.hpp>
#include <vine/robotics/kinematics/Frame.hpp>
#include <vine/robotics/kinematics/KinematicsBase.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <robotstudio/kit/ScannerEdit.hpp>

namespace robotstudio
{

/**
 * @brief Gives Qt one of this product's strings.
 *
 * @details
 * - `vn::String` is UTF-8 and Qt takes the bytes, so this is the whole conversion a panel needs.
 * - The translation itself is written at the call site as `vn::appfw::translate(u8"robotstudio", u8"...")`: that call
 *   with two literals is what `lupdate` extracts, so a wrapper around it would keep the catalogue from being built.
 *
 * @param text The string to show.
 * @return The same text as a `QString`.
 */
QString productText(const vn::String& text);

/**
 * @brief The UTF-8 spelling of a Qt string: a command argument, or a sentence the product hands back to the framework.
 *
 * @details
 * - A form holds what the user typed as a `QString` and a command takes a `vn::String`; a sentence composed with
 *   `QString::arg` (a catalog `%1` template, as `Qt` spells placeholders) has to come back the same way. This is the ONE
 *   conversion between the two, so two surfaces cannot encode the same text differently (`G6`).
 *
 * @param text The text a field holds, or a sentence composed in Qt.
 * @return The same text, as the UTF-8 string the framework takes.
 */
vn::String commandText(const QString& text);

/**
 * @brief The kind of one joint: its motion type, not its name.
 *
 * @details
 * - One spelling for every surface that names a joint kind (the structure tree, the link info panel): two copies of
 *   this mapping would answer the same question differently the moment a frame type is added (`G1`).
 * - A surface that holds the TYPE rather than a frame - a field that lists the kinds creation offers - reads the same
 *   mapping through this overload, so the three words are never written twice (`G6`).
 *
 * @param type The joint's motion type.
 * @return The translated joint type.
 */
QString jointKindText(vn::robotics::kinematics::FrameType type);

/**
 * @brief The kind of one joint, read from the joint itself.
 *
 * @param joint The joint to name.
 * @return The translated joint type.
 */
QString jointKindText(const vn::robotics::kinematics::Frame& joint);

/**
 * @brief The kind of one device, as the product names it.
 *
 * @details
 * - ONE SPELLING PER KIND: the Backstage New page's entries and the properties panel's `Kind` row read this switch,
 *   so a kind cannot be "External axis" on one surface and "External Axis" on the other (`G1`, `G6`). The kit
 *   carries no UI text (it links neither Appfw nor Qt), so the words live on this side.
 * - It is the WORD for a kind, not a list of what can be built: which kinds a New entry offers is `kit::deviceKinds()`,
 *   and a kind that list does not carry gets no entry regardless of the label here (`2.23`).
 *
 * @param kind The device kind the model states.
 * @return The translated label; "Other" for a kind this product has no word for.
 */
QString deviceKindText(vn::robotics::workcell::DeviceKind kind);

/**
 * @brief The product's word for what one link of a scanner definition is.
 *
 * @details
 * - ONE SPELLING PER ROLE: the link list's kind cell and the link information panel's Optics page both read this
 *   switch, so an ordinary link cannot be "Standard" on one surface and "Link" on the other (`G1`, `G6`).
 * - `None` is called "Link" because that is what the link IS when no optical part names it: a role is a kind of link,
 *   not a property bolted on, and a link list that says "Standard" for an ordinary link would be naming the absence
 *   of something rather than the thing (`G12`).
 *
 * @param role The role the definition states.
 * @return The translated label.
 */
QString linkRoleText(kit::LinkRole role);

/**
 * @brief The product's word for one inverse-kinematics solver type.
 *
 * @details
 * - ONE SPELLING PER SOLVER: the device information page lists the types a definition may record, so the entries and
 *   any other surface that names a solver read this switch instead of writing the three words again (`G1`, `G6`).
 * - `None` is the model's "no preference recorded", not a solver; the word says so rather than inventing a name.
 *
 * @param type The solver type the model stores.
 * @return The translated label.
 */
QString ikSolverText(vn::robotics::kinematics::IKSolverType type);

} // namespace robotstudio
