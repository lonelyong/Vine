#pragma once

#include <array>
#include <cstddef>

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QString>
#include <QTabWidget>
#include <QTreeWidget>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/robotics/workcell/Device.hpp>

#include "PanelBase.hpp"

namespace robotstudio
{

/**
 * @brief `robotstudio.dock.info`: one device definition's own facts - identity, misc parameters, measurement volume.
 *
 * @details
 * - THE PANEL IS THE REFERENCE BUILDER'S DEVICE INFORMATION SURFACE (`2.45`), and its name says exactly what it
 *   holds: the facts of ONE DEVICE rather than of a link or a scene object. The subject is a device document's own
 *   definition, or the picture's selected instance in a scene, so it reads the same `PanelBase::builderDevice()` as
 *   the link and material panels and follows the same selection. A scene instance is a workcell object with no
 *   definition to install, so its fields are read-only, exactly like the material library.
 * - THREE PAGES, ONE SUBJECT: `Metadata` states the fixed identity/product/version fields (`DeviceMetadata`) and the
 *   solver preference a motion device records; `Parameters` states the free key/value map a package round-trips;
 *   `Measurement` states the volume a SCANNER measures through (its origin frame and three view planes), and exists
 *   only for a scanner definition because no other kind stores one (`2.46`). All three are definition content and all
 *   three are written through the document's whole-value verbs (`setMetadata`, `setAdditionalParameters`,
 *   `setMeasurementParameters`), so a field the page does not show survives the edit (`G1`, `G4`).
 * - EVERY EDIT IS ONE DEFINITION INSTALL: the verbs clone the definition, change it and hand a complete new one to
 *   `Device::init()` (`2.16`), so a refused edit leaves the live device untouched. The fields commit on
 *   `editingFinished`, the table on a cell that finished editing and the measurement page on a finished plane number;
 *   a commit that states what the definition already carries answers `changed == false` and does not dirty the
 *   document.
 * - THE REBUILD RESTATES AND NEVER REPLACES: a commit announces one content change, which reaches `rebuild()` from
 *   inside the widget's own signal; the rows are kept and their text is rewritten (`C17`, `P8`). The parameter row a
 *   user selected is kept BY KEY across that refresh.
 * - A FIELD THE MODEL DOES NOT CARRY IS NOT INVENTED (`G4`): the length unit is normalized to millimetres on load and
 *   the save's unit is an export option, so no editable unit field exists; the device's display name is the scene
 *   object's name, not `metadata.name`.
 */
class DeviceInfoPanel final : public PanelBase {
  public:
    /**
     * @brief Builds the panel.
     *
     * @param parent Passed to the panel's widget; a dock re-parents it when it takes the panel over.
     */
    explicit DeviceInfoPanel(QWidget* parent = nullptr);

  public:
    /**
     * @brief Whether the shown document is a definition the fields may write.
     *
     * @return true for a device document; false for a scene instance and for no document.
     */
    bool editable() const;

    /**
     * @brief The text one editable metadata field shows.
     *
     * @param caption The English source caption (`"Name"`, `"Serial number"`, ...), as `lupdate` extracted it.
     * @return The field's text; empty for a caption this page has no field for.
     */
    QString fieldText(const char* caption) const;

    /**
     * @brief Puts text into one editable metadata field without committing it.
     *
     * @param caption The English source caption.
     * @param text    The text to show in the field.
     */
    void putFieldText(const char* caption, const QString& text);

    /// Commits the metadata fields the way a finished field edit does.
    void commitFields();

    /// Whether the IK solver row is stated for the shown device (a motion device only).
    bool ikFieldVisible() const;

    /// The IK combo's current index.
    int ikTypeIndex() const;

    /**
     * @brief Selects one IK solver and commits, the way picking an entry does.
     *
     * @param index The entry's index in the combo.
     */
    void selectIkType(int index);

    /// Number of parameter rows.
    int parameterCount() const;

    /**
     * @brief One cell of the parameter table.
     *
     * @param row    The row.
     * @param column 0 is the key, 1 the value.
     * @return The cell's text; empty for a row that does not exist.
     */
    QString parameterCell(int row, int column) const;

    /**
     * @brief Writes one parameter cell and commits, the way a finished cell edit does.
     *
     * @param row    The row.
     * @param column 0 is the key, 1 the value.
     * @param text   The text to store.
     */
    void setParameterCell(int row, int column, const QString& text);

    /// Appends an empty parameter row.
    void addParameterRow();

    /**
     * @brief Removes one parameter row and commits.
     *
     * @param row The row to remove.
     */
    void removeParameterRow(int row);

    /// Whether the Measurement page is offered for the shown device (a scanner definition only).
    bool measurementVisible() const;

    /// How many origin-frame entries the Measurement page lists ("None" included).
    int measurementOriginCount() const;

    /**
     * @brief The text of one origin-frame entry.
     *
     * @param index The entry's index.
     * @return The entry's text; empty for an index the combo does not hold.
     */
    QString measurementOriginText(int index) const;

    /// The selected origin-frame entry.
    int measurementOriginIndex() const;

    /**
     * @brief Selects one origin frame and commits, the way picking an entry does.
     *
     * @param index The entry's index in the combo.
     */
    void selectMeasurementOrigin(int index);

    /**
     * @brief One number of one view plane.
     *
     * @param row    The plane: 0 near, 1 best, 2 far.
     * @param column 0 width, 1 height, 2 distance.
     * @return The value; 0 for a cell the page does not hold.
     */
    double measurementNumber(int row, int column) const;

    /**
     * @brief Writes one view-plane number and commits, the way a finished field does.
     *
     * @param row    The plane.
     * @param column The number.
     * @param value  The value to store.
     */
    void setMeasurementNumber(int row, int column, double value);

  protected:
    void rebuild() override;

    void onViewStateChanged() override;

  private:
    /// Every editable metadata field; the order is the order the page lays them out in.
    enum class Field : std::size_t
    {
        Id,
        Name,
        Description,
        Serial,
        Manufacturer,
        Author,
        Model,
        Version,
        Count,
    };

    /**
     * @brief The translated caption of one field.
     *
     * @param field The field.
     * @return Its caption.
     */
    static vn::String captionOf(Field field);

    /**
     * @brief The metadata member one field edits.
     *
     * @param metadata The metadata value being composed.
     * @param field    The field.
     * @return The member the field writes.
     */
    static vn::String& metadataField(vn::robotics::workcell::DeviceMetadata& metadata, Field field);

    /**
     * @brief The field widget whose caption is an English source caption.
     *
     * @param caption The English source caption.
     * @return The widget, or null when the page has no such field.
     */
    QLineEdit* fieldWidget(const char* caption) const;

    /// Composes the page's fields into one metadata value and writes it through the document's verb.
    void commitMetadata();

    /// Composes the parameter table into one map and writes it through the document's verb.
    void commitParameters();

    /// Composes the origin frame and the nine plane numbers into one volume and writes it through the verb.
    void commitMeasurement();

    /// States the metadata page from one device, enabling the fields when it is a definition this document owns.
    void stateFields(const vn::robotics::workcell::Device* device, bool editable);

    /// States the parameter table from one device, keeping the selected row by key.
    void stateParameters(const vn::robotics::workcell::Device* device, bool editable);

    /**
     * @brief States the Measurement page from one device, offering it only for a scanner definition.
     *
     * @param device   The shown device; null shows the empty page.
     * @param editable Whether this document owns the definition.
     */
    void stateMeasurement(const vn::robotics::workcell::Device* device, bool editable);

    /**
     * @brief The map the parameter table states right now.
     *
     * @param valid Whether every key is non-empty and unique; false when OK must not be written.
     * @return The map; a row with an empty key is skipped.
     */
    vn::robotics::workcell::DeviceData::AdditionalParameters parameterMap(bool& valid) const;

    std::array<QLineEdit*, static_cast<std::size_t>(Field::Count)> fields_{};

    QTabWidget* tabs_{ nullptr };

    QLabel*      kind_{ nullptr };
    QLabel*      joint_count_{ nullptr };
    QLabel*      created_{ nullptr };
    QLabel*      modified_{ nullptr };
    QLabel*      ik_caption_{ nullptr };
    QComboBox*   ik_{ nullptr };

    QWidget*     parameters_page_{ nullptr };
    QTreeWidget* parameters_{ nullptr };
    QPushButton* add_parameter_{ nullptr };
    QPushButton* remove_parameter_{ nullptr };

    /// The three view planes in the order the model names them, and their three numbers in display order.
    static constexpr std::size_t kPlaneCount  = 3;
    static constexpr std::size_t kNumberCount = 3;

    QWidget*                   measurement_page_{ nullptr };
    QComboBox*                 origin_{ nullptr };
    std::array<std::array<QDoubleSpinBox*, kNumberCount>, kPlaneCount> planes_{};

    /// The device the page currently states; a different one (a selection switch) rebuilds, a pose does not.
    const vn::robotics::workcell::Device* shown_device_{ nullptr };
    /// The parameter row a user selected, kept across a rebuild.
    QString selected_key_;
    /// True while the page is filled or the table is composed, so a write-back is not taken as an edit.
    bool updating_{ false };
};

} // namespace robotstudio
