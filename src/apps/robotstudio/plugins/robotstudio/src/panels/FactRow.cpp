#include "FactRow.hpp"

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

FactRow addFactRow(QWidget* parent, QGridLayout& grid, int row, const vn::String& caption)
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

void hideFact(FactRow& row)
{
    if (row.caption == nullptr || row.value == nullptr) {
        return;
    }
    row.value->clear();
    row.caption->hide();
    row.value->hide();
}

void showFact(FactRow& row, const QString& text)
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

void showFact(FactRow& row, const vn::String& text)
{
    showFact(row, productText(text));
}

void showFact(FactRow& row, std::size_t count)
{
    showFact(row, QString::number(static_cast<qulonglong>(count)));
}

void hideFacts(std::span<FactRow> rows)
{
    for (FactRow& row : rows) {
        hideFact(row);
    }
}

const FactRow* findFact(std::span<const FactRow> rows, const char* caption)
{
    const QString wanted = productText(vn::appfw::translate("robotstudio", caption));
    for (const FactRow& row : rows) {
        if (row.caption != nullptr && row.caption->text() == wanted) {
            return &row;
        }
    }
    return nullptr;
}

bool factVisible(const FactRow& row)
{
    return row.value != nullptr && !row.value->isHidden();
}

QString factText(const FactRow& row)
{
    return row.value != nullptr ? row.value->text() : QString();
}

} // namespace robotstudio
