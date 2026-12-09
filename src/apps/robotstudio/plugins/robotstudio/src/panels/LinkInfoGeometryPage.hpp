#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <vector>

#include <QColor>
#include <QString>

#include <vine/String.hpp>
#include <vine/intrusive_ptr.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/models/Shape.hpp>
#include <vine/robotics/workcell/Collision.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Link.hpp>
#include <vine/robotics/workcell/Visual.hpp>
#include <robotstudio/kit/GeometryEdit.hpp>

#include "WheelGuard.hpp"

class QComboBox;
class QDoubleSpinBox;
class QGroupBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace robotstudio
{

class PlacementEdit;

/**
 * @brief One geometry page of the link information panel: a slot's table, the fields of the row it selects, and the
 *        one reading of "a shape at a placement" both pages share.
 *
 * @details
 * - A PAGE IS A SLOT, NOT A FLAG: the constructor names the slot this page lists, and the cells, the words, the
 *   material row and the verb the panel dispatches all follow from that name - no rule below asks "which page am I"
 *   at run time (`2.34`, `G1`, `G12`).
 * - IT OWNS NO DOCUMENT AND NO COMMAND: the page reads a link, states widgets and answers what its fields say
 *   (`source()`, `placement()`, `delta()`); the panel owns the document, the owner name and the verbs, and writes
 *   only after asking (`C8`, `2.37`).
 * - ONE ROW IS THE SUBJECT: the table is the list and the fields edit the row it selects, so Add appends and selects,
 *   Remove drops the row the user is on, and a commit states that row and nothing else (`2.34`).
 * - THE ROWS ARE KEPT WHILE THE LINK AND THE COUNT ARE: a pose change rewrites cells only, and the page never replaces
 *   a widget from inside a signal (`C17`, `P8`).
 * - A KIND THIS BUILD CANNOT CREATE IS STATED, NOT HIDDEN: the kind combo carries its family word as its own entry, the
 *   fields keep the stored shape, and picking a creatable kind converts the row (`2.36`, `RS19`).
 */
class LinkInfoGeometryPage {
  public:
    /// Which slot this page lists.
    enum class Slot : std::uint8_t
    {
        /// A drawn surface; it carries a library material.
        Visual,
        /// An approximation a check uses; it carries no material.
        Collision,
    };

    /// The widgets the page drives; `LinkInfoPanel.ui` owns them and the panel hands them over.
    struct Widgets {
        /// The slot's rows; column 0 is each row's index.
        QTreeWidget*    table{ nullptr };
        /// The sentence shown instead of an empty table.
        QLabel*         empty_label{ nullptr };
        /// The verb that appends the page's default geometry.
        QPushButton*    add{ nullptr };
        /// The verb that drops the selected row.
        QPushButton*    remove{ nullptr };
        /// The shape kind, in `kit::geometryTypes()` order.
        QComboBox*      kind{ nullptr };
        /// Width (a box), radius (a cylinder or a sphere).
        QDoubleSpinBox* size_x{ nullptr };
        /// Height (a box or a cylinder).
        QDoubleSpinBox* size_y{ nullptr };
        /// Depth (a box).
        QDoubleSpinBox* size_z{ nullptr };
        /// The caption of the file row, which hides with it.
        QLabel*         file_label{ nullptr };
        /// The path and its Browse button, which hide for a primitive.
        QWidget*        file_row{ nullptr };
        /// The path a file row reads.
        QLineEdit*      file_edit{ nullptr };
        /// Lets the user pick the file.
        QPushButton*    browse{ nullptr };
        /// The sentence stating what the chosen kind reads.
        QLabel*         hint{ nullptr };
        /// The group the page's six placement numbers are placed in.
        QGroupBox*      placement_group{ nullptr };
        /// The library entry a visual's material is assigned through; null for a slot that carries none.
        QComboBox*      material{ nullptr };
    };

    /// One row as the page reads it: the shape it holds and where it sits, in the kit's own placement vocabulary.
    struct SlotGeometry {
        /// The row's shape; null when the row carries none.
        vn::intrusive_ptr<vn::models::Shape> shape;
        /// The body's placement in the link's base frame.
        robotstudio::kit::GeometryPlacement placement;
    };

    /// What the fields state that the row they edit does not.
    struct Delta {
        /// The kind is a different table row (or none, for a kind this build cannot create).
        bool kind{ false };
        /// A primitive states dimensions the row does not hold.
        bool size{ false };
        /// A file row states a path (the model keeps none, so a stated path is always an edit).
        bool file{ false };
        /// The offset or the rotation differs from the row's.
        bool placement{ false };

        /// Whether the shape the row stores has to be built again.
        [[nodiscard]] bool shapeChanged() const noexcept
        {
            return kind || size || file;
        }

        /// Whether anything at all would be written.
        [[nodiscard]] bool any() const noexcept
        {
            return shapeChanged() || placement;
        }
    };

    /**
     * @brief Builds one page over the widgets the .ui file created, and puts the six placement numbers in its group.
     *
     * @param slot    Which slot the page lists.
     * @param widgets The page's widgets; borrowed, owned by the panel's widget tree.
     */
    explicit LinkInfoGeometryPage(Slot slot, const Widgets& widgets);

    /// Fired when a field of the selected row was committed; true when the panel installed a change.
    std::function<bool()> on_edited;
    /// Fired when the user asks for the page's default geometry; true when the panel appended one.
    std::function<bool()> on_added;
    /// Fired when the user asks to drop the selected row; true when the panel removed it.
    std::function<bool()> on_removed;

  public:
    /// Which slot this page lists.
    [[nodiscard]] Slot slot() const noexcept
    {
        return slot_;
    }

    /// Whether the page's fields may install an edit (a scene's device is shown, never written).
    [[nodiscard]] bool isEditable() const noexcept
    {
        return editable_;
    }

    /// The number of rows the table carries.
    [[nodiscard]] int rowCount() const;

    /// The row the table selects, or -1 when none is.
    [[nodiscard]] int selectedRow() const;

    /**
     * @brief Selects one row the way a click does.
     *
     * @param row The row to select.
     */
    void select(int row);

    /// The row a rebuild selects again; 0 when none was named.
    [[nodiscard]] int keptRow() const noexcept
    {
        return kept_row_;
    }

    /// Names the row a rebuild selects again - what Add and Remove set to the index the user is on next.
    void keepRow(int row) noexcept
    {
        kept_row_ = row;
    }

    /**
     * @brief States the table, its cells and the selected row's fields from the shown link.
     *
     * @details
     * - THE ROWS ARE KEPT WHILE THE DEVICE, THE LINK AND THE COUNT ARE: a pose change rewrites cells only, and a
     *   different link rebuilds the rows and selects the one the page was on, clamped to the list.
     * - THE FIELDS ARE RESTATED WHEN THE MODEL MOVED UNDER THEM, never merely because a refresh happened, so a draft
     *   survives another surface's edit (`2.31`).
     * - THE PAGE ADOPTS THE LINK BEFORE IT STATES A ROW: stating a row reads it back through this identity, so a page
     *   that read first would stop outside the row it was reading.
     *
     * @param device   The device owning the link; its library fills the material combo.
     * @param link     The link to show.
     * @param editable Whether this document IS the definition.
     */
    void state(const vn::robotics::workcell::Device& device, const vn::robotics::workcell::Link& link, bool editable);

    /// Empties the page: there is no link to show.
    void clear();

    /// States the selected row's geometry in the fields again: the answer to a refused edit.
    void stateFields();

    /**
     * @brief The geometry of the row the table selects.
     *
     * @details
     * - This is the one place that knows a visual and a collision are two roles of one geometry: the page states a row
     *   index, and the answer is the same pair - a shape and a placement - whichever list carries it (`G1`, `G13`).
     *
     * @return The row's geometry; nothing when no link is shown, no row is selected, or the index is outside the list.
     */
    [[nodiscard]] std::optional<SlotGeometry> geometry() const;

    /**
     * @brief What the fields state that the row they edit does not.
     *
     * @param slot The row the fields describe.
     * @return Which parts of the geometry moved.
     */
    [[nodiscard]] Delta delta(const SlotGeometry& slot) const;

    /// The source the fields state, in the kit's own vocabulary.
    [[nodiscard]] robotstudio::kit::GeometrySource source() const;

    /// The placement the fields state, in the link's base frame.
    [[nodiscard]] robotstudio::kit::GeometryPlacement placement() const;

    /// Whether the chosen kind is a file row, whose edit the panel dispatches as the command that reads it.
    [[nodiscard]] bool statesFile() const noexcept;

    /// The geometry Add appends: the table's first kind at the product's default size (a null source for an empty table).
    [[nodiscard]] static robotstudio::kit::GeometrySource defaultSource();

    /**
     * @brief States a kind in the fields without committing it.
     *
     * @param token The row's stable token (`box`, `mesh`, ...); an unknown token changes nothing.
     */
    void putKind(const vn::String& token);

    /**
     * @brief States a path in the fields without committing it.
     *
     * @param file The path to show.
     */
    void putFile(const vn::String& file);

    /**
     * @brief States dimensions in the fields without committing them.
     *
     * @param x Width or radius, millimetres.
     * @param y Height, millimetres.
     * @param z Depth, millimetres.
     */
    void putSize(double x, double y, double z);

    /**
     * @brief States a placement in the fields without committing it.
     *
     * @param offset  The offset, millimetres.
     * @param degrees The extrinsic-XYZ rotation, degrees.
     */
    void putPlacement(const vn::math::Vec3d& offset, const vn::math::Vec3d& degrees);

    /// The library entry the material combo offers; empty for a page without one.
    [[nodiscard]] QString materialChoice() const;

    /**
     * @brief Puts one library entry into the material combo.
     *
     * @param name The entry's shown name; an unknown one leaves no entry.
     */
    void setMaterialChoice(const QString& name);

  private:
    /// The values one kind keeps while another is shown, so switching away and back does not throw them away.
    struct Draft {
        vn::math::Vec3d size_mm{ 0.0, 0.0, 0.0 };
        QString         file;
    };

    /// Switches the fields to one row of `kit::geometryTypes()`, remembering the values the row being left holds.
    void selectKind(const robotstudio::kit::GeometryTypeInfo* row);

    /// The combo index one kind occupies, or -1 (0 for the stored kind's own entry when it stated one).
    [[nodiscard]] int menuIndex(const robotstudio::kit::GeometryTypeInfo* row) const;

    /// The geometry one row holds, or nothing when the link has no such row.
    [[nodiscard]] std::optional<SlotGeometry> slotAt(int row) const;

    /// A user picked a row: the fields state it and the page's verbs follow.
    void onPicked(QTreeWidgetItem* current);

    /// Enables the fields the chosen kind reads and states what each one means.
    void updateFields();

    /// Whether the model moved the selected row's geometry since the fields were filled.
    [[nodiscard]] bool fieldsAreStale() const;

    /// Fills the material combo with the device's library, keeping the user's pending choice.
    std::map<QString, QColor> fillMaterialCombo(const vn::robotics::workcell::Device& device);

    /// Puts the selected row's library entry into the combo.
    void syncMaterialChoice();

    /// Enables the page's verbs for the shown document and row.
    void stateActions();

    /// States one visual row: the kind its shape states and the library entry it draws with.
    void stateVisualCells(QTreeWidgetItem& item, const vn::robotics::workcell::Visual& visual) const;

    /// States one collision row: kind, size, offset and rotation.
    void stateCollisionCells(QTreeWidgetItem& item, const vn::robotics::workcell::Collision& body) const;

    /// Lets the user pick a file for the chosen kind; the page stores the path and never reads it.
    void pickFile();

  private:
    /// Which slot this page lists; every rule below follows from it.
    Slot                                    slot_{ Slot::Visual };
    /// The widgets the panel handed over; borrowed, owned by the panel's widget tree.
    Widgets                                 widgets_;
    /// The six numbers that place the geometry; the group's layout owns it.
    PlacementEdit*                          placement_{ nullptr };
    /// Swallows the wheel over the page's numbers: a scroll through the dock never edits a definition.
    WheelGuard                              guard_;

    /// The device and link the rows were built for: identity is by pointer and name, because a definition install
    /// replaces the links while the device object and the names survive. `shown_link_` is the object to read now; the
    /// page adopts it on every state, before it reads a row through it.
    const vn::robotics::workcell::Device*   shown_device_{ nullptr };
    const vn::robotics::workcell::Link*     shown_link_{ nullptr };
    QString                                 shown_link_name_;
    std::size_t                             shown_count_{ 0 };
    /// The row a rebuild selects again: the page's one carried state.
    int                                     kept_row_{ 0 };

    /// The row the fields state, or -1 when none is selected.
    int                                     row_{ -1 };
    /// The kind the combo names, or null for a stored kind this build cannot create.
    const robotstudio::kit::GeometryTypeInfo* current_{ nullptr };
    /// The values typed for each kind.
    std::map<const robotstudio::kit::GeometryTypeInfo*, Draft> memory_;
    /// The kind combo's entries, in its order; null marks the stored kind's own (non-committing) entry.
    std::vector<const robotstudio::kit::GeometryTypeInfo*> menu_;
    /// What the stated row held when the fields were filled, so a refresh can tell the model moved under them.
    const vn::models::Shape*                stated_shape_{ nullptr };
    std::optional<vn::math::Vec3d>          stated_size_;
    robotstudio::kit::GeometryPlacement     stated_placement_;
    /// The library colours the material column shows, by the entry's shown name.
    std::map<QString, QColor>               swatches_;

    /// Whether this document IS the definition the page may install into.
    bool                                    editable_{ false };
};

} // namespace robotstudio
