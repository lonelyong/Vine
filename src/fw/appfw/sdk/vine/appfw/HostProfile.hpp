#pragma once

#include "appfw_global.hpp"

#include <cstdint>

#include <vine/String.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief What kind of process a product is.
 *
 * @details
 * - This is identity and policy metadata: a host reports it, a settings surface may show it, and a product may branch
 *   on it where the answer is genuinely about the product. It is never the criterion of a loadability or availability
 *   decision - those read capabilities (see HostCapability), because two products of the same kind can still provide a
 *   different set.
 * - `Unspecified` is what a value starts as; a leaf resolves it (a GUI leaf is `Desktop`, a console leaf is
 *   `Console`, a test fixture is `Test`).
 */
enum class HostKind : std::uint8_t
{
    Unspecified, // Not declared (and not resolved by a leaf).
    Desktop,     // A windowed desktop product.
    Console,     // A console product with no window system.
    Server,      // A non-interactive product.
    Test,        // A test fixture.
};

/**
 * @brief A fact about what the running process provides.
 *
 * @details
 * - A capability is a property of the PROCESS, not a category of plugin: `app_shell` loads in every host and uses
 *   `Widgets` to decide which contributions to build. Excluding a whole plugin would lose its headless half.
 * - The bits are shared by the two consumers that must agree: a plugin's contribution guards
 *   (`Application::hasCapability()`) and a command's `CommandRequirements::host_capabilities`.
 * - `Render` is a product declaration, not a property of QApplication: a GUI product without a render backend declares
 *   `Widgets` only, and a server that owns a device declares `Render` without `Widgets`.
 */
enum class HostCapability : std::uint32_t
{
    None    = 0,
    Widgets = 1u << 0, // The process can build and show widgets (a QApplication exists).
    Render  = 1u << 1, // The process can create render devices and views.
};

VN_ENABLE_ENUM_FLAGS(HostCapability);

/**
 * @brief What a process does with a quit request that nobody can answer.
 *
 * @details
 * - This is the POLICY half of "unattended": `UserIO::isInteractive()` says whether a person can answer at all, and
 *   this value says what the process does instead - the two are separate because a person can be absent for one
 *   invocation and present for the next, while the policy is a run-wide choice.
 * - The values name what happens to the WORK, not to the quit: `Cancel` alone would read as "cancel the request".
 * - A signal (`SIGINT` / `SIGTERM`) is always answered from this value and never prompts; a window close may still be
 *   asked through the window's close gate, because the desktop convention is that it can be refused.
 */
enum class QuitPolicy : std::uint8_t
{
    /// Let the running work finish, then quit; the exit code is the work's own outcome.
    WaitForWork,

    /// Stop the running work and quit now; the exit code is the shell's interrupted/terminated status.
    CancelWork,
};

/**
 * @brief The resolved host profile of a product: kind plus capabilities.
 *
 * @details
 * - Built from `AppConfig::host` by the leaf: `createGuiApplication()` adds `Widgets` to the declared set, because a
 *   windowed leaf that cannot build a widget is a contradiction. `createApplication()` adds nothing.
 * - Read through `Application::host()` and `Application::hasCapability()`; no caller recomputes it from the config or
 *   from a cast to a leaf type.
 */
struct AppHost {
    /// What kind of process this is; identity and policy metadata only.
    HostKind kind = HostKind::Unspecified;

    /// What the process structurally provides.
    HostCapability capabilities = HostCapability::None;
};

VN_APPFW_NS_END
