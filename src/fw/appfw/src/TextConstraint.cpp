#include "TextConstraint.hpp"

#include <QString>
#include <QTextBoundaryFinder>

#include "TextConversion.hpp"

VN_APPFW_NS_BEGIN

namespace detail
{

int graphemeClusterCount(const String& text)
{
    const QString              qtext = toQString(text);
    QTextBoundaryFinder        finder(QTextBoundaryFinder::Grapheme, qtext);
    int                        count = 0;
    while (finder.toNextBoundary() >= 0) {
        ++count;
    }
    return count;
}

QRegularExpression compileWholeTextPattern(const String& pattern)
{
    if (pattern.empty()) {
        // A default-constructed expression is valid and matches every text, which is the answer "no pattern".
        return {};
    }
    return QRegularExpression(QRegularExpression::anchoredPattern(toQString(pattern)));
}

bool matchesTextPattern(const QRegularExpression& pattern, const String& text)
{
    return pattern.match(toQString(text)).hasMatch();
}

} // namespace detail

VN_APPFW_NS_END
