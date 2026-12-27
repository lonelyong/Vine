#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include <vine/appfw/appfw_global.hpp>

#include <vine/String.hpp>

#include <vine/appfw/cli/CliOptions.hpp>

VN_APPFW_NS_BEGIN

namespace detail
{

/// One process-level option row: the parser, conflict checks and help all read this table.
enum class ProcessOptionId : std::uint8_t
{
    Quiet,
    Verbose,
    Debug,
    ResultFormat,
    NoPlugins,
    Plugins,
    SkipPlugin,
    PluginDir,
    ConfigFile,
    NoConfig,
    SaveConfig,
    NonInteractive,
    OnQuit,
    Count,
};

/// Number of process option rows; `Count` closes the enumerator so the state array cannot drift from the table.
inline constexpr std::size_t kProcessOptionCount = static_cast<std::size_t>(ProcessOptionId::Count);

/**
 * @brief Which runs a process option applies to.
 *
 * @details
 * - `AnyAction` describes the process itself (logging verbosity): it applies to a host action and to a pre-host
 *   standalone product action alike, because both execute inside this process and install the console logger.
 * - `ProductAction` configures a standalone product action's machine result document; a host action already selects
 *   its answer through its own `--json`, so accepting the option there would create a second spelling for one choice.
 * - `HostAction` configures the application host (plugin policy, configuration persistence/path, interaction and quit
 *   policy). A product action answers before that host exists, so accepting the option would silently ignore it; the
 *   parser refuses it and names the host as its subject.
 */
enum class ProcessOptionScope : std::uint8_t
{
    AnyAction,
    ProductAction,
    HostAction,
};

/// One process-level option row: spelling, value policy, scope and help text.
struct ProcessOptionSpec
{
    ProcessOptionId    id;
    const char*        name;
    bool               takes_value;
    bool               repeatable;
    ProcessOptionScope scope;
    const char*        value_label;
    const char*        description;
};

/**
 * @brief Returns the process option table in `ProcessOptionId` enumerator order.
 *
 * @return The table; parser, help and reserved-name validation all read this span.
 */
VN_APPFW_API std::span<const ProcessOptionSpec> processOptions() noexcept;

/**
 * @brief Finds the process option a token names, in either `--name` or `--name=value` spelling.
 *
 * @param token Token to classify.
 * @return The matching row, or nullptr when the token names no process option.
 */
VN_APPFW_API const ProcessOptionSpec* findProcessOption(const String& token);

/**
 * @brief Reports whether a declared parameter name is reserved by a process-level option.
 *
 * @details
 * - Process options belong to the CLI run and appear after the action, interleaved with its own options; an action
 *   parameter with the same long name would make one spelling mean two things (`G1`, `G4`), so action tables refuse it.
 *
 * @param name Parameter name without the leading dashes.
 * @return true when a process option owns that long name.
 */
VN_APPFW_API bool isProcessOptionName(const String& name);

/**
 * @brief Collects the process options parsed from one action's option area.
 *
 * @details
 * - The state owns the option side effects (duplicate policy, scope tracking, value validation and cross-option
 *   conflicts) while the parser owns the token cursor and the invocation's action selection.
 * - A refusal leaves the invocation parsed so far intact, so `--result-format` selected before a later refusal still
 *   reaches the runner's one-document renderer.
 */
class VN_APPFW_API ProcessOptionState
{
  public:
    /**
     * @brief Binds the state to the invocation being built.
     *
     * @param invocation Invocation the parsed options write into; must outlive this state.
     */
    explicit ProcessOptionState(CliInvocation& invocation) noexcept;

    /**
     * @brief Applies one recognised process option and reports the token it used.
     *
     * @param option      Row matched by the parser.
     * @param token       Token spelling the option.
     * @param tokens      All command-line tokens.
     * @param index       Index of @p token in @p tokens.
     * @param next_index  Receives the index after the option and its value.
     * @return What refused the option, or empty on success.
     */
    String consume(const ProcessOptionSpec& option,
                   const String&           token,
                   std::span<const String> tokens,
                   std::size_t             index,
                   std::size_t&            next_index);

    /**
     * @brief Returns the combination rule no single option row can express.
     *
     * @return The refusal sentence, or empty when the parsed options are compatible.
     */
    String combinationProblem() const;

    /**
     * @brief Reports whether any process option was seen.
     *
     * @return true once a row was consumed (even when its value is later refused).
     */
    bool any() const noexcept
    {
        return any_;
    }

    /**
     * @brief Returns the first host-scoped option spelling, for a product-action refusal.
     *
     * @return The option spelling, or nullptr when no host-scoped option was given.
     */
    const char* hostOption() const noexcept
    {
        return host_option_;
    }

    /**
     * @brief Returns the first product-action-scoped option spelling, for a host-action refusal.
     *
     * @return The option spelling, or nullptr when no product-action-scoped option was given.
     */
    const char* productOption() const noexcept
    {
        return product_option_;
    }

  private:
    CliInvocation&                        invocation_;
    bool                                  any_{ false };
    const char*                           host_option_{ nullptr };
    const char*                           product_option_{ nullptr };
    std::array<bool, kProcessOptionCount> seen_{};
};

} // namespace detail

VN_APPFW_NS_END
