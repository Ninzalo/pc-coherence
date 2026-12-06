#ifndef RWH_APP_WINDOW_EMITTER_HPP
#define RWH_APP_WINDOW_EMITTER_HPP
// RW-H-017 (H-WINDOWS, Stage 3A MVP blocker): host -> client window
// lifecycle EMISSION. The host already tracks windows
// (core/WindowRegistry), resolves relationships, and auto-shares
// captures — but before this change no production code sent
// WindowAnnounce / WindowUpdate / WindowRemove envelopes and the
// signaling path was reply-only, so a paired client could never see a
// window. This component closes the gap:
//
//   WindowRegistry notification (Announce / Update / Reannounce / Remove)
//     -> WindowSignalEmitter (envelope construction; the documented
//        re-announce workaround for every update)
//     -> WindowPushSink (broadcast to PAIRED signaling connections only;
//        SignalingSessionHandler implements the sink — it owns the
//        per-connection pairing state)
//
// PORTABLE: no Win32. The production wiring lives in app/AppController.cpp
// (ProductionWindowSink forwards every registry notification here, next
// to the capture manager); the tests drive the registry with scripted
// window events (the same seam the Win32 adapter drives in production).
//
// Documented workaround (core/window_registry.hpp,
// RegistryNotificationKind::Reannounce + emitReannounce): the wire
// WindowUpdate type has NO parent/owner/session/role fields (schema
// v0.1.0), so EVERY Update / Reannounce is emitted as a re-sent
// window_announce — an idempotent upsert on window_id from the client's
// perspective. The wire window_update kind therefore stays unused by
// the host (CONTRACT gap recorded in docs/STATUS.md).

#include <mutex>
#include <string>
#include <unordered_set>

#include "core/protocol_types.hpp"
#include "core/window_registry.hpp"

namespace remotewindows::app {

// The minimal push channel the emitter needs: send one envelope to
// every PAIRED signaling connection (PROTOCOL §6: unpaired clients
// receive no window state). Implemented by SignalingSessionHandler.
//
// Thread safety: a correct implementation MUST be callable from any
// thread (the registry-notification thread) while per-connection worker
// threads concurrently send replies on the same sockets.
class WindowPushSink {
 public:
  virtual ~WindowPushSink() = default;
  // Sends `envelope` to every paired connection. Returns the number of
  // connections actually reached. A connection that is closing may
  // fail to receive; that is not an error for the caller (its worker
  // deregisters the session).
  virtual size_t broadcastToPaired(const protocol::Envelope& envelope) = 0;
};

// Builds window_announce / window_remove envelopes from registry
// notifications and pushes them to the sink.
class WindowSignalEmitter {
 public:
  explicit WindowSignalEmitter(WindowPushSink* sink);

  // Builds a window_announce envelope from `record` (window_id,
  // application_session_id, RESOLVED parent/owner remote window_ids,
  // role via toProtocolRole, modal = WindowModal OR AppModal, visible,
  // z_order, title, DPI-aware physical-pixel geometry, state).
  // Returns false when the record cannot be expressed on the wire —
  // the wire WindowAnnounce REQUIRES a non-empty application_session_id
  // (an uncorrelated window has none and is never announced),
  // non-zero dimensions, a wire-range DPI (25..400), and a title within
  // the 512-char bound (protocol v0.1.0 validation).
  static bool buildAnnounce(const core::WindowRecord& record,
                            protocol::Envelope& out);

  // Builds a window_remove envelope (window_id + reason). `reason` is
  // the registry's protocol WindowRemovalReason name ("closed" /
  // "unavailable"); returns false for an unknown name.
  static bool buildRemove(const std::string& window_id,
                          const std::string& reason,
                          protocol::Envelope& out);

  // Handles one registry notification:
  //   Announce / Update / Reannounce -> window_announce (upsert). The
  //   Update kind rides the documented re-announce workaround; the
  //   Reannounce kind (session/role/relationship change) is the
  //   documented case. Both are idempotent on the client (window_id).
  //   Remove -> window_remove, but ONLY for a window this emitter
  //   previously announced — a client cannot remove a window it never
  //   saw (uncorrelated windows were never announced).
  // Returns true ONLY when this call broadcast the FIRST
  // window_announce for that window (the app layer's window.announced
  // INFO telemetry seam — HI-BOX-NO-VIDEO-FIX Fix 4: "never tracked"
  // vs "tracked-but-uncorrelated" vs "announced" were otherwise
  // indistinguishable in host.log). Re-announces, rejected builds
  // (gating, Remove) return false.
  bool onNotification(const core::RegistryNotification& n);

 private:
  WindowPushSink* sink_;
  mutable std::mutex mu_;
  // Durable remote ids the emitter has actually announced to clients.
  std::unordered_set<std::string> announced_;
};

}  // namespace remotewindows::app

#endif  // RWH_APP_WINDOW_EMITTER_HPP
