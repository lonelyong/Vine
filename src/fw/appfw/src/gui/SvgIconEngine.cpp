#include "SvgIconEngine.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <mutex>
#include <utility>

#include <QCryptographicHash>
#include <QFile>
#include <QIconEngine>
#include <QImage>
#include <QPainter>
#include <QPainterStateGuard>
#include <QPixmap>
#include <QRectF>
#include <QSvgRenderer>

VN_APPFWGUI_NS_BEGIN

namespace detail
{

namespace
{

/// Largest invalid bound of the margin fraction: strictly below 0.5 so the artwork keeps a non-zero area.
constexpr double kMaxMarginExclusive = 0.5;

/// Opacity of a disabled icon; the vector engine keeps each SVG's own paint but fades it like stock icon disabled mode.
constexpr double kDisabledOpacity = 0.45;

/// Pixmaps up to this physical edge use supersampling, so small taskbar and title-bar icons get finer edge coverage.
constexpr int kSupersampleEdge   = 64;
constexpr int kSupersampleFactor = 4;

bool isValidMargin(double margin)
{
    return std::isfinite(margin) && margin >= 0.0 && margin < kMaxMarginExclusive;
}

std::unique_ptr<QSvgRenderer> makeRenderer(const QByteArray& source)
{
    auto renderer = std::make_unique<QSvgRenderer>(source);
    if (renderer->isValid()) {
        renderer->setAspectRatioMode(Qt::KeepAspectRatio);
    }
    return renderer;
}

QString makeKey(const QByteArray& source, double margin, const QString& name)
{
    const QByteArray digest = QCryptographicHash::hash(source, QCryptographicHash::Sha1).toHex();
    return QStringLiteral("vnsvg:%1:%2:%3").arg(QString::fromLatin1(digest), QString::number(margin, 'g', 9), name);
}

/**
 * @brief Vector QIconEngine over one SVG document.
 *
 * @details
 * - Renders from the stored source at the requested size and device pixel ratio on every call; it never caches a
 *   fixed-size bitmap, so QIcon keeps its vector behaviour.
 * - Antialiasing, aspect-preserving fit and the optional margin are applied in one render path shared by paint() and
 *   scaledPixmap(); the source is re-parsed for each clone so copied icons have independent renderers, while a mutex
 *   serializes the non-const QSvgRenderer::render call when copies share an engine.
 * - QIcon::Mode::Disabled fades the artwork (one opacity over the rendered SVG): the SVG's own paints are kept, while a
 *   greyed command item reads as disabled instead of staying visually identical to an enabled one.
 */
class SvgIconEngine final : public QIconEngine
{
  public:
    SvgIconEngine(QByteArray source, double margin, QString name)
      : source_(std::move(source))
      , margin_(margin)
      , name_(std::move(name))
      , renderer_(makeRenderer(source_))
      , key_(makeKey(source_, margin_, name_))
    {}

    SvgIconEngine(const SvgIconEngine& other)
      : QIconEngine(other)
      , source_(other.source_)
      , margin_(other.margin_)
      , name_(other.name_)
      , renderer_(makeRenderer(source_))
      , key_(other.key_)
    {}

    ~SvgIconEngine() override = default;

    void paint(QPainter* painter, const QRect& rect, QIcon::Mode mode, QIcon::State) override
    {
        renderInto(painter, QRectF(rect), mode);
    }

    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override
    {
        return scaledPixmap(size, mode, state, 1.0);
    }

    QPixmap scaledPixmap(const QSize& size, QIcon::Mode mode, QIcon::State, qreal scale) override
    {
        if (!isValid() || size.isEmpty() || scale <= 0.0) {
            return {};
        }
        const QSize physical(qMax(1, qRound(size.width() * scale)), qMax(1, qRound(size.height() * scale)));
        const int   factor = std::max(physical.width(), physical.height()) <= kSupersampleEdge ? kSupersampleFactor : 1;
        const QSize render_size = physical * factor;

        QImage image(render_size, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        {
            QPainter painter(&image);
            renderInto(&painter, QRectF(QPointF(0.0, 0.0), QSizeF(render_size)), mode);
        }
        if (factor > 1) {
            image = image.scaled(physical, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        }
        QPixmap pixmap = QPixmap::fromImage(image);
        pixmap.setDevicePixelRatio(scale);
        return pixmap;
    }

    QSize actualSize(const QSize& size, QIcon::Mode, QIcon::State) override
    {
        return isValid() ? size : QSize();
    }

    QIconEngine* clone() const override
    {
        return new SvgIconEngine(*this);
    }

    QString key() const override
    {
        return key_;
    }

    QString iconName() override
    {
        return name_;
    }

    bool isNull() override
    {
        return !isValid();
    }

  private:
    bool isValid() const
    {
        return renderer_ != nullptr && renderer_->isValid();
    }

    /// Insets @p bounds by the margin fraction on every edge and renders the SVG into the remaining area.
    void renderInto(QPainter* painter, const QRectF& bounds, const QIcon::Mode mode)
    {
        if (painter == nullptr || !isValid() || bounds.isEmpty()) {
            return;
        }
        const qreal  inset  = margin_ * std::min(bounds.width(), bounds.height());
        const QRectF target = bounds.adjusted(inset, inset, -inset, -inset);
        if (target.width() <= 0.0 || target.height() <= 0.0) {
            return;
        }
        const std::lock_guard<std::mutex> lock(render_mutex_);
        const QPainterStateGuard         guard(painter);
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
        if (mode == QIcon::Disabled) {
            painter->setOpacity(painter->opacity() * kDisabledOpacity);
        }
        renderer_->render(painter, target);
    }

    QByteArray                    source_;
    double                        margin_;
    QString                       name_;
    std::unique_ptr<QSvgRenderer> renderer_;
    QString                       key_;
    mutable std::mutex            render_mutex_;
};

} // namespace

QIcon makeSvgIcon(const QByteArray& svg, double margin, const QString& name)
{
    if (svg.isEmpty() || !isValidMargin(margin)) {
        return {};
    }
    auto engine = std::make_unique<SvgIconEngine>(svg, margin, name);
    if (engine->isNull()) {
        return {};
    }
    return QIcon(engine.release());
}

QIcon loadSvgIcon(const QString& path, double margin)
{
    if (path.isEmpty() || !isValidMargin(margin)) {
        return {};
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return makeSvgIcon(file.readAll(), margin, path);
}

QIcon loadIconFromPath(const QString& path)
{
    if (path.isEmpty()) {
        return {};
    }
    if (path.endsWith(QStringLiteral(".svg"), Qt::CaseInsensitive)) {
        return loadSvgIcon(path);
    }
    return QIcon(path);
}

} // namespace detail

VN_APPFWGUI_NS_END
