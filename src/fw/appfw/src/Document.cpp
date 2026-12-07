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

bool Document::save()
{
    // No source and no writer: a type that can be saved overrides this (see the header).
    return false;
}

bool Document::saveAs(const DocumentSource&)
{
    // A type that writes nowhere refuses; its override writes to the new source and records it (see the header).
    return false;
}

std::vector<String> Document::saveExtensions() const
{
    return {};
}

void Document::setSource(DocumentSource source)
{
    source_ = std::move(source);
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

void ContentDocument::markClean() noexcept
{
    dirty_ = false;
}

VN_APPFW_NS_END
