#pragma once

#include <cstddef>
#include <span>

#include <QGridLayout>
#include <QLabel>
#include <QString>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/appfw/Translation.hpp>

#include "ProductText.hpp"

namespace robotstudio
{

/**
 * @brief One read-only "caption + value" row: the unit a fact panel is made of.
 *
 * @details
 * - A FACT PANEL SHOWS FACTS AND NOTHING ELSE: the caption is the model's vocabulary and the value is what the
 *   document answers right now, so the row owns no state of its own. The one rule the row carries is what to do with
 *   a fact the document does not have: HIDE THE ROW rather than delete it (a widget created once is never replaced
 *   from inside a signal, `C17`), and show it again with a text the next refresh brings.
 * - ONE DEFINITION, TWO PANELS: `SceneObjectInfoPanel` and `LinkInfoPanel` both show such rows; a second copy of the
 *   hide/show rule or of the caption lookup would make the two answer "which fact is shown" differently the first
 *   time one of them changes (`G1`, `G5`, `G6`).
 * - The caption is stored as the TRANSLATED label, and `findFact()` translates the English source before comparing,
 *   so a test seam that names `"Name"` keeps working in every language.
 */
struct FactRow {
    /// The translated caption; null for a field no page was built for.
    QLabel* caption{ nullptr };
    /// The value; null for a field no page was built for.
    QLabel* value{ nullptr };
};

/**
 * @brief Creates one caption/value row in a grid.
 *
 * @param parent  The widget the labels belong to.
 * @param grid    The grid the row is added to.
 * @param row     The grid row to fill.
 * @param caption The translated caption (the caller's `translate()` result).
 * @return The row; its value starts empty and hidden until a fact is shown.
 */
inline FactRow addFactRow(QWidget* parent, QGridLayout& grid, int row, const vn::String& caption)
{
    FactRow fact;
    fact.caption = new QLabel(productText(caption), parent);
    fact.value   = new QLabel(parent);
    fact.value->setTextInteractionFlags(Qt::TextSelectableByMouse);
    fact.caption->hide();
    fact.value->hide();
    grid.addWidget(fact.caption, row, 0, Qt::AlignRight | Qt::AlignVCenter);
    grid.addWidget(fact.value, row, 1);
    return fact;
}

/**
 * @brief Hides one row and clears its value: the panel has no fact for it right now.
 *
 * @param row The row to hide.
 */
inline void hideFact(FactRow& row)
{
    if (row.caption == nullptr || row.value == nullptr) {
        return;
    }
    row.value->clear();
    row.caption->hide();
    row.value->hide();
}

/**
 * @brief Shows one fact.
 *
 * @param row  The row to show; a null row (a field with no page) is ignored.
 * @param text The fact's text; an empty one hides the row, because a row that carries nothing is not a fact.
 */
inline void showFact(FactRow& row, const QString& text)
{
    if (row.caption == nullptr || row.value == nullptr) {
        return;
    }
    if (text.isEmpty()) {
        hideFact(row);
        return;
    }
    row.value->setText(text);
    row.caption->show();
    row.value->show();
}

/**
 * @brief Shows one fact stated by the document, or hides the row when the document has none.
 *
 * @param row  The row to show.
 * @param text The fact; an empty string hides the row, so a caller does not have to test it first.
 */
inline void showFact(FactRow& row, const vn::String& text)
{
    showFact(row, productText(text));
}

/**
 * @brief Shows one counted fact.
 *
 * @param row   The row to show.
 * @param count The number to state.
 */
inline void showFact(FactRow& row, std::size_t count)
{
    showFact(row, QString::number(static_cast<qulonglong>(count)));
}

/**
 * @brief Hides every row of one panel.
 *
 * @param rows The panel's rows.
 */
inline void hideFacts(std::span<FactRow> rows)
{
    for (FactRow& row : rows) {
        hideFact(row);
    }
}

/**
 * @brief The row whose caption is the translated form of an English source caption.
 *
 * @param rows    The panel's rows.
 * @param caption The English source caption (`"Name"`, `"Parent joint"`, ...), as `lupdate` extracted it.
 * @return The row, or null when the panel has no such row.
 */
[[nodiscard]] inline const FactRow* findFact(std::span<const FactRow> rows, const char* caption)
{
    const QString wanted = productText(vn::appfw::translate("robotstudio", caption));
    for (const FactRow& row : rows) {
        if (row.caption != nullptr && row.caption->text() == wanted) {
            return &row;
        }
    }
    return nullptr;
}

/**
 * @brief Whether one row carries a fact right now.
 *
 * @param row The row to ask about.
 * @return true when the row is shown.
 */
[[nodiscard]] inline bool factVisible(const FactRow& row)
{
    return row.value != nullptr && !row.value->isHidden();
}

/**
 * @brief The text one row carries right now.
 *
 * @param row The row to read.
 * @return Its value's text; empty for a hidden or null row.
 */
[[nodiscard]] inline QString factText(const FactRow& row)
{
    return row.value != nullptr ? row.value->text() : QString();
}

} // namespace robotstudio
