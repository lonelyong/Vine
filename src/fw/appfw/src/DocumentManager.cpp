#include <vine/appfw/DocumentManager.hpp>

#include <algorithm>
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

VN_APPFW_NS_BEGIN

namespace
{

// UTF-8 view of a text for logging, without allocating (the same one-line helper ConfigManager.cpp and
// PluginManager.cpp carry; vn::String is UTF-8-backed, so this is a view over the same bytes).
std::string_view toUtf8View(const String& s) noexcept
{
    return { reinterpret_cast<const char*>(s.data()), s.size() };
}

/**
 * @brief Fires one event without letting a handler's exception reach the manager (a handler is user code: see the class note, and CommandManager for the same
 *   wrapper).
 */
void fireEvent(Event<DocumentManager, DocumentEventArgs>& event, DocumentManager& owner, DocumentEventArgs& args)
{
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
 * @brief One registered type: what to show for it, who registered it, what a new one may be told and how to make one.
 */
struct DocumentType {
    String                                           display_name;
    String                                           description;
    String                                           icon;
    String                                           owner;
    CommandParameterSet                              creation; // What a new one may be told; empty for no choice.
    std::function<Document*(const CommandArguments&)> create;  // May be empty: a type that can only be opened.
};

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
    String                                          source_scheme;
    std::function<Document*(raw_ptr<const Object>)> open;
    std::function<int(raw_ptr<const Object>)>       refine; // May be empty: accept with score 1.
};

} // namespace

VN_OBJECT_META_IMPL(DocumentEventArgs, EventArgs)

DocumentEventArgs::DocumentEventArgs(Document* document)
  : document_(document)
{}

Document* DocumentEventArgs::document() const
{
    return document_;
}

struct DocumentManager::Impl {
    /// Application this manager belongs to, or nullptr for a standalone one (only the registration-owner tag needs it).
    Application* app = nullptr;

    /// Registered types by id; a map, so types() is ordered by id and does not depend on registration order.
    std::map<String, DocumentType> types;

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

    /**
     * @brief 一个文档进集合的唯一入口：create() 与 openPayload() 都把校验过的实例交给它（保证两者的行为一致）。
     */
    Document* adopt(std::unique_ptr<Document> created, const String& type_id, const String& origin);
};

Document* DocumentManager::Impl::adopt(std::unique_ptr<Document> created, const String& type_id, const String& origin)
{
    if (created == nullptr) {
        VN_LOGW("{} of document type '{}' returned no document", toUtf8View(origin), toUtf8View(type_id));
        return nullptr;
    }
    if (created->typeId() != type_id) {
        // 注册与实例必须一致：管理器里的一切都以 id 为键，报另一个 id 的文档会被列在它并不应答的类型下。
        VN_LOGW("{} registered as '{}' created a '{}' document; refused", toUtf8View(origin), toUtf8View(type_id), toUtf8View(created->typeId()));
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
                                   registration.creation, registration.create });
    return true;
}

bool DocumentManager::addOpener(TypeId                                          payload_type,
                                const String&                                   type_id,
                                int                                             priority,
                                String                                          source_scheme,
                                std::function<Document*(raw_ptr<const Object>)> open,
                                std::function<int(raw_ptr<const Object>)>       refine)
{
    if (type_id.empty() || !open || payload_type == nullptr) {
        return false;
    }
    if (d->types.find(type_id) == d->types.end()) {
        // A payload nobody can build is worse than no registration: it looks like it works until something opens one.
        VN_LOGW("an opener for the unregistered document type '{}' was refused", toUtf8View(type_id));
        return false;
    }

    d->openers.push_back(Opener{ type_id, payload_type, payloadDepth(payload_type), priority, std::move(source_scheme), std::move(open), std::move(refine) });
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
        DocumentTypeInfo info;
        info.type_id      = type_id;
        info.display_name = type.display_name;
        info.description  = type.description;
        info.icon         = type.icon;
        info.owner        = type.owner;
        info.can_create   = (type.create != nullptr);
        info.creation     = type.creation;

        // What the type can be built FROM: filled from the openers, so a panel answers "can anything open this?"
        // without the framework knowing a single payload type. The name is the payload's own (its metadata), not a
        // second name supplied at registration, so the two cannot disagree.
        for (const Opener& opener : d->openers) {
            if (opener.type_id != type_id) {
                continue;
            }
            info.payload_types.push_back(opener.payload_type->fullName());
            if (!opener.source_scheme.empty() &&
                std::find(info.source_schemes.begin(), info.source_schemes.end(), opener.source_scheme) == info.source_schemes.end())
            {
                info.source_schemes.push_back(opener.source_scheme);
            }
        }

        result.push_back(std::move(info));
    }
    return result;
}

Document* DocumentManager::open(raw_ptr<const Object> payload)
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
        // Registering a type accepts it AND anything derived from it (the same "is a kind of" EventBus substitutes
        // on), so a payload hierarchy needs no support from the framework: the opener gets the type it registered for.
        if (!payload_type->isKindOf(d->openers[index].payload_type)) {
            continue;
        }

        // Called on a copy OF THE OPENER (never of the payload - the framework does not copy payloads): refine is user
        // code and may register another opener, which moves the std::function that is running right now out from under
        // us.
        const std::function<int(raw_ptr<const Object>)> refine = d->openers[index].refine;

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
        const std::function<Document*(raw_ptr<const Object>)> open    = d->openers[candidate.order].open;
        const String                                          type_id = d->openers[candidate.order].type_id;

        Document* document = d->adopt(std::unique_ptr<Document>(open(payload)), type_id, u8"an opener");
        if (document == nullptr) {
            continue; // The opener failed (it logged why); a later candidate may still build one.
        }

        DocumentEventArgs args(document);
        fireEvent(opened, *this, args);

        // A handler may have closed it again ("it turned out not to be openable"): then the document is gone from the
        // open set and destroyed, and handing it back would hand back a dangling pointer. The contract is "a usable
        // document or nullptr", never "a pointer that was valid a moment ago".
        if (d->find(document) == d->documents.end()) {
            return nullptr;
        }
        return document;
    }
    return nullptr;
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

    Document* document = d->adopt(std::unique_ptr<Document>(type->second.create(checked.canonical)),
                                  creation.type_id, u8"the factory");
    if (document == nullptr) {
        result.reason = String(u8"the factory of '") + creation.type_id + u8"' produced no document of that type";
        return result;
    }

    DocumentEventArgs args(document);
    fireEvent(opened, *this, args);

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
    if (document != nullptr && d->find(document) == d->documents.end()) {
        return false;
    }
    if (d->current == document) {
        return true;
    }

    d->current = document;

    DocumentEventArgs args(document);
    fireEvent(currentChanged, *this, args);
    return true;
}

CloseResult::CloseResult(CloseRefusal refusal, String reason)
  : refusal_(refusal)
  , reason_(std::move(reason))
{}

bool CloseResult::isClosed() const noexcept
{
    return refusal_ == CloseRefusal::None;
}

CloseRefusal CloseResult::refusal() const noexcept
{
    return refusal_;
}

const String& CloseResult::reason() const noexcept
{
    return reason_;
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
        fireEvent(currentChanged, *this, cleared);
    }

    DocumentEventArgs args(document);
    fireEvent(closed, *this, args);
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

namespace
{

/**
 * @brief Writes one sentence through the current application's text channel, when there is one to write to.
 *
 * @param sentence The sentence to present; an empty one writes nothing.
 */
void presentSentence(const String& sentence)
{
    if (sentence.empty()) {
        return;
    }
    Application* const app = Application::current();
    if (app == nullptr) {
        return;
    }
    if (UserIO* const io = app->userIO(); io != nullptr) {
        io->putString(sentence);
    }
}

} // namespace

void presentCloseRefusal(const CloseResult& result)
{
    if (result.isClosed()) {
        return;
    }
    presentSentence(result.reason());
}

void presentCloseRefusal(const CloseAnswer& answer)
{
    if (answer.allowed) {
        return;
    }
    presentSentence(answer.reason);
}

VN_APPFW_NS_END
