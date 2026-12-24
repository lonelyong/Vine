#include <vine/appfw/DocumentFileFlow.hpp>

#include <algorithm>

VN_APPFW_NS_BEGIN

namespace
{

/**
 * @brief One format's named filter: its name is the label and its extensions are the suffix list.
 */
UserIO::FileFilter toFilter(const DocumentFormatInfo& format)
{
    UserIO::FileFilter filter;
    filter.label      = format.name;
    filter.extensions = format.extensions;
    return filter;
}

/**
 * @brief The formats of one type that carry a file suffix and satisfy @p include, in registration order.
 */
template <typename Include>
std::vector<DocumentFormatInfo> fileFormats(const DocumentManager& documents, const String& type_id, Include include)
{
    std::vector<DocumentFormatInfo> formats;
    for (const DocumentFormatInfo& format : documents.formats(type_id)) {
        if (!format.extensions.empty() && include(format)) {
            formats.push_back(format);
        }
    }
    return formats;
}

/**
 * @brief The formats of EVERY registered type that carry a file suffix and satisfy @p include, in registry order
 *   (types by id, formats in registration order).
 */
template <typename Include>
std::vector<DocumentFormatInfo> allFileFormats(const DocumentManager& documents, Include include)
{
    std::vector<DocumentFormatInfo> formats;
    for (const DocumentTypeInfo& type : documents.types()) {
        for (const DocumentFormatInfo& format : fileFormats(documents, type.type_id, include)) {
            formats.push_back(format);
        }
    }
    return formats;
}

/// Whether a format can read (the open flow's capability).
bool isReadable(const DocumentFormatInfo& format)
{
    return format.can_read;
}

/// Whether a format can write (the save flow's capability).
bool isWritable(const DocumentFormatInfo& format)
{
    return format.can_write;
}

/**
 * @brief Maps the formats of one file-flow query to the prompt's named filters.
 */
std::vector<UserIO::FileFilter> toFilters(const std::vector<DocumentFormatInfo>& formats)
{
    std::vector<UserIO::FileFilter> filters;
    filters.reserve(formats.size());
    for (const DocumentFormatInfo& format : formats) {
        filters.push_back(toFilter(format));
    }
    return filters;
}

/**
 * @brief Joins the extensions of a file-format list, each spelled with its dot (".stl, .obj").
 */
String joinSuffixText(const std::vector<DocumentFormatInfo>& formats)
{
    String text;
    for (const DocumentFormatInfo& format : formats) {
        for (const String& extension : format.extensions) {
            if (!text.empty()) {
                text += u8", ";
            }
            text += String(u8".") + extension;
        }
    }
    return text;
}

} // namespace

std::vector<UserIO::FileFilter> DocumentFileFlow::openFilters(const DocumentManager& documents)
{
    return toFilters(allFileFormats(documents, isReadable));
}

std::vector<UserIO::FileFilter> DocumentFileFlow::openFilters(const DocumentManager& documents, const String& type_id)
{
    return toFilters(fileFormats(documents, type_id, isReadable));
}

std::vector<UserIO::FileFilter> DocumentFileFlow::openFilters(const DocumentManager& documents, const String& type_id,
                                                              const String& format)
{
    const std::optional<DocumentFormatInfo> named = documents.findFormat(type_id, format);
    if (!named.has_value() || !named->can_read || named->extensions.empty()) {
        return {};
    }
    UserIO::FileFilter filter;
    filter.label      = named->name;
    filter.extensions = named->extensions;
    return { std::move(filter) };
}

std::vector<UserIO::FileFilter> DocumentFileFlow::saveFilters(const DocumentManager& documents, const String& type_id,
                                                              const String& recorded_format)
{
    std::vector<DocumentFormatInfo> formats = fileFormats(documents, type_id, isWritable);

    // The document's recorded format comes first, so the dialog's default type is the one the file already is.
    const auto recorded = std::find_if(formats.begin(), formats.end(), [&recorded_format](const DocumentFormatInfo& format) {
        return format.name == recorded_format;
    });
    if (recorded != formats.end() && recorded != formats.begin()) {
        std::rotate(formats.begin(), recorded, recorded + 1);
    }
    return toFilters(formats);
}

std::optional<DocumentFormatReader> DocumentFileFlow::readerForSource(const DocumentManager& documents,
                                                                      const DocumentSource& source)
{
    if (!isFileSource(source)) {
        return std::nullopt;
    }
    const String suffix = suffixOf(fileSourcePath(source));
    if (suffix.empty()) {
        return std::nullopt;
    }
    return documents.readerForExtension(suffix);
}

std::optional<DocumentFormatReader> DocumentFileFlow::readerForSource(const DocumentManager& documents,
                                                                      const String& type_id, const DocumentSource& source)
{
    if (!isFileSource(source)) {
        return std::nullopt;
    }
    const String suffix = suffixOf(fileSourcePath(source));
    if (suffix.empty()) {
        return std::nullopt;
    }
    return documents.readerForExtension(type_id, suffix);
}

std::optional<DocumentFormatReader> DocumentFileFlow::readerForOpen(const DocumentManager& documents,
                                                                      const DocumentSource& source,
                                                                      const String& type_id, const String& format)
{
    // A named format is the codec: the suffix is not read and the source's scheme is the format's to judge. A format
    // name is unique within its type, so a named format without a type names no codec.
    if (!format.empty()) {
        return type_id.empty() ? std::nullopt : documents.readerForFormat(type_id, format);
    }
    return type_id.empty() ? readerForSource(documents, source) : readerForSource(documents, type_id, source);
}

std::optional<DocumentFormatInfo> DocumentFileFlow::writableFormatForPath(const DocumentManager& documents,
                                                                          const String& type_id,
                                                                          const std::filesystem::path& path)
{
    const String suffix = suffixOf(path);
    if (suffix.empty()) {
        return std::nullopt;
    }
    const std::optional<DocumentFormatInfo> format = documents.formatForExtension(type_id, suffix);
    if (!format.has_value() || !format->can_write) {
        return std::nullopt;
    }
    return format;
}

String DocumentFileFlow::suffixOf(const std::filesystem::path& path)
{
    const std::u8string suffix = path.extension().u8string();
    if (suffix.empty() || suffix == u8".") {
        return {};
    }
    return String(suffix);
}

String DocumentFileFlow::readableSuffixText(const DocumentManager& documents)
{
    return joinSuffixText(allFileFormats(documents, isReadable));
}

String DocumentFileFlow::readableSuffixText(const DocumentManager& documents, const String& type_id)
{
    return joinSuffixText(fileFormats(documents, type_id, isReadable));
}

String DocumentFileFlow::writableSuffixText(const DocumentManager& documents, const String& type_id)
{
    return joinSuffixText(fileFormats(documents, type_id, isWritable));
}

VN_APPFW_NS_END
