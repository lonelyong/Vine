#include "DocumentFileFlow.hpp"

#include <algorithm>
#include <utility>

namespace vn::app_shell
{

namespace
{

/**
 * @brief One format's named filter: the format name is the label, its extensions the suffix list.
 */
vn::appfw::UserIO::FileFilter makeFilter(const vn::appfw::DocumentFormatInfo& format)
{
    vn::appfw::UserIO::FileFilter filter;
    filter.label      = format.name;
    filter.extensions = format.extensions;
    return filter;
}

/**
 * @brief Joins the extensions of the formats that satisfy @p include, each spelled with its dot.
 */
template <typename Include>
vn::String joinSuffixes(const std::vector<vn::appfw::DocumentFormatInfo>& formats, Include include)
{
    vn::String joined;
    for (const vn::appfw::DocumentFormatInfo& format : formats) {
        if (!include(format)) {
            continue;
        }
        for (const vn::String& extension : format.extensions) {
            if (!joined.empty()) {
                joined += u8", ";
            }
            joined += vn::String(u8".") + extension;
        }
    }
    return joined;
}

} // namespace

std::vector<vn::appfw::UserIO::FileFilter> DocumentFileFlow::openFilters(const vn::appfw::DocumentManager& documents,
                                                                          const vn::String&                    type_id)
{
    std::vector<vn::appfw::UserIO::FileFilter> filters;
    for (const vn::appfw::DocumentFormatInfo& format : documents.formats(type_id)) {
        if (!format.can_read || format.extensions.empty()) {
            continue;
        }
        filters.push_back(makeFilter(format));
    }
    return filters;
}

std::optional<vn::appfw::DocumentFormatReader> DocumentFileFlow::readerForSource(const vn::appfw::DocumentManager& documents,
                                                                                 const vn::String&                    type_id,
                                                                                 const vn::appfw::DocumentSource&     source)
{
    if (!source.valid() || source.scheme != u8"file") {
        return std::nullopt;
    }
    const vn::String suffix = suffixOf(vn::appfw::fileSourcePath(source));
    if (suffix.empty()) {
        return std::nullopt;
    }
    return documents.readerForExtension(type_id, suffix);
}

std::vector<vn::appfw::UserIO::FileFilter> DocumentFileFlow::saveFilters(const vn::appfw::DocumentManager& documents,
                                                                          const vn::String&                    type_id,
                                                                          const vn::String&                    recorded_format)
{
    std::vector<vn::appfw::UserIO::FileFilter> filters;
    for (const vn::appfw::DocumentFormatInfo& format : documents.formats(type_id)) {
        if (!format.can_write || format.extensions.empty()) {
            continue;
        }
        filters.push_back(makeFilter(format));
    }

    // The document's recorded format comes first, so the dialog's default type is the one the file already is.
    const auto recorded = std::find_if(filters.begin(), filters.end(), [&recorded_format](const vn::appfw::UserIO::FileFilter& filter) {
        return filter.label == recorded_format;
    });
    if (recorded != filters.end() && recorded != filters.begin()) {
        std::rotate(filters.begin(), recorded, recorded + 1);
    }
    return filters;
}

vn::String DocumentFileFlow::suffixOf(const std::filesystem::path& path)
{
    const std::u8string suffix = path.extension().u8string();
    if (suffix.empty() || suffix == u8".") {
        return {};
    }
    return vn::String(suffix.data(), suffix.size());
}

vn::String DocumentFileFlow::readableSuffixes(const vn::appfw::DocumentManager& documents, const vn::String& type_id)
{
    return joinSuffixes(documents.formats(type_id), [](const vn::appfw::DocumentFormatInfo& format) { return format.can_read; });
}

vn::String DocumentFileFlow::writableSuffixes(const vn::appfw::DocumentManager& documents, const vn::String& type_id)
{
    return joinSuffixes(documents.formats(type_id), [](const vn::appfw::DocumentFormatInfo& format) { return format.can_write; });
}

} // namespace vn::app_shell
