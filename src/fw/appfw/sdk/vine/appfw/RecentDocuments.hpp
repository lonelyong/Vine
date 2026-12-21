#pragma once

#include "appfw_global.hpp"

#include <cstddef>
#include <memory>
#include <optional>
#include <vector>

#include <vine/Events.hpp>
#include <vine/Ptr.hpp>
#include <vine/String.hpp>

#include "CommandArguments.hpp"
#include "Document.hpp"

VN_APPFW_NS_BEGIN

class ConfigManager;
class DocumentManager;

/**
 * @brief One document the user opened recently: where it came from, what type it is and the title to show.
 *
 * @details
 * - A VALUE, NOT A DOCUMENT: the list outlives every open document - it is persisted and shown after a restart - so
 *   an entry holds what outlived the document (its source, its type and its title), never a pointer to it.
 * - THE SOURCE IS THE ENTRY'S IDENTITY: opening the same source again moves its entry to the front instead of
 *   adding a second row, whichever title the document had that time.
 */
struct VN_APPFW_API RecentDocument {
    /// Where the document came from; a recorded entry carries a valid source (see DocumentSource::valid()).
    DocumentSource source;

    /// The document type id (Document::typeId()); the key the reopen command is registered under.
    String type_id;

    /// The document's title when it was recorded: what a surface shows without opening the file.
    String title;

    /**
     * @brief Answers whether the two entries state the same document with the same title.
     *
     * @param other Entry to compare with.
     * @return true when every field is equal.
     */
    bool operator==(const RecentDocument& other) const = default;
};

/**
 * @brief How one document type is reopened: the command that opens a file of it, and the parameter that carries the path.
 *
 * @details
 * - OPENING A FILE IS PRODUCT VOCABULARY: the framework cannot build a document from a path (the document type owns
 *   its payload and its readers), so the product registers the command that can, once per document type.
 * - The command receives the entry's source ADDRESS as the declared argument (see RecentDocuments::reopenFor()).
 */
struct VN_APPFW_API RecentOpener {
    /// Command name a click dispatches.
    String command;

    /// Declared parameter of that command that receives the source address.
    String argument;

    /**
     * @brief Answers whether the two openers state the same invocation.
     *
     * @param other Opener to compare with.
     * @return true when both names are equal.
     */
    bool operator==(const RecentOpener& other) const = default;
};

/**
 * @brief One click on a recent entry: the command to dispatch and the values it carries.
 */
struct VN_APPFW_API RecentReopen {
    /// Registered command name (the row's identity on the command surface).
    String command;

    /// Values that reopen the entry: the opener's argument name with the entry's source address.
    CommandArguments arguments;
};

/**
 * @brief The product's recent documents: the sources the user opened, most recent first, and how to reopen them.
 *
 * @details
 * - ONE PRODUCT'S LIST, PERSISTED IN THE SHARED CONFIGURATION: every product of this tree shares `Vine.json`
 *   (AppConfig::name), so the list is stored under the product-scoped key of configKey().
 * - RECORDING IS AUTOMATIC: the service listens to `DocumentManager::opened` and records every document that carries
 *   a valid source; a host that writes a document to a new file states it again through remember(Document), which is
 *   what covers the save-as half (no manager event exists for a source that changes under a live document).
 * - REOPENING IS A PRODUCT FACT: a product registers the command that reopens each of its document types
 *   (registerOpener()), and reopenFor() turns an entry into the command and values a surface binds - the pair a
 *   command item (RibbonAction) carries, so the shell's Recent page binds it without knowing any product command.
 * - BOUNDED, MOVED TO THE FRONT, DEDUPLICATED BY SOURCE: at most kMaxEntries entries; remembering an existing source
 *   moves it to the front instead of adding a second row.
 * - The service lives with the Application and is reached through Application::recentDocuments().
 *
 * THREAD AFFINITY: application thread only, like the DocumentManager it listens to and the widgets that read it.
 */
class VN_APPFW_API RecentDocuments {
  public:
    /// How many entries the list keeps: remembering past the end drops the oldest entry.
    static constexpr std::size_t kMaxEntries = 10;

    /// Fired after what a surface shows may have changed: an entry was remembered, the list was cleared, or an opener
    /// was registered (an entry's reopen action changed).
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
     * @brief Records a document the application holds: its source, its type id and its title.
     *
     * @details
     * - THE SAVE-AS HALF: a document written to a new file keeps the same type and changes its source, and no manager
     *   event announces that; the success path states the document here and it enters the list.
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
     * @brief Registers the command that reopens a document of a type.
     *
     * @details
     * - ONE OPENER PER TYPE: a second registration for a type is refused - a product states how its type is reopened
     *   once, and a second answer could silently replace the first.
     * - The command is NOT looked up here: a type may be registered before its command, and a surface binding an
     *   unknown command gets the command manager's own answer.
     * - Fires changed(), because what a recent entry of this type reopens to changed.
     *
     * @param type_id  Document type id the opener belongs to (Document::typeId()).
     * @param command  Command name the click dispatches.
     * @param argument Declared parameter of that command that receives the source address.
     * @return true when the opener was registered; false when a name is empty or the type already has one.
     */
    bool registerOpener(const String& type_id, const String& command, const String& argument);

    /**
     * @brief Returns the opener registered for a document type.
     *
     * @param type_id Document type id to look up.
     * @return The opener, borrowed; nullptr when no opener was registered for the type.
     */
    const RecentOpener* openerFor(const String& type_id) const;

    /**
     * @brief Builds the command invocation that reopens one entry.
     *
     * @details
     * - The invocation is the opener registered for the entry's type, carrying the entry's source address as the
     *   opener's declared argument - what a command item binds (RibbonAction::setCommand(name, arguments)).
     *
     * @param entry Entry to reopen.
     * @return The command and its values; std::nullopt when the entry's type has no registered opener.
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
