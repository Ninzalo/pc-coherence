// HI-BOX-CLOSE-FREEZE-PHASE3 (H-FOUND): the dispatch hand-off queue.
//
// The live wedge (2026-12-10, image 8302383, host PID 7208): the
// window-source hook thread ran the ENTIRE sink pipeline synchronously
// (registry apply -> syncLaunchSessions -> drainTerminatedStreams ->
// emitter broadcast -> capture manager). One wedgeable step on that
// thread dead-stopped BOTH the event path and the scan path at once —
// zero window events of any kind after the first window destroy, and a
// second app launch stayed unannounced for 4+ minutes while the media
// and signaling threads stayed healthy. Phase-3 makes scanner liveness
// a DISPATCH-LAYER invariant: the hook thread ONLY enqueues (bounded,
// non-blocking); a dedicated dispatch worker runs the pipeline.
//
// Correctness argument (why dropping is safe): window notifications
// are LEVEL-TRIGGERED state. The reconciliation scan (every ~2 s) is
// the convergence backstop — it re-derives the full window state from
// the desktop, so any dropped or coalesced notification is corrected
// by the next scan:
//   - events keep FIFO order (a Destroy must never be reordered after
//     the Create it removes — the registry state machine depends on
//     it),
//   - scans COALESCE: a pending scan is replaced by the newer full
//     snapshot (the newest state supersedes; a scan is a snapshot, not
//     a delta),
//   - overflow drops the OLDEST item and COUNTS it (the sink logs the
//     counter as capture.dispatch_overflow — a growing counter localizes
//     a wedged/slow dispatch worker in host.log).
//
// Thread model: push() is called on the window-source hook thread
// (non-blocking — it NEVER waits); pop()/stop() on the dispatch worker
// thread. The mutex is held only for the container operation (no
// outward calls under it), so push() cannot block on anything that can
// wedge. Portable (pure C++17): the Win32 hook thread and the app-layer
// worker wiring are compile-gated on the Windows runner.
#ifndef REMOVEWINDOWS_HOST_CORE_DISPATCH_QUEUE_HPP
#define REMOVEWINDOWS_HOST_CORE_DISPATCH_QUEUE_HPP

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <vector>

#include "core/window_registry.hpp"

namespace remotewindows::core {

// One queued dispatch unit: either a window event to apply through the
// registry, or a reconciliation snapshot to reconcile. The scan carries
// its own dedup baseline (the registry event sequence snapshotted when
// the hook thread started the enumeration — see WindowSourceSink::
// onScanStarted), so the worker does not need to read the registry on
// the hook thread's behalf.
struct DispatchItem {
  enum Kind { kEvent, kScan };
  Kind kind = kEvent;
  WindowEvent event;                      // kEvent
  std::vector<NativeWindowInfo> scan;     // kScan
  EventSequence scan_started_at = 0;      // kScan
};

// Bounded FIFO with scan coalescing. See the file header for the
// level-triggered convergence argument that makes drop/coalesce safe.
class DispatchQueue {
 public:
  static constexpr size_t kDefaultCapacity = 256;

  explicit DispatchQueue(size_t capacity = kDefaultCapacity)
      : capacity_(capacity == 0 ? 1 : capacity) {}

  // Non-blocking. Returns false ONLY when the item was not enqueued and
  // not counted as a drop — with the current policy push() always
  // succeeds (full queue => drop-oldest first, then enqueue; a pending
  // scan is coalesced instead). Kept as bool for a clean call site.
  bool push(DispatchItem item) {
    std::lock_guard<std::mutex> lk(mu_);
    if (item.kind == DispatchItem::kScan) {
      // Coalesce: replace the newest pending scan in place (its slot
      // keeps the queue's event/scan relative order). A scan is a full
      // snapshot — the newest supersedes; no drop is counted (this is
      // the designed behavior, not overflow).
      for (auto it = items_.rbegin(); it != items_.rend(); ++it) {
        if (it->kind == DispatchItem::kScan) {
          it->scan = std::move(item.scan);
          it->scan_started_at = item.scan_started_at;
          return true;
        }
      }
    }
    if (items_.size() >= capacity_) {
      // Overflow: drop the OLDEST item (events keep the relative order
      // of the survivors; the next reconcile scan converges whatever
      // was dropped) and count it.
      items_.pop_front();
      ++dropped_total_;
    }
    items_.push_back(std::move(item));
    cv_.notify_all();  // wake the blocked worker (pop waits on cv_)
    return true;
  }

  // Blocks until an item is available or stop() is called. Returns
  // false when stopped (pending items are discarded with the queue —
  // bounded shutdown; the producer is already stopped by the time the
  // sink stops the worker). Returns false on an empty queue ONLY when
  // stopped — a blocked popper is woken by push().
  bool pop(DispatchItem& out) {
    std::unique_lock<std::mutex> lk(mu_);
    cv_.wait(lk, [this] { return stopped_ || !items_.empty(); });
    if (stopped_ || items_.empty()) return false;
    out = std::move(items_.front());
    items_.pop_front();
    return true;
  }

  // HI-BOX-SCANNER-WEDGE-PHASE4 (H-FOUND): TIMED pop for the dispatch
  // worker's scanner-staleness watchdog. Waits up to `timeout` for an
  // item; returns true iff an item was popped. Returns false on TIMEOUT
  // (queue still empty, not stopped) OR on stop — call stopped() to tell
  // the two apart. This lets the worker wake periodically while idle and
  // notice the window-source hook thread (the ONLY producer of scans) has
  // gone silent, instead of blocking forever in pop() with no way to see
  // it. stop() still wakes a blocked pop_for promptly (cv_.notify_all).
  bool pop_for(DispatchItem& out, std::chrono::milliseconds timeout) {
    std::unique_lock<std::mutex> lk(mu_);
    if (!cv_.wait_for(lk, timeout,
                      [this] { return stopped_ || !items_.empty(); })) {
      return false;  // timed out — queue still empty, not stopped
    }
    if (stopped_ || items_.empty()) return false;  // stop(): bounded shutdown
    out = std::move(items_.front());
    items_.pop_front();
    return true;
  }

  // True once stop() has been called (the worker uses this to tell a
  // clean shutdown from an idle pop_for timeout).
  bool stopped() const {
    std::lock_guard<std::mutex> lk(mu_);
    return stopped_;
  }

  // Wake the worker and reject later pops. Idempotent.
  void stop() {
    {
      std::lock_guard<std::mutex> lk(mu_);
      stopped_ = true;
    }
    cv_.notify_all();
  }

  size_t size() const {
    std::lock_guard<std::mutex> lk(mu_);
    return items_.size();
  }

  // Total items dropped by overflow (the sink logs this as
  // capture.dispatch_overflow — a growing counter localizes a wedged
  // or slow dispatch worker).
  uint64_t dropped_total() const {
    std::lock_guard<std::mutex> lk(mu_);
    return dropped_total_;
  }

 private:
  mutable std::mutex mu_;
  std::condition_variable cv_;
  std::deque<DispatchItem> items_;
  const size_t capacity_;
  uint64_t dropped_total_ = 0;
  bool stopped_ = false;
};

}  // namespace remotewindows::core

#endif  // REMOVEWINDOWS_HOST_CORE_DISPATCH_QUEUE_HPP