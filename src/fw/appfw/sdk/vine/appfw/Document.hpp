#pragma once

#include "appfw_global.hpp"

#include <filesystem>
#include <optional>
#include <vector>

#include <vine/Object.hpp>
#include <vine/String.hpp>

VN_APPFW_NS_BEGIN

class DocumentManager;

/**
 * @brief Where a document came from and where save() writes it back: a scheme plus an address.
 *
 * A VALUE on purpose - two strings, nothing more - so a host can compare two documents' sources (is this one already
 * open?), remember the last one, and rebuild a "recent documents" list from a config file. The framework NEVER
 * interprets either string: the SCHEME names who does ("file", "package", "device", ...) and the ADDRESS is whatever
 * that party put there. Today a format's read/write and the file flow (`DocumentFileFlow`) resolve the scheme
 * (`isFileSource()` / `fileSourcePath()` are the `file` scheme's helpers); a medium provider is the deferred seam
 * (appfw-document-model.md 2.8).
 *
 * THE EMPTY SOURCE (see valid()) means "this document is not backed by anything": a new document, or one that came
 * from a place there is no writing back to (the clipboard, a generated document). A save in place cannot succeed for
 * it, and a host offers "save as" instead of "save".
 */
struct VN_APPFW_API DocumentSource {
    /// Who interprets the address; empty means the document has no source at all.
    String scheme;

    /// The rest of the address; its meaning belongs to the scheme and to the document type.
    String address;

    /**
     * @brief Reports whether this source names a location: a scheme and an address, the scheme carrying no ':'.
     *
     * @return true when the value is a usable source and can be spelled as `scheme:address` (sourceText()).
     */
    bool valid() const noexcept
    {
        return !scheme.empty() && !address.empty() && scheme.find(u8':') == String::npos;
    }

    /// Compares sources by both halves (a host uses this to tell "already open" from "open it again").
    bool operator==(const DocumentSource& other) const = default;
};

/**
 * @brief The source a filesystem path gives a document: the `file` scheme, with the path as its address.
 *
 * @details
 * - THE ONE SPELLING OF "THIS DOCUMENT CAME FROM THIS FILE": a product that opens files and a host that saves one
 *   to a new path otherwise spell the pair themselves, and the two spellings disagree the moment a file name is not
 *   ASCII - `vn::String` holds UTF-8, so the address is the path's UTF-8 text, while a local-8-bit spelling loses
 *   characters (or throws) on a platform whose ANSI code page cannot carry them (`G1`, `G6`).
 * - It is a convenience over `DocumentSource{...}`, not a rule the framework enforces: a type records whatever scheme
 *   and address it likes, and `fileSourcePath()` only means something for a source this function built.
 * - The address is the path as given, not an absolute one; making a path absolute is the caller's decision, and two
 *   documents compare by the text their type recorded.
 *
 * @param path The file the content was read from, or the file a save-as chose.
 * @return `{ u8"file", <the path's UTF-8 text> }`.
 */
VN_APPFW_API DocumentSource fileSource(const std::filesystem::path& path);

/**
 * @brief The path a `file` source names.
 *
 * @details
 * - The inverse of fileSource(): a type that records a path as its address reads it back here instead of rebuilding
 *   the conversion (and the encoding) itself.
 * - It does not check the scheme. A caller that needs "is this my kind of source" asks `source().scheme` first, the
 *   way a reload command already does, because only the caller knows which schemes it writes.
 *
 * @param source A source whose scheme is `file`.
 * @return The path the address spells; empty when the address is empty.
 */
VN_APPFW_API std::filesystem::path fileSourcePath(const DocumentSource& source);

/**
 * @brief Reports whether a source names a file: a valid source whose scheme is `file`.
 *
 * @details
 * - THE `file` SCHEME'S TEST, beside its two conversions: a format codec or the file flow asks this instead of
 *   comparing `scheme` to a literal at every call site (`G1`, `G6`). A source whose scheme is not `file`, or an
 *   invalid source (see DocumentSource::valid()), is not a file source.
 * - It decides the scheme only: whether the address is a resolvable path is still the reader's or writer's question.
 *
 * @param source Source to test.
 * @return true when `source` is valid and its scheme is `file`.
 */
VN_APPFW_API bool isFileSource(const DocumentSource& source);

/**
 * @brief The canonical text of a source: `scheme:address`, or empty when the source is invalid.
 *
 * @details
 * - THE ONE SPELLING A SOURCE TRAVELS AS: the `input` argument the shell's open flow receives, the cell a manager
 *   panel shows, and what a persisted recent entry is reopened with. One spelling means two surfaces cannot disagree
 *   (`G1`).
 * - A source is valid (see DocumentSource::valid()) when both halves are non-empty and the scheme carries no ':', so
 *   the colon between them is unambiguous; an invalid source has no text and answers an empty string.
 * - The address keeps every later colon, which is what lets the Windows path in `file:C:\dir\a.stl` round-trip.
 *
 * @param source Source to spell.
 * @return `scheme + ":" + address`, or empty when `source` is invalid.
 */
VN_APPFW_API String sourceText(const DocumentSource& source);

/**
 * @brief The source a canonical text spells, or std::nullopt when the text is not a source.
 *
 * @details
 * - THE INVERSE OF sourceText(): splits the text at the FIRST colon into the scheme and the address; the address keeps
 *   every later colon. A text with no colon, an empty scheme or an empty address is not a source.
 * - It is the only parser the `Source` command parameter kind and the shell's open flow use, so the grammar
 *   stated to a user and the grammar dispatch checks are one function (`G1`, `G4`).
 * - A Windows path is not a source: `C:\dir\a.stl` parses as scheme `C` (its first colon is the drive separator),
 *   which is why every producer builds a source with fileSource() and spells it with sourceText() (`N11` in
 *   `appfw-document-model.md`).
 *
 * @param text Text to parse.
 * @return The source, or std::nullopt when the text names none.
 */
VN_APPFW_API std::optional<DocumentSource> sourceFromText(const String& text);

/**
 * @brief The name a save-as picker starts with: the document's title carrying the type's preferred suffix.
 *
 * @details
 * - THE THIRD PIECE OF THE FILE-SOURCE VOCABULARY, beside fileSource() and fileSourcePath(): a title is a document's
 *   name, not a path, and the writable formats say which suffixes the type writes, so the suggestion is a fact of
 *   those two values rather than a decision either caller makes. Two hosts that each build one disagree the moment a
 *   title carries a suffix (an opened document is titled with its file name) or a type lists more than one format
 *   (`G1`).
 * - It REPLACES the suffix rather than appending one, so a document titled `robot.rsdev` suggests `robot.rsdev` and
 *   not `robot.rsdev.rsdev`.
 * - An empty title or an empty extension list suggests nothing (an empty path): a picker then starts empty, which is
 *   the honest answer - this code cannot invent a name out of nothing.
 *
 * @param title      The document's title.
 * @param extensions The type's save suffixes, most preferred first (DocumentTypeInfo::save_extensions).
 * @return The suggested path, or an empty path when there is nothing to build one from.
 */
VN_APPFW_API std::filesystem::path suggestedFileName(const String& title, const std::vector<String>& extensions);

/**
 * @brief One open document: its type, its title and its lifecycle - never its presentation.
 *
 * A document is the half of "what the application works on" that does not depend on how it is shown: the
 * DocumentManager owns the open set and asks these four questions, a host decides what to do with the answers, and a
 * document TYPE (usually owned by the plugin that can read and write it) answers them. WHAT the document holds - a
 * mesh, a robot, a table, a picture - is not the framework's business, and neither is whether it is shown in a 3D
 * view, a table or anything else: that belongs to a view type, and how many views a host puts on screen belongs to
 * the host.
 *
 * WHAT THIS CLASS DELIBERATELY DOES NOT HAVE: a window, a widget, a scene, a render area, a path, a "save
 * as" dialog, or a prompt. Asking the user is the application's business (it is the half that has a user interface),
 * which is also why canClose() is a QUERY: the manager refuses the close, and the application decides what to do about
 * the refusal - save first, ask, or leave it open.
 *
 * THREAD AFFINITY: a document is an application-thread object, like the widgets and graphics objects a view builds
 * from it. A document type whose data is expensive to read may load it on the pool, but it must hand the result back
 * to the application thread before the document is created or mutated - the same rule the demo's cube maps follow.
 *
 * OWNERSHIP: the DocumentManager owns every open document (close() is what destroys it). A caller holding a
 * Document* must treat it as borrowed: the pointer is valid until the document is closed, and the close's event is the
 * last moment it can be used.
 */
class VN_APPFW_API Document : public Object {
    VN_OBJECT_META_DECL;
    VN_DISABLE_COPY_MOVE(Document);
    friend class DocumentManager;

  public:
    Document();
    ~Document() override;

  public:
    /**
     * @brief Returns the registered type this document belongs to.
     *
     * This is the id the type was registered under (DocumentManager::registerType()), and create() checks that the
     * instance agrees with its registration: a factory that returns a document reporting a different type is refused
     * rather than entering the open set under a name it does not answer to.
     *
     * @return The type id; never empty for a document the manager accepted.
     */
    virtual String typeId() const = 0;

    /**
     * @brief Returns the title a host shows wherever it presents this document.
     *
     * @return The display title; may change over the document's life (a document that learns its name from a file it
     *         was opened from reports it here).
     */
    virtual String title() const = 0;

    /**
     * @brief Reports whether the document holds changes that are written nowhere yet.
     *
     * PURE ON PURPOSE: every document type has to say what "unsaved" means for it. The framework cannot guess it - a
     * scratch document is never dirty, a loaded file is dirty as soon as it is edited - and a wrong default here
     * either loses a user's work silently or keeps asking about a document that has nothing to save.
     *
     * @return true when the document has changes a save would write.
     */
    virtual bool isDirty() const = 0;

    /**
     * @brief Reports whether the document may be closed now.
     *
     * The default is the conservative one: anything that is not dirty closes, and a dirty document is refused - the
     * manager reports that by returning false from close() and leaving the document open (and current) for the
     * application to deal with. A type that may close while dirty (it auto-saves, or its changes are disposable)
     * overrides this; a type that wants the user's answer does NOT override it (asking is the application's job).
     *
     * A REFUSAL IS WHAT ASKS THE APPLICATION: `DocumentManager::setCloseQuestion()` is the seam the application installs
     * its question in (save / discard / cancel), asked only when this answer refused, and a "yes" there allows the
     * close past the refusal it settled. So this answers "may the content be dropped SILENTLY", and the question
     * answers "the caller has now settled it" - which is why a type states the first and never the second.
     *
     * @return true to let close() drop the document, false to refuse it.
     */
    virtual bool canClose() const;

  public:
    /**
     * @brief Returns where this document came from: the location a save in place writes back to.
     *
     * @return The source the manager recorded when a format opened the document (or when a save-as completed); an
     *         INVALID source (see DocumentSource::valid()) for a document that is not backed by anything. A
     *         payload-built document may carry the origin its payload states.
     */
    DocumentSource source() const noexcept;

    /**
     * @brief Returns the name of the format this document's bytes are in.
     *
     * @details
     * - The format registry's name for the codec that read (or wrote) this document's bytes
     *   (DocumentManager::registerFormat()); EMPTY for a created document and for one built from a payload, which have
     *   no format until a save-as names one (`C13`, `N12` of `appfw-document-model.md`).
     * - The manager records it together with the source when a format opens the document and after a successful
     *   save-as; `DocumentManager::canSave()` reads it (`2.12`).
     *
     * @return The registered format name, or an empty string when the document has no format.
     */
    String format() const noexcept;

  protected:
    /**
     * @brief Records a source the document type itself knows, or clears it.
     *
     * @details
     * - A document type calls this when its content arrives with a location (a payload carrying a source, a
     *   constructor building from one). The manager records source AND format together through its private
     *   recordOrigin() when a format opens the document or a save-as succeeds (`G1`).
     *
     * @param source The source to record; an invalid one (see DocumentSource::valid()) clears it.
     */
    void setSource(DocumentSource source);

    /**
     * @brief The hook the manager calls after a successful write: the document's content now equals its source.
     *
     * @details
     * - A save changes no content, so there is nothing to announce by default. ContentDocument overrides this to
     *   clear its dirty flag without firing a signal.
     * - On a save-as the manager records source() and format() BEFORE calling this, so a type that follows its
     *   source in its title reads the new values here (`appfw-document-model.md` 2.6).
     *
     * @note The manager calls this from DocumentManager::save() / saveAs() only, after the format's write succeeded
     *       and the origin is recorded - never a product command.
     */
    virtual void markSaved();

  private:
    /**
     * @brief Records the origin the manager established: the source and the format name, together.
     *
     * @details
     * - THE MANAGER'S ONE RECORDING CALL: a document opened through a format or saved through save-as receives
     *   both halves at once, so source() and format() cannot disagree about the location and codec (`G1`, `G4`).
     * - A document type records a source of its own through setSource(); a format name belongs to the manager's
     *   format registry, never to the type (`appfw-document-model.md` 2.12).
     *
     * @param source The source the document was opened from or written to.
     * @param format Name of the registered format the bytes are in.
     */
    void recordOrigin(DocumentSource source, String format);

    /// Where this document came from; invalid when it is backed by nothing.
    DocumentSource source_;

    /// The registered format name the document's bytes are in; empty for a created or payload-built document.
    String format_;
};

VN_APPFW_NS_END
