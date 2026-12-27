#pragma once

#include <span>

#include <vine/String.hpp>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandDeclaration.hpp>
#include <vine/appfw/ICommandOutputSerializer.hpp>
#include <vine/appfw/appfw_global.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief The JSON document `--format json` (and `--json`) prints for one command result.
 *
 * @details
 * - The schema is stable and versioned (`schema`): `status`, `message` and `outputs []`, where an output is
 *   `{name, kind, value}`. `kind` is the leaf kind for a scalar output (`integer`, `text`, ...) and `record` or
 *   `list` for a shaped one; a record's `value` is an object keyed by its declared field names, a list's is an array.
 * - The DECLARATION is the contract: outputs are rendered in declaration order, and each value's kind is the
 *   declared kind, never inferred from the value. A result is validated against its declaration before it reaches
 *   the caller, so a produced value the declaration does not name cannot appear here.
 * - `CommandResult::data()` is never serialised: it is an opaque host payload with no contract.
 * - It is an internal class (this header is not installed): the built-in registered by the manager under the name
 *   `json`, and the document a script consumes.
 */
class VN_APPFW_API JsonCommandOutputSerializer final : public ICommandOutputSerializer
{
  public:
    /// The registered name this document is selected under (`json`).
    inline static constexpr char8_t kFormatName[] = u8"json";

    JsonCommandOutputSerializer();
    ~JsonCommandOutputSerializer() override;

    /**
     * @brief The name this document is registered and selected under.
     *
     * @return `json`.
     */
    String name() const override;

    /**
     * @brief States what this document carries, in one line, for `list_cmd_formats`.
     *
     * @return The description, in English.
     */
    String description() const override;

    /**
     * @brief Writes the result as one compact JSON document.
     *
     * @param result   Result to render.
     * @param declared Outputs the command declared; empty when it declared none.
     * @return One compact JSON document.
     */
    String serialize(const CommandResult& result, std::span<const CommandOutput> declared) const override;
};

VN_APPFW_NS_END
