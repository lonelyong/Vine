#pragma once

#include <QFont>
#include <QFrame>
#include <QLabel>
#include <QPalette>
#include <QString>
#include <QWidget>

#include <vine/String.hpp>

namespace meshstudio::panelstyle
{

/**
 * @brief Shared presentation helpers for MeshStudio's dock panels.
 *
 * @details
 * - One place for the panel margins, section headers, muted captions and value labels, so the three panels read as
 *   one family instead of three slightly different grids.
 * - Everything is palette-driven: no fixed colours, so light and dark themes both stay legible.
 */

/// Converts a Vine UTF-8 string to QString.
inline QString textOf(const vn::String& text)
{
    return QString::fromUtf8(reinterpret_cast<const char*>(text.data()), static_cast<int>(text.size()));
}

/// Paints @p label with the palette's muted text colour (captions and secondary facts).
inline void setSecondary(QLabel* label)
{
    QPalette palette = label->palette();
    palette.setColor(QPalette::WindowText, palette.color(QPalette::PlaceholderText));
    label->setPalette(palette);
}

/// A bold section heading at the top of a panel section.
inline QLabel* sectionLabel(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    QFont font  = label->font();
    font.setBold(true);
    label->setFont(font);
    return label;
}

/// A muted field caption (for example "Vertices" or "Type").
inline QLabel* captionLabel(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    setSecondary(label);
    return label;
}

/// A selectable, word-wrapping value label.
inline QLabel* valueLabel(QWidget* parent)
{
    auto* label = new QLabel(parent);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return label;
}

/// A subtle horizontal rule between panel sections.
inline QFrame* divider(QWidget* parent)
{
    auto* line = new QFrame(parent);
    line->setFrameShape(QFrame::HLine);
    line->setFrameShadow(QFrame::Plain);
    QPalette palette = line->palette();
    palette.setColor(QPalette::WindowText, palette.color(QPalette::Mid));
    line->setPalette(palette);
    return line;
}

} // namespace meshstudio::panelstyle
