#include "TextShape.hpp"

#include <QString>
#include <QTextBoundaryFinder>

VN_APPFW_NS_BEGIN

namespace detail
{

namespace
{

/**
 * @brief Converts a framework string to the Qt text the boundary finder and the pattern engine take.
 */
QString toQString(const String& value)
{
    return QString::fromStdU16String(value.toUtf16());
}

} // namespace

int graphemeCount(const String& text)
{
    const QString              qtext = toQString(text);
    QTextBoundaryFinder        finder(QTextBoundaryFinder::Grapheme, qtext);
    int                        count = 0;
    while (finder.toNextBoundary() >= 0) {
        ++count;
    }
    return count;
}

QRegularExpression compileWholeStringPattern(const String& pattern)
{
    if (pattern.empty()) {
        // A default-constructed expression is valid and matches every text, which is the answer "no pattern".
        return {};
    }
    return QRegularExpression(QRegularExpression::anchoredPattern(toQString(pattern)));
}

bool matchesWholeString(const QRegularExpression& pattern, const String& text)
{
    return pattern.match(toQString(text)).hasMatch();
}

} // namespace detail

VN_APPFW_NS_END
