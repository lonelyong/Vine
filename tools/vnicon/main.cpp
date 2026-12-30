/**
 * @file main.cpp
 * @brief Renders a square SVG application mark into a multi-size Windows executable icon (.ico).
 *
 * Every product's executable icon is a build-time artifact of the same SVG artwork its window icon,
 * startup frame and about page use, but nothing in the source tree can rasterize an SVG while the
 * resource compiler runs. This tool closes that gap with the Qt build the project already depends
 * on (QSvgRenderer), so re-running it after an artwork change regenerates the one committed `.ico`
 * from the one committed `.svg`:
 *
 *   vnicon --svg <mark.svg> --ico <mark.ico> [--sizes 16,20,24,32,40,48,64,128,256]
 *
 * The default sizes are the standard Windows icon set (100%-200% scaling including the 20 px and
 * 40 px shell variants). The 256 px entry is stored PNG-compressed, the smaller entries as 32-bit
 * BI_RGB bitmaps (BGRA + AND mask), which is the layout Windows Explorer, the taskbar and the
 * common dialogs expect.
 */

#include <QBuffer>
#include <QByteArray>
#include <QCoreApplication>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QRectF>
#include <QSvgRenderer>
#include <QStringList>
#include <QTextStream>

#include <cstdint>
#include <vector>

namespace {

/// The standard Windows icon size set: 16-256 px including the 20 px and 40 px shell variants.
constexpr int kDefaultSizes[] = { 16, 20, 24, 32, 40, 48, 64, 128, 256 };

/// Writes one little-endian 16-bit value.
void putLe16(QByteArray& out, int offset, std::uint16_t value)
{
    out[offset]     = static_cast<char>(value & 0xFFu);
    out[offset + 1] = static_cast<char>((value >> 8) & 0xFFu);
}

/// Writes one little-endian 32-bit value.
void putLe32(QByteArray& out, int offset, std::uint32_t value)
{
    out[offset]     = static_cast<char>(value & 0xFFu);
    out[offset + 1] = static_cast<char>((value >> 8) & 0xFFu);
    out[offset + 2] = static_cast<char>((value >> 16) & 0xFFu);
    out[offset + 3] = static_cast<char>((value >> 24) & 0xFFu);
}

/// Renders the SVG at exactly `size` x `size` pixels (vector rasterization, not a resize of a larger image).
QImage renderMark(QSvgRenderer& renderer, int size)
{
    QImage image(size, size, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    renderer.render(&painter, QRectF(0.0, 0.0, size, size));
    painter.end();
    return image;
}

/// Encodes one image as a 32-bit BI_RGB DIB: BITMAPINFOHEADER, bottom-up BGRA pixels, then the 1-bit AND mask.
QByteArray encodeDib(const QImage& source)
{
    const QImage image       = source.convertToFormat(QImage::Format_ARGB32);
    const int    width       = image.width();
    const int    height      = image.height();
    const int    mask_stride = ((width + 31) / 32) * 4;
    const int    pixels_base = 40;
    const int    mask_base   = pixels_base + width * height * 4;

    QByteArray out(mask_base + mask_stride * height, Qt::Uninitialized);
    out.fill(0);
    putLe32(out, 0, 40);                                            // biSize: BITMAPINFOHEADER
    putLe32(out, 4, static_cast<std::uint32_t>(width));             // biWidth
    putLe32(out, 8, static_cast<std::uint32_t>(height * 2));        // biHeight: XOR + AND halves
    putLe16(out, 12, 1);                                            // biPlanes
    putLe16(out, 14, 32);                                           // biBitCount
    putLe32(out, 16, 0);                                            // biCompression: BI_RGB
    putLe32(out, 20, static_cast<std::uint32_t>(width * height * 4)); // biSizeImage

    int offset = pixels_base;
    for (int y = height - 1; y >= 0; --y) {
        const QRgb* line = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = 0; x < width; ++x) {
            const QRgb pixel = line[x];
            out[offset++]     = static_cast<char>(qBlue(pixel));
            out[offset++]     = static_cast<char>(qGreen(pixel));
            out[offset++]     = static_cast<char>(qRed(pixel));
            out[offset++]     = static_cast<char>(qAlpha(pixel));
        }
    }

    for (int y = height - 1; y >= 0; --y) {
        const QRgb* line        = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        const int   mask_offset = mask_base + (height - 1 - y) * mask_stride;
        for (int x = 0; x < width; ++x) {
            if (qAlpha(line[x]) == 0) {
                out[mask_offset + x / 8] |= static_cast<char>(1u << (7 - (x % 8)));
            }
        }
    }
    return out;
}

/// Encodes one image as a PNG file in memory; the 256 px icon entry is stored this way.
QByteArray encodePng(const QImage& image)
{
    QByteArray bytes;
    QBuffer    buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return bytes;
}

/// Assembles the ICONDIR + ICONDIRENTRY table + image payloads.
QByteArray encodeIco(const std::vector<QImage>& images)
{
    const int      count  = static_cast<int>(images.size());
    const int      header = 6 + 16 * count;
    QByteArray     payload;
    QByteArray     entries(16 * count, Qt::Uninitialized);
    entries.fill(0);

    int offset = header;
    for (int i = 0; i < count; ++i) {
        const QImage& image = images[i];
        const QByteArray data = image.width() >= 256 ? encodePng(image) : encodeDib(image);
        const int entry = 16 * i;
        entries[entry]     = static_cast<char>(image.width() >= 256 ? 0 : image.width());
        entries[entry + 1] = static_cast<char>(image.height() >= 256 ? 0 : image.height());
        putLe16(entries, entry + 4, 1);                                 // planes
        putLe16(entries, entry + 6, 32);                                // bit count
        putLe32(entries, entry + 8, static_cast<std::uint32_t>(data.size()));
        putLe32(entries, entry + 12, static_cast<std::uint32_t>(offset));
        payload += data;
        offset += data.size();
    }

    QByteArray out(6, Qt::Uninitialized);
    out.fill(0);
    putLe16(out, 2, 1);                                  // type: icon
    putLe16(out, 4, static_cast<std::uint16_t>(count));
    return out + entries + payload;
}

/// Parses a comma-separated list of icon edge lengths.
bool parseSizes(const QString& text, std::vector<int>& sizes)
{
    sizes.clear();
    for (const QString& part : text.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        bool       ok    = false;
        const int  value = part.trimmed().toInt(&ok);
        if (!ok || value < 1 || value > 256) {
            return false;
        }
        sizes.push_back(value);
    }
    return !sizes.empty();
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QTextStream      out(stdout);
    QTextStream      err(stderr);

    QString     svg_path;
    QString     ico_path;
    QString     sizes_text;
    const QStringList arguments = QCoreApplication::arguments();
    for (int i = 1; i < arguments.size(); ++i) {
        const QString& argument = arguments[i];
        if (argument == QLatin1String("--svg") && i + 1 < arguments.size()) {
            svg_path = arguments[++i];
        }
        else if (argument == QLatin1String("--ico") && i + 1 < arguments.size()) {
            ico_path = arguments[++i];
        }
        else if (argument == QLatin1String("--sizes") && i + 1 < arguments.size()) {
            sizes_text = arguments[++i];
        }
        else {
            err << "vnicon: unknown argument '" << argument << "'\n";
            return 2;
        }
    }
    if (svg_path.isEmpty() || ico_path.isEmpty()) {
        err << "usage: vnicon --svg <mark.svg> --ico <mark.ico> [--sizes 16,20,24,32,40,48,64,128,256]\n";
        return 2;
    }

    std::vector<int> sizes;
    if (sizes_text.isEmpty()) {
        sizes.assign(std::begin(kDefaultSizes), std::end(kDefaultSizes));
    }
    else if (!parseSizes(sizes_text, sizes)) {
        err << "vnicon: --sizes must be a comma-separated list of 1-256\n";
        return 2;
    }

    QSvgRenderer renderer(svg_path);
    if (!renderer.isValid()) {
        err << "vnicon: cannot render '" << svg_path << "' as SVG\n";
        return 1;
    }

    std::vector<QImage> images;
    images.reserve(sizes.size());
    for (int size : sizes) {
        images.push_back(renderMark(renderer, size));
    }

    const QByteArray ico = encodeIco(images);
    QFile            file(ico_path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(ico) != ico.size()) {
        err << "vnicon: cannot write '" << ico_path << "'\n";
        return 1;
    }

    out << "vnicon: " << ico_path << " (" << images.size() << " image(s), " << ico.size() << " bytes)\n";
    return 0;
}
