#include <gtest/gtest.h>

#include <limits>

#include <QFile>
#include <QIcon>
#include <QImage>
#include <QPainter>
#include <QPixmap>
#include <QSize>
#include <QTransform>

#include <vine/appfw/gui/Icon.hpp>

namespace guifw = vn::appfw::gui;

namespace
{

/// A flat full-bleed red square: every inside pixel is opaque red and every margin pixel is transparent.
vn::String redSquareSvg()
{
    return vn::String(
      u8R"SVG(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24"><rect width="24" height="24" fill="#FF0000"/></svg>)SVG");
}

bool isTransparent(const QImage& image, int x, int y)
{
    return qAlpha(image.pixel(x, y)) == 0;
}

bool isOpaqueRed(const QImage& image, int x, int y)
{
    const QRgb pixel = image.pixel(x, y);
    return qAlpha(pixel) == 255 && qRed(pixel) == 255 && qGreen(pixel) == 0 && qBlue(pixel) == 0;
}

} // namespace

TEST(IconTest, InlineSvgIconKeepsVectorRenderingAtRequestedSizeAndDevicePixelRatio)
{
    const guifw::Icon icon = guifw::Icon::fromSvg(redSquareSvg());
    ASSERT_FALSE(icon.isNull());

    const QPixmap small = icon.value().pixmap(QSize(16, 16));
    const QPixmap large = icon.value().pixmap(QSize(128, 128));
    ASSERT_EQ(small.size(), QSize(16, 16));
    ASSERT_EQ(large.size(), QSize(128, 128));
    EXPECT_TRUE(isOpaqueRed(small.toImage(), 8, 8));
    EXPECT_TRUE(isOpaqueRed(large.toImage(), 64, 64));

    // QIcon asks the vector engine for 32 logical pixels at 2x, and the engine answers a 64 px image carrying DPR 2.
    const QPixmap scaled = icon.value().pixmap(QSize(32, 32), 2.0);
    ASSERT_EQ(scaled.size(), QSize(64, 64));
    EXPECT_DOUBLE_EQ(scaled.devicePixelRatio(), 2.0);
    EXPECT_TRUE(isOpaqueRed(scaled.toImage(), 32, 32));
}

TEST(IconTest, IconMarginScalesWithTheRequestedSize)
{
    guifw::IconOptions options;
    options.margin = 0.25;
    const guifw::Icon icon = guifw::Icon::fromSvg(redSquareSvg(), options);
    ASSERT_FALSE(icon.isNull());

    const QImage large = icon.value().pixmap(QSize(100, 100)).toImage().convertToFormat(QImage::Format_ARGB32);
    ASSERT_EQ(large.size(), QSize(100, 100));
    EXPECT_TRUE(isTransparent(large, 0, 0));
    EXPECT_TRUE(isTransparent(large, 20, 20));
    EXPECT_TRUE(isOpaqueRed(large, 50, 50));
    EXPECT_TRUE(isTransparent(large, 99, 99));

    // The same 25 % margin at 20 px leaves a 5 px border rather than the 25 px border of the 100 px render.
    const QImage small = icon.value().pixmap(QSize(20, 20)).toImage().convertToFormat(QImage::Format_ARGB32);
    EXPECT_TRUE(isTransparent(small, 2, 2));
    EXPECT_TRUE(isOpaqueRed(small, 10, 10));
    EXPECT_TRUE(isTransparent(small, 17, 17));
}

TEST(IconTest, InvalidMarginAnswersANullIcon)
{
    const vn::String svg = redSquareSvg();
    for (const double margin : { 0.5, -0.1, std::numeric_limits<double>::quiet_NaN() }) {
        guifw::IconOptions options;
        options.margin = margin;
        EXPECT_TRUE(guifw::Icon::fromSvg(svg, options).isNull()) << "margin " << margin;
    }
}

TEST(IconTest, NonSquareSvgArtworkIsAspectFitIntoTheSquareSlot)
{
    const guifw::Icon icon = guifw::Icon::fromSvg(vn::String(
      u8R"SVG(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 12"><rect width="24" height="12" fill="#FF0000"/></svg>)SVG"));
    ASSERT_FALSE(icon.isNull());

    const QImage image = icon.value().pixmap(QSize(48, 48)).toImage().convertToFormat(QImage::Format_ARGB32);
    EXPECT_TRUE(isTransparent(image, 24, 4)) << "the top band stays empty";
    EXPECT_TRUE(isOpaqueRed(image, 24, 24)) << "the artwork is centred vertically";
    EXPECT_TRUE(isTransparent(image, 24, 44)) << "the bottom band stays empty";
}

TEST(IconTest, PaintHonoursTheMarginAndRestoresTheCallerPainterState)
{
    guifw::IconOptions options;
    options.margin = 0.25;
    const guifw::Icon icon = guifw::Icon::fromSvg(redSquareSvg(), options);
    ASSERT_FALSE(icon.isNull());

    QImage image(80, 80, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, false);
    QTransform transform;
    transform.translate(8.0, 8.0);
    painter.setTransform(transform);
    icon.value().paint(&painter, QRect(0, 0, 64, 64));

    // The engine's own hint changes stay inside its paint call; the caller's state is untouched.
    EXPECT_FALSE(painter.testRenderHint(QPainter::Antialiasing));
    EXPECT_EQ(painter.transform(), transform);
    painter.end();

    const QImage rendered = image.convertToFormat(QImage::Format_ARGB32);
    EXPECT_TRUE(isTransparent(rendered, 14, 14)) << "the outer 16 px of the 64 px slot stay transparent";
    EXPECT_TRUE(isOpaqueRed(rendered, 40, 40)) << "the inset artwork is drawn at the painter's offset";
}

TEST(IconTest, DisabledModeFadesTheSvgArtwork)
{
    const guifw::Icon icon = guifw::Icon::fromSvg(redSquareSvg());
    ASSERT_FALSE(icon.isNull());

    const QImage normal = icon.value().pixmap(QSize(32, 32), QIcon::Normal, QIcon::Off).toImage().convertToFormat(QImage::Format_ARGB32);
    const QImage disabled = icon.value().pixmap(QSize(32, 32), QIcon::Disabled, QIcon::Off).toImage().convertToFormat(QImage::Format_ARGB32);
    ASSERT_EQ(qAlpha(normal.pixel(16, 16)), 255);
    const int disabled_alpha = qAlpha(disabled.pixel(16, 16));
    EXPECT_GT(disabled_alpha, 0);
    EXPECT_LT(disabled_alpha, 200) << "a disabled icon must fade so a greyed command differs from an enabled one";

    // paint() honours the same mode and still keeps the caller's painter state.
    QImage painted(32, 32, QImage::Format_ARGB32_Premultiplied);
    painted.fill(Qt::transparent);
    QPainter painter(&painted);
    icon.value().paint(&painter, QRect(0, 0, 32, 32), Qt::AlignCenter, QIcon::Disabled, QIcon::Off);
    EXPECT_TRUE(painter.isActive());
    painter.end();
    EXPECT_LT(qAlpha(painted.pixel(16, 16)), 200);
}

TEST(IconTest, InvalidInlineSvgStillAnswersANullIcon)
{
    EXPECT_TRUE(guifw::Icon::fromSvg(vn::String()).isNull());
    EXPECT_TRUE(guifw::Icon::fromSvg(vn::String(u8"not svg")).isNull());
}

TEST(IconTest, SvgPathIconUsesTheSameVectorRendering)
{
    ASSERT_TRUE(QFile::exists(QStringLiteral(":/icons/about.svg")));
    const guifw::Icon icon(vn::String(u8":/icons/about.svg"));
    ASSERT_FALSE(icon.isNull());
    EXPECT_EQ(icon.value().name(), QStringLiteral(":/icons/about.svg"));
    EXPECT_EQ(icon.value().pixmap(QSize(24, 24)).size(), QSize(24, 24));
    EXPECT_EQ(icon.value().pixmap(QSize(64, 64)).size(), QSize(64, 64));
    EXPECT_TRUE(guifw::Icon(vn::String(u8":/icons/does-not-exist.svg")).isNull());
}
