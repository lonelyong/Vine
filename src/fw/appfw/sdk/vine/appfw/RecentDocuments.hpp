#pragma once

#include "appfw_global.hpp"

#include <cstddef>
#include <memory>
#include <optional>
#include <vector>

#include <vine/Events.hpp>
#include <vine/Ptr.hpp>
#include <vine/String.hpp>

#include "Document.hpp"

VN_APPFW_NS_BEGIN

class ConfigManager;
class DocumentManager;

/**
 * @brief One document the user opened recently: where it came from, what type and format it was opened with, and the
 *        title to show.
 *
 * @details
 * - A VALUE, NOT A DOCUMENT: the list outlives every open document - it is persisted and shown after a restart - so
 *   an entry holds what outlived the document (its source, its type, its recorded format and its title), never a
 *   pointer to it.
 * - THE SOURCE IS THE ENTRY'S IDENTITY: opening the same source again moves its entry to the front instead of
 *   adding a second row, whichever type, format and title the document had that time.
 * - THE FORMAT IS HOW THE DOCUMENT WAS OPENED: `Document::format()` names the codec the bytes were read with, so an
 *   entry opened through a named format (a suffix-less format, or a non-`file` source) can be reopened from the list.
 *   An entry persisted before the format was recorded carries an empty name and is reopened by the file suffix
 *   (`DocumentFileFlow::readerForOpen()`).
 */
struct VN_APPFW_API RecentDocument {
    /// Where the document came from; a recorded entry carries a valid source (see DocumentSource::valid()).
    DocumentSource source;

    /// The document type id (Document::typeId()); the type whose readable formats reopen the entry (`can_open`).
    String type_id;

    /// Name of the format the document was opened in (`Document::format()`); empty = resolved by the file suffix.
    String format;

    /// The document's title when it was recorded: what a surface shows without opening the file.
    String title;

    /**
     * @brief Answers whether the two entries state the same document with the same format and title.
     *
     * @param other Entry to compare with.
     * @return true when every field is equal.
     */
    bool operator==(const RecentDocument& other) const = default;
};

/**
 * @brief One click on a recent entry: the type, source and format the open request names.
 *
 * @details
 * - The file flow (`DocumentFileFlow::readerForOpen()`) resolves `{type_id, source, format}` to a readable codec and
 *   the page dispatches the open flow's values (`type`, `format` when recorded, `input: sourceText(source)`); the
 *   recent service names no command (`appfw-document-model.md` 2.12, `appfw-recent.md` F3).
 */
struct VN_APPFW_API RecentReopen {
    /// Id of the document type the entry belongs to (a type with `can_open`).
    String type_id;

    /// Where the document came from: the canonical source, scheme included.
    DocumentSource source;

    /// Name of the format the document was opened in (`RecentDocument::format`); empty = resolved by the file suffix.
    String format;
};

/**
 * @brief The product's recent documents: the sources the user opened, most recent first, and how to reopen them.
 *
 * @details
 * - ONE PRODUCT'S LIST, PERSISTED IN THE SHARED CONFIGURATION: every product of this tree shares `Vine.json`
 *   (AppConfig::name), so the list is stored under the product-scoped key of configKey().
 * - RECORDING IS AUTOMATIC: the service listens to `DocumentManager::opened` and `DocumentManager::saved_as`, so every
 *   document that enters the open set with a valid source and every save-as that establishes a new source and format
 *   is recorded (its source, type id, recorded format and title). `remember(Document)` remains the explicit verb for
 *   a host that records a document outside those events.
 * - REOPENING IS A TYPE FACT: reopenFor() answers the entry's `{type_id, source, format}` when the entry's type is
 *   registered and can be opened (a readable format exists); whether that request resolves to a readable codec is the
 *   file flow's question (`DocumentFileFlow::readerForOpen()`), and the page dispatches the open flow
 *   (`appfw-document-model.md` 2.12).
 * - BOUNDED, MOVED TO THE FRONT, DEDUPLICATED BY SOURCE: at most kMaxEntries entries; remembering an existing source
 *   moves it to the front instead of adding a second row.
 * - FOLLOWS THE TYPE REGISTRY TOO: registering a type or a format of one fires changed(), because what a recent entry
 *   of that type reopens to has just appeared or changed.
 * - The service lives with the Application and is reached through Application::recentDocuments().
 *
 * THREAD AFFINITY: application thread only, like the DocumentManager it listens to and the widgets that read it.
 */
class VN_APPFW_API RecentDocuments {
  public:
    /// How many entries the list keeps: remembering past the end drops the oldest entry.
    static constexpr std::size_t kMaxEntries = 10;

    /// Fired after what a surface shows may have changed: an entry was remembered, the list was cleared, or a document
    /// type or a format of one was registered (an entry's reopen action changed).
    Event<RecentDocuments, EventArgs> changed;

  public:
    /**
     * @brief Builds the product's list from the configuration and starts recording the documents the manager opens.
     *
     * @details
     * - The stored list is read here, so the configuration file has to be loaded already (Application::initialize()
     *   builds the service after it).
     * - An entry that does not read back as a recorded document is skipped with a warning: a configuration file
     *   written by another build must not refuse the whole list.
     *
     * @param config     Configuration the list is stored in, borrowed; nullptr means nothing is persisted.
     * @param documents  Manager whose `opened` event feeds the list, borrowed; nullptr means recording is manual.
     * @param product_id Product whose list this is (AppConfig::product_id); empty for a host with no product id.
     */
    RecentDocuments(rptr<ConfigManager> config, rptr<DocumentManager> documents, String product_id);
    ~RecentDocuments();

  public:
    /**
     * @brief Returns the entries, most recent first.
     *
     * @return The entries, borrowed; valid until the next change to the list.
     */
    const std::vector<RecentDocument>& entries() const;

    /**
     * @brief Reports whether the list holds no entry.
     *
     * @return true when entries() is empty.
     */
    bool empty() const;

    /**
     * @brief Records a document as recently used: an existing entry for the same source moves to the front.
     *
     * @details
     * - An entry without a valid source (DocumentSource::valid()) is ignored: there is nothing to reopen.
     * - The list is truncated to kMaxEntries afterwards, so the oldest entry falls off.
     * - Recording what is already the newest entry unchanged does nothing and fires nothing.
     *
     * @param entry Document to record.
     */
    void remember(const RecentDocument& entry);

    /**
     * @brief Records a document the application holds: its source, its type id, its recorded format and its title.
     *
     * @details
     * - The explicit form for a caller that has a document outside the manager events (`opened`, `saved_as`); the
     *   service already records both of those automatically, so a save-as or an open needs no call here.
     * - A document with no source (Document::source() not valid) is ignored.
     *
     * @param document Document to record.
     */
    void remember(const Document& document);

    /**
     * @brief Clears the list.
     *
     * @details
     * - Fires changed() once; a list that was already empty fires nothing.
     */
    void clear();

  public:
    /**
     * @brief Answers what a recent entry reopens: its type, source and recorded format, when the type can be opened.
     *
     * @details
     * - Returns `{type_id, source, format}` when the entry's source is valid and its type is registered with `can_open`
     *   (some format of the type is readable). Whether that request resolves to a readable codec - and, for an entry
     *   with no recorded format, the file suffix it names - is the file flow's question
     *   (`DocumentFileFlow::readerForOpen()`), not this service's: a type may open other schemes than `file`.
     * - An entry whose source is invalid, whose type is not registered or whose type has no readable format answers
     *   std::nullopt.
     *
     * @param entry Entry to reopen.
     * @return The type id, the source and the recorded format, or std::nullopt.
     */
    std::optional<RecentReopen> reopenFor(const RecentDocument& entry) const;

  public:
    /**
     * @brief Returns the configuration key a product's list is stored under.
     *
     * @param product_id Product whose list it is; empty answers the unscoped key.
     * @return `files.recent.<product_id>`, or `files.recent` for an empty id.
     */
    static String configKey(const String& product_id);

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

VN_APPFW_NS_END
