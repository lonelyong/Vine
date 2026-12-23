#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>
#include <thread>
#include <utility>

#include <vine/appfw/OperationProgress.hpp>
#include <vine/appfw/ProgressHost.hpp>
#include <vine/progress/ProgressRange.hpp>
#include <vine/progress/ProgressScope.hpp>

using vn::appfw::ProgressHost;
using vn::progress::ProgressRange;
using vn::progress::ProgressScope;

namespace
{

TEST(ProgressHostTest, NoHostByDefault)
{
    EXPECT_EQ(ProgressHost::foregroundHost(), nullptr);
    EXPECT_FALSE(ProgressHost::hasActiveHosts());
}

TEST(ProgressHostTest, HostBecomesActiveAndClears)
{
    EXPECT_EQ(ProgressHost::foregroundHost(), nullptr);
    {
        // 默认是后台宿主；提升为前台后 current() 才能看到它。
        ProgressHost host;
        EXPECT_EQ(ProgressHost::foregroundHost(), nullptr);
        host.setForeground(true);
        EXPECT_EQ(ProgressHost::foregroundHost(), &host);
        EXPECT_TRUE(ProgressHost::hasActiveHosts());
        EXPECT_TRUE(host.isForeground());
    }
    EXPECT_EQ(ProgressHost::foregroundHost(), nullptr);
    EXPECT_FALSE(ProgressHost::hasActiveHosts());
}

// 一次取样回答两个问题：谁在前台、旁边还有几个。两个列表来自同一把锁，后台数不会是“两次读之间注册”的产物。
TEST(ProgressHostTest, ViewAnswersTheChainAndTheBackgroundCountTogether)
{
    ProgressHost background(std::stop_source{}, u8"Background work");
    ProgressHost foreground(std::stop_source{}, u8"Foreground work");
    foreground.setForeground(true);

    const ProgressHost::View view = ProgressHost::currentView();
    ASSERT_EQ(view.foreground.size(), 1u);
    EXPECT_EQ(view.foreground.front().id, ProgressHost::currentSnapshot()->id);
    EXPECT_EQ(view.active.size(), 2u) << "两个宿主都被列出";
    EXPECT_EQ(view.backgroundCount(), 1u) << "只有链外的那一个是后台";

    // 已有的单列表查询与同一个视图一致。
    EXPECT_EQ(ProgressHost::activeSnapshots().size(), view.active.size());
    EXPECT_EQ(ProgressHost::foregroundSnapshots().size(), view.foreground.size());
}

// 观察者拿到的是值：宿主在别的线程销毁后，快照仍然可读，其中的取消状态也仍然可用。
TEST(ProgressHostTest, SnapshotIsAValueThatOutlivesItsHost)
{
    ProgressHost::Snapshot kept;
    std::uint64_t          first_id = 0;
    {
        ProgressHost host;
        host.setForeground(true);
        host.setLabel(u8"导出");

        const auto current = ProgressHost::currentSnapshot();
        ASSERT_TRUE(current.has_value());
        kept     = *current;
        first_id = kept.id;

        EXPECT_EQ(kept.label, vn::String(u8"导出"));
        EXPECT_EQ(ProgressHost::foregroundSnapshots().size(), 1u);
        EXPECT_EQ(ProgressHost::activeHostCount(), 1u);
    }

    // 宿主已销毁：快照仍是快照，前台空了，而快照里的取消状态依然有效（取消按钮按下的正是它）。
    EXPECT_EQ(kept.label, vn::String(u8"导出"));
    EXPECT_FALSE(ProgressHost::currentSnapshot().has_value());
    EXPECT_EQ(ProgressHost::activeHostCount(), 0u);
    kept.cancelSource.request_stop();
    EXPECT_TRUE(kept.cancelSource.stop_requested());

    // 标识不重复：两次操作的快照不会被当成同一个宿主。
    ProgressHost second;
    second.setForeground(true);
    const auto other = ProgressHost::currentSnapshot();
    ASSERT_TRUE(other.has_value());
    EXPECT_NE(other->id, first_id);
}

// 宿主在一条线程上反复创建/销毁，观察者从另一条线程反复取样：观察者拿到的只能是值。
// 旧实现给的是裸指针，观察者随后读它，而宿主正是这时候析构的（F-3）；这条用例在 TSAN 下才有分量，
// 平时它也钉住"取样不依赖宿主活着"这一条。
TEST(ProgressHostTest, SnapshotsCanBeTakenWhileHostsComeAndGo)
{
    std::atomic<bool> stop{ false };
    std::atomic<int>  taken{ 0 };

    std::thread observer([&] {
        while (!stop.load(std::memory_order_relaxed)) {
            const auto foreground = ProgressHost::foregroundSnapshots();

            // 另一个入口也一起取样：两个调用各取各的，之间的时间差里宿主可能已经没了，
            // 所以这里不断言两者的关系，只看"取到了什么"。
            static_cast<void>(ProgressHost::activeHostCount());

            for (const auto& snapshot : foreground) {
                // 拷贝出来的字段可读，取消状态也还能用（取消按钮按的就是它）。
                static_cast<void>(snapshot.label);
                static_cast<void>(snapshot.cancelSource.stop_requested());
            }
            taken.fetch_add(1, std::memory_order_relaxed);
        }
    });

    for (int i = 0; i < 200; ++i) {
        ProgressHost host;
        host.setForeground(true);
        host.setLabel(u8"并发");
    }

    stop.store(true, std::memory_order_relaxed);
    observer.join();

    EXPECT_GT(taken.load(), 0);
    EXPECT_EQ(ProgressHost::activeHostCount(), 0u);
}

TEST(ProgressHostTest, ReportsProgressThroughScope)
{
    ProgressHost  host;
    constexpr int n = 10;
    {
        ProgressScope scope(host.range(), "Exporting", n);
        // Half of the steps advance the indicator to the middle of the scale.
        for (int i = 0; i < 5; ++i) {
            scope.next(1);
        }
        EXPECT_NEAR(host.indicator().position(), 0.5, 1e-9);
    }
    // Completing the scope drives the indicator to the end of the scale.
    EXPECT_NEAR(host.indicator().position(), 1.0, 1e-9);
}

TEST(ProgressHostTest, CancelRequestsStop)
{
    ProgressHost  host;
    ProgressScope scope(host.range(), "Cancel", 1);
    EXPECT_FALSE(scope.isCancelled());

    host.cancelSource().request_stop();
    EXPECT_TRUE(scope.isCancelled());
    EXPECT_TRUE(host.indicator().isCancelled());
    EXPECT_TRUE(host.indicator().token().stop_requested());
}

TEST(ProgressHostTest, ScopeHelperReportsProgress)
{
    ProgressHost host;

    // 便捷方法：直接建顶层 scope，避免直接碰 one-shot 的 ProgressRange。
    {
        ProgressScope scope = host.scope(u8"Exporting", 10);
        EXPECT_TRUE(scope.isActive());
        for (int i = 0; i < 5; ++i) {
            scope.next(1);
        }
        EXPECT_NEAR(host.indicator().position(), 0.5, 1e-9);
    }
    // 顶层 scope 销毁后推进到结尾。
    EXPECT_NEAR(host.indicator().position(), 1.0, 1e-9);
}

// The name a scope is given must be the stage a presenter draws: base's scope carries no name, so the helper writes it
// through the host label instead (appfw-progress.md 4.1).
TEST(ProgressHostTest, ScopeHelperNamesTheStageItStarts)
{
    ProgressHost host;
    host.setForeground(true);

    auto scope = host.scope(u8"Exporting", 4);
    EXPECT_EQ(host.label(), u8"Exporting");
    // 同一次调用写两处：host 的 label 给 presenter 画，scope 的 name 是阶段的身份（name() + parent() 可拼面包屑）。
    EXPECT_EQ(scope.name(), std::string("Exporting"));

    const auto snapshot = ProgressHost::currentSnapshot();
    ASSERT_TRUE(snapshot.has_value());
    EXPECT_EQ(snapshot->label, vn::String(u8"Exporting"));
}

// An anonymous scope (the default argument) is a progress handle, not a label command: it must not erase the stage an
// operation already set.
TEST(ProgressHostTest, ScopeWithoutANameLeavesTheStageAlone)
{
    ProgressHost host;
    host.setForeground(true);
    host.setLabel(u8"Reading");

    auto scope = host.scope(vn::String{}, 4);
    EXPECT_EQ(host.label(), u8"Reading");
}

// A stage transition is ONE visible change: a synchronous observer that samples from changed() must never see the new
// stage at the previous stage's position (the label used to be written before the reset).
TEST(ProgressHostTest, ScopePublishesTheNewStageAtTheResetPosition)
{
    ProgressHost host;
    host.setForeground(true);

    std::vector<std::pair<vn::String, double>> observed;
    auto connection = ProgressHost::changed().connect([&observed] {
        const auto snapshot = ProgressHost::currentSnapshot();
        if (snapshot.has_value()) {
            observed.emplace_back(snapshot->label, snapshot->position);
        }
    });

    {
        ProgressScope first = host.scope(u8"first", 2);
        first.next(1);
    }
    observed.clear();

    // Starting the second stage from a finished bar must show it at zero, not at the first stage's end.
    ProgressScope second = host.scope(u8"second", 2);
    ASSERT_FALSE(observed.empty());
    for (const auto& [label, position] : observed) {
        EXPECT_EQ(label, vn::String(u8"second"));
        EXPECT_DOUBLE_EQ(position, 0.0);
    }
    EXPECT_EQ(observed.size(), 1u) << "the reset publishes the transition; the label change is not announced again";
    connection.disconnect();
}

// A stage started from a position nobody was told about still has a visible change to report - its name - so the label
// change itself is published exactly once. Without it a fresh run would carry the previous stage's name until its
// first percent step.
TEST(ProgressHostTest, ScopePublishesALabelChangeTheResetCannotAnnounce)
{
    ProgressHost host;
    host.setForeground(true);

    int  published  = 0;
    auto connection = ProgressHost::changed().connect([&published] { ++published; });

    auto scope = host.scope(u8"first", 4); // nothing was announced yet, so start() has no restart to report
    EXPECT_EQ(published, 1) << "a label change is one announcement even when the reset is invisible";
    connection.disconnect();
}

TEST(ProgressHostTest, RangeIsActiveOnceOnly)
{
    ProgressHost host;

    ProgressRange r = host.range();
    EXPECT_TRUE(r.isActive());

    // A root feeds exactly one top-level scope: the scope consumes the move-only range.
    ProgressScope s1(std::move(r), "a", 10);
    EXPECT_TRUE(s1.isActive());
    EXPECT_FALSE(r.isActive()) << "the consumed range must be empty";

    // Reusing it cannot silently take the root a second time.
    ProgressScope s2(std::move(r), "b", 10);
    EXPECT_FALSE(s2.isActive());

    // Several stages are nested: one top-level scope, sub-ranges allocated with next().
    ProgressScope root = host.scope(u8"whole", 10);
    ProgressRange part = root.next(4);
    ProgressScope stage(std::move(part), "stage", 4);
    EXPECT_TRUE(stage.isActive());
}

TEST(ProgressHostTest, LabelRoundTrip)
{
    ProgressHost host;
    EXPECT_TRUE(host.label().empty());
    host.setLabel(u8"Importing mesh");
    EXPECT_EQ(host.label(), u8"Importing mesh");
}

// The task's identity and its stage are two facts: a task list row needs both, and one field cannot answer both.
TEST(ProgressHostTest, SnapshotCarriesTheTitleTheCreatorChose)
{
    ProgressHost host(std::stop_source{}, u8"Simplifying the model");
    host.setForeground(true);
    host.setLabel(u8"mesh 2/7");

    const auto snapshot = ProgressHost::currentSnapshot();
    ASSERT_TRUE(snapshot.has_value());
    EXPECT_EQ(snapshot->title, vn::String(u8"Simplifying the model"));
    EXPECT_EQ(snapshot->label, vn::String(u8"mesh 2/7"));

    // A host created without a title reports an empty one instead of borrowing the stage label.
    ProgressHost untitled;
    untitled.setForeground(true); // pushed on top
    const auto other = ProgressHost::currentSnapshot();
    ASSERT_TRUE(other.has_value());
    EXPECT_TRUE(other->title.empty());
    EXPECT_NE(other->id, snapshot->id);
}

// activeSnapshots() is the observer's presentation view of the register: value copies in registration order, safe
// across threads, with the foreground stack asked separately (the role is not a snapshot field).
TEST(ProgressHostTest, ActiveSnapshotsListEveryHostAsAValue)
{
    ProgressHost first(std::stop_source{}, u8"first");
    ProgressHost second(std::stop_source{}, u8"second");
    ProgressHost third(std::stop_source{}, u8"third");
    second.setForeground(true);

    const auto snapshots = ProgressHost::activeSnapshots();
    ASSERT_EQ(snapshots.size(), 3u);
    EXPECT_EQ(snapshots[0].title, vn::String(u8"first"));
    EXPECT_EQ(snapshots[1].title, vn::String(u8"second"));
    EXPECT_EQ(snapshots[2].title, vn::String(u8"third"));

    const auto foreground = ProgressHost::foregroundSnapshots();
    ASSERT_EQ(foreground.size(), 1u);
    EXPECT_EQ(foreground.front().id, snapshots[1].id) << "the foreground stack names the same identity";

    // A destroyed host leaves the registry: the copies that were taken keep their values, but nothing points at it.
    {
        ProgressHost fourth(std::stop_source{}, u8"fourth");
    }
    const auto after = ProgressHost::activeSnapshots();
    ASSERT_EQ(after.size(), 3u);
    for (const auto& snapshot : after) {
        EXPECT_NE(snapshot.title, vn::String(u8"fourth"));
    }
}

TEST(ProgressHostTest, NestedHostDoesNotClobberForeground)
{
    ProgressHost outer;
    outer.setForeground(true);
    EXPECT_EQ(ProgressHost::foregroundHost(), &outer);
    {
        // 嵌套/后台宿主不能抢占前台槽位。
        ProgressHost inner;
        EXPECT_EQ(ProgressHost::foregroundHost(), &outer);
        EXPECT_FALSE(inner.isForeground());
        EXPECT_EQ(ProgressHost::activeHostCount(), 2u); // 内部宿主仍注册着（有独立 indicator）
    }
    // 后台宿主销毁不会清掉前台宿主。
    EXPECT_EQ(ProgressHost::foregroundHost(), &outer);
    EXPECT_TRUE(outer.isForeground());
}

TEST(ProgressHostTest, ConcurrentHostsCoexist)
{
    ProgressHost fg(std::stop_source{}, u8"fg");
    fg.setForeground(true);
    ProgressHost bg1(std::stop_source{}, u8"bg1");
    ProgressHost bg2(std::stop_source{}, u8"bg2");

    EXPECT_TRUE(fg.isForeground());
    EXPECT_FALSE(bg1.isForeground());
    EXPECT_FALSE(bg2.isForeground());
    EXPECT_EQ(ProgressHost::foregroundHost(), &fg);
    // 只有 fg 进入前台栈；bg1/bg2 是后台宿主。
    const ProgressHost::View view = ProgressHost::currentView();
    EXPECT_EQ(view.foreground.size(), 1u);
    EXPECT_EQ(view.foreground.front().title, vn::String(u8"fg"));

    // 注册表包含全部活跃宿主（前台栈 + 后台），前台是其中一员。
    ASSERT_EQ(view.active.size(), 3u);
    EXPECT_EQ(view.active[0].title, vn::String(u8"fg"));
    EXPECT_EQ(view.active[1].title, vn::String(u8"bg1"));
    EXPECT_EQ(view.active[2].title, vn::String(u8"bg2"));
    EXPECT_EQ(view.backgroundCount(), 2u);
}

TEST(ProgressHostTest, ForegroundStackPushRestoresOnDestroy)
{
    ProgressHost parent;
    parent.setForeground(true);
    EXPECT_EQ(ProgressHost::foregroundHost(), &parent);

    {
        // 子宿主压栈顶替父宿主。
        ProgressHost child;
        child.setForeground(true);
        EXPECT_EQ(ProgressHost::foregroundHost(), &child);
        EXPECT_TRUE(child.isForeground());
        // 父宿主仍在链内（非后台），只是不再是栈顶。
        EXPECT_TRUE(parent.isForeground());
        EXPECT_EQ(ProgressHost::currentView().foreground.size(), 2u);

        // 后台宿主不进前台栈。
        ProgressHost bg;
        EXPECT_FALSE(bg.isForeground());
        EXPECT_EQ(ProgressHost::currentView().foreground.size(), 2u);
        EXPECT_EQ(ProgressHost::activeHostCount(), 3u);
    }

    // 子宿主析构 → 自动恢复父宿主为栈顶。
    EXPECT_EQ(ProgressHost::foregroundHost(), &parent);
    EXPECT_TRUE(parent.isForeground());

    // 显式降级：从链中移除。
    parent.setForeground(false);
    EXPECT_EQ(ProgressHost::foregroundHost(), nullptr);
    EXPECT_FALSE(parent.isForeground());
}

TEST(ProgressHostTest, PositionIsReadableFromOtherThread)
{
    ProgressHost      host;
    std::atomic<bool> done{ false };

    std::thread worker([&] {
        ProgressScope scope(host.range(), "Worker", 100);
        for (int i = 0; i < 100; ++i) {
            scope.next(1);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        done.store(true);
    });

    double last = 0.0;
    while (!done.load()) {
        last = host.indicator().position();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    worker.join();

    EXPECT_NEAR(host.indicator().position(), 1.0, 1e-9);
    EXPECT_GE(last, 0.0);
}

TEST(ProgressHostTest, ChangedFiresOnRegistrationLabelAndForeground)
{
    int  events  = 0;
    auto handler = ProgressHost::changed().connect([&events] { ++events; });

    ProgressHost host;
    EXPECT_EQ(events, 1); // 注册

    host.setLabel(u8"导入");
    EXPECT_EQ(events, 2);
    host.setLabel(u8"导入");
    EXPECT_EQ(events, 2); // 标签没变：不打扰观察者

    host.setForeground(true);
    EXPECT_EQ(events, 3);
    host.setForeground(true);
    EXPECT_EQ(events, 3); // 已经在前台栈里：不重复通知

    host.setForeground(false);
    EXPECT_EQ(events, 4);
}

TEST(ProgressHostTest, ChangedFiresWhenTheLastHostIsGone)
{
    int  events  = 0;
    auto handler = ProgressHost::changed().connect([&events] { ++events; });

    {
        ProgressHost host;
        host.setForeground(true);
        EXPECT_EQ(events, 2);
    }

    // 宿主析构要发通知，否则呈现者永远停在"还在跑"。
    EXPECT_EQ(events, 3);
    EXPECT_EQ(ProgressHost::foregroundHost(), nullptr);
}

TEST(ProgressHostTest, ChangedIsCoalescedToPercentSteps)
{
    ProgressHost host;

    int  events  = 0;
    auto handler = ProgressHost::changed().connect([&events] { ++events; });

    constexpr int kItems = 10'000;
    {
        ProgressScope scope = host.scope(u8"coalesce", kItems);
        for (int i = 0; i < kItems; ++i) {
            scope.next(1);
        }
    }

    // 一万个条目只该通知约 100 次（每个百分点一次），不是一万次。
    EXPECT_GE(events, 100);
    EXPECT_LE(events, 103);
}

TEST(ProgressHostTest, ChangedIsSilentAfterTheHandleIsGone)
{
    int events = 0;
    {
        auto handler = ProgressHost::changed().connect([&events] { ++events; });
        {
            ProgressHost host;
            EXPECT_EQ(events, 1); // 注册
        }
        EXPECT_EQ(events, 2); // 注销，句柄还在
    }

    // 句柄析构即取消订阅：之后的变更不再打扰它。
    ProgressHost other;
    EXPECT_EQ(events, 2);
}

// 任何一份共享取消状态上的 request_stop()（状态栏的取消按钮拿的是快照里的副本）都是一次可观察的状态变化：
// 呈现者收到通知后显示 "Cancelling…"，不需要轮询，也不靠第二个标志位。
TEST(ProgressHostTest, CancelRequestFiresChangedAndIsVisibleInTheSnapshot)
{
    ProgressHost host(std::stop_source{}, u8"Opening");
    host.setForeground(true);

    int  events  = 0;
    auto handler = ProgressHost::changed().connect([&events] { ++events; });

    const auto snapshot = ProgressHost::currentSnapshot();
    ASSERT_TRUE(snapshot.has_value());
    EXPECT_FALSE(snapshot->cancelSource.stop_requested());
    std::stop_source shared = snapshot->cancelSource;
    shared.request_stop();

    EXPECT_EQ(events, 1) << "a stop request is published like every other host state change";
    const auto after = ProgressHost::currentSnapshot();
    ASSERT_TRUE(after.has_value());
    EXPECT_TRUE(after->cancelSource.stop_requested());
}

// A host waiting for the user stays on its slot (the gate still sees it), but the presentation reads omit it and the
// chain it blocks - and it is not counted as background - so no presenter needs a filter. It returns when the wait ends.
TEST(ProgressHostTest, WaitingHostIsOmittedFromPresentationReadsOnly)
{
    ProgressHost host;
    host.setForeground(true);
    ProgressHost background(std::stop_source{}, u8"Background");

    const vn::appfw::OperationProgress progress(&host);
    int                                events  = 0;
    auto                               handler = ProgressHost::changed().connect([&events] { ++events; });

    {
        const auto waiting = progress.waiting();
        EXPECT_FALSE(ProgressHost::currentSnapshot().has_value()) << "waiting is not presented as running work";
        EXPECT_TRUE(ProgressHost::foregroundSnapshots().empty());
        const ProgressHost::View view = ProgressHost::currentView();
        EXPECT_TRUE(view.foreground.empty());
        ASSERT_EQ(view.active.size(), 1u) << "only the background host is presented";
        EXPECT_EQ(view.active.front().title, vn::String(u8"Background"));
        EXPECT_EQ(view.backgroundCount(), 1u) << "a parked chain is hidden, not counted as background";
        EXPECT_TRUE(ProgressHost::hasForegroundHost()) << "waiting keeps its slot; only presentation skips it";
        EXPECT_EQ(ProgressHost::activeHostCount(), 2u) << "waiting still holds the registration";
        EXPECT_EQ(events, 1);
    }

    const auto after = ProgressHost::currentSnapshot();
    ASSERT_TRUE(after.has_value());
    EXPECT_EQ(ProgressHost::foregroundSnapshots().size(), 1u);
    EXPECT_EQ(ProgressHost::activeSnapshots().size(), 2u);
    EXPECT_EQ(events, 2);
}

} // namespace
