#include <vine/appfw/ProgressHost.hpp>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <utility>

#include <vine/progress/ProgressRange.hpp>
#include <vine/progress/ProgressScope.hpp>

VN_APPFW_NS_BEGIN

namespace
{

/**
 * @brief The one table the process-wide registry owns: every live host, the foreground stack and the identity counter.
 *
 * The members share one mutex, so they live in one object: a second global next to the mutex would let a future edit
 * guard one and forget the other (`G1`).
 */
struct Registry {
    /// Guards active and foreground; hosts register, unregister and move between the two on any thread.
    std::mutex mutex;

    /// All active hosts (foreground stack + background), registration order.
    std::vector<ProgressHost*> active;

    /// The foreground stack: a foreground chain's LongRunning hosts, outermost first.
    std::vector<ProgressHost*> foreground;

    /// Hands every host a distinct identity.
    ///
    /// A presenter has to tell "a new operation owns the bar" from "the same one reported again", and it may not
    /// do that by pointer: the host can be destroyed on another thread. The number is relayed in Snapshot::id.
    std::atomic<std::uint64_t> next_id{ 1 };
};

/**
 * @brief Returns the process registry.
 *
 * Function-local static: it is built on first use, so a host constructed from a worker thread - the first thing an
 * operation typically does - cannot race a static initialization at program start.
 *
 * @return The registry.
 */
Registry& registry()
{
    static Registry value;
    return value;
}

/**
 * @brief Removes this host from the foreground stack if present; the caller holds Registry::mutex.
 *
 * @param value Registry to edit.
 * @param host  Host to remove.
 * @return true if the host was in the stack.
 */
bool removeFromForegroundStack(Registry& value, ProgressHost* host)
{
    auto it = std::find(value.foreground.begin(), value.foreground.end(), host);
    if (it == value.foreground.end()) {
        return false;
    }
    value.foreground.erase(it);
    return true;
}

/**
 * @brief Returns the next host identity.
 *
 * @return A number no other host of this process has.
 */
std::uint64_t nextHostId() noexcept
{
    return registry().next_id.fetch_add(1, std::memory_order_relaxed);
}

} // namespace

Signal<>& ProgressHost::changed()
{
    // Function-local static: the signal is built on first use, so a host
    // constructed from a worker thread - the first thing an operation typically
    // does - cannot race a static initialization at program start.
    static Signal<> signal;
    return signal;
}

ProgressHost::ProgressHost()
  : ProgressHost(std::stop_source{})
{}

ProgressHost::ProgressHost(std::stop_source source)
  : ProgressHost(std::move(source), String{})
{}

ProgressHost::ProgressHost(std::stop_source source, String title)
  : stop_source_(std::move(source))
  , indicator_(stop_source_.get_token())
  , id_(nextHostId())
  , title_(std::move(title))
{
    indicator_.setPositionCallback([this] { changed().trigger(); });

    {
        Registry&       value = registry();
        std::lock_guard lock(value.mutex);
        value.active.push_back(this);
    }

    changed().trigger();
}

ProgressHost::~ProgressHost()
{
    {
        Registry&       value = registry();
        std::lock_guard lock(value.mutex);
        if (auto it = std::find(value.active.begin(), value.active.end(), this); it != value.active.end()) {
            value.active.erase(it);
        }
        // Removing from the stack restores the previous foreground host.
        removeFromForegroundStack(value, this);
    }

    // Signalled after the host left the registry, so an observer that samples it in its handler sees the
    // restored foreground instead of this host. The signal carries no payload for the same reason.
    changed().trigger();
}

ProgressHost::Snapshot ProgressHost::snapshotLocked() const
{
    Snapshot snapshot;
    snapshot.id           = id_;
    snapshot.position     = indicator_.position();
    snapshot.title        = title_;
    snapshot.label        = label();
    snapshot.cancelSource = stop_source_;
    return snapshot;
}

ProgressHost* ProgressHost::foregroundHost()
{
    Registry&       value = registry();
    std::lock_guard lock(value.mutex);
    return value.foreground.empty() ? nullptr : value.foreground.back();
}

bool ProgressHost::hasForegroundHost()
{
    Registry&       value = registry();
    std::lock_guard lock(value.mutex);
    return !value.foreground.empty();
}

bool ProgressHost::isActive()
{
    Registry&       value = registry();
    std::lock_guard lock(value.mutex);
    return !value.active.empty();
}

std::optional<ProgressHost::Snapshot> ProgressHost::currentSnapshot()
{
    Registry&       value = registry();
    std::lock_guard lock(value.mutex);
    if (value.foreground.empty()) {
        return std::nullopt;
    }
    return value.foreground.back()->snapshotLocked();
}

std::vector<ProgressHost::Snapshot> ProgressHost::foregroundSnapshots()
{
    return currentView().foreground;
}

ProgressHost::View ProgressHost::currentView()
{
    Registry&       value = registry();
    std::lock_guard lock(value.mutex);

    // Both lists from the one critical section: "the chain" and "everything active" belong to the same instant, so the
    // derived background count cannot be off by a host that registered between two calls.
    View view;
    view.foreground.reserve(value.foreground.size());
    for (const ProgressHost* host : value.foreground) {
        view.foreground.push_back(host->snapshotLocked());
    }
    view.active.reserve(value.active.size());
    for (const ProgressHost* host : value.active) {
        view.active.push_back(host->snapshotLocked());
    }
    return view;
}

std::size_t ProgressHost::activeHostCount()
{
    Registry&       value = registry();
    std::lock_guard lock(value.mutex);
    return value.active.size();
}

std::vector<ProgressHost::Snapshot> ProgressHost::activeSnapshots()
{
    return currentView().active;
}

std::vector<ProgressHost*> ProgressHost::activeHosts()
{
    Registry&       value = registry();
    std::lock_guard lock(value.mutex);
    return value.active;
}

std::vector<ProgressHost*> ProgressHost::foregroundStack()
{
    Registry&       value = registry();
    std::lock_guard lock(value.mutex);
    return value.foreground;
}

void ProgressHost::setForeground(bool fg)
{
    bool stack_changed = false;
    {
        Registry&       value = registry();
        std::lock_guard lock(value.mutex);
        if (fg) {
            auto it = std::find(value.foreground.begin(), value.foreground.end(), this);
            if (it == value.foreground.end()) {
                value.foreground.push_back(this);
                stack_changed = true;
            }
        }
        else {
            stack_changed = removeFromForegroundStack(value, this);
        }
    }

    // Promoting an already-foreground host, or demoting a background one, leaves
    // the observable state alone and stays silent.
    if (stack_changed) {
        changed().trigger();
    }
}

bool ProgressHost::isForeground() const
{
    Registry&       value = registry();
    std::lock_guard lock(value.mutex);
    return std::find(value.foreground.begin(), value.foreground.end(), this) != value.foreground.end();
}

progress::ProgressIndicator& ProgressHost::indicator()
{
    return indicator_;
}

const progress::ProgressIndicator& ProgressHost::indicator() const
{
    return indicator_;
}

std::stop_source& ProgressHost::cancelSource()
{
    return stop_source_;
}

const std::stop_source& ProgressHost::cancelSource() const
{
    return stop_source_;
}

progress::ProgressRange ProgressHost::range()
{
    return indicator_.start();
}

progress::ProgressScope ProgressHost::scope(const String& name, double max)
{
    // The name is the stage a presenter shows, so it goes through the host's label: a scope's own name has no
    // consumer, and a parameter nothing displays is a parameter that lies (G4). An empty name leaves the label alone,
    // so scope() with no argument cannot erase the stage an operation already set.
    if (!name.empty()) {
        setLabel(name);
    }

    // The root range from range() is consumed by exactly this scope, so the
    // caller never touches the one-shot ProgressRange directly. The progress
    // module below appfw is Qt-free and spells its labels as UTF-8 std::string.
    return progress::ProgressScope(range(), name.as_std_str(), max);
}

void ProgressHost::setLabel(const String& label)
{
    {
        std::lock_guard lock(label_mutex_);
        if (label_ == label) {
            return;
        }
        label_ = label;
    }

    changed().trigger();
}

String ProgressHost::label() const
{
    std::lock_guard lock(label_mutex_);
    return label_;
}

VN_APPFW_NS_END
