#pragma once

#include <span>

#include <vine/Object.hpp>
#include <vine/String.hpp>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandDeclaration.hpp>
#include <vine/appfw/appfw_global.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief One output format, written as the run's whole document.
 *
 * @details
 * - The name is the FORMAT's (`json`, `yaml`) and the object writes it: a serializer answers the WHOLE result - the
 *   status, the message and every declared output - so `--format json` and a plugin's `yaml` are the same kind of
 *   thing: the document IS the answer, and no host adds chrome of its own on top of it.
 * - It is PURE: no environment, no clock, no file and no translation is read, and the same result and declaration
 *   must produce the same bytes. That is what makes a document usable as a script's input (`G4`, `G10`).
 * - It is STATELESS after registration: whatever a format needs (a template pattern, an indentation preference) is
 *   state of the INSTANCE registered under its name, never of one call.
 * - It never sees a viewport: a console's column width, colours and status sentence belong to the layout that hosts
 *   it, not to the document a format produces (`G2`: a document must not depend on the terminal that prints it).
 * - The name is part of the format (`name()`): registration takes the key from the object, so a format cannot be
 *   listed under one name and selected by another (`G1`).
 *
 * @note
 * - `CommandManager` owns the instance and lends it out for a call (`registerCommandOutputSerializer`); a plugin
 *   removes what it registered in `unload()`, like every other row it adds. A framework built-in cannot be removed:
 *   the manager promises that `json` answers in every host.
 */
class VN_APPFW_API ICommandOutputSerializer : public Object
{
    VN_OBJECT_META_DECL;

  public:
    /**
     * @brief Constructs the interface; a concrete serializer states its format's name, its one-line description and
     *        its rendering.
     */
    ICommandOutputSerializer();
    ~ICommandOutputSerializer() override;

    /**
     * @brief The name `--format`, the configuration state and a listing select this format by.
     *
     * @details
     * - A lowercase token (`json`, `yaml`), never UI text: it is the registry key and the subject of `list_cmd_formats`.
     * - It is the format's identity, so it is a constant of the class: a configured instance may hold a pattern or an
     *   indentation, but not a second name.
     *
     * @return The stable name.
     */
    [[nodiscard]] virtual String name() const = 0;

    /**
     * @brief States what this format is for, in one line, for `list_cmd_formats`.
     *
     * @return English text, never translated: it describes a machine vocabulary, not a UI label.
     */
    [[nodiscard]] virtual String description() const = 0;

    /**
     * @brief Writes one result as the document this serializer defines.
     *
     * @details
     * - Declared outputs are rendered in DECLARATION order, each read with the shape the declaration states; an
     *   output the result does not carry is left out.
     * - `CommandResult::data()` is never part of a document: it is an opaque host payload with no contract.
     * - A malformed result cannot reach here: dispatch validates every produced value against the declaration
     *   before the result is reported, so a serializer reads a shape it was promised.
     *
     * @param result   Result to render.
     * @param declared Outputs the command declared; empty when it declared none.
     * @return The document text.
     */
    [[nodiscard]] virtual String serialize(const CommandResult& result, std::span<const CommandOutput> declared) const = 0;
};

/**
 * @brief Metadata of one registered output format, as the listings report it.
 *
 * @details
 * - The row is read from the registered serializer (its description) and from the manager's owner tag, so a listing
 *   never instantiates a command and never keeps a borrowed serializer.
 * - It belongs beside the format interface, not in `CommandManager.hpp`: a list of formats is a fact about formats,
 *   and its consumers must be able to name it without the manager that stores the registry.
 */
struct CommandOutputSerializerInfo {
    /// Name `--format` and the configuration state select.
    String name;

    /// Name of the plugin that registered the format; empty for the framework's built-ins.
    String owner;

    /// The serializer's one-line description.
    String description;
};

VN_APPFW_NS_END
