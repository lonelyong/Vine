#include <vine/appfw/RecentDocuments.hpp>

#include <algorithm>
#include <optional>
#include <utility>

#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>

#include <vine/appfw/ConfigManager.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/logging/Log.hpp>

#include "TextConversion.hpp"

VN_APPFW_NS_BEGIN

namespace
{

/**
 * @brief The stored form of one entry: a JSON object, the text written into the configuration's string array.
 *
 * @details
 * - ONE ELEMENT OF THE CONFIGURATION'S STRING ARRAY IS ONE ENTRY: the configuration stores scalars and their arrays
 *   only (ConfigManager), so an entry's fields are encoded as one self-describing text - a JSON object whose fields
 *   are named, so a field a later build adds is read back by name instead of by position.
 *
 * @param entry Entry to encode.
 * @return The entry's compact JSON text.
 */
String encodeEntry(const RecentDocument& entry)
{
    QJsonObject object;
    object.insert(QStringLiteral("scheme"), detail::toQString(entry.source.scheme));
    object.insert(QStringLiteral("address"), detail::toQString(entry.source.address));
    object.insert(QStringLiteral("type"), detail::toQString(entry.type_id));
    object.insert(QStringLiteral("format"), detail::toQString(entry.format));
    object.insert(QStringLiteral("title"), detail::toQString(entry.title));
    return detail::fromQByteArray(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

/**
 * @brief Reads one stored entry back; std::nullopt for a text that is not a recorded document.
 *
 * @details
 * - A CONFIGURATION FILE IS A BOUNDARY (a user or another build wrote it): a text that is not an object, misses a
 *   field, holds a field of the wrong kind or names an invalid source is skipped by the caller with a warning instead
 *   of refusing the whole list.
 * - `format` IS OPTIONAL ON READ: a record written before the format was recorded carries no such key and answers an
 *   empty format, which the open flow resolves by the file suffix.
 *
 * @param text Element of the configuration's string array.
 * @return The decoded entry, or std::nullopt when the text does not hold one.
 */
std::optional<RecentDocument> decodeEntry(const String& text)
{
    QJsonParseError     error{};
    const QJsonDocument document = QJsonDocument::fromJson(detail::toQByteArray(text), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        return std::nullopt;
    }

    const QJsonObject object  = document.object();
    const QJsonValue  scheme  = object.value(QStringLiteral("scheme"));
    const QJsonValue  address = object.value(QStringLiteral("address"));
    const QJsonValue  type    = object.value(QStringLiteral("type"));
    const QJsonValue  format  = object.value(QStringLiteral("format"));
    const QJsonValue  title   = object.value(QStringLiteral("title"));
    if (!scheme.isString() || !address.isString() || !type.isString() || !title.isString() ||
        (!format.isUndefined() && !format.isString())) {
        return std::nullopt;
    }

    RecentDocument entry;
    entry.source  = DocumentSource{ detail::fromQString(scheme.toString()), detail::fromQString(address.toString()) };
    entry.type_id = detail::fromQString(type.toString());
    entry.format  = format.isString() ? detail::fromQString(format.toString()) : String{};
    entry.title   = detail::fromQString(title.toString());
    if (!entry.source.valid()) {
        return std::nullopt;
    }
    return entry;
}

} // namespace

struct RecentDocuments::Impl {
    /// Configuration the list is stored in; nullptr for a service that persists nothing.
    ConfigManager* config{ nullptr };
    /// Document manager whose open types declare how a file is reopened; nullptr for a manual list with no registry.
    DocumentManager* documents{ nullptr };
    /// Key this product's list lives under (configKey()).
    String key;
    /// The entries, most recent first.
    std::vector<RecentDocument> entries;
    /// Keeps the `opened` subscription alive; dropping it stops the automatic recording.
    Connection opened_connection;
    /// Keeps the `saved_as` subscription alive; dropping it stops the automatic recording of a save-as origin.
    Connection saved_as_connection;
    /// Keeps the type-registry subscription alive; dropping it stops re-announcing reopenability changes.
    Connection types_connection;

    /**
     * @brief Writes the entries to the configuration as the product's string array.
     */
    void persist()
    {
        if (config == nullptr) {
            return;
        }
        std::vector<String> encoded;
        encoded.reserve(entries.size());
        for (const RecentDocument& entry : entries) {
            encoded.push_back(encodeEntry(entry));
        }
        config->setStringArray(key, encoded);
    }
};

RecentDocuments::RecentDocuments(rptr<ConfigManager> config, rptr<DocumentManager> documents, String product_id)
  : d(std::make_unique<Impl>())
{
    d->config = config;
    d->key    = configKey(product_id);

    // The stored list is the state this run starts with (the configuration file is loaded before this service is
    // built). An entry that does not read back is skipped: the rest of the list is still the user's history.
    if (d->config != nullptr) {
        for (const String& text : d->config->getStringArray(d->key)) {
            std::optional<RecentDocument> entry = decodeEntry(text);
            if (!entry.has_value()) {
                VN_LOGW("recent documents: an entry of '{}' is not a recorded document and is skipped", d->key.as_std_str());
                continue;
            }
            if (d->entries.size() < kMaxEntries) {
                d->entries.push_back(std::move(*entry));
            }
        }
    }

    // Automatic recording: a document that enters the open set with a source is one the user just opened, and a
    // successful save-as establishes a new source and format under a live document. In both events the document is
    // alive during the dispatch, and remember(Document) copies what outlives it. The same manager announces a newly
    // registered type or format: what a recent entry reopens through may have appeared or changed, so a surface
    // showing the list is told to read the type registry again.
    if (documents != nullptr) {
        d->documents = documents;
        d->opened_connection = documents->opened.connect([this](DocumentManager&, DocumentEventArgs& args) {
            if (Document* document = args.document(); document != nullptr) {
                remember(*document);
            }
        });
        d->saved_as_connection = documents->saved_as.connect([this](DocumentManager&, DocumentEventArgs& args) {
            if (Document* document = args.document(); document != nullptr) {
                remember(*document);
            }
        });
        d->types_connection = documents->types_changed.connect([this](DocumentManager&, EventArgs&) {
            EventArgs args;
            changed.trigger(*this, args);
        });
    }
}

RecentDocuments::~RecentDocuments() = default;

const std::vector<RecentDocument>& RecentDocuments::entries() const
{
    return d->entries;
}

bool RecentDocuments::empty() const
{
    return d->entries.empty();
}

void RecentDocuments::remember(const RecentDocument& entry)
{
    if (!entry.source.valid()) {
        return;
    }

    std::vector<RecentDocument>& entries = d->entries;
    const auto existing = std::find_if(entries.begin(), entries.end(), [&entry](const RecentDocument& candidate) {
        return candidate.source == entry.source;
    });
    if (existing != entries.end()) {
        if (existing == entries.begin() && *existing == entry) {
            return; // already the newest entry, with nothing about it changed
        }
        entries.erase(existing);
    }

    entries.insert(entries.begin(), entry);
    if (entries.size() > kMaxEntries) {
        entries.resize(kMaxEntries);
    }

    d->persist();

    EventArgs args;
    changed.trigger(*this, args);
}

void RecentDocuments::remember(const Document& document)
{
    const DocumentSource source = document.source();
    if (!source.valid()) {
        return;
    }
    remember(RecentDocument{ source, document.typeId(), document.format(), document.title() });
}

void RecentDocuments::clear()
{
    if (d->entries.empty()) {
        return;
    }

    d->entries.clear();
    d->persist();

    EventArgs args;
    changed.trigger(*this, args);
}

std::optional<RecentReopen> RecentDocuments::reopenFor(const RecentDocument& entry) const
{
    if (d->documents == nullptr || !entry.source.valid()) {
        return std::nullopt;
    }

    const std::optional<DocumentTypeInfo> type = d->documents->typeInfo(entry.type_id);
    if (!type.has_value() || !type->can_open) {
        return std::nullopt;
    }

    return RecentReopen{ entry.type_id, entry.source, entry.format };
}

String RecentDocuments::configKey(const String& product_id)
{
    if (product_id.empty()) {
        return String(u8"files.recent");
    }
    return String(u8"files.recent.") + product_id;
}

VN_APPFW_NS_END
