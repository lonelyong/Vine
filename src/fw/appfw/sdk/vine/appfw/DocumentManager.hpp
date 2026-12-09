#pragma once

#include "appfw_global.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include <vine/Events.hpp>
#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/Type.hpp>
#include <vine/appfw/CloseAnswer.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/raw_ptr.hpp>

VN_APPFW_NS_BEGIN

class Application;
class Document;

/**
 * @brief A type that may be registered as a payload: an Object that carries type metadata of its own.
 *
 * A payload's own Type is the key an opener is registered under (registerOpener()) and what openPayload() matches a
 * concrete payload against, which is why the metadata has to be the payload's own and not an inherited one: without
 * VN_OBJECT_META_DECL, desc() would resolve to Object::desc() and key every such payload on the same type. Declaring
 * it is that half of the rule - the second half is VN_OBJECT_META_IMPL in exactly one translation unit, which the type
 * metadata enforces itself rather than the framework: Type refuses a second Type for the same C++ type. So a payload is
 * deliberately not header-only.
 */
template <typename T>
concept DocumentPayload = ObjectBased<T> && TypeDescribed<T> && (&T::desc != &Object::desc);

/**
 * @brief Stable identity of one open document, issued by the manager that adopted it.
 *
 * @details
 * - An id is valid while the document is in that manager's open set, and a manager never reuses one. A close that
 *   outlives the frame which requested it (a command's `afterExecution()` step) therefore names the document by id:
 *   the `Document*` it was dispatched with is a borrow that ends with the frame.
 * - Zero is not an id. It is what `DocumentManager::documentId()` returns for a document the manager does not hold.
 */
using DocumentId = std::uint64_t;

/**
 * @brief Which rule refused a close request.
 *
 * @details
 * - `Gate` is the framework's answer: a live command declared this document, so the close gate refused. The gate's
 *   sentence is `CloseResult::reason()`.
 * - `Document` is the document's own answer (`canClose()`), which carries no sentence: what refuses and what to say
 *   about it belong to the document type's product.
 * - `Question` is the application's answer: `canClose()` refused, the application installed a close question, and the
 *   answer was "do not close". It carries the answer's sentence when the question stated one (a save that failed says
 *   why) and none when the user cancelled - the person who answered needs no explanation.
 * - `NotOpen` is the manager's answer: it holds no document with the requested id, so no close was attempted and
 *   nothing changed. This is a different outcome from `None`, which means the document did close.
 * - `None` is the only value a successful close reports.
 *
 * The values are APPENDED, never reordered: a plugin compares them across the module boundary.
 */
enum class CloseRefusal : std::uint8_t
{
    None,     // The document closed.
    Gate,     // The close gate refused; reason() carries its sentence.
    Document, // The document's canClose() refused.
    NotOpen,  // No open document has the requested id; nothing was attempted.
    Question, // canClose() refused and the application's close question did not allow the close.
};

/**
 * @brief The outcome of one close request: which rule answered, and the sentence it stated.
 *
 * @details
 * - The result is returned rather than only logged because the party that ASKED for the close is the one that can
 *   present it: the window's tab, a floating window, the console command. A close that reports only "no" is the
 *   failure mode this type exists to remove.
 * - THE OUTCOME IS ONE FACT, HELD ONCE: the refusal kind is the whole answer, and `None` means the document closed -
 *   `isClosed()` derives from it, so an outcome cannot say "closed" and name a refusing rule at the same time (`G1`,
 *   `G4`). A second `bool` member would be the same fact spelled twice, and its default would be a contradiction.
 * - `refusal()` says WHICH rule answered, because they answer to different owners: the gate's sentence is the
 *   framework's to show, while the document's veto is product knowledge with no framework sentence.
 */
class VN_APPFW_API CloseResult {
  public:
    CloseResult() = delete;

    /**
     * @brief Constructs the outcome of one close request.
     *
     * @param refusal Which rule answered; `None` means the document closed, `NotOpen` means nothing was attempted.
     * @param reason  The refusing rule's sentence; empty when it stated none, and always empty for `None` / `NotOpen`.
     */
    CloseResult(CloseRefusal refusal, String reason = {});

  public:
    /**
     * @brief Returns whether the document was closed.
     *
     * @return true exactly when refusal() is `None`; there is no other state it can report.
     */
    bool isClosed() const noexcept;

    /**
     * @brief Returns which rule answered the close.
     *
     * @return The rule's kind; `None` exactly when the document closed, `NotOpen` when the manager did not hold it.
     */
    CloseRefusal refusal() const noexcept;

    /**
     * @brief Returns the refusing rule's sentence, or an empty string.
     *
     * @return The sentence of the rule that refused - the close gate's, or the close question's when it stated one;
     *         empty for `Document`, `NotOpen`, `None`, and a question the user answered with "do not close".
     */
    const String& reason() const noexcept;

  private:
    CloseRefusal refusal_;
    String       reason_;
};

/**
 * @brief Presents a close refusal through the current application's `UserIO`, when the outcome carries a sentence.
 *
 * @details
 * - THE ONE PRESENTATION OF A CLOSE REFUSAL: the window's close gate (which holds a `CloseAnswer`), the document's
 *   tab, a floating window and `close_document` (which hold a `CloseResult`) all reach the user through this rule, so
 *   the sentence a rule stated is shown the same way wherever the ask came from (`G1`, `G6`).
 * - A refusing rule's sentence is shown when it stated one (the close gate always does; a close question does when it
 *   could not settle the refusal). A `Document` refusal and `NotOpen` are silent, and so is a cancelled answer: the
 *   first two have nothing to say, and the third was answered by the person who asked for the close.
 * - This is the framework's presentation of its own answer, not a dialog: it writes one line through the application's
 *   text channel. A product that wants a modal asks inside its own gate, where the question belongs.
 * - A process with no current application, or one that has no `UserIO`, presents nothing; the outcome is still the
 *   caller's to read.
 *
 * @param result The close outcome to present; only a refusal that stated a sentence is written.
 */
VN_APPFW_API void presentCloseRefusal(const CloseResult& result);

/**
 * @brief Presents the answer a close rule gave, through the same rule `presentCloseRefusal(const CloseResult&)` uses.
 *
 * @details
 * - This is the form a party that HOLDS THE ANSWER rather than an outcome calls - the window's close filter, which
 *   asked its gate and has the `CloseAnswer` in hand. It presents exactly the sentences the outcome form presents, so
 *   a window refusal and a document refusal cannot drift into two presentations of one fact (`G1`, `G6`).
 * - An allowed answer and one that states no sentence present nothing.
 *
 * @param answer The answer to present; only a refusal that stated a sentence is written.
 */
VN_APPFW_API void presentCloseRefusal(const CloseAnswer& answer);

/**
 * @brief Document event arguments: carry the document the event is about.
 *
 * `opened` and `closed` carry the document that entered or left the open set; `currentChanged` carries the NEW current
 * document, which is null when the manager has none. A handler may read the document (its title, its dirty state) but
 * must not assume it stays alive after the event returns - for `closed` this event is the last moment the document
 * exists at all.
 */
class VN_APPFW_API DocumentEventArgs : public EventArgs {
    VN_OBJECT_META_DECL;

  public:
    /**
     * @brief Wraps the document an event is about.
     *
     * @param document Document the event is about; null means "no current document" for currentChanged.
     */
    explicit DocumentEventArgs(Document* document);

    /**
     * @brief Returns the document the event is about.
     *
     * @return The document, or nullptr for a currentChanged that means "none".
     */
    Document* document() const;

  private:
    Document* document_;
};

/**
 * @brief What a plugin registers for one document type: how to show it and how to make one.
 *
 * A struct rather than a parameter list because every field but the id is optional and named at the call site (see
 * CommandInfo for the same reasoning on the listing side).
 */
struct DocumentTypeRegistration {
    /// Id create() and registerOpener() take, and what Document::typeId() must report; required, never empty.
    String type_id;

    /// Name to show a user (may be empty; a host falls back to the id).
    String display_name;

    /// Longer text for a manager panel or a tooltip (may be empty).
    String description;

    /// Inline SVG, the same form VN_DECLARE_PLUGIN takes (may be empty).
    String icon;

    /**
     * @brief What a new document of this type may be told; empty means "nothing to choose".
     *
     * @details
     * - The values a create factory receives are checked against THIS declaration by `create()`, so a type states
     *   its creation choice once, and every entry that makes one (the shell's `open_document`, a product's New
     *   surface, a script) is validated by the same rule (`G1`, `G4`).
     * - It is the command-parameter vocabulary: a choice is a `Choice` with its `choices`, a value with a default is
     *   an optional parameter that carries one, and a required one must be supplied. A type with no creation choice
     *   leaves it empty.
     * - The set itself is checked when the type is registered, by the framework's one declaration rule: a declaration
     *   a call could only discover as broken is refused before any call is made.
     */
    CommandParameterSet creation;

    /// Creates a document with NO source (a "new document"), told the validated creation values; may be null for a
    /// type that can only be opened.
    std::function<Document*(const CommandArguments&)> create;
};

/**
 * @brief One registered document type, as a manager panel needs it.
 *
 * The registration fields, plus what the registry knows and the type cannot say for itself: who registered it, whether
 * it can be created from nothing, and what it can be built FROM (the payload list, filled by registerOpener()).
 */
struct DocumentTypeInfo {
    /// Id create() and openers take.
    String type_id;
    /// Name to show a user; empty when the type registered none.
    String display_name;
    /// Longer text; empty when the type registered none.
    String description;
    /// Inline SVG; empty when the type registered none.
    String icon;
    /// Name of the plugin that registered the type; empty for a host registration.
    String owner;
    /// Whether registerType() was given a create factory (false: the type can only be opened).
    bool can_create = false;
    /// Fully qualified names of the payload types this type's openers accept, from each payload's own metadata (the
    /// payload name is not registered separately: the type is the key, so its name cannot drift from it).
    std::vector<String> payload_types;
    /// Source schemes this type's openers produce (see DocumentSource::scheme); empty for a type with no openers.
    std::vector<String> source_schemes;
    /// What a new document of this type may be told (empty: nothing to choose); see DocumentTypeRegistration::creation.
    CommandParameterSet creation;
};

/**
 * @brief One request to make a new document: the type, and the values its declared creation asks for.
 *
 * @details
 * - The values are checked against the type's `DocumentTypeRegistration::creation` by `create()`, so a caller states
 *   what the user chose and does not repeat the "what is allowed" rule.
 * - An empty `values` is the "no choice stated" case: the type's defaults apply, and a type whose creation declares a
 *   required parameter refuses the request instead of inventing a value.
 */
struct VN_APPFW_API DocumentCreation {
    /// Id of a registered type.
    String type_id;
    /// Values for the type's declared creation set; a name the declaration does not carry is refused.
    CommandArguments values;
};

/**
 * @brief One creation attempt's answer: the document, or the sentence saying why none was made.
 *
 * @details
 * - `document` is borrowed: the manager owns it, exactly like `create()`'s return value.
 * - Both members are empty/null when a handler of `opened` closed the new document again before `create()`
 *   returned - the framework made one, and the application decided not to keep it.
 */
struct VN_APPFW_API CreationResult {
    /// The new document (owned by the manager), or null when nothing was created.
    Document* document{ nullptr };
    /// Why nothing was created; empty on success.
    String reason;
};

/**
 * @brief What an opener registration carries: the document type it builds and how it builds one from a payload.
 *
 * A struct rather than a parameter list for the same reason DocumentTypeRegistration is one: every field but the id and
 * the callback is optional, and named fields at the call site cannot be swapped for one another - which two
 * std::function parameters of different signatures certainly can. It is templated on the payload type because that is
 * what the framework keys the registration under and what makes the callbacks typed: an opener receives its own payload
 * type, never an Object it has to cast itself.
 *
 * A designated initializer list has to follow the declaration order below (C++20): type_id, priority, open,
 * source_scheme, refine.
 */
template <typename Payload>
struct DocumentOpenerRegistration {
    /// Id of the registered type this opener builds (see registerType()); required, never empty, and registered first.
    String type_id;

    /// Tie-breaker among openers of the same payload, higher first; may be negative (see registerOpener()).
    int priority = 0;

    /// Builds the document from the payload; required (a registration without one is refused).
    std::function<Document*(const Payload&)> open;

    /// Scheme this opener produces (DocumentSource::scheme), for listing; may be empty.
    String source_scheme;

    /// Optional finer judgement on the payload: a score above 0 accepts it (higher is tried earlier), 0 and below
    /// refuses it. A registration with no refine accepts every payload of its type with score 1.
    std::function<int(const Payload&)> refine;
};

/**
 * @brief Owns the open documents: which types exist, which documents are open, which one is current.
 *
 * The framework's whole document surface, and deliberately no more: it answers "what is open" and "which one is
 * current" and lets the application decide everything else. It knows NOTHING about single- versus multi-document
 * applications (a host that allows one at a time closes the previous one itself), nothing about layout or tabs, and
 * nothing about views: a document type says what it is, a view type says how it is shown, a host decides where.
 *
 * Application holds the single instance (Application::documentManager()).
 *
 * THREAD AFFINITY: application thread only, like the documents it owns. It carries no lock on purpose: the mutations
 * it makes (create / close / setCurrent) are one host's actions on one window, and the events it fires hand user code
 * the manager itself, so a handler is free to call back in - the same "no lock held while running user code" rule the
 * rest of appfw follows.
 */
class VN_APPFW_API DocumentManager {
  public:
    /**
     * @brief Constructs a manager.
     *
     * @param owner Application this manager belongs to, or nullptr for a standalone one (tests, tools). It is used for
     *              one thing: reading the current registration owner tag so a type records which plugin registered it.
     */
    explicit DocumentManager(Application* owner = nullptr);
    virtual ~DocumentManager();

  public:
    /// Fired after a document entered the open set (it is in documents() when a handler runs).
    Event<DocumentManager, DocumentEventArgs> opened;
    /// Fired after a document left the open set (it is gone from documents(), but still alive during this event).
    Event<DocumentManager, DocumentEventArgs> closed;
    /// Fired after current() changed; carries the NEW current document, null for "none".
    Event<DocumentManager, DocumentEventArgs> currentChanged;

  public:
    /**
     * @brief Makes a document type available to this manager.
     *
     * Called by the plugin that owns the type, from its load(). One id is one type: a second registration under a
     * taken id is refused (rather than silently replacing the factory, which would leave the documents already built
     * by the first one unexplained). A creation declaration the framework's rules reject is refused here as well,
     * so an unusable table fails its registration instead of the first create() that reaches it.
     *
     * @param registration The type's id, how to show it and how to create one (see DocumentTypeRegistration).
     * @return true when the type was registered; false when the id is empty, already taken, or its creation
     *         declaration is invalid.
     */
    bool registerType(const DocumentTypeRegistration& registration);

    /**
     * @brief Reports whether a type id is registered.
     *
     * @param type_id Id to look up.
     * @return true when registerType() accepted this id.
     */
    bool isTypeRegistered(const String& type_id) const;

    /**
     * @brief Lists the registered types, ordered by id.
     *
     * @return One entry per registered type (for a "new document" menu and for a manager panel); empty when none is
     *         registered.
     */
    std::vector<DocumentTypeInfo> types() const;

  public:
    /**
     * @brief Registers an opener: "this type can be built from THIS payload" (see DocumentOpenerRegistration).
     *
     * THE PAYLOAD IS A PRIVATE PROTOCOL between whoever opens and the type - a value object such as "a virtual file
     * tree plus a path", "an image on the clipboard", "a device handle", or a struct carrying several inputs. It
     * derives from Object (see DocumentPayload) so that its type is one the framework already has a name and identity
     * for, and that Type is the key: it is what this opener is registered under, what open() matches a concrete payload
     * against, and where the name a manager panel shows comes from. This is the same type-erased shape
     * EventBus::subscribe() uses, so appfw has one runtime type system instead of two. The framework never looks
     * inside a payload and never names a payload type of its own.
     *
     * THE PAYLOAD IS BORROWED. The @p open callback receives it by reference and must not keep a pointer to the payload
     * object itself: that object only has to live for the call, while anything it POINTS AT (a Vfs, a device, an image
     * buffer) has to outlive the document the opener builds. What a document does keep is what it copied out of the
     * payload (see open(), and appfw-document-model.md 6.1 (payload lifetime) and 3.1.5 (the view layer)).
     *
     * THE FRAMEWORK NEVER COPIES A PAYLOAD EITHER: it goes from the caller's object to @p open as one reference, and
     * nothing in between holds it.
     *
     * REGISTERING FOR A TYPE MEANS ACCEPTING THAT TYPE AND ANYTHING DERIVED FROM IT: the payload's own type has to be
     * a kind of the registered one, and @p open always receives the type it registered for - so a payload hierarchy
     * works without the framework knowing anything about it, the same way EventBus delivers a derived event to a
     * subscriber of its base.
     *
     * SEVERAL OPENERS MAY MATCH: the MOST SPECIFIC registration is tried first (the registered type closest to the
     * payload's own type: "this kind of payload is mine", said structurally), then by refinement score (high first, see
     * DocumentOpenerRegistration::refine), then by priority (high first), then in registration order, and the first one
     * that returns a document wins. So a registration for a base type is a fallback that runs when the specific ones
     * refuse or return nothing, and a score never outranks specificity. That is what tells ".urdf" and ".stl" in the
     * same tree apart without the framework knowing about extensions.
     *
     * @tparam Payload      The payload type this opener accepts; the type is the key, and it needs metadata of its own
     *                      (VN_OBJECT_META_DECL here, VN_OBJECT_META_IMPL in one .cpp).
     * @param registration  What to register; every field is documented on DocumentOpenerRegistration.
     * @return true when the opener was registered, false when the type id is empty or not registered, or the
     *         registration carries no open callback.
     */
    template <DocumentPayload Payload>
    bool registerOpener(const DocumentOpenerRegistration<Payload>& registration)
    {
        // Checked here and not in addOpener(): the callback it receives is wrapped below, so it is never the null one.
        if (!registration.open) {
            return false;
        }

        return addOpener(
            Payload::desc(),
            registration.type_id,
            registration.priority,
            registration.source_scheme,
            [open = registration.open](raw_ptr<const Object> payload) -> Document* {
                // The key is Payload::desc() and open() matched the runtime type against it first, so this cast cannot
                // fail - it is the checked way of giving the opener back the type it registered for.
                const Payload* typed = obj_cast<Payload>(payload);
                return typed != nullptr ? open(*typed) : nullptr;
            },
            registration.refine ? std::function<int(raw_ptr<const Object>)>([refine = registration.refine](raw_ptr<const Object> payload) {
                const Payload* typed = obj_cast<Payload>(payload);
                return typed != nullptr ? refine(*typed) : 0;
            })
                                : std::function<int(raw_ptr<const Object>)>());
    }

    /**
     * @brief Builds a document from a borrowed payload object, by the openers registered for its runtime type.
     *
     * The key is the payload's own type (payload->getType()), so there is nothing for a caller to get wrong and no
     * typed overload to keep in sync: a template parameter would only restate the type of the reference it was handed.
     * The payload is a pointer the way close() and setCurrent() take pointers - it is borrowed, it is what the caller
     * owns, and nullptr is the legal "nothing to open from".
     *
     * THE PAYLOAD IS BORROWED AND READ DURING THIS CALL ONLY. Two lifetimes are in play, and only the first one is the
     * manager's business:
     *   - the PAYLOAD OBJECT (the descriptor itself, e.g. "a virtual tree plus a path") lives for this call - the
     *     manager never keeps it and a document must not keep a POINTER to it. What it MAY keep is what it needs out of
     *     it: a type that wants to re-read later copies the fields it needs (the Vfs handle, the path) into itself or
     *     into its source - that is the opener's job, and it is what makes a refresh possible without the framework
     *     owning any payload;
     *   - whatever the payload POINTS AT (a Vfs, a device, an image buffer) has to outlive the DOCUMENT, because the
     *     document keeps using it long after this call returned (see appfw-document-model.md 6.1).
     *
     * THE FRAMEWORK NEVER COPIES A PAYLOAD, and it does not help anyone keep one alive either: the copying half is the
     * document type's (copy the fields you need into yourself, see the first bullet) and the keeping half is the
     * caller's (keep the description itself if you want to open from it again later). Nothing in this path hides a copy
     * - the caller's object reaches the opener as one reference.
     *
     * The openers considered are the ones registered when the call started: an opener registered while this call is
     * running (from a refine() or an open() of an earlier candidate) does not join it, the same rule EventBus::publish()
     * follows for a subscription added during a dispatch. A payload matches every opener registered for a type it is a
     * kind of, and they are tried most specific first (see registerOpener()).
     *
     * @param payload Borrowed payload to open from - an lvalue the caller owns (there is deliberately no value form: a
     *                payload is a descriptor that may hold references) - or nullptr for "nothing to open from", which
     *                asks no opener and fires nothing.
     * @return The new document (owned by this manager), or nullptr when no opener accepts the payload, when every
     *         candidate refused, when the document a candidate built does not report the type it was registered as, or
     *         when a handler of `opened` closed that document again before this call returned.
     */
    Document* open(raw_ptr<const Object> payload);

  public:
    /**
     * @brief Creates a document of the given type, told what its declared creation asks for.
     *
     * DOES NOT TOUCH current(): creating and selecting are two decisions, and a host that wants the new document
     * selected says so with setCurrent(). The `opened` event fires after the document is in documents(), so a
     * handler that wants to show it can.
     *
     * THE VALUES ARE CHECKED HERE, against the type's declared creation set: an undeclared name, a value of the wrong
     * kind and a missing required parameter are refused with a sentence, and the factory is only called with the
     * canonical values (defaults filled). A type whose creation declares nothing receives an empty set.
     *
     * @param creation The type and the values a caller states.
     * @return The new document and an empty reason, or a null document and the sentence that refused it.
     */
    CreationResult create(const DocumentCreation& creation);

    /**
     * @brief Creates a document of the given type with no creation values.
     *
     * DOES NOT TOUCH current(): creating and selecting are two decisions, and a host that wants the new document
     * selected says so with setCurrent(). The `opened` event fires after the document is in documents(), so a
     * handler that wants to show it can.
     *
     * THE TYPE'S DEFAULTS APPLY: this is `create(DocumentCreation{type_id, {}})` for a type whose creation needs no
     * choice. A type whose creation declares a required parameter cannot be created this way and answers null.
     *
     * @param type_id Id of a registered type that has a create factory (a type that can only be opened reports
     *                can_create == false and cannot be built this way).
     * @return The new document (owned by this manager), or nullptr when the id is not registered, the type has no
     *         create factory, the factory failed, the instance it returned does not report the type it was
     *         registered as, or a handler of `opened` closed it again before this call returned.
     */
    Document* create(const String& type_id);

  public:
    /**
     * @brief Lists the open documents, in the order they were created.
     *
     * @return Borrowed pointers, one per open document; the caller must not keep them past the document's close.
     */
    std::vector<Document*> documents() const;

    /**
     * @brief Returns the current document.
     *
     * "Current" is the manager's answer to "which document is the user working on", for commands and hosts that need
     * one - it says nothing about what is on screen: a host may show the current document, or several, or none.
     *
     * @return The current document, or nullptr when none was selected.
     */
    Document* current() const;

    /**
     * @brief Finds the open documents a user-facing name refers to: exact title first, else exact type id.
     *
     * @details
     * - A surface that lets the user name a document ("switch to X") must not walk the open set itself: the set belongs
     *   to this manager, and a second walk is a second answer that can drift from what documents() reports.
     * - ALL documents that answer to the name are returned, in open order. Titles win over type ids; within the winning
     *   kind the caller gets every match and decides what to say (a switch command reports the ambiguity, a picker
     *   lists them). Picking one here would turn "which document" into a lottery.
     * - The comparison is exact (UTF-8, case-sensitive): this answers "the name it was given", not "a name that
     *   resembles it".
     *
     * @param title_or_type_id Text to look up; an empty text matches nothing.
     * @return The matching documents; empty when none. Borrowed - each is valid until that document closes.
     */
    std::vector<Document*> findByTitleOrTypeId(const String& title_or_type_id) const;

  public:
    /**
     * @brief Selects the current document.
     *
     * @param document Document to select, which must be one this manager owns, or nullptr to clear the selection.
     * @return true when current() now is @p document, false when it is not a document of this manager (the selection
     *         is left untouched). Selecting what is already current is a no-op and fires nothing.
     */
    bool setCurrent(Document* document);

    /**
     * @brief Closes a document: asks it first, removes it, and destroys it.
     *
     * THREE RULES ANSWER, IN THIS ORDER, and each refusal changes NOTHING - the document stays open and current()
     * stays what it was, so a host can resolve the refusal and try again:
     *
     * 1. the close gate the application installed (setCloseGate()), because while a command is acting on the document
     *    closing it would destroy what the command holds a borrowed pointer to, and a task in progress has not
     *    committed a change yet - so the document's own answer would be "clean, may close" and cannot carry that fact;
     * 2. the document's own canClose(), which states whether its content may be dropped silently;
     * 3. the close question the application installed (setCloseQuestion()), asked ONLY when canClose() refused. The
     *    refused answer is what tells the application there is something to ask about, and an `allow()` answer lets
     *    the close proceed because it has settled exactly that refusal (by saving the document, or by the user
     *    discarding it).
     *
     * Every rule answers the one `CloseAnswer` type (`CloseAnswer.hpp`), so there is no second spelling of "may this
     * be lost?". A rule's sentence travels in `CloseResult::reason()`, and each rule that refused is named.
     *
     * THE GATE IS ASKED AGAIN after the question returned: a question may run a modal, which leaves the event loop
     * live while the user answers, so a chain can start acting on the document meanwhile. The gate's first answer is
     * stale by then, and a close must never destroy what a live chain holds - so the same gate decides a second time
     * before the document leaves the set (`P16` of `appfw-close-and-quit.md`). The document is resolved again by its id
     * at that moment too: a second close delivered from inside the dialog may already have ended it, and this request
     * then answers `NotOpen` instead of touching what it resolved before the question.
     *
     * The order is the framework's, and it is the reason this is one path and not three: work still acting on the
     * document is answered before content the user can keep, because a save asked while a task is running promises
     * content that task may still change. A document whose canClose() allows the close is never questioned.
     *
     * When the document accepts, it leaves the open set before the events fire (a handler that walks documents() sees
     * the set as it is now), is still alive during them (a handler may read it - this is where a host saves what it
     * needs from the document), and is destroyed when close() returns unless the caller kept it alive some other way.
     *
     * A closed document that was current leaves NO current document, and `currentChanged` fires BEFORE `closed`: a
     * host that wants "the next one" as its new current does that in its `closed` handler, and firing it first is what
     * keeps that choice from being overwritten a moment later.
     *
     * @param document Document to close, which must be one this manager owns.
     * @return Whether it was closed, and the gate's reason when the gate refused. A refusal by the document's own
     *         `canClose()` carries no reason - that judgement belongs to the document's product. A pointer this manager
     *         does not hold answers `NotOpen` and acts on nothing.
     */
    CloseResult close(Document* document);

    /**
     * @brief Closes the open document with this id.
     *
     * @details
     * - This is the form a close that outlives its requesting frame uses: a command captures `documentId(document)`
     *   while it still borrows the document, then closes by that value once its execution has ended. The pointer may
     *   be gone (and its address reused) by then, so it must not be kept.
     * - Ids are manager-scoped and never reused, and `0` is never an id. An id this manager does not hold - because
     *   the document closed in between, or the id belongs to another manager - answers `NotOpen` and changes nothing.
     *
     * @param id Identity returned by documentId() for a document of this manager.
     * @return The same outcome close(Document*) reports; `NotOpen` when no open document has this id.
     */
    CloseResult close(DocumentId id);

    /**
     * @brief Returns the stable id this manager issued for an open document.
     *
     * @details
     * - A caller that must name the document after the current frame captures this value, not the pointer: the
     *   pointer is a borrow that ends at the document's close, while the id stops matching as soon as it does.
     * - The id is issued when the manager adopts the document and is never reused by that manager, so a stale id can
     *   never name a later document that happens to sit at the same address.
     *
     * @param document Document to look up; may be nullptr.
     * @return Its id, or `0` when this manager does not hold it.
     */
    DocumentId documentId(const Document* document) const;

    /**
     * @brief The rule checked before a document may close: whether anything OUTSIDE the document forbids its close.
     *
     * @details
     * - The application composes this from the services it owns (`CommandManager::isTargetBusy()`), so every close
     *   caller - the window's tab, the console, a plugin - gets the same answer without knowing who else is using the
     *   document.
     * - It answers `CloseAnswer`, like every close rule: allowed, refused with a sentence, or cancelled. A sentence is
     *   what lets the user act on the refusal, and an unexplained "nothing happened" is the failure mode this seam
     *   exists to remove.
     */
    using CloseGate = std::function<CloseAnswer(const Document*)>;

    /**
     * @brief Installs the rule asked before a document closes.
     *
     * @details
     * - The gate runs on the thread that asks to close, BEFORE canClose() and outside every manager lock; it must be
     *   cheap and must not close documents itself.
     * - It is asked ONCE per close request, and a SECOND time when the close question runs - the question may show a
     *   modal, so work can start or change the document while it is open, and the answer given before it is stale. A
     *   gate implementation therefore sees up to two asks for one close, and answers about the document as it is now.
     * - An empty function removes the gate. The default is "no gate": a DocumentManager used without an application
     *   closes exactly as it did before this seam existed.
     * - It answers about OTHER WORK, which is why it is not where a user is asked: the question has its own seam
     *   (`setCloseQuestion()`), asked after the document refused and so ordered behind this gate by the framework.
     *
     * @param gate Rule to consult; may be empty.
     */
    void setCloseGate(CloseGate gate);

    /**
     * @brief The application's answer when a document's own rule refuses its close: may the close proceed now?
     *
     * @details
     * - Asked ONLY when `canClose()` refused - a document that allows the close is never questioned - and after the
     *   close gate, which reports other work still acting on the document. Both are the framework's order, because a
     *   save asked while a task is running would write content that task may still change.
     * - It MAY ACT before answering: this is where the application performs whatever the refusal needs - save the
     *   document, or ask the user and act on the answer - and `true` then allows the close, because it has settled
     *   exactly the refusal `canClose()` raised.
     * - It runs on the thread that asks to close, outside every manager lock, once per close request (a click is not a
     *   frame): it may show a modal dialog. It must not close the document itself.
     * - The gate is asked AGAIN once it answered `true`, because a modal leaves the event loop live and a chain can
     *   start acting on the document while the user answers - a `true` here therefore does not by itself close the
     *   document, and the answer must be true of the content the user was shown.
     * - An empty function means "do not ask": a refused `canClose()` then stays the whole answer, which is what a
     *   headless host and a product with nothing to ask need.
     * - It answers `CloseAnswer`, like every close rule: `allow()` lets the close proceed (the question settled the
     *   refusal - it saved the document, or the user discarded it), `cancel()` is the user's "do not close" and
     *   presents nothing, and `refuse(sentence)` keeps the document open and says why (a save that failed).
     *
     * @param document The document whose own rule refused the close.
     * @return The application's answer.
     */
    using CloseQuestion = std::function<CloseAnswer(Document&)>;

    /**
     * @brief Installs the application's question, asked when a document's own rule refuses its close.
     *
     * @details
     * - The framework never asks on its own: a dirty document is the document's `canClose()` fact, and asking a user
     *   is the application's business (it is the half that has a user interface). This seam is where that question is
     *   handed in, so every close caller - the window's tab, a floating window, the console command - gets it without
     *   knowing that an answer exists.
     * - An empty function removes the question.
     * - It must not REPLACE itself: it runs from the manager's own storage, so calling `setCloseQuestion()` from inside
     *   the callback destroys the function object that is executing (the same rule a signal handler follows).
     *
     * @param question Question to ask; may be empty.
     */
    void setCloseQuestion(CloseQuestion question);

  private:
    /**
     * @brief Non-template tail of registerOpener<Payload>(): the template restores the payload type inside both callbacks.
     */
    bool addOpener(TypeId                                          payload_type,
                   const String&                                   type_id,
                   int                                             priority,
                   String                                          source_scheme,
                   std::function<Document*(raw_ptr<const Object>)> open,
                   std::function<int(raw_ptr<const Object>)>       refine);

    struct Impl;
    std::unique_ptr<Impl> d;
};

VN_APPFW_NS_END
