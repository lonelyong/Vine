#pragma once

#include "appfw_global.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include <vine/Events.hpp>
#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/Type.hpp>
#include <vine/appfw/CloseAnswer.hpp>
#include <vine/appfw/CloseResult.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/Ptr.hpp>
#include <vine/progress/ProgressRange.hpp>

VN_APPFW_NS_BEGIN

class Application;
class Document;

/**
 * @brief A type that may be registered as a payload: an Object that carries type metadata of its own.
 *
 * A payload's own Type is the key an opener is registered under (registerOpener()) and what open() matches a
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
 * @brief Document event arguments: carry the document the event is about.
 *
 * `opened` and `closed` carry the document that entered or left the open set; `current_changed` carries the NEW current
 * document, which is null when the manager has none; `saved_as` carries the document whose source and format were just
 * recorded. A handler may read the document (its title, its dirty state) but must not assume it stays alive after the
 * event returns - for `closed` this event is the last moment the document exists at all. A handler may also close the
 * document it is being told about; the manager keeps it alive until the whole event dispatch finishes, so the remaining
 * handlers of that dispatch can still read it, and destroys it afterwards (unless a later handler closed it, `closed`
 * has already run for it).
 */
class VN_APPFW_API DocumentEventArgs : public EventArgs {
    VN_OBJECT_META_DECL;

  public:
    /**
     * @brief Wraps the document an event is about.
     *
     * @param document Document the event is about; null means "no current document" for current_changed.
     */
    explicit DocumentEventArgs(rptr<Document> document);

    /**
     * @brief Returns the document the event is about.
     *
     * @return The document, borrowed; nullptr for a current_changed that means "none".
     */
    rptr<Document> document() const;

  private:
    rptr<Document> document_;
};

/**
 * @brief What a plugin registers for one document type: how to show it, how to make one and how its content becomes a payload.
 *
 * @details
 * - A struct rather than a parameter list because every field but the id is optional and named at the call site (see
 *   CommandInfo for the same reasoning on the listing side).
 * - It declares NO open door, NO save fact and NO format (`appfw-document-model.md` 2.7): the type's formats are
 *   registered through DocumentManager::registerFormat(), and can_open / can_save / save_extensions derive from them.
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
     *   its creation choice once, and every entry that makes one (the shell's `create_document`, a product's New
     *   surface, a script) is validated by the same rule (`G1`, `G4`).
     * - It is the command-parameter vocabulary: a choice is a `Choice` with its `choices`, a value with a default is
     *   an optional parameter that carries one, and a required one must be supplied. A type with no creation choice
     *   leaves it empty.
     * - The set itself is checked when the type is registered, by the framework's one declaration rule: a declaration
     *   a call could only discover as broken is refused before any call is made.
     */
    CommandParameterSet creation;

    /// Creates a document with NO source (a "new document"), told the validated creation values; may be null for a
    /// type that can only be opened. The manager owns the document the factory answers.
    std::function<std::unique_ptr<Document>(const CommandArguments&)> create;

    /**
     * @brief Turns a document of this type into its content payload: the inverse of an opener's `open`.
     *
     * @details
     * - The payload a format's `write` receives (DocumentFormatRegistration::write): the manager obtains it from the
     *   document, hands it to `write`, and never exposes the document class to the format. A null payload refuses
     *   the save, and a type that registered no content callback cannot register a writable format.
     * - The payload is the same value the type's opener accepts, so the type owner publishes one content payload for
     *   both directions (`appfw-document-model.md` 2.7, 2.12).
     */
    std::function<std::unique_ptr<vn::Object>(const Document&)> content;
};

/**
 * @brief The effective read-parameter declaration of one format for one open (`appfw-format-read-parameters.md` 2.3).
 *
 * @details
 * - `declaration` is a copy of the format's declared set with its runtime defaults overlaid, ready to be shown by a
 *   prompt and then passed to resolveReadValues(); empty when the format declares no read parameters.
 * - `problem` is non-empty when the format's defaults provider failed or returned a value that does not fit its
 *   declaration; the open is then refused with that sentence.
 */
struct VN_APPFW_API DocumentReadPreparation {
    /// Effective declaration with runtime defaults resolved; empty = the format declares no read parameters.
    CommandParameterSet declaration;

    /// Refusal sentence from preparing the runtime defaults; empty when preparation succeeded.
    String problem;
};

/**
 * @brief The canonical read values of one open, or the sentence that refused the supplied values.
 *
 * @details
 * - Produced by DocumentManager::resolveReadValues(); `values` carries validated typed values with defaults filled
 *   in declaration order, ready for the worker read callback. A format with no read parameters answers an empty
 *   record.
 * - `problem` is non-empty when a supplied value does not fit its declaration, a required value is missing or the
 *   supplied carrier names an undeclared parameter; the open is then refused with that sentence.
 */
struct VN_APPFW_API DocumentReadResolution {
    /// Canonical typed values for the read callback; empty on refusal or when the format declares no parameters.
    CommandArguments values;

    /// Refusal sentence from resolving the read values; empty when resolution succeeded.
    String problem;
};

/**
 * @brief What a plugin registers for one format of a document type: its name, its file-suffix hints and its codec.
 *
 * @details
 * - ONE REGISTRATION PER SERIALIZATION FORMAT of a registered document type (registerFormat()). The capability is
 *   the callback's presence: `read` set makes the format readable, `write` set makes it writable, and there is no
 *   second boolean to contradict it (`appfw-document-model.md` 2.12).
 * - `read` runs on the caller's thread in openFormat(), and on a worker when the caller takes it through
 *   readerForFormat() / readerForExtension(); it is worker-safe (a value source, canonical read values, a payload
 *   result, no manager or document state). A null payload is a refusal; the callback states why in a log line.
 * - `read_parameters` declares optional `write`-independent per-open parameters in the command-parameter vocabulary
 *   (`appfw-format-read-parameters.md` 2.1); an empty declaration is a format that takes no parameter. `read_defaults`
 *   optionally supplies typed runtime defaults for those declared names on the application thread when an open
 *   begins (`2.2`); it needs a non-empty declaration. Both are validated by `DocumentManager::registerFormat()` /
 *   `prepareReadParameters()` and never by the worker `read`.
 * - `write` runs on the application thread and receives the type's content payload (DocumentTypeRegistration::content),
 *   never a Document; `false` is a refusal. The manager runs it between the content callback and the origin record +
 *   Document::markSaved(), and never hands it out as a value (N16).
 * - `extensions` are FILE-MEDIUM hints without the dot (`stl`, not `.stl`), most preferred first: the format's
 *   identity is its `(type_id, name)` pair, and a suffix only answers "which format is a picked file?". One suffix
 *   names one format in the manager (across every type), so a suffix that is empty or carries a dot, `:`, white space
 *   or a path separator, that appears twice, or that another format of ANY registered type already claims is refused
 *   at registration. A format may declare none (a codec reached by its name - a non-file source, a memory payload -
 *   which takes no part in the suffix table).
 */
struct DocumentFormatRegistration {
    /// Id of the registered document type the format reads and writes; required, never empty, and registered first.
    String type_id;

    /// The format's stable name, unique within the type (`stl`, `rsdev`, `acme.xyz`); required, never empty.
    String name;

    /// File-suffix hints without the dot, most preferred first; may be empty (no file suffix hint).
    std::vector<String> extensions;

    /// Optional per-open read parameters declared in the command-parameter vocabulary; empty = none.
    CommandParameterSet read_parameters;

    /// Optional application-thread provider of runtime defaults (typed values) for `read_parameters`;
    /// empty = declaration defaults only.
    std::function<CommandArguments()> read_defaults;

    /// Reads a source and canonical read values into a payload a registered opener of the type accepts;
    /// null refuses (worker-safe).
    std::function<std::unique_ptr<vn::Object>(const DocumentSource&, const CommandArguments&, vn::progress::ProgressRange)> read;

    /// Writes the type's content payload to a source; true when the source now holds it (application thread).
    std::function<bool(const vn::Object& content, const DocumentSource&)> write;
};

/**
 * @brief One registered format as a listing reads it: its identity, its suffix hints and its capabilities.
 *
 * @details
 * - Carries NO callback, so a listing or a UI value cannot call a codec behind the manager's back (`2.12`, D21);
 *   the readable codec value is DocumentFormatReader.
 */
struct DocumentFormatInfo {
    /// Id of the document type the format belongs to.
    String type_id;
    /// The format's name within the type.
    String name;
    /// File-suffix hints without the dot, most preferred first; empty = no file suffix hint.
    std::vector<String> extensions;
    /// Name of the plugin that registered the format; empty for a host registration.
    String owner;
    /// Whether the format registered a `read` callback.
    bool can_read = false;
    /// Whether the format registered a `write` callback.
    bool can_write = false;
};

/**
 * @brief The readable codec value a LongRunning command carries to a worker: the type, the format name and `read`.
 *
 * @details
 * - Returned by readerForFormat() / readerForExtension(); std::nullopt for an unknown or non-readable format. The
 *   caller runs `read` on a worker (worker-safe) and hands this value with the payload to openFormatPayload() on the
 *   application thread.
 * - The value also carries the format's read-parameter declaration and runtime defaults provider so the open command
 *   can prepare, prompt and resolve them through the manager (`appfw-format-read-parameters.md` 2.3).
 */
struct DocumentFormatReader {
    /// Id of the document type the format belongs to.
    String type_id;
    /// The format's name within the type.
    String name;
    /// The format's declared read parameters; empty = none.
    CommandParameterSet read_parameters;
    /// Optional runtime defaults provider for `read_parameters`; app thread only; empty = declaration defaults only.
    std::function<CommandArguments()> read_defaults;
    /// The format's read callback (never empty); consumes canonical values from resolveReadValues().
    std::function<std::unique_ptr<vn::Object>(const DocumentSource&, const CommandArguments&, vn::progress::ProgressRange)> read;
};

/**
 * @brief One registered document type as the registry knows it: the declared facts plus the derived ones.
 *
 * @details
 * - The record typeInfo() BUILDS ON DEMAND from the type's registration and its formats; the registry stores no
 *   derived copy (`appfw-document-model.md` 2.7).
 * - `owner` and `can_create` are the registry's facts (who registered the type, and whether a create factory was
 *   given); `can_open`, `can_save` and `save_extensions` are DERIVED from `formats(type_id)` - a readable / writable
 *   format exists, and the writable formats' extensions in registration order. Every other field is the type's own
 *   declaration.
 * - Opener registrations are NOT projected here: what a type can be built from is listed separately by
 *   `DocumentManager::openers()` (`DocumentOpenerInfo`), so a type's facts have one owner and no derived copy.
 */
struct DocumentTypeInfo {
    /// Id create() and registerOpener() take.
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
    /// Whether some format of the type is readable; derived from formats(type_id).
    bool can_open = false;
    /// Whether some format of the type is writable; derived from formats(type_id).
    bool can_save = false;
    /// The FILE suffixes of the writable formats in registration order (picker hints); empty = no hint to offer.
    std::vector<String> save_extensions;
    /// What a new document of this type may be told (empty: nothing to choose); see DocumentTypeRegistration::creation.
    CommandParameterSet creation;
};

/**
 * @brief One registered opener as a listing reports it: the type it builds and the payload it accepts.
 */
struct DocumentOpenerInfo {
    /// Id of the document type the opener builds.
    String type_id;
    /// Fully qualified name of the payload type, from the payload's own metadata.
    String payload_type;
    /// Tie-breaker among openers of the same payload (higher first); may be negative.
    int priority = 0;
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
    /// The new document (owned by the manager, borrowed here), or null when nothing was created.
    rptr<Document> document{ nullptr };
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
 * refine.
 */
template <typename Payload>
struct DocumentOpenerRegistration {
    /// Id of the registered type this opener builds (see registerType()); required, never empty, and registered first.
    String type_id;

    /// Tie-breaker among openers of the same payload, higher first; may be negative (see registerOpener()).
    int priority = 0;

    /// Builds the document from the payload; required (a registration without one is refused). The manager owns the
    /// document the factory answers.
    std::function<std::unique_ptr<Document>(const Payload&)> open;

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
     * @param owner Application this manager belongs to, borrowed, or nullptr for a standalone one (tests, tools). It
     *              is used for one thing: reading the current registration owner tag so a type records which plugin
     *              registered it.
     */
    explicit DocumentManager(rptr<Application> owner = nullptr);
    virtual ~DocumentManager();

  public:
    /// Fired after a document entered the open set (it is in documents() when a handler runs).
    Event<DocumentManager, DocumentEventArgs> opened;
    /// Fired after a document left the open set (it is gone from documents(), but still alive during this event).
    Event<DocumentManager, DocumentEventArgs> closed;
    /// Fired after current() changed; carries the NEW current document, null for "none".
    Event<DocumentManager, DocumentEventArgs> current_changed;
    /// Fired after a successful saveAs() recorded the new source and format on the document (it is in documents()).
    Event<DocumentManager, DocumentEventArgs> saved_as;
    /// Fired after a document type or a format of a type was registered: what a surface derives from the type
    /// registry (the shell's Open/Save pages, the Recent page's reopenability) re-reads it.
    Event<DocumentManager, EventArgs> types_changed;

  public:
    /**
     * @brief Makes a document type available to this manager.
     *
     * Called by the plugin that owns the type, from its load(). One id is one type: a second registration under a
     * taken id is refused (rather than silently replacing the factory, which would leave the documents already built
     * by the first one unexplained). A creation declaration the framework's rules reject is refused here as well, so
     * an unusable registration fails instead of the first caller that reaches it. The type's open door and save facts
     * derive from the formats registered for it (registerFormat()).
     *
     * @param registration The type's id, how to show it, create one and its optional content callback (see
     *                     DocumentTypeRegistration).
     * @return true when the type was registered; false when the id is empty, already taken, or one of its
     *         declarations is invalid.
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

    /**
     * @brief Looks one registered type up.
     *
     * @param type_id Id to look up.
     * @return The type's facts, or std::nullopt when the id is not registered.
     */
    std::optional<DocumentTypeInfo> typeInfo(const String& type_id) const;

    /**
     * @brief Lists the registered opener registrations as a manager panel reads them.
     *
     * @return One entry per opener registration, in registration order; empty when none is registered.
     */
    std::vector<DocumentOpenerInfo> openers() const;

  public:
    /**
     * @brief Registers one serialization format of a registered document type (see DocumentFormatRegistration).
     *
     * @details
     * - Called by the plugin that owns the format, from its load(), after the type it belongs to was registered.
     *   `types_changed` fires after a successful registration, because the type's derived facts (can_open, can_save,
     *   save_extensions) may have changed. There is no unregister: a format callback must stay valid for the process
     *   lifetime, as a type's and an opener's do.
     * - Refused (logged): an empty or unregistered type id, an empty name or a name already registered for the type,
     *   a suffix that is empty or carries a dot, `:`, white space or a path separator, a suffix repeated within the
     *   registration or claimed by another format of ANY registered type (one file suffix names one format in the
     *   manager - the file-first open flow resolves a source by its suffix alone), a registration with neither `read`
     *   nor `write`, and a writable format whose type registered no `content` callback. The owner is
     *   Application::registrationOwner(). A non-empty `read_parameters` declaration is checked with the same
     *   declaration rule as a command's or creation's table; `read_defaults` without a non-empty declaration, or a
     *   read-parameter declaration on a format with no `read` callback, is refused.
     *
     * @param registration The format's type, name, suffix hints and codec callbacks.
     * @return true when the format was registered; false when one of the rules above refused it.
     */
    bool registerFormat(const DocumentFormatRegistration& registration);

    /**
     * @brief Prepares one format's read parameters for one open on the application thread.
     *
     * @details
     * - A format with no `read_parameters` answers an empty `declaration` and an empty `problem`.
     * - Otherwise copies the declared set and calls its `read_defaults` provider once (when present); every value the
     *   provider returns must name a non-required declared parameter, be unique and fit its kind and constraint with
     *   the framework's typed-value validator (`checkArguments`, with required flags relaxed so an omitted required
     *   parameter waits for resolution). Valid values replace that parameter's `default_value` on the copy; omitted
     *   names keep their static declaration default. A provider exception, token carrier or invalid value answers a
     *   non-empty `problem` and leaves `declaration` empty. Missing required parameters are NOT a preparation failure
     *   - the resolution step reports them after the prompt/defaults are applied.
     *
     * @param reader Readable codec value from readerForFormat() / readerForExtension(); borrowed.
     * @return The effective declaration and defaults snapshot, or a refusal sentence.
     */
    DocumentReadPreparation prepareReadParameters(const DocumentFormatReader& reader) const;

    /**
     * @brief Resolves supplied values against one prepared read-parameter declaration into canonical typed values.
     *
     * @details
     * - Runs the framework's one invocation validator over the prepared declaration: a carrier holding tokens (the
     *   answer of UserIO::readInputAsync()) is parsed by the command token grammar; a carrier holding typed values
     *   (CommandArguments::fromValues()) is checked by checkArguments(); both fill defaults, enforce constraints and
     *   report missing required parameters with one sentence.
     * - A format with no declared parameters accepts only an empty carrier and answers an empty record; a supplied
     *   value for a format with no parameters is refused.
     *
     * @param prepared Effective declaration returned by prepareReadParameters(); borrowed.
     * @param supplied Values or token-shaped arguments from a prompt or a programmatic caller; borrowed.
     * @return Canonical typed read values for the worker read, or a refusal sentence.
     */
    DocumentReadResolution resolveReadValues(const DocumentReadPreparation& prepared,
                                             const CommandArguments& supplied) const;

    /**
     * @brief Lists one type's registered formats in registration order.
     *
     * @param type_id Id of a registered type.
     * @return One metadata entry per format; empty for an unregistered type or a type with no format.
     */
    std::vector<DocumentFormatInfo> formats(const String& type_id) const;

    /**
     * @brief Looks one format up by its name within a type.
     *
     * @param type_id Id of a registered type.
     * @param name    Format name (exact match).
     * @return The format's metadata, or std::nullopt when the type or the name is unknown.
     */
    std::optional<DocumentFormatInfo> findFormat(const String& type_id, const String& name) const;

    /**
     * @brief Looks one format up by a file suffix within one type (the save-as selector).
     *
     * @details
     * - ASCII case-insensitive on the suffix; a single leading `.` is accepted (`stl` and `.STL` both match `stl`).
     * - The type-scoped lookup is the SAVE-AS selector: the document's type is known there, so a suffix claimed by
     *   another type's format must not resolve. The file-first open flow asks the app-wide overload below instead.
     *
     * @param type_id   Id of a registered type.
     * @param extension Suffix to match, with or without its leading dot.
     * @return The first format in registration order claiming the suffix, or std::nullopt.
     */
    std::optional<DocumentFormatInfo> formatForExtension(const String& type_id, const String& extension) const;

    /**
     * @brief Looks the format claiming a file suffix up across EVERY registered type (the file-first open selector).
     *
     * @details
     * - One file suffix names one format in this manager: registration refuses a suffix another type already claims,
     *   so this answer is unambiguous. A suffix-less format takes no part in the suffix table; it is opened by its
     *   name via `readerForFormat()`, which is how an in-memory or non-file source is reached.
     * - ASCII case-insensitive; a single leading `.` is accepted (`stl` and `.STL` both match `stl`).
     *
     * @param extension Suffix to match, with or without its leading dot.
     * @return The format claiming the suffix (carrying its type id), or std::nullopt.
     */
    std::optional<DocumentFormatInfo> formatForExtension(const String& extension) const;

    /**
     * @brief Answers the readable codec value of one format, to carry to a worker.
     *
     * @param type_id Id of a registered type.
     * @param name    Format name.
     * @return The reader, or std::nullopt when the format is unknown or not readable.
     */
    std::optional<DocumentFormatReader> readerForFormat(const String& type_id, const String& name) const;

    /**
     * @brief Answers the readable codec value for a file suffix within one type (see formatForExtension()).
     *
     * @param type_id   Id of a registered type.
     * @param extension Suffix to match, with or without its leading dot.
     * @return The reader, or std::nullopt when no format claims the suffix or the claimed one is not readable.
     */
    std::optional<DocumentFormatReader> readerForExtension(const String& type_id, const String& extension) const;

    /**
     * @brief Answers the readable codec value of the format claiming a file suffix across every registered type.
     *
     * @param extension Suffix to match, with or without its leading dot.
     * @return The reader (carrying the type id and format name it belongs to), or std::nullopt when no format claims
     *         the suffix or the claiming format is not readable.
     */
    std::optional<DocumentFormatReader> readerForExtension(const String& extension) const;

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
            [open = registration.open](rptr<const Object> payload) -> std::unique_ptr<Document> {
                // The key is Payload::desc() and open() matched the runtime type against it first, so this cast cannot
                // fail - it is the checked way of giving the opener back the type it registered for.
                const Payload* typed = obj_cast<Payload>(payload);
                return typed != nullptr ? open(*typed) : nullptr;
            },
            registration.refine ? std::function<int(rptr<const Object>)>([refine = registration.refine](rptr<const Object> payload) {
                const Payload* typed = obj_cast<Payload>(payload);
                return typed != nullptr ? refine(*typed) : 0;
            })
                                : std::function<int(rptr<const Object>)>());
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
     * @return The new document, borrowed (this manager owns it), or nullptr when no opener accepts the payload, when
     *         every candidate refused, when the document a candidate built does not report the type it was registered
     *         as, or when a handler of `opened` closed that document again before this call returned.
     */
    rptr<Document> open(rptr<const Object> payload);

  public:
    /**
     * @brief Opens a source through one readable format: runs its `read` on the caller's thread, opens the payload
     *        through the type's openers, records source + format and returns the document.
     *
     * @details
     * - `openFormat()` prepares the format's read parameters (runtime defaults provider included), resolves an empty
     *   supplied carrier through the one validator and runs `read` with canonical typed values on this thread; it
     *   never prompts. Refuses (nullptr, logged) an unknown or unreadable format of the type, an invalid source (see
     *   `DocumentSource::valid()`), a defaults/supplied-value refusal, a read that answered null, and a payload no
     *   registered opener of the type accepts. Does NOT touch current() and fires nothing on a refusal.
     * - The document's source and format are recorded BEFORE `opened` fires, so a handler sees them. The caller is
     *   the application thread; a UI path takes a DocumentFormatReader from readerForFormat() / readerForExtension()
     *   to a worker and calls openFormatPayload() with that same value back here (`appfw-document-model.md` 2.12).
     *
     * @param type_id  Id of the registered type.
     * @param format   Name of a readable format of that type.
     * @param source   The source to read.
     * @param progress Portion of the caller's scale the read reports into; empty = unobserved.
     * @return The new document, borrowed (this manager owns it), or nullptr.
     */
    rptr<Document> openFormat(const String& type_id, const String& format, const DocumentSource& source,
                              vn::progress::ProgressRange progress = {});

    /**
     * @brief Opens a source through one readable format with caller-supplied read values.
     *
     * @details
     * - Prepares the format's read parameters (including its runtime defaults provider) and resolves the supplied
     *   carrier through resolveReadValues(); a refusal (unknown format, invalid source, bad default, bad supplied
     *   value or missing required parameter) logs the reason and returns null without reading. Never prompts.
     * - Runs the format's `read` with the canonical values on the caller's thread, then installs the payload exactly
     *   as the defaults-only overload does.
     *
     * @param type_id             Id of the registered type.
     * @param format              Name of a readable format of that type.
     * @param source              The source to read.
     * @param supplied_read_values Explicit typed values or token-shaped arguments for the format's read parameters.
     * @param progress            Portion of the caller's scale the read reports into; empty = unobserved.
     * @return The new document, borrowed (this manager owns it), or nullptr.
     */
    rptr<Document> openFormat(const String& type_id, const String& format, const DocumentSource& source,
                              const CommandArguments& supplied_read_values,
                              vn::progress::ProgressRange progress = {});

    /**
     * @brief The application-thread install half of a format read that ran on a worker (see openFormat()).
     *
     * @details
     * - `reader` is the codec value the read ran from: its type and format name are recorded on the document and
     *   restrict the openers to that type. Passing the same value the worker used keeps the payload and the
     *   recorded format tied to one identity (`G4`).
     * - Refuses (nullptr, logged) a reader whose type/name names no registered readable format, an invalid source (see
     *   `DocumentSource::valid()`), a null payload and a payload no registered opener of the type accepts. Records
     *   `source` and the reader's format before `opened` fires; does not touch current().
     *
     * @param reader  The readable codec value the payload was read with.
     * @param source  The source the payload was read from.
     * @param payload The payload the format's read answered; null refuses.
     * @return The new document, borrowed, or nullptr.
     */
    rptr<Document> openFormatPayload(const DocumentFormatReader& reader, const DocumentSource& source,
                                     std::unique_ptr<vn::Object> payload);

  public:
    /**
     * @brief Reports whether a save in place would write: the document's format is a writable format of its type and
     *        its source is valid.
     *
     * @param document Document to test.
     * @return true when DocumentManager::save() would run the type's content callback and the format's write.
     */
    bool canSave(const Document& document) const;

    /**
     * @brief Writes the document back through its recorded format at its recorded source.
     *
     * @details
     * - Asks the type's `content` callback for the content payload, runs the recorded format's `write(content,
     *   source)` on this thread, and on success calls Document::markSaved(). A null content payload or a false write
     *   is a refusal and changes nothing (the document keeps its source, its format and its dirty flag).
     * - Refuses when canSave(document) is false.
     *
     * @param document Document to save.
     * @return true when the source now holds the document's content; false on any refusal.
     */
    bool save(Document& document);

    /**
     * @brief Writes the document through a named writable format to `source`, recording source + format on success.
     *
     * @details
     * - `format` must name a writable format of the document's type and `source` must be valid; the type's `content`
     *   callback produces the payload the format's `write(content, source)` writes. On success the document records
     *   `source` and `format`, Document::markSaved() is called, and `saved_as` fires; on failure source, format and
     *   dirty stay as they were and no event fires (`appfw-document-model.md` 2.6).
     *
     * @param document Document to write.
     * @param source   Destination source; an invalid source is refused.
     * @param format   Name of a writable format of the document's type.
     * @return true when `source` now holds the content and the document recorded it; false on any refusal.
     */
    bool saveAs(Document& document, const DocumentSource& source, const String& format);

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
     * @return The new document, borrowed (this manager owns it), or nullptr when the id is not registered, the type
     *         has no create factory, the factory failed, the instance it returned does not report the type it was
     *         registered as, or a handler of `opened` closed it again before this call returned.
     */
    rptr<Document> create(const String& type_id);

  public:
    /**
     * @brief Lists the open documents, in the order they were created.
     *
     * @return Borrowed pointers, one per open document; the caller must not keep them past the document's close.
     */
    std::vector<rptr<Document>> documents() const;

    /**
     * @brief Returns the current document.
     *
     * "Current" is the manager's answer to "which document is the user working on", for commands and hosts that need
     * one - it says nothing about what is on screen: a host may show the current document, or several, or none.
     *
     * @return The current document, borrowed, or nullptr when none was selected.
     */
    rptr<Document> current() const;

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
    std::vector<rptr<Document>> findByTitleOrTypeId(const String& title_or_type_id) const;

  public:
    /**
     * @brief Selects the current document.
     *
     * @param document Document to select, which must be one this manager owns, or nullptr to clear the selection.
     * @return true when current() now is @p document, false when it is not a document of this manager or a
     *         current_changed handler closed the selected document (or selected another) during the event.
     *         Selecting what is already current is a no-op and fires nothing.
     */
    bool setCurrent(rptr<Document> document);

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
     * A close requested FROM an event handler keeps the document alive until that enclosing dispatch finishes, so the
     * remaining handlers of the same event still read a valid document; it is destroyed then.
     *
     * A closed document that was current leaves NO current document, and `current_changed` fires BEFORE `closed`: a
     * host that wants "the next one" as its new current does that in its `closed` handler, and firing it first is what
     * keeps that choice from being overwritten a moment later.
     *
     * @param document Document to close, which must be one this manager owns.
     * @return Whether it was closed, and the gate's reason when the gate refused. A refusal by the document's own
     *         `canClose()` carries no reason - that judgement belongs to the document's product. A pointer this manager
     *         does not hold answers `NotOpen` and acts on nothing.
     */
    CloseResult close(rptr<Document> document);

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
    DocumentId documentId(rptr<const Document> document) const;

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
    using CloseGate = std::function<CloseAnswer(rptr<const Document>)>;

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
     * @brief The one open path: resolves the openers, adopts the document, records the source/format and fires
     *        `opened`.
     *
     * @details
     * - `open()` passes no filter and no record; `openFormatPayload()` restricts candidates to the type's openers and
     *   records the source and format before `opened` fires, so both paths cannot disagree about when a document
     *   enters the set or what the event sees.
     *
     * @param payload   Borrowed payload to open from; nullptr answers nullptr.
     * @param only_type When non-null, only openers of this type id are considered.
     * @param source    When non-null, recorded with @p format through Document::recordOrigin() before `opened` fires.
     * @param format    When non-null, recorded with @p source through Document::recordOrigin() before `opened` fires.
     * @return The new document, borrowed (this manager owns it), or nullptr.
     */
    rptr<Document> openPayload(rptr<const Object> payload, const String* only_type, const DocumentSource* source,
                               const String* format);

    /**
     * @brief The shared write half of save() and saveAs(): runs the type's content callback and one format's `write`.
     *
     * @details
     * - Resolves the type's `content` callback and the named format's `write`; a missing type, content callback or
     *   writable format is refused. The callbacks and the format name are copied before user code runs, because a
     *   callback may register another format of the type and reallocate the manager's format list (`G10`).
     * - The `write` receives the content payload and `source`; a null content payload or a false write refuses and
     *   leaves the document untouched. The caller records source/format and calls Document::markSaved() on true.
     *
     * @param document    Document whose type supplies the content callback.
     * @param format_name Name of a writable format of the document's type.
     * @param source      Source to write to.
     * @return true when the format wrote the content; false on any refusal.
     */
    bool writeThrough(Document& document, const String& format_name, const DocumentSource& source);

    /**
     * @brief Non-template tail of registerOpener<Payload>(): the template restores the payload type inside both callbacks.
     */
    bool addOpener(TypeId                                                      payload_type,
                   const String&                                               type_id,
                   int                                                         priority,
                   std::function<std::unique_ptr<Document>(rptr<const Object>)> open,
                   std::function<int(rptr<const Object>)>                       refine);

    struct Impl;
    std::unique_ptr<Impl> d;
};

VN_APPFW_NS_END
