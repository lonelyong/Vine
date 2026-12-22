#include <vine/appfw/Document.hpp>

#include <utility>

#include <vine/appfw/ContentDocument.hpp>

VN_APPFW_NS_BEGIN

VN_OBJECT_META_IMPL(Document, Object)

Document::Document()  = default;
Document::~Document() = default;

bool Document::canClose() const
{
    return !isDirty();
}

DocumentSource Document::source() const noexcept
{
    return source_;
}

DocumentSource fileSource(const std::filesystem::path& path)
{
    return { String(u8"file"), String(path.u8string()) };
}

std::filesystem::path fileSourcePath(const DocumentSource& source)
{
    return std::filesystem::path(source.address.as_std_u8str());
}

bool isFileSource(const DocumentSource& source)
{
    return source.valid() && source.scheme == u8"file";
}

String sourceText(const DocumentSource& source)
{
    if (!source.valid()) {
        return {};
    }
    String text = source.scheme;
    text += u8":";
    text += source.address;
    return text;
}

std::optional<DocumentSource> sourceFromText(const String& text)
{
    const String::size_type colon = text.find(u8':');
    if (colon == String::npos) {
        return std::nullopt;
    }
    String scheme  = text.substr(0, colon);
    String address = text.substr(colon + 1);
    if (scheme.empty() || address.empty()) {
        return std::nullopt;
    }
    return DocumentSource{ std::move(scheme), std::move(address) };
}

std::filesystem::path suggestedFileName(const String& title, const std::vector<String>& extensions)
{
    if (title.empty() || extensions.empty()) {
        return {};
    }

    std::filesystem::path name(title.as_std_u8str());
    name.replace_extension(std::u8string(u8".") + extensions.front().as_std_u8str());
    return name;
}

String Document::format() const noexcept
{
    return format_;
}

void Document::setSource(DocumentSource source)
{
    source_ = std::move(source);
}

void Document::recordOrigin(DocumentSource source, String format)
{
    source_ = std::move(source);
    format_ = std::move(format);
}

void Document::markSaved()
{
    // The default does nothing: saving changes no content to announce, and a plain document holds no dirty flag.
}

void ContentDocument::commitChange()
{
    dirty_ = true;
    changed.trigger(*this);
}

void ContentDocument::adoptContent()
{
    dirty_ = false;
    changed.trigger(*this);
}

void ContentDocument::markSaved()
{
    dirty_ = false;
}

VN_APPFW_NS_END
