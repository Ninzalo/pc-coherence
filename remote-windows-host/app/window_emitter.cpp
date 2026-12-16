
#include "app/window_emitter.hpp"

namespace remotewindows::app {

namespace {

// Map the record's visibility/shape to the wire WindowState. The wire
// rejects UNSPECIFIED, so every record maps to a concrete state.
protocol::WindowState stateFor(const core::WindowRecord& r) {
  if (!r.visible) return protocol::WindowState::HIDDEN;
  if (r.minimized) return protocol::WindowState::MINIMIZED;
  if (r.maximized) return protocol::WindowState::MAXIMIZED;
  return protocol::WindowState::NORMAL;
}

}  // namespace

WindowSignalEmitter::WindowSignalEmitter(WindowPushSink* sink)
    : sink_(sink) {}

bool WindowSignalEmitter::buildAnnounce(const core::WindowRecord& record,
                                        protocol::Envelope& out) {
  // The wire WindowAnnounce requires (protocol v0.1.0 validation): a
  // non-empty application_session_id (1..64), non-zero dimensions,
  // dpi in 25..400, and a title within the 512-char bound. An
  // uncorrelated record has no session id — it is never announced.
  if (record.app_session_id.empty()) return false;
  if (record.width_px == 0 || record.height_px == 0) return false;
  if (record.dpi_scale_percent < 25 || record.dpi_scale_percent > 400)
    return false;
  if (record.title.size() > 512) return false;

  protocol::WindowAnnounce wa;
  wa.window_id = record.window_id;
  wa.application_session_id = record.app_session_id;
  // RESOLVED remote identities (the registry maintains these; never
  // the native HWNDs).
  wa.parent_window_id = record.parent_window_id;
  wa.owner_window_id = record.owner_window_id;
  // The wire has no auxiliary value: Auxiliary maps to dialog (the
  // documented toProtocolRole mapping). Unknown -> wire "unknown",
  // which is a valid (non-unspecified) role.
  wa.role = core::toProtocolRole(record.role);
  // Both WindowModal and AppModal serialize as modal=true (the finer
  // state is host-internal for the capture layer).
  wa.modal = record.modality != core::WindowModality::None;
  wa.visible = record.visible;
  wa.z_order = record.z_order_rank;
  wa.title = record.title;
  // Window-rect geometry (the WGC capture surface — the streamed-geometry
  // decision, core/stream_geometry.hpp) in physical pixels (true
  // post-DPI-fix: Per-Monitor v2 declared via app/resources/rwh-host.manifest).
  wa.x = record.x;
  wa.y = record.y;
  wa.width_px = record.width_px;
  wa.height_px = record.height_px;
  wa.dpi_scale_percent = record.dpi_scale_percent;
  wa.state = stateFor(record);

  out.kind = "window_announce";
  out.payload = wa;
  return true;
}

bool WindowSignalEmitter::buildRemove(const std::string& window_id,
                                      const std::string& reason,
                                      protocol::Envelope& out) {
  protocol::WindowRemovalReason r{};
  if (!protocol::windowRemovalReasonFromName(reason, r)) return false;
  protocol::WindowRemove wr;
  wr.window_id = window_id;
  wr.reason = r;
  out.kind = "window_remove";
  out.payload = wr;
  return true;
}

bool WindowSignalEmitter::onNotification(const core::RegistryNotification& n) {
  if (!sink_) return false;

  if (n.kind == core::RegistryNotificationKind::Remove) {
    bool was_announced = false;
    {
      std::lock_guard<std::mutex> lk(mu_);
      was_announced = announced_.count(n.window_id) != 0;
    }
    // A client cannot remove a window it never saw: uncorrelated
    // windows were never announced, so their Remove is a no-op.
    if (!was_announced) return false;
    {
      std::lock_guard<std::mutex> lk(mu_);
      announced_.erase(n.window_id);
    }
    protocol::Envelope e;
    if (!buildRemove(n.window_id, n.remove_reason, e)) return false;
    sink_->broadcastToPaired(e);
    return false;  // a Remove is never a first announce
  }

  // Announce / Update / Reannounce: a (re-)sent window_announce — the
  // documented workaround for the wire WindowUpdate gap (parent/owner/
  // session/role are only expressible in window_announce; the client
  // upserts idempotently on window_id).
  protocol::Envelope e;
  if (!buildAnnounce(n.record, e)) return false;
  bool first_announce = false;
  {
    std::lock_guard<std::mutex> lk(mu_);
    first_announce = announced_.insert(n.window_id).second;
  }
  sink_->broadcastToPaired(e);
  return first_announce;
}

}  // namespace remotewindows::app
