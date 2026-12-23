#include <vine/appfw/ProgressHost.hpp>

#include <algorithm>
#include <atomic>
#include <cassert>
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

    // Registered after the host is visible: a source that is already stopped runs the callback here, once, with the
    // host already registered, and no second notification is needed for the same state.
    const bool already_stopped = stop_source_.stop_requested();
    cancel_observer_.emplace(stop_source_.get_token(), +[] { ProgressHost::changed().trigger(); });
    if (!already_stopped) {
        changed().trigger();
    }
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

void ProgressHost::beginWaiting()
{
    if (waiting_count_.fetch_add(1, std::memory_order_acq_rel) == 0u) {
        changed().trigger();
    }
}

void ProgressHost::endWaiting()
{
    assert(waiting_count_.load(std::memory_order_acquire) > 0u);
    if (waiting_count_.fetch_sub(1, std::memory_order_acq_rel) == 1u) {
        changed().trigger();
    }
}

bool ProgressHost::isWaiting() const noexcept
{
    return waiting_count_.load(std::memory_order_acquire) > 0u;
}

rptr<ProgressHost> ProgressHost::foregroundHost()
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

bool ProgressHost::hasActiveHosts()
{
    Registry&       value = registry();
    std::lock_guard lock(value.mutex);
    return !value.active.empty();
}

std::optional<ProgressHost::Snapshot> ProgressHost::currentSnapshot()
{
    const View view = currentView();
    if (view.foreground.empty()) {
        return std::nullopt;
    }
    return view.foreground.back();
}

std::vector<ProgressHost::Snapshot> ProgressHost::foregroundSnapshots()
{
    return currentView().foreground;
}

ProgressHost::View ProgressHost::currentView()
{
    Registry&       value = registry();
    std::lock_guard lock(value.mutex);

    // One read of every registered host; every list below is a projection of these copies, never a second sample. The
    // scan is linear per chain host because a registry holds the number of concurrent operations, not work items.
    std::vector<Snapshot> snapshots;
    snapshots.reserve(value.active.size());
    for (const ProgressHost* host : value.active) {
        snapshots.push_back(host->snapshotLocked());
    }

    // Waiting for the user is not work: a host in a waiting scope is left out, and the foreground chain it belongs to
    // is parked as a whole (the parent is blocked by the waiting child). Occupancy queries still count them.
    const bool chain_waiting = std::any_of(value.foreground.begin(), value.foreground.end(), [](const ProgressHost* host) { return host->isWaiting(); });

    View view;
    if (!chain_waiting) {
        view.foreground.reserve(value.foreground.size());
        for (const ProgressHost* host : value.foreground) {
            const auto it = std::find_if(snapshots.begin(), snapshots.end(), [host](const Snapshot& snapshot) {
                return snapshot.id == host->id_;
            });
            if (it != snapshots.end()) {
                view.foreground.push_back(*it);
            }
        }
    }

    view.active.reserve(snapshots.size());
    for (std::size_t index = 0; index < snapshots.size(); ++index) {
        const ProgressHost* host = value.active[index];
        if (host->isWaiting()) {
            continue;
        }
        if (chain_waiting && std::find(value.foreground.begin(), value.foreground.end(), host) != value.foreground.end()) {
            continue; // a parked chain is not presented as background either
        }
        view.active.push_back(std::move(snapshots[index]));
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
    // The name is the stage a presenter shows, so it goes through the host's label: that is the fact every presenter
    // draws. The scope carries the same name as the stage's identity, for a consumer that walks stage names
    // (name() + parent()); the two cannot drift at creation because this one call writes them. An empty name leaves the
    // label alone, so scope() with no argument cannot erase the stage an operation already set.
    const bool renamed = !name.empty() && storeLabel(name);

    // ONE publish per visible change. start() announces the reset by itself when observers were told a non-zero
    // position (a finished bar must be seen to restart); when nothing was announced, the label change is the only fact
    // to publish, and it is published here. Publishing unconditionally would announce the same state twice on every
    // stage that follows a reported one.
    const bool reset_publishes = indicator_.announcedPosition() > 0.0;

    // Consume the root range here rather than inside the scope's constructor argument, so the reset happens after the
    // new label is stored: every announcement an observer can run from carries the new stage at the reset position,
    // never the previous stage's.
    progress::ProgressRange root = range();
    if (renamed && !reset_publishes) {
        changed().trigger();
    }

    // The root range from range() is consumed by exactly this scope, so the caller never touches the one-shot
    // ProgressRange directly. The progress module below appfw is Qt-free, so the name crosses as UTF-8.
    return progress::ProgressScope(std::move(root), name.as_std_str(), max);
}

bool ProgressHost::storeLabel(const String& label)
{
    std::lock_guard lock(label_mutex_);
    if (label_ == label) {
        return false;
    }
    label_ = label;
    return true;
}

void ProgressHost::setLabel(const String& label)
{
    if (storeLabel(label)) {
        changed().trigger();
    }
}

String ProgressHost::label() const
{
    std::lock_guard lock(label_mutex_);
    return label_;
}

VN_APPFW_NS_END
