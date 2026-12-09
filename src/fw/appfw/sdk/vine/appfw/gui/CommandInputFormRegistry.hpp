#pragma once

#include <functional>
#include <memory>

#include <vine/String.hpp>

#include <vine/appfw/CommandInputRequest.hpp>
#include <vine/appfw/appfw_global.hpp>

VN_APPFWGUI_NS_BEGIN

class CommandInputForm;

/**
 * @brief Which command's input a product presents with its own form - the table the visual collector consults first.
 *
 * @details
 * - "Which form presents this command" is a fact of the host's UI, not of the command, so a product registers it where
 *   it registers its views. The consumer exists today (`robotstudio`'s `add_link`, whose parent list is a fact of the
 *   open definition), which is what makes the extension point a real one rather than an anticipated one (`G8`).
 * - ONE TABLE WITH A FALLBACK: a command with no row keeps the generated `CommandParameterDialog`, so a form is an
 *   addition, never a requirement - every declared command still runs from the declaration alone (`G9`).
 * - The registry OWNS THE FACTORIES and never the forms: `createForm()` builds one form per read and hands it to the
 *   caller, who owns it for that read.
 * - GUI-ONLY and keyed by the CANONICAL command name (a form registered under an alias is not found); a headless host
 *   has no table and the console never consults one.
 *
 * @warning
 * - A `std::function` registered here points into the registering module's code. A plugin removes every row it
 *   registered in `unload()`, before its library goes away; the registry does not track owners.
 * - Application (GUI) thread only.
 */
class VN_APPFW_API CommandInputFormRegistry {
  public:
    /**
     * @brief Builds one form for a request; may answer null to defer to the generated form.
     *
     * @details The factory runs on the application thread and may read the request's target (the open document) to
     *          decide what to present. It copies whatever it keeps; the request borrows its declaration.
     */
    using Factory = std::function<std::unique_ptr<CommandInputForm>(const vn::appfw::CommandInputRequest&)>;

    /**
     * @brief Constructs an empty table; every command keeps the generated form until a row is registered.
     */
    CommandInputFormRegistry();
    ~CommandInputFormRegistry();

    CommandInputFormRegistry(const CommandInputFormRegistry&)            = delete;
    CommandInputFormRegistry& operator=(const CommandInputFormRegistry&) = delete;

  public:
    /**
     * @brief Registers the form that presents one command's input.
     *
     * @param command  Canonical command name the table is keyed by; required, never empty.
     * @param factory  Factory building one form for a request; required.
     * @return true when the row was inserted; false for an empty name, a null factory, or a command already taken.
     */
    bool registerForm(const String& command, Factory factory);

    /**
     * @brief Removes one command's form, restoring the generated dialog for it.
     *
     * @param command Canonical command name.
     * @return true when a row was removed, false when none was registered.
     */
    bool unregisterForm(const String& command);

    /**
     * @brief Reports whether a product form is registered for a command.
     *
     * @param command Canonical command name.
     * @return true when a form is registered under that name.
     */
    bool hasForm(const String& command) const;

    /**
     * @brief Builds the form a request is answered with, or reports that the generated one should be used.
     *
     * @details A factory that throws is caught and logged (the same treatment a throwing command factory gets), and
     *          the call answers null so the collector falls back to the generated form instead of leaving the read
     *          parked.
     *
     * @param request The ask; its command names the row, its target what the form reads.
     * @return One form owned by the caller, or null when no row exists or the factory declined.
     */
    std::unique_ptr<CommandInputForm> createForm(const vn::appfw::CommandInputRequest& request) const;

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

VN_APPFWGUI_NS_END
