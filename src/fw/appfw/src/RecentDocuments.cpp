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
 *   only (ConfigManager), so an entry with four fields is encoded as one self-describing text - a JSON object whose
 *   fields are named, so a field a later build adds is read back by name instead of by position.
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
    const QJsonValue  title   = object.value(QStringLiteral("title"));
    if (!scheme.isString() || !address.isString() || !type.isString() || !title.isString()) {
        return std::nullopt;
    }

    RecentDocument entry;
    entry.source  = DocumentSource{ detail::fromQString(scheme.toString()), detail::fromQString(address.toString()) };
    entry.type_id = detail::fromQString(type.toString());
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
    /// Key this product's list lives under (configKey()).
    String key;
    /// The entries, most recent first.
    std::vector<RecentDocument> entries;
    /// Registered openers: type id and how that type is reopened. A short list - a product has a handful of types.
    std::vector<std::pair<String, RecentOpener>> openers;
    /// Keeps the `opened` subscription alive; dropping it stops the automatic recording.
    Connection opened_connection;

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

    // Automatic recording: a document that enters the open set with a source is one the user just opened. The
    // document is alive during the event (DocumentManager::opened), and remember(Document) copies what outlives it.
    if (documents != nullptr) {
        d->opened_connection = documents->opened.connect([this](DocumentManager&, DocumentEventArgs& args) {
            if (Document* document = args.document(); document != nullptr) {
                remember(*document);
            }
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
    remember(RecentDocument{ source, document.typeId(), document.title() });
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

bool RecentDocuments::registerOpener(const String& type_id, const String& command, const String& argument)
{
    if (type_id.empty() || command.empty() || argument.empty()) {
        return false;
    }
    if (openerFor(type_id) != nullptr) {
        return false;
    }

    d->openers.emplace_back(type_id, RecentOpener{ command, argument });

    // What a recent entry of this type reopens to changed, so a surface showing the list re-reads it.
    EventArgs args;
    changed.trigger(*this, args);
    return true;
}

const RecentOpener* RecentDocuments::openerFor(const String& type_id) const
{
    for (const auto& entry : d->openers) {
        if (entry.first == type_id) {
            return &entry.second;
        }
    }
    return nullptr;
}

std::optional<RecentReopen> RecentDocuments::reopenFor(const RecentDocument& entry) const
{
    const RecentOpener* opener = openerFor(entry.type_id);
    if (opener == nullptr || !entry.source.valid()) {
        return std::nullopt;
    }

    RecentReopen reopen;
    reopen.command   = opener->command;
    reopen.arguments = CommandArguments::fromValues({ { opener->argument, CommandValue(entry.source.address) } });
    return reopen;
}

String RecentDocuments::configKey(const String& product_id)
{
    if (product_id.empty()) {
        return String(u8"files.recent");
    }
    return String(u8"files.recent.") + product_id;
}

VN_APPFW_NS_END
