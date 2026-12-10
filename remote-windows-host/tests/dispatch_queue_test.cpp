// HI-BOX-CLOSE-FREEZE-PHASE3: portable unit tests for the dispatch
// hand-off queue (core/dispatch_queue.hpp) — the bounded queue that
// decouples the window-source hook thread from the sink pipeline.
//
// The live wedge (2026-12-10, image 8302383): the window-source hook
// thread ran the ENTIRE sink pipeline synchronously (registry apply +
// syncLaunchSessions + drainTerminatedStreams + emitter broadcast +
// capture manager). One wedgeable step on that thread dead-stopped
// BOTH the event path and the scan path (zero window events after the
// first destroy; a second launch stayed unannounced). Phase-3 makes
// scanner liveness a DISPATCH-LAYER invariant: the hook thread only
// enqueues (bounded, non-blocking); a dedicated dispatch worker runs
// the pipeline. Window notifications are level-triggered state, so:
//   - events keep FIFO order (a destroy must never be reordered after
//     the create it removes),
//   - scans COALESCE (the newest full snapshot supersedes any pending
//     scan — the reconciliation scan is the convergence backstop),
//   - overflow drops the OLDEST item and COUNTS it (the sink logs the
//     counter; the next reconcile converges the dropped state).
// Pure portable logic — runs on any host (house pattern cf.
// cadence_redraw_test.cpp); the Win32 hook thread and the app-layer
// worker wiring are compile-gated on the Windows runner.
#include <gtest/gtest.h>

#include <atomic>
#include <thread>

#include "core/dispatch_queue.hpp"

namespace remotewindows::core {
namespace {

WindowEvent MakeEvent(WinEventKind kind, const std::string& hwnd) {
  WindowEvent ev;
  ev.kind = kind;
  ev.info.hwnd = hwnd;
  return ev;
}

DispatchItem MakeEventItem(WinEventKind kind, const std::string& hwnd) {
  DispatchItem item;
  item.kind = DispatchItem::kEvent;
  item.event = MakeEvent(kind, hwnd);
  return item;
}

DispatchItem MakeScanItem(uint64_t seq, const std::string& hwnd) {
  DispatchItem item;
  item.kind = DispatchItem::kScan;
  item.scan_started_at = seq;
  NativeWindowInfo info;
  info.hwnd = hwnd;
  item.scan.push_back(info);
  return item;
}

// Events keep FIFO order (destroy-after-create must survive the queue).
TEST(DispatchQueue, FifoEventOrder) {
  DispatchQueue q(8);
  EXPECT_TRUE(q.push(MakeEventItem(WinEventKind::Create, "w1")));
  EXPECT_TRUE(q.push(MakeEventItem(WinEventKind::Show, "w2")));
  EXPECT_TRUE(q.push(MakeEventItem(WinEventKind::Destroy, "w3")));
  EXPECT_EQ(q.size(), 3u);
  EXPECT_EQ(q.dropped_total(), 0u);

  DispatchItem out;
  ASSERT_TRUE(q.pop(out));
  EXPECT_EQ(out.event.kind, WinEventKind::Create);
  ASSERT_TRUE(q.pop(out));
  EXPECT_EQ(out.event.kind, WinEventKind::Show);
  ASSERT_TRUE(q.pop(out));
  EXPECT_EQ(out.event.kind, WinEventKind::Destroy);
  EXPECT_EQ(q.size(), 0u);  // drained (pop() blocks when empty — worker
                            // semantics; the empty state is size()==0)
}

// Bounded: overflow drops the OLDEST event and counts it. The remaining
// events keep their relative order.
TEST(DispatchQueue, OverflowDropsOldestAndCounts) {
  DispatchQueue q(2);
  EXPECT_TRUE(q.push(MakeEventItem(WinEventKind::Create, "w1")));
  EXPECT_TRUE(q.push(MakeEventItem(WinEventKind::Show, "w2")));
  EXPECT_TRUE(q.push(MakeEventItem(WinEventKind::Destroy, "w3")));  // drops w1
  EXPECT_TRUE(q.push(MakeEventItem(WinEventKind::Hide, "w4")));     // drops w2
  EXPECT_EQ(q.dropped_total(), 2u);
  EXPECT_EQ(q.size(), 2u);

  DispatchItem out;
  ASSERT_TRUE(q.pop(out));
  EXPECT_EQ(out.event.info.hwnd, "w3");  // oldest SURVIVOR
  ASSERT_TRUE(q.pop(out));
  EXPECT_EQ(out.event.info.hwnd, "w4");
}

// Scans coalesce: a pending scan is REPLACED by the newer snapshot
// (level-triggered: the newest full state supersedes; the next
// reconcile is the convergence backstop). No drop is counted for the
// superseded scan — coalescing is the designed behavior, not overflow.
TEST(DispatchQueue, ScanCoalescingKeepsNewest) {
  DispatchQueue q(8);
  EXPECT_TRUE(q.push(MakeScanItem(10, "old")));
  EXPECT_TRUE(q.push(MakeScanItem(11, "new")));
  EXPECT_EQ(q.size(), 1u);
  EXPECT_EQ(q.dropped_total(), 0u);

  DispatchItem out;
  ASSERT_TRUE(q.pop(out));
  EXPECT_EQ(out.kind, DispatchItem::kScan);
  EXPECT_EQ(out.scan_started_at, 11u);
  ASSERT_EQ(out.scan.size(), 1u);
  EXPECT_EQ(out.scan[0].hwnd, "new");
}

// Coalescing must not reorder events around the pending scan: an event
// queued BEFORE the scans is still processed first; the coalesced scan
// (newest) follows.
TEST(DispatchQueue, ScanCoalesceKeepsEventOrder) {
  DispatchQueue q(8);
  EXPECT_TRUE(q.push(MakeEventItem(WinEventKind::Create, "e1")));
  EXPECT_TRUE(q.push(MakeScanItem(10, "s1")));
  EXPECT_TRUE(q.push(MakeScanItem(11, "s2")));  // replaces s1 in place
  EXPECT_EQ(q.size(), 2u);

  DispatchItem out;
  ASSERT_TRUE(q.pop(out));
  EXPECT_EQ(out.kind, DispatchItem::kEvent);
  EXPECT_EQ(out.event.info.hwnd, "e1");
  ASSERT_TRUE(q.pop(out));
  EXPECT_EQ(out.kind, DispatchItem::kScan);
  EXPECT_EQ(out.scan_started_at, 11u);
  EXPECT_EQ(out.scan[0].hwnd, "s2");
}

// A scan pushed while the queue is FULL coalesces with the pending
// scan instead of dropping the oldest event (the queue stays under
// capacity — scans are full snapshots, never need a second slot).
TEST(DispatchQueue, ScanCoalesceUnderFullQueue) {
  DispatchQueue q(2);
  EXPECT_TRUE(q.push(MakeEventItem(WinEventKind::Create, "e1")));
  EXPECT_TRUE(q.push(MakeScanItem(10, "s1")));   // queue now full
  EXPECT_TRUE(q.push(MakeScanItem(11, "s2")));   // coalesces -> still 2
  EXPECT_EQ(q.size(), 2u);
  EXPECT_EQ(q.dropped_total(), 0u);

  DispatchItem out;
  ASSERT_TRUE(q.pop(out));
  EXPECT_EQ(out.kind, DispatchItem::kEvent);
  ASSERT_TRUE(q.pop(out));
  EXPECT_EQ(out.kind, DispatchItem::kScan);
  EXPECT_EQ(out.scan_started_at, 11u);
}

// stop() wakes a blocked popper and makes every later pop return false
// (bounded shutdown: pending items are discarded with the queue — the
// producer is already stopped by the time the sink stops the worker).
TEST(DispatchQueue, StopWakesBlockedPopper) {
  DispatchQueue q(8);
  std::atomic<bool> popped{false};
  std::thread consumer([&] {
    DispatchItem out;
    popped.store(q.pop(out));
  });
  // Give the consumer time to block on the empty queue.
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  q.stop();
  consumer.join();
  EXPECT_FALSE(popped.load());

  // After stop: even a queued item is not delivered (bounded shutdown).
  EXPECT_TRUE(q.push(MakeEventItem(WinEventKind::Create, "w1")));
  DispatchItem out;
  EXPECT_FALSE(q.pop(out));
}

// push() after stop() stays safe (the queue is still a valid, locked
// container — the producer may outlive the worker by microseconds
// during teardown ordering).
TEST(DispatchQueue, PushAfterStopIsSafe) {
  DispatchQueue q(8);
  q.stop();
  EXPECT_TRUE(q.push(MakeEventItem(WinEventKind::Create, "w1")));
  DispatchItem out;
  EXPECT_FALSE(q.pop(out));
}

// HI-BOX-SCANNER-WEDGE-PHASE4: pop_for TIMES OUT on an empty queue
// (returns false, stopped() stays false) — the dispatch worker's
// scanner-staleness watchdog polls with this so it can notice a silent
// hook thread instead of blocking forever in pop().
TEST(DispatchQueue, PopForTimesOutWhenEmpty) {
  DispatchQueue q(8);
  DispatchItem out;
  const auto t0 = std::chrono::steady_clock::now();
  EXPECT_FALSE(q.pop_for(out, std::chrono::milliseconds(80)));
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - t0)
                           .count();
  EXPECT_GE(elapsed, 60);   // actually waited (bounded by the timeout)
  EXPECT_LE(elapsed, 2000);  // ...and did not overrun wildly
  EXPECT_FALSE(q.stopped());  // a timeout is NOT a stop
}

// pop_for returns an available item immediately (no timeout wait) —
// the normal flowing path is unchanged.
TEST(DispatchQueue, PopForReturnsAvailableItemImmediately) {
  DispatchQueue q(8);
  EXPECT_TRUE(q.push(MakeScanItem(7, "w1")));
  DispatchItem out;
  const auto t0 = std::chrono::steady_clock::now();
  EXPECT_TRUE(q.pop_for(out, std::chrono::milliseconds(2000)));
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - t0)
                           .count();
  EXPECT_EQ(out.kind, DispatchItem::kScan);
  EXPECT_EQ(out.scan_started_at, 7u);
  EXPECT_LT(elapsed, 500);  // returned at once, not after the timeout
}

// stop() wakes a BLOCKED pop_for promptly and stopped() reports the
// shutdown (the worker distinguishes a clean stop from an idle timeout).
TEST(DispatchQueue, PopForStopWakesBlockedPopper) {
  DispatchQueue q(8);
  std::atomic<bool> popped{true};
  std::atomic<bool> was_stopped{false};
  std::thread consumer([&] {
    DispatchItem out;
    // Long timeout: only stop() (or an item) can end this wait.
    popped.store(q.pop_for(out, std::chrono::milliseconds(30000)));
    was_stopped.store(q.stopped());
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  const auto t0 = std::chrono::steady_clock::now();
  q.stop();
  consumer.join();
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - t0)
                           .count();
  EXPECT_FALSE(popped.load());   // no item was delivered
  EXPECT_TRUE(was_stopped.load());
  EXPECT_LT(elapsed, 5000);      // stop() woke it promptly (<< 30 s timeout)
}

}  // namespace
}  // namespace remotewindows::core