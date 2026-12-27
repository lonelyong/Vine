#include <vine/appfw/DocumentManager.hpp>

#include <algorithm>
#include <exception>
#include <map>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/UserIO.hpp>
#include <vine/logging/Log.hpp>

#include "CommandGrammar.hpp"
#include "TextConversion.hpp"

VN_APPFW_NS_BEGIN

namespace
{

using detail::toUtf8View;

/**
 * @brief One registered type: what to show for it, who registered it, what a new one may be told, how to make one and
 *   how its content becomes a payload.
 */
struct DocumentType {
    String              display_name;
    String              description;
    String              icon;
    String              owner;
    CommandParameterSet creation; ///< What a new one may be told; empty for no choice.

    /// Creates a new document; empty for a type that can only be opened.
    std::function<std::unique_ptr<Document>(const CommandArguments&)> create;

    /// Turns a document into the type's content payload; empty means no writable format.
    std::function<std::unique_ptr<vn::Object>(const Document&)> content;
};

/**
 * @brief One registered format: its identity, suffix hints, owner and codec callbacks (DocumentFormatRegistration).
 */
struct Format {
    String              type_id;
    String              name;
    std::vector<String> extensions;            ///< Suffix hints as registered (spelling kept for listings).
    std::vector<String> normalized_extensions; ///< ASCII-lowercased, no leading dot, parallel to extensions; the lookup key.
    String              owner;
    CommandParameterSet read_parameters;             ///< Optional per-open read parameters; empty = none.
    std::function<CommandArguments()> read_defaults; ///< Optional application-thread runtime defaults for read_parameters.
    std::function<std::unique_ptr<vn::Object>(const DocumentSource&, const CommandArguments&, vn::progress::ProgressRange)> read;
    std::function<bool(const vn::Object&, const DocumentSource&)> write;
};

/**
 * @brief One format's readable codec value as readerForFormat() / readerForExtension() hand it out.
 *
 * @param format Registered format whose `read` callback is set; borrowed.
 * @return The reader carrying the format's declaration, defaults provider and read callback.
 */
DocumentFormatReader describeReader(const Format& format)
{
    DocumentFormatReader reader;
    reader.type_id         = format.type_id;
    reader.name            = format.name;
    reader.read_parameters = format.read_parameters;
    reader.read_defaults   = format.read_defaults;
    reader.read            = format.read;
    return reader;
}

/**
 * @brief Refuses one read-parameter preparation with a sentence and no declaration.
 *
 * @param problem Refusal sentence.
 * @return A preparation whose `declaration` is empty and whose `problem` is @p problem.
 */
DocumentReadPreparation refuseReadPreparation(String problem)
{
    DocumentReadPreparation refused;
    refused.problem = std::move(problem);
    return refused;
}

/**
 * @brief The ASCII-lowercased suffix with one leading dot removed: the form formatForExtension() compares in.
 *
 * @param extension Suffix as a caller spelled it (`stl`, `.STL`, `.stl`).
 * @return The normalized suffix; empty for an empty input or a bare dot.
 */
String normalizeSuffix(const String& extension)
{
    String value = extension;
    if (value.startsWith(u8'.')) {
        value = value.substr(1);
    }
    for (String::size_type index = 0; index < value.size(); ++index) {
        const char8_t c = value[index];
        if (c >= u8'A' && c <= u8'Z') {
            value[index] = static_cast<char8_t>(c - u8'A' + u8'a');
        }
    }
    return value;
}

/**
 * @brief Reports whether a registered suffix follows the grammar: non-empty and free of dot, white space and path
 *        separators.
 *
 * @param suffix Suffix as registered (without the dot).
 * @return true when the suffix is usable as a file-suffix hint.
 */
bool validFormatSuffix(const String& suffix)
{
    if (suffix.empty()) {
        return false;
    }
    for (String::size_type index = 0; index < suffix.size(); ++index) {
        const char8_t c = suffix[index];
        if (c == u8'.' || c == u8'/' || c == u8'\\' || c == u8':' || c == u8' ' || c == u8'\t' || c == u8'\r' || c == u8'\n' ||
            c == u8'\v' || c == u8'\f') {
            return false;
        }
    }
    return true;
}

/**
 * @brief One format's metadata record as a listing reads it (DocumentFormatInfo).
 */
DocumentFormatInfo describeFormat(const Format& format)
{
    DocumentFormatInfo info;
    info.type_id   = format.type_id;
    info.name      = format.name;
    info.extensions = format.extensions;
    info.owner     = format.owner;
    info.can_read  = (format.read != nullptr);
    info.can_write = (format.write != nullptr);
    return info;
}

/**
 * @brief How specific a registered payload type is: its depth in its own chain (Object::desc() is 0).
 */
std::size_t payloadDepth(TypeId payload_type) noexcept
{
    // Only ancestors of a payload can match it (see the match in open()), so the deeper the registered type, the
    // closer it sits to the payload - and a payload hierarchy orders itself without the framework knowing it exists.
    std::size_t depth = 0;
    for (const Type* ancestor = payload_type->parent(); ancestor != nullptr; ancestor = ancestor->parent()) {
        ++depth;
    }
    return depth;
}

/**
 * @brief One registered opener: the payload type it takes, how it is ordered, and how it builds a document.
 */
struct Opener {
    String                                          type_id;
    TypeId                                          payload_type;      // The key: the payload's own type metadata.
    std::size_t                                     payload_depth = 0; // How specific that key is (see addOpener()).
    int                                             priority      = 0;
    std::function<std::unique_ptr<Document>(rptr<const Object>)> open;
    std::function<int(rptr<const Object>)>       refine; // May be empty: accept with score 1.
};

/**
 * @brief One type's facts as a caller reads them: the declared facts plus the registry's facts, with can_open,
 *   can_save and save_extensions derived from the type's formats.
 */
DocumentTypeInfo describeType(const String& type_id, const DocumentType& type, std::span<const Format> formats)
{
    DocumentTypeInfo info;
    info.type_id      = type_id;
    info.display_name = type.display_name;
    info.description  = type.description;
    info.icon         = type.icon;
    info.owner        = type.owner;
    info.can_create   = (type.create != nullptr);
    info.can_open     = false;
    info.can_save     = false;
    for (const Format& format : formats) {
        if (format.read) {
            info.can_open = true;
        }
        if (format.write) {
            info.can_save = true;
            info.save_extensions.insert(info.save_extensions.end(), format.extensions.begin(), format.extensions.end());
        }
    }
    info.creation = type.creation;
    return info;
}

} // namespace

VN_OBJECT_META_IMPL(DocumentEventArgs, EventArgs)

DocumentEventArgs::DocumentEventArgs(rptr<Document> document)
  : document_(document)
{}

rptr<Document> DocumentEventArgs::document() const
{
    return document_;
}

struct DocumentManager::Impl {
    /// Application this manager belongs to, or nullptr for a standalone one (only the registration-owner tag needs it).
    Application* app = nullptr;

    /// Registered types by id; a map, so types() is ordered by id and does not depend on registration order.
    std::map<String, DocumentType> types;

    /// Registered formats by type id, in registration order (an empty entry when a type has none).
    std::map<String, std::vector<Format>> formats;

    /// The formats registered for one type, in registration order; an empty list when none.
    const std::vector<Format>& formatsOf(const String& type_id) const
    {
        static const std::vector<Format> none;
        const auto                       found = formats.find(type_id);
        return found != formats.end() ? found->second : none;
    }

    /// One registered format by name within a type, or nullptr.
    const Format* findFormatRecord(const String& type_id, const String& name) const
    {
        const std::vector<Format>& registered = formatsOf(type_id);
        const auto                 found      = std::find_if(registered.begin(), registered.end(),
                                                             [&name](const Format& format) { return format.name == name; });
        return found != registered.end() ? &*found : nullptr;
    }

    /// One registered format claiming a file suffix within a type, or nullptr.
    const Format* findFormatBySuffix(const String& type_id, const String& extension) const
    {
        const String wanted = normalizeSuffix(extension);
        if (wanted.empty()) {
            return nullptr;
        }
        for (const Format& format : formatsOf(type_id)) {
            if (std::find(format.normalized_extensions.begin(), format.normalized_extensions.end(), wanted) !=
                format.normalized_extensions.end()) {
                return &format;
            }
        }
        return nullptr;
    }

    /// The one registered format claiming a file suffix in ANY type, or nullptr (the manager's suffix table).
    ///
    /// registerFormat() refuses a suffix another format of this manager already claims, so at most one format owns a
    /// suffix; the walk visits the types in id order and returns the first match, which keeps the answer deterministic
    /// even if that rule were ever broken.
    const Format* findFormatBySuffixAnyType(const String& extension) const
    {
        const String wanted = normalizeSuffix(extension);
        if (wanted.empty()) {
            return nullptr;
        }
        for (const auto& [type_id, registered] : formats) {
            static_cast<void>(type_id);
            for (const Format& format : registered) {
                if (std::find(format.normalized_extensions.begin(), format.normalized_extensions.end(), wanted) !=
                    format.normalized_extensions.end()) {
                    return &format;
                }
            }
        }
        return nullptr;
    }

    /// Registered openers, in registration order (a matching pass sorts a copy).
    std::vector<Opener> openers;

    /// One open document and the identity this manager issued for it; one entry per document, in creation order.
    struct Entry {
        DocumentId                id = 0;
        std::unique_ptr<Document> document;
    };

    /// The open documents, in creation order. The manager owns them and close() destroys them.
    std::vector<Entry> documents;

    /// The next identity to issue. Starts at 1 (0 means "not an open document") and is never rewound.
    DocumentId next_id = 1;

    /// The selected document, or nullptr. Borrowed: it is one of `documents`.
    Document* current = nullptr;

    /// The application-composed rule consulted before a close; empty when none is installed.
    DocumentManager::CloseGate close_gate;

    /// The application's question, asked when a document's own rule refuses its close; empty when none is installed.
    DocumentManager::CloseQuestion close_question;

    auto find(Document* document)
    {
        return std::find_if(documents.begin(), documents.end(), [document](const Entry& held) { return held.document.get() == document; });
    }

    /// Nesting depth of the event dispatches currently running; the outermost one releases retired documents.
    std::size_t event_depth = 0;

    /// Documents closed during an event dispatch, kept alive until the enclosing dispatch finishes.
    std::vector<std::unique_ptr<Document>> retired;

    /**
     * @brief Releases every document retired during the dispatch that just ended, when it was the outermost one.
     */
    void endEvent()
    {
        if (--event_depth != 0 || retired.empty()) {
            return;
        }
        std::vector<std::unique_ptr<Document>> dying = std::move(retired);
        retired.clear();
        dying.clear();
    }

    /**
     * @brief Fires one event without letting a handler's exception reach the manager (a handler is user code: see the
     *   class note, and CommandManager for the same wrapper), and keeps a document closed by a handler alive until the
     *   outermost dispatch ends.
     */
    template <typename TArgs>
    void fire(Event<DocumentManager, TArgs>& event, DocumentManager& owner, TArgs& args)
    {
        struct DispatchScope {
            Impl& impl;
            explicit DispatchScope(Impl& impl)
              : impl(impl)
            {
                ++impl.event_depth;
            }
            ~DispatchScope()
            {
                impl.endEvent();
            }
        } scope(*this);
        try {
            event.trigger(owner, args);
        }
        catch (const std::exception& e) {
            VN_LOGE("document event handler threw: {}", e.what());
        }
        catch (...) {
            VN_LOGE("document event handler threw");
        }
    }

    /**
     * @brief The one entry a document takes into the open set: create() and open() both hand their checked
     *   instance to it, so the two paths cannot behave differently.
     *
     * @param created  Document the factory/opener answered; the manager takes ownership when adopted.
     * @param type_id  The registration id the instance must report.
     * @param origin   Who made it (`the factory`, `an opener`), named in the log and the refusal sentence.
     * @param refusal  When non-null and the instance is refused, receives the sentence a caller can present.
     * @return The adopted document (borrowed), or nullptr when it was refused.
     */
    Document* adopt(std::unique_ptr<Document> created, const String& type_id, const String& origin, String* refusal = nullptr);
};

Document* DocumentManager::Impl::adopt(std::unique_ptr<Document> created, const String& type_id, const String& origin,
                                       String* refusal)
{
    if (created == nullptr) {
        VN_LOGW("{} of document type '{}' returned no document", toUtf8View(origin), toUtf8View(type_id));
        if (refusal != nullptr) {
            *refusal = String(u8"the ") + origin + u8" of '" + type_id + u8"' produced no document";
        }
        return nullptr;
    }
    if (created->typeId() != type_id) {
        // The registration and the instance must agree: everything in this manager is keyed by id, so a document
        // reporting another id would be listed under a type it does not answer to.
        const String actual = created->typeId();
        VN_LOGW("{} registered as '{}' created a '{}' document; refused", toUtf8View(origin), toUtf8View(type_id),
                toUtf8View(actual));
        if (refusal != nullptr) {
            *refusal = String(u8"the ") + origin + u8" of '" + type_id + u8"' produced a document of type '" + actual + u8"'";
        }
        return nullptr;
    }

    Document* document = created.get();
    documents.push_back(Entry{ next_id++, std::move(created) });
    return document;
}

DocumentManager::DocumentManager(Application* owner)
  : d(std::make_unique<Impl>())
{
    d->app = owner;
}

DocumentManager::~DocumentManager() = default;

bool DocumentManager::registerType(const DocumentTypeRegistration& registration)
{
    if (registration.type_id.empty()) {
        VN_LOGW("a document type without an id was refused");
        return false;
    }
    if (d->types.find(registration.type_id) != d->types.end()) {
        // One id is one type. Replacing the factory would leave documents the previous one built answering to an id
        // that no longer means what they are.
        VN_LOGW("document type '{}' is already registered; the second registration is ignored", toUtf8View(registration.type_id));
        return false;
    }

    // The creation declaration is registration data, so it is checked where it enters - by the same rule a command's
    // parameter table passes at registration (C11). A table a call could never satisfy is refused here, instead of
    // blaming the first caller that had nothing to do with it.
    if (const String problem = declarationProblem(std::span<const CommandParameterSet>(&registration.creation, 1)); !problem.empty()) {
        VN_LOGW("document type '{}' declares an invalid creation parameter set: {}", toUtf8View(registration.type_id), toUtf8View(problem));
        return false;
    }

    // The tag the plugin loader sets around a plugin's registration (Application::registrationOwner()), so a manager
    // panel can say which plugin contributed this type.
    const String owner = d->app != nullptr ? d->app->registrationOwner() : String();

    d->types.emplace(registration.type_id,
                     DocumentType{ registration.display_name, registration.description, registration.icon, owner,
                                   registration.creation, registration.create, registration.content });

    // What a surface derives from the type registry (the shell's Open/Save pages, the Recent page's reopenability)
    // re-reads it; fired after the type is stored, like `opened` fires after the document is in the set.
    EventArgs args;
    d->fire(types_changed, *this, args);
    return true;
}

bool DocumentManager::addOpener(TypeId                                                      payload_type,
                                const String&                                               type_id,
                                int                                                         priority,
                                std::function<std::unique_ptr<Document>(rptr<const Object>)> open,
                                std::function<int(rptr<const Object>)>                       refine)
{
    if (type_id.empty() || !open || payload_type == nullptr) {
        return false;
    }
    if (d->types.find(type_id) == d->types.end()) {
        // A payload nobody can build is worse than no registration: it looks like it works until something opens one.
        VN_LOGW("an opener for the unregistered document type '{}' was refused", toUtf8View(type_id));
        return false;
    }

    d->openers.push_back(Opener{ type_id, payload_type, payloadDepth(payload_type), priority, std::move(open), std::move(refine) });
    return true;
}

bool DocumentManager::isTypeRegistered(const String& type_id) const
{
    return d->types.find(type_id) != d->types.end();
}

void DocumentManager::setCloseGate(CloseGate gate)
{
    d->close_gate = std::move(gate);
}

void DocumentManager::setCloseQuestion(CloseQuestion question)
{
    d->close_question = std::move(question);
}

std::vector<DocumentTypeInfo> DocumentManager::types() const
{
    std::vector<DocumentTypeInfo> result;
    result.reserve(d->types.size());
    for (const auto& [type_id, type] : d->types) {
        result.push_back(describeType(type_id, type, d->formatsOf(type_id)));
    }
    return result;
}

std::optional<DocumentTypeInfo> DocumentManager::typeInfo(const String& type_id) const
{
    const auto type = d->types.find(type_id);
    if (type == d->types.end()) {
        return std::nullopt;
    }
    return describeType(type->first, type->second, d->formatsOf(type->first));
}

std::vector<DocumentOpenerInfo> DocumentManager::openers() const
{
    std::vector<DocumentOpenerInfo> result;
    result.reserve(d->openers.size());
    for (const Opener& opener : d->openers) {
        result.push_back(DocumentOpenerInfo{ opener.type_id, opener.payload_type->fullName(), opener.priority });
    }
    return result;
}

bool DocumentManager::registerFormat(const DocumentFormatRegistration& registration)
{
    if (registration.type_id.empty()) {
        VN_LOGW("a document format without a type id was refused");
        return false;
    }
    const auto type = d->types.find(registration.type_id);
    if (type == d->types.end()) {
        VN_LOGW("a format for the unregistered document type '{}' was refused", toUtf8View(registration.type_id));
        return false;
    }
    if (registration.name.empty()) {
        VN_LOGW("a format of document type '{}' without a name was refused", toUtf8View(registration.type_id));
        return false;
    }
    if (!registration.read && !registration.write) {
        VN_LOGW("the format '{}' of document type '{}' has neither read nor write; refused", toUtf8View(registration.name),
                toUtf8View(registration.type_id));
        return false;
    }
    if (registration.write && !type->second.content) {
        VN_LOGW("the writable format '{}' of document type '{}' was refused: the type registers no content callback",
                toUtf8View(registration.name), toUtf8View(registration.type_id));
        return false;
    }
    const bool declares_read_parameters = !registration.read_parameters.parameters.empty();
    if (registration.read_defaults && !declares_read_parameters) {
        VN_LOGW("the format '{}' of document type '{}' supplies read defaults without declared read parameters; refused",
                toUtf8View(registration.name), toUtf8View(registration.type_id));
        return false;
    }
    if (declares_read_parameters && !registration.read) {
        VN_LOGW("the format '{}' of document type '{}' declares read parameters without a read callback; refused",
                toUtf8View(registration.name), toUtf8View(registration.type_id));
        return false;
    }
    if (declares_read_parameters) {
        const String problem = declarationProblem(std::span<const CommandParameterSet>(&registration.read_parameters, 1));
        if (!problem.empty()) {
            VN_LOGW("the format '{}' of document type '{}' declares invalid read parameters: {}", toUtf8View(registration.name),
                    toUtf8View(registration.type_id), toUtf8View(problem));
            return false;
        }
    }

    const std::vector<Format>& existing = d->formatsOf(registration.type_id);
    if (std::any_of(existing.begin(), existing.end(), [&registration](const Format& format) { return format.name == registration.name; })) {
        VN_LOGW("the format '{}' of document type '{}' is already registered; the second registration is ignored",
                toUtf8View(registration.name), toUtf8View(registration.type_id));
        return false;
    }
    std::vector<String> claimed_here;
    claimed_here.reserve(registration.extensions.size());
    for (const String& suffix : registration.extensions) {
        if (!validFormatSuffix(suffix)) {
            VN_LOGW("the format '{}' of document type '{}' declares an invalid suffix '{}'", toUtf8View(registration.name),
                    toUtf8View(registration.type_id), toUtf8View(suffix));
            return false;
        }
        const String wanted = normalizeSuffix(suffix);
        if (std::find(claimed_here.begin(), claimed_here.end(), wanted) != claimed_here.end()) {
            VN_LOGW("the format '{}' of document type '{}' lists the suffix '{}' twice", toUtf8View(registration.name),
                    toUtf8View(registration.type_id), toUtf8View(suffix));
            return false;
        }
        // ONE FILE SUFFIX NAMES ONE FORMAT IN THIS MANAGER: the file-first open flow picks the format (and its type)
        // from a picked file's suffix alone, so a suffix another type already claims would make that answer depend on
        // registration order (`G1`). A suffix-less format stays out of this table entirely.
        if (const Format* const claiming = d->findFormatBySuffixAnyType(suffix); claiming != nullptr) {
            VN_LOGW("the format '{}' of document type '{}' declares the suffix '{}' already claimed by format '{}' of "
                    "document type '{}'",
                    toUtf8View(registration.name), toUtf8View(registration.type_id), toUtf8View(suffix),
                    toUtf8View(claiming->name), toUtf8View(claiming->type_id));
            return false;
        }
        claimed_here.push_back(wanted);
    }

    Format format;
    format.type_id               = registration.type_id;
    format.name                  = registration.name;
    format.extensions            = registration.extensions;
    format.normalized_extensions = std::move(claimed_here);
    format.owner                 = d->app != nullptr ? d->app->registrationOwner() : String();
    format.read_parameters       = registration.read_parameters;
    format.read_defaults         = registration.read_defaults;
    format.read                  = registration.read;
    format.write                 = registration.write;
    d->formats[registration.type_id].push_back(std::move(format));

    // The type's derived facts (can_open, can_save, save_extensions) may have changed: a surface showing them reads
    // the registry again.
    EventArgs args;
    d->fire(types_changed, *this, args);
    return true;
}

std::vector<DocumentFormatInfo> DocumentManager::formats(const String& type_id) const
{
    const std::vector<Format>&     registered = d->formatsOf(type_id);
    std::vector<DocumentFormatInfo> result;
    result.reserve(registered.size());
    for (const Format& format : registered) {
        result.push_back(describeFormat(format));
    }
    return result;
}

std::optional<DocumentFormatInfo> DocumentManager::findFormat(const String& type_id, const String& name) const
{
    const Format* registered = d->findFormatRecord(type_id, name);
    if (registered == nullptr) {
        return std::nullopt;
    }
    return describeFormat(*registered);
}

std::optional<DocumentFormatInfo> DocumentManager::formatForExtension(const String& type_id, const String& extension) const
{
    const Format* registered = d->findFormatBySuffix(type_id, extension);
    if (registered == nullptr) {
        return std::nullopt;
    }
    return describeFormat(*registered);
}

std::optional<DocumentFormatInfo> DocumentManager::formatForExtension(const String& extension) const
{
    const Format* registered = d->findFormatBySuffixAnyType(extension);
    if (registered == nullptr) {
        return std::nullopt;
    }
    return describeFormat(*registered);
}

std::optional<DocumentFormatReader> DocumentManager::readerForFormat(const String& type_id, const String& name) const
{
    const Format* registered = d->findFormatRecord(type_id, name);
    if (registered == nullptr || !registered->read) {
        return std::nullopt;
    }
    return describeReader(*registered);
}

std::optional<DocumentFormatReader> DocumentManager::readerForExtension(const String& type_id, const String& extension) const
{
    const Format* registered = d->findFormatBySuffix(type_id, extension);
    if (registered == nullptr || !registered->read) {
        return std::nullopt;
    }
    return describeReader(*registered);
}

std::optional<DocumentFormatReader> DocumentManager::readerForExtension(const String& extension) const
{
    const Format* registered = d->findFormatBySuffixAnyType(extension);
    if (registered == nullptr || !registered->read) {
        return std::nullopt;
    }
    return describeReader(*registered);
}

rptr<Document> DocumentManager::openPayload(rptr<const Object> payload, const String* only_type,
                                             const DocumentSource* source, const String* format)
{
    if (payload == nullptr) {
        return nullptr; // "Nothing to open from" is not an error: no opener is asked and nothing is reported.
    }

    // The key is the payload's own metadata. Compared with Type::operator==, which goes down to the C++ type_info: a
    // healthy process holds exactly one Type per C++ type (a second construction throws), and this keeps matching even
    // in the unlikely case of two modules having ended up with two Type objects for the same payload type.
    const Type* payload_type = payload->getType();

    /**
     * @brief A candidate is an INDEX into d->openers, never a pointer into it: user code runs below (refine, open), and registerOpener() appends to that
     *   vector, which reallocates it and would leave a pointer dangling mid-call.
     */
    struct Candidate {
        std::size_t order;
        int         score;
    };

    // Snapshot: an opener registered while this call runs does not join it (the rule EventBus::publish() follows for a
    // subscription added during a dispatch), so a single open cannot see a half-updated registry.
    const std::size_t      count = d->openers.size();
    std::vector<Candidate> candidates;
    for (std::size_t index = 0; index < count; ++index) {
        // A format open only considers the type's openers: the payload is the type's content, and another type's
        // opener must not steal it.
        if (only_type != nullptr && d->openers[index].type_id != *only_type) {
            continue;
        }
        // Registering a type accepts it AND anything derived from it (the same "is a kind of" EventBus substitutes
        // on), so a payload hierarchy needs no support from the framework: the opener gets the type it registered for.
        if (!payload_type->isKindOf(d->openers[index].payload_type)) {
            continue;
        }

        // Called on a copy OF THE OPENER (never of the payload - the framework does not copy payloads): refine is user
        // code and may register another opener, which moves the std::function that is running right now out from under
        // us.
        const std::function<int(rptr<const Object>)> refine = d->openers[index].refine;

        // No refine means "I take every payload of my type"; one that says 0 or below refuses it.
        const int score = refine ? refine(payload) : 1;
        if (score <= 0) {
            continue;
        }
        candidates.push_back(Candidate{ index, score });
    }

    if (candidates.empty()) {
        // Naming the payload type is what turns "it did not open" into "nothing here takes this thing".
        VN_LOGW("no opener accepts a payload of type '{}'", toUtf8View(payload_type->fullName()));
        return nullptr;
    }

    std::stable_sort(candidates.begin(), candidates.end(), [this](const Candidate& left, const Candidate& right) {
        const Opener& left_opener  = d->openers[left.order];
        const Opener& right_opener = d->openers[right.order];

        // Specificity first: "this kind of payload is mine" is a structural statement, and a content-based score must
        // not steal a payload from the opener that registered for the payload's own type.
        if (left_opener.payload_depth != right_opener.payload_depth) {
            return left_opener.payload_depth > right_opener.payload_depth;
        }
        if (left.score != right.score) {
            return left.score > right.score; // A finer judgement wins over a coarse one.
        }
        if (left_opener.priority != right_opener.priority) {
            return left_opener.priority > right_opener.priority;
        }
        return left.order < right.order; // Same payload, same priority: whoever registered first.
    });

    for (const Candidate& candidate : candidates) {
        // Opener copied again (not the payload), for the same reason as refine above: open is user code too. Re-read
        // through the index, never through a reference taken before a call that could have grown the vector.
        const std::function<std::unique_ptr<Document>(rptr<const Object>)> open = d->openers[candidate.order].open;
        const String                                          type_id = d->openers[candidate.order].type_id;

        Document* document = d->adopt(open(payload), type_id, u8"an opener");
        if (document == nullptr) {
            continue; // The opener failed (it logged why); a later candidate may still build one.
        }

        // The origin is recorded BEFORE `opened` fires, so a handler sees the source and format the document has.
        if (source != nullptr && format != nullptr) {
            document->recordOrigin(*source, *format);
        }

        DocumentEventArgs args(document);
        d->fire(opened, *this, args);

        // A handler may have closed it again ("it turned out not to be openable"): then the document is gone from the
        // open set, and handing it back would hand back a dangling pointer. The contract is "a usable document or
        // nullptr", never "a pointer that was valid a moment ago". (The dispatch kept it alive for its handlers; once
        // the outermost dispatch ends it is destroyed.)
        if (d->find(document) == d->documents.end()) {
            return nullptr;
        }
        return document;
    }
    return nullptr;
}

rptr<Document> DocumentManager::open(rptr<const Object> payload)
{
    return openPayload(payload, nullptr, nullptr, nullptr);
}

DocumentReadPreparation DocumentManager::prepareReadParameters(const DocumentFormatReader& reader) const
{
    if (reader.read_parameters.parameters.empty()) {
        return {};
    }

    DocumentReadPreparation prepared;
    prepared.declaration = reader.read_parameters;
    if (!reader.read_defaults) {
        return prepared;
    }

    CommandArguments supplied;
    try {
        supplied = reader.read_defaults();
    }
    catch (const std::exception& error) {
        return refuseReadPreparation(String(u8"the read parameter defaults provider failed: ") + String::fromUtf8(error.what()));
    }
    catch (...) {
        return refuseReadPreparation(u8"the read parameter defaults provider failed");
    }
    if (!supplied.tokens().empty()) {
        return refuseReadPreparation(u8"the read parameter defaults provider must return typed values");
    }

    for (const auto& entry : supplied.values()) {
        const String& name = entry.first;
        for (const CommandParameter& parameter : prepared.declaration.parameters) {
            if (parameter.name == name && parameter.required) {
                return refuseReadPreparation(String(u8"required read parameter --") + name + u8" cannot have a default");
            }
        }
    }

    // checkArguments() is the framework's one typed-value validator; relaxing the required flags lets an omitted
    // required parameter wait for resolution while every value the provider DOES return is checked exactly as a call
    // value would be (name, kind, constraint).
    CommandParameterSet constraint_probe = prepared.declaration;
    for (CommandParameter& parameter : constraint_probe.parameters) {
        parameter.required = false;
    }
    const CheckedArguments checked = checkArguments(constraint_probe, supplied);
    if (!checked.ok) {
        return refuseReadPreparation(checked.problem);
    }
    for (const auto& [name, value] : checked.canonical.values()) {
        const bool provided = std::any_of(supplied.values().begin(), supplied.values().end(),
                                          [&name](const auto& entry) { return entry.first == name; });
        if (!provided) {
            continue;
        }
        for (CommandParameter& parameter : prepared.declaration.parameters) {
            if (parameter.name == name) {
                parameter.default_value = value;
                break;
            }
        }
    }
    return prepared;
}

DocumentReadResolution DocumentManager::resolveReadValues(const DocumentReadPreparation& prepared,
                                                          const CommandArguments& supplied) const
{
    DocumentReadResolution resolution;
    if (!prepared.problem.empty()) {
        resolution.problem = prepared.problem;
        return resolution;
    }
    if (prepared.declaration.parameters.empty()) {
        if (!supplied.tokens().empty() || !supplied.values().empty()) {
            resolution.problem = String(u8"the format declares no read parameters");
        }
        return resolution;
    }
    const detail::DeclarationValidation validation =
      detail::validateInvocation(String(u8"read"), std::span<const CommandParameterSet>(&prepared.declaration, 1), supplied);
    if (!validation.ok) {
        resolution.problem = validation.problem.empty() ? String(u8"the read parameters are invalid") : validation.problem;
        return resolution;
    }
    resolution.values = validation.canonical;
    return resolution;
}

rptr<Document> DocumentManager::openFormat(const String& type_id, const String& format, const DocumentSource& source,
                                           vn::progress::ProgressRange progress)
{
    return openFormat(type_id, format, source, CommandArguments{}, std::move(progress));
}

rptr<Document> DocumentManager::openFormat(const String& type_id, const String& format, const DocumentSource& source,
                                           const CommandArguments& supplied_read_values,
                                           vn::progress::ProgressRange progress)
{
    if (!source.valid()) {
        VN_LOGW("open through format '{}' of document type '{}' refused: the source is invalid",
                toUtf8View(format), toUtf8View(type_id));
        return nullptr;
    }
    const std::optional<DocumentFormatReader> reader = readerForFormat(type_id, format);
    if (!reader.has_value()) {
        VN_LOGW("document type '{}' has no readable format '{}'", toUtf8View(type_id), toUtf8View(format));
        return nullptr;
    }
    const DocumentReadPreparation prepared = prepareReadParameters(*reader);
    if (!prepared.problem.empty()) {
        VN_LOGW("open through format '{}' of document type '{}' refused: {}", toUtf8View(format),
                toUtf8View(type_id), toUtf8View(prepared.problem));
        return nullptr;
    }
    const DocumentReadResolution resolution = resolveReadValues(prepared, supplied_read_values);
    if (!resolution.problem.empty()) {
        VN_LOGW("open through format '{}' of document type '{}' refused: {}", toUtf8View(format),
                toUtf8View(type_id), toUtf8View(resolution.problem));
        return nullptr;
    }

    std::unique_ptr<vn::Object> payload = reader->read(source, resolution.values, std::move(progress));
    if (payload == nullptr) {
        VN_LOGW("the format '{}' of document type '{}' read no payload", toUtf8View(format), toUtf8View(type_id));
        return nullptr;
    }
    return openFormatPayload(*reader, source, std::move(payload));
}

rptr<Document> DocumentManager::openFormatPayload(const DocumentFormatReader& reader, const DocumentSource& source,
                                                  std::unique_ptr<vn::Object> payload)
{
    if (!source.valid()) {
        VN_LOGW("open through format '{}' of document type '{}' refused: the source is invalid",
                toUtf8View(reader.name), toUtf8View(reader.type_id));
        return nullptr;
    }
    const Format* registered = d->findFormatRecord(reader.type_id, reader.name);
    if (registered == nullptr || !registered->read) {
        VN_LOGW("document type '{}' has no readable format '{}'", toUtf8View(reader.type_id),
                toUtf8View(reader.name));
        return nullptr;
    }
    if (payload == nullptr) {
        VN_LOGW("no payload was given for the format '{}' of document type '{}'", toUtf8View(reader.name),
                toUtf8View(reader.type_id));
        return nullptr;
    }
    return openPayload(payload.get(), &reader.type_id, &source, &reader.name);
}

bool DocumentManager::canSave(const Document& document) const
{
    if (!document.source().valid()) {
        return false;
    }
    const String format_name = document.format();
    if (format_name.empty()) {
        return false;
    }
    const Format* format = d->findFormatRecord(document.typeId(), format_name);
    return format != nullptr && format->write != nullptr;
}

bool DocumentManager::writeThrough(Document& document, const String& format_name, const DocumentSource& source)
{
    const auto type = d->types.find(document.typeId());
    if (type == d->types.end() || !type->second.content) {
        VN_LOGW("the document '{}' cannot be saved: its type '{}' registers no content callback", toUtf8View(document.title()),
                toUtf8View(document.typeId()));
        return false;
    }
    const Format* format = d->findFormatRecord(document.typeId(), format_name);
    if (format == nullptr || !format->write) {
        VN_LOGW("document type '{}' has no writable format '{}'", toUtf8View(document.typeId()), toUtf8View(format_name));
        return false;
    }

    // Copy both callbacks and the name BEFORE any user code runs: the content callback or the writer may register
    // another format of the type, which reallocates the type's format list and invalidates `format` (G10). The
    // content is the type owner's payload; write runs here, on the application thread, between the content callback
    // and markSaved() - it is never handed out as a value (C14, N16).
    const std::function<bool(const vn::Object&, const DocumentSource&)> write = format->write;
    const String                                                        written_format = format->name;
    const std::function<std::unique_ptr<vn::Object>(const Document&)>   content = type->second.content;

    std::unique_ptr<vn::Object> payload = content(document);
    if (payload == nullptr) {
        VN_LOGW("the content callback of document type '{}' produced no payload for '{}'", toUtf8View(document.typeId()),
                toUtf8View(document.title()));
        return false;
    }
    if (!write(*payload, source)) {
        VN_LOGW("the format '{}' refused to write '{}'", toUtf8View(written_format), toUtf8View(document.title()));
        return false;
    }
    return true;
}

bool DocumentManager::save(Document& document)
{
    if (!canSave(document)) {
        return false;
    }
    if (!writeThrough(document, document.format(), document.source())) {
        return false;
    }
    document.markSaved();
    return true;
}

bool DocumentManager::saveAs(Document& document, const DocumentSource& source, const String& format_name)
{
    if (!source.valid()) {
        VN_LOGW("save-as refused: the source is invalid");
        return false;
    }
    if (!writeThrough(document, format_name, source)) {
        return false;
    }
    document.recordOrigin(source, format_name);
    document.markSaved();

    // The document's source and format just changed under a live document: announce the established origin so the
    // framework's own listeners (the recent list) and any host follow it without each caller remembering to repeat
    // the record.
    DocumentEventArgs args(&document);
    d->fire(saved_as, *this, args);
    return true;
}

CreationResult DocumentManager::create(const DocumentCreation& creation)
{
    CreationResult result;

    const auto type = d->types.find(creation.type_id);
    if (type == d->types.end()) {
        result.reason = String(u8"no document type is registered as '") + creation.type_id + u8"'";
        VN_LOGW("{}", toUtf8View(result.reason));
        return result;
    }
    if (!type->second.create) {
        // Legitimate: a type that can only be opened (it has no "empty" state to start from).
        result.reason = String(u8"document type '") + creation.type_id + u8"' can only be opened, not created";
        VN_LOGW("{}", toUtf8View(result.reason));
        return result;
    }

    // The type's declaration is the contract; the factory never sees a value it did not declare (G1, G4).
    const CheckedArguments checked = checkArguments(type->second.creation, creation.values);
    if (!checked.ok) {
        result.reason = String(u8"document type '") + creation.type_id + u8"' refused its creation values: " + checked.problem;
        return result;
    }

    String             refusal;
    Document* document = d->adopt(type->second.create(checked.canonical),
                                  creation.type_id, u8"the factory", &refusal);
    if (document == nullptr) {
        result.reason = std::move(refusal);
        return result;
    }

    DocumentEventArgs args(document);
    d->fire(opened, *this, args);

    // A handler is free to close the document it was just told about, and then this pointer is not a document any more.
    // Nothing was refused there: the application made one and decided not to keep it, so the answer says so by being
    // empty rather than by inventing a reason.
    if (d->find(document) == d->documents.end()) {
        return result;
    }
    result.document = document;
    return result;
}

Document* DocumentManager::create(const String& type_id)
{
    CreationResult created = create(DocumentCreation{ type_id, CommandArguments() });
    if (created.document == nullptr && !created.reason.empty()) {
        // The convenience form has no reason channel; the log is where a caller of this overload can read it.
        VN_LOGW("{}", toUtf8View(created.reason));
    }
    return created.document;
}

std::vector<Document*> DocumentManager::documents() const
{
    std::vector<Document*> result;
    result.reserve(d->documents.size());
    for (const auto& held : d->documents) {
        result.push_back(held.document.get());
    }
    return result;
}

Document* DocumentManager::current() const
{
    return d->current;
}

std::vector<Document*> DocumentManager::findByTitleOrTypeId(const String& title_or_type_id) const
{
    std::vector<Document*> matches;
    if (title_or_type_id.empty()) {
        return matches;
    }

    for (const auto& held : d->documents) {
        if (held.document->title() == title_or_type_id) {
            matches.push_back(held.document.get());
        }
    }
    if (!matches.empty()) {
        return matches;
    }

    for (const auto& held : d->documents) {
        if (held.document->typeId() == title_or_type_id) {
            matches.push_back(held.document.get());
        }
    }
    return matches;
}

bool DocumentManager::setCurrent(Document* document)
{
    DocumentId selected_id = 0;
    if (document != nullptr) {
        const auto held = d->find(document);
        if (held == d->documents.end()) {
            return false;
        }
        selected_id = held->id;
    }
    if (d->current == document) {
        return true;
    }

    d->current = document;
    DocumentEventArgs args(document);
    d->fire(current_changed, *this, args);

    // A handler may have closed the selected document or selected another one during the event; the answer reports
    // whether the requested document is still current, by id so a recycled address cannot answer for it.
    if (document == nullptr) {
        return d->current == nullptr;
    }
    return d->current != nullptr && documentId(d->current) == selected_id;
}

CloseResult DocumentManager::close(Document* document)
{
    // A pointer names a LIVE borrow: resolve it once, then run the one close path. A pointer this manager does not
    // hold is not a refusal by either half - the document is simply not open here.
    const DocumentId id = documentId(document);
    if (id == 0) {
        return CloseResult(CloseRefusal::NotOpen);
    }
    return close(id);
}

CloseResult DocumentManager::close(DocumentId id)
{
    // The one lookup, used twice: the question may run an event loop, and a close delivered from inside it can end this
    // document's life - the id still identifies it afterwards, the iterator and the pointer do not.
    const auto find_held = [this, id]() {
        return std::find_if(d->documents.begin(), d->documents.end(), [id](const Impl::Entry& entry) { return entry.id == id; });
    };

    auto held = find_held();
    if (held == d->documents.end()) {
        return CloseResult(CloseRefusal::NotOpen);
    }

    Document* document = held->document.get();

    // The gate names a fact the document cannot see (a command acting on it right now), and a task in progress has not
    // committed a change yet - a content-defined canClose() would say "yes". Its answer is only true for the INSTANT it
    // is given, which is why the same probe answers both asks below: once before the document is asked whether it may
    // close, and once after a close question that may have run an event loop.
    const auto gate_refusal = [&]() -> std::optional<CloseAnswer> {
        if (!d->close_gate) {
            return std::nullopt;
        }
        CloseAnswer answer = d->close_gate(document);
        if (answer.allowed) {
            return std::nullopt;
        }
        if (!answer.reason.empty()) {
            VN_LOGW("document '{}' was not closed: {}", toUtf8View(document->title()), toUtf8View(answer.reason));
        }
        return answer;
    };

    if (std::optional<CloseAnswer> refused = gate_refusal(); refused.has_value()) {
        return CloseResult(CloseRefusal::Gate, std::move(refused->reason));
    }
    if (!document->canClose()) {
        // The document's own rule refused. With no question that refusal is the whole answer (a headless host cannot
        // ask). With one, the application may settle it - save the document, or let the user discard it - and an allow
        // answer lets the close past the rule it was asked to settle. The gate was asked first on purpose: a save
        // asked while a task is running would write content that task may still change.
        if (!d->close_question) {
            // Refused: the open set and the selection are untouched, so the caller can save and try again. No sentence:
            // the judgement is the document type's own product knowledge, not a sentence this manager invents for it.
            return CloseResult(CloseRefusal::Document);
        }
        CloseAnswer answer = d->close_question(*document);
        if (!answer.allowed) {
            // The answer's own sentence travels: a question that could not settle the refusal (a write that failed)
            // says why, and a "do not close" carries none - the person who answered needs no explanation.
            return CloseResult(CloseRefusal::Question, std::move(answer.reason));
        }

        // THE QUESTION YIELDS: it may run a modal on this thread, so the event loop is live for as long as the answer
        // is outstanding - a chain can start, or one that was scheduled can act on this document, WHILE the user is
        // answering, and a second close delivered from inside the dialog may already have ended this one. Both the
        // iterator and the pointer are stale; the id is not, and an id that stopped matching is exactly `NotOpen`.
        held = find_held();
        if (held == d->documents.end()) {
            return CloseResult(CloseRefusal::NotOpen);
        }
        document = held->document.get();

        // The gate's earlier answer is stale by construction, so it is asked again before the document leaves the set:
        // a close must never destroy what a live chain now holds (`P16`).
        if (std::optional<CloseAnswer> refused = gate_refusal(); refused.has_value()) {
            return CloseResult(CloseRefusal::Gate, std::move(refused->reason));
        }
    }

    // Out of the set FIRST (a handler that walks documents() sees the set as it is now), but alive until the end of
    // this function: the events below are the last moment a handler may read the document.
    std::unique_ptr<Document> closing = std::move(held->document);
    d->documents.erase(held);

    const bool was_current = (d->current == document);
    if (was_current) {
        // BEFORE `closed` on purpose: a host that picks a replacement in its `closed` handler would otherwise have its
        // choice overwritten by this very notification (see the header).
        d->current = nullptr;
        DocumentEventArgs cleared(nullptr);
        d->fire(current_changed, *this, cleared);
    }

    DocumentEventArgs args(document);
    d->fire(closed, *this, args);

    // A close requested from an event handler (the opened/current_changed dispatch that is still running around us)
    // cannot destroy the document yet: the remaining handlers of that event hold a borrowed pointer to it and may read
    // it. Retire it to the enclosing dispatch, which destroys it when the outermost event finishes. A close from
    // outside dispatch still destroys on return, as the header promises.
    if (d->event_depth > 0) {
        d->retired.push_back(std::move(closing));
    }
    return CloseResult(CloseRefusal::None);
}

DocumentId DocumentManager::documentId(const Document* document) const
{
    if (document == nullptr) {
        return 0;
    }
    for (const auto& held : d->documents) {
        if (held.document.get() == document) {
            return held.id;
        }
    }
    return 0;
}

VN_APPFW_NS_END
