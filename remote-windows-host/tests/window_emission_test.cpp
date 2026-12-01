
// RW-H-017 (H-WINDOWS, Stage 3A MVP blocker): host->client window
// lifecycle EMISSION tests. The host tracks windows (core/WindowRegistry)
// but before this task no production code sent WindowAnnounce /
// WindowUpdate / WindowRemove envelopes — the signaling path was
// reply-only, so a paired client could never see a window. These tests
// verify the full push path on the existing in-process harness (real
// SignalingServer + SignalingClient loopback, NO live WGC — the
// registry is driven with scripted window events, the same seam the
// Win32 adapter drives in production):
//
//   (a) a PAIRED client RECEIVES window_announce when a window is
//       announced, with the correct record fields (window_id,
//       app_session_id, parent/owner remote ids, role, modal, visible,
//       z_order, title, DPI-aware geometry, state);
//   (b) an update / reannounce RE-SENDS window_announce (the documented
//       idempotent-upsert workaround — the wire WindowUpdate has no
//       parent/owner/session/role fields);
//   (c) window_remove is sent on destroy (only for windows that were
//       actually announced);
//   (d) an UNPAIRED client receives NO emission.

#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "app/SessionAuth.hpp"
#include "app/window_emitter.hpp"
#include "core/window_registry.hpp"
#include "network/signaling_client.hpp"
#include "network/signaling_server.hpp"

using namespace remotewindows;
namespace proto = remotewindows::protocol;
namespace netns = remotewindows::net;

namespace {

// A full first-sight observation (what a Win32 CREATE event carries).
core::NativeWindowInfo makeInfo(const std::string& hwnd, uint32_t pid) {
  core::NativeWindowInfo i;
  i.hwnd = hwnd;
  i.pid = pid;
  i.tid = pid * 10;
  i.has_title = true;
  i.title = "T";
  i.has_class = true;
  i.window_class = "App";
  i.has_geometry = true;
  i.x = 10;
  i.y = 20;
  i.width_px = 100;
  i.height_px = 50;
  i.dpi_scale_percent = 100;
  i.has_visibility = true;
  i.visible = true;
  i.has_state = true;
  i.enabled = true;
  i.minimized = false;
  i.maximized = false;
  i.has_z_order = true;
  i.z_order_rank = 0;
  i.has_relationships = true;  // all edges nullopt unless set
  return i;
}

core::WindowEvent ev(core::WinEventKind k, core::NativeWindowInfo i) {
  return {k, std::move(i)};
}

core::WindowEvent nameChange(const std::string& hwnd, const std::string& t) {
  core::NativeWindowInfo i;
  i.hwnd = hwnd;
  i.has_title = true;
  i.title = t;
  return {core::WinEventKind::NameChange, i};
}

core::WindowEvent setVisible(const std::string& hwnd, bool visible) {
  core::NativeWindowInfo i;
  i.hwnd = hwnd;
  i.has_visibility = true;
  i.visible = visible;
  return {core::WinEventKind::Show, i};
}

core::WindowEvent setMinimized(const std::string& hwnd, bool minimized) {
  core::NativeWindowInfo i;
  i.hwnd = hwnd;
  i.has_state = true;
  i.enabled = true;
  i.minimized = minimized;
  i.maximized = false;
  return {minimized ? core::WinEventKind::Minimize
                    : core::WinEventKind::Restore,
          i};
}

bool isUuidFormat(const std::string& s) {
  if (s.size() != 36) return false;
  const auto hex = [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
  };
  for (int p = 0; p < 36; ++p) {
    if (p == 8 || p == 13 || p == 18 || p == 23) {
      if (s[p] != '-') return false;
    } else if (!hex(s[p])) {
      return false;
    }
  }
  return s[14] == '4' &&
         (s[19] == '8' || s[19] == '9' || s[19] == 'a' || s[19] == 'b');
}

// Full emission harness: real registry + emitter + session handler +
// real loopback signaling channel (no live WGC — scripted events).
struct EmissionFixture {
  std::string err;
  core::WindowRegistry registry;
  app::SignalingSessionHandler handler;  // logger: nullptr
  netns::SignalingServer server;
  app::WindowSignalEmitter emitter;

  EmissionFixture()
      : handler("HOST-017"), server(&handler), emitter(&handler) {
    const bool ok = server.start("127.0.0.1", 0, err);
    if (!ok) {
      std::fprintf(stderr, "EmissionFixture: server start failed: %s\n",
                   err.c_str());
      std::abort();
    }
    handler.setSignalingServer(&server);
  }

  uint16_t port() { return server.port(err); }

  // Apply one scripted event to the registry and feed every resulting
  // notification to the emitter (mirrors ProductionWindowSink).
  void drive(core::WindowEvent event) {
    for (const core::RegistryNotification& n : registry.applyEvent(event))
      emitter.onNotification(n);
  }
};

// HELLO -> host HELLO + challenge -> code + nonce -> PAIRING_RESULT
// accepted (same in-process pairing pattern as the selftest).
bool pairClient(netns::SignalingClient& client,
                app::SignalingSessionHandler& handler,
                std::string& err) {
  proto::Envelope hello;
  hello.kind = "hello";
  proto::Hello h;
  h.product_name = "macos-client";
  h.app_version = "0.1.0";
  hello.payload = h;
  if (!client.sendEnvelope(hello, err)) return false;

  std::string code;
  auto r1 = client.readEnvelope(5000, err, code);
  if (!r1 || r1->kind != "hello") return false;
  auto r2 = client.readEnvelope(5000, err, code);
  if (!r2 || r2->kind != "pairing_challenge") return false;
  const auto* pc = std::get_if<proto::PairingChallenge>(&r2->payload);
  if (!pc || !pc->challenge_nonce.has_value()) return false;

  proto::Envelope attempt;
  attempt.kind = "pairing_challenge";
  proto::PairingChallenge ap;
  ap.one_time_code = handler.currentPairingCode();
  ap.challenge_nonce = *pc->challenge_nonce;
  attempt.payload = ap;
  if (!client.sendEnvelope(attempt, err)) return false;

  auto r3 = client.readEnvelope(5000, err, code);
  if (!r3 || r3->kind != "pairing_result") return false;
  const auto* pr = std::get_if<proto::PairingResult>(&r3->payload);
  return pr && pr->accepted;
}

std::optional<proto::Envelope> read(netns::SignalingClient& client,
                                    int timeout_ms, std::string& err) {
  std::string code;
  return client.readEnvelope(timeout_ms, err, code);
}

const proto::WindowAnnounce* announceOf(const proto::Envelope& e) {
  return std::get_if<proto::WindowAnnounce>(&e.payload);
}

}  // namespace

// (a) + (e): a paired client receives window_announce when a window is
// announced; the envelope fields are the record's fields (window_id,
// app_session_id, role, modal, visible, z_order, title, DPI geometry,
// state).
TEST(WindowEmission, PairedReceivesAnnounceWithFullRecordFields) {
  EmissionFixture fx;
  netns::SignalingClient client;
  ASSERT_TRUE(client.connectTo("127.0.0.1", fx.port(), fx.err)) << fx.err;
  ASSERT_TRUE(pairClient(client, fx.handler, fx.err)) << fx.err;

  fx.registry.registerSession("sess-017", 4242);
  auto info = makeInfo("0xA0", 4242);
  info.title = "MainWindow";
  info.x = 5;
  info.y = 7;
  info.width_px = 320;
  info.height_px = 200;
  info.dpi_scale_percent = 150;
  fx.drive(ev(core::WinEventKind::Create, info));

  auto got = read(client, 5000, fx.err);
  ASSERT_TRUE(got.has_value()) << fx.err;
  EXPECT_EQ(got->kind, "window_announce");
  const auto* wa = announceOf(*got);
  ASSERT_NE(wa, nullptr);

  const auto rec = fx.registry.findByHwnd("0xA0");
  ASSERT_TRUE(rec.has_value());
  EXPECT_TRUE(isUuidFormat(wa->window_id)) << wa->window_id;
  EXPECT_EQ(wa->window_id, rec->window_id);  // durable id, never the HWND
  EXPECT_NE(wa->window_id, "0xA0");
  EXPECT_EQ(wa->application_session_id, "sess-017");
  EXPECT_EQ(wa->role, proto::WindowRole::MAIN);  // session anchor
  EXPECT_FALSE(wa->modal);  // no owner -> WindowModality::None
  EXPECT_TRUE(wa->visible);
  EXPECT_EQ(wa->z_order, 0);
  EXPECT_EQ(wa->title, "MainWindow");
  EXPECT_EQ(wa->x, 5);
  EXPECT_EQ(wa->y, 7);
  EXPECT_EQ(wa->width_px, 320u);
  EXPECT_EQ(wa->height_px, 200u);
  EXPECT_EQ(wa->dpi_scale_percent, 150u);
  EXPECT_EQ(wa->state, proto::WindowState::NORMAL);
  EXPECT_FALSE(wa->parent_window_id.has_value());
  EXPECT_FALSE(wa->owner_window_id.has_value());
  client.close();
}

// (b): every Update / Reannounce RE-SENDS window_announce — the
// documented idempotent-upsert workaround (the wire WindowUpdate has no
// parent/owner/session/role fields). Covers: a title-change Update, a
// late-owner Reannounce (owner resolves to a REMOTE window_id), and the
// rule that a non-session-correlated window (no announce) produces no
// emission even though it triggers the reannounce.
TEST(WindowEmission, UpdateAndReannounceResendAnnounceUpsert) {
  EmissionFixture fx;
  netns::SignalingClient client;
  ASSERT_TRUE(client.connectTo("127.0.0.1", fx.port(), fx.err)) << fx.err;
  ASSERT_TRUE(pairClient(client, fx.handler, fx.err)) << fx.err;

  fx.registry.registerSession("sess-017", 4242);

  // A: the session anchor (primary pid's first top-level).
  auto ainfo = makeInfo("0xA0", 4242);
  ainfo.title = "Main";
  fx.drive(ev(core::WinEventKind::Create, ainfo));
  const std::string id_a =
      fx.registry.findByHwnd("0xA0").value().window_id;

  auto g1 = read(client, 5000, fx.err);
  ASSERT_TRUE(g1.has_value()) << fx.err;
  ASSERT_EQ(g1->kind, "window_announce");
  EXPECT_EQ(announceOf(*g1)->window_id, id_a);

  // Name change -> Update notification -> re-sent window_announce with
  // the SAME window_id (idempotent upsert) and the new title.
  fx.drive(nameChange("0xA0", "Main (renamed)"));
  auto g2 = read(client, 5000, fx.err);
  ASSERT_TRUE(g2.has_value()) << fx.err;
  EXPECT_EQ(g2->kind, "window_announce");  // not a window_update
  const auto* w2 = announceOf(*g2);
  ASSERT_NE(w2, nullptr);
  EXPECT_EQ(w2->window_id, id_a);
  EXPECT_EQ(w2->title, "Main (renamed)");

  // D: owned by not-yet-tracked 0xE0; correlated via pid + owner
  // corroboration (ADR-0006), role dialog, window-modal (owner enabled
  // by default), owner UNRESOLVED at birth.
  auto dinfo = makeInfo("0xD0", 4242);
  dinfo.title = "Dialog";
  dinfo.owner_hwnd = "0xE0";
  fx.drive(ev(core::WinEventKind::Create, dinfo));
  const std::string id_d =
      fx.registry.findByHwnd("0xD0").value().window_id;

  auto g3 = read(client, 5000, fx.err);
  ASSERT_TRUE(g3.has_value()) << fx.err;
  EXPECT_EQ(g3->kind, "window_announce");
  const auto* w3 = announceOf(*g3);
  ASSERT_NE(w3, nullptr);
  EXPECT_EQ(w3->window_id, id_d);
  EXPECT_EQ(w3->role, proto::WindowRole::DIALOG);
  EXPECT_TRUE(w3->modal);  // WindowModal -> modal=true on the wire
  EXPECT_FALSE(w3->owner_window_id.has_value());  // unresolved yet

  // E: no owner edge, no structural hint -> NOT session-correlated
  // (no announce for E). But E's registration resolves D's owner ->
  // Reannounce(D) -> re-sent window_announce carrying the RESOLVED
  // remote owner id.
  auto einfo = makeInfo("0xE0", 4242);
  einfo.title = "Helper";
  fx.drive(ev(core::WinEventKind::Create, einfo));
  const std::string id_e =
      fx.registry.findByHwnd("0xE0").value().window_id;

  auto g4 = read(client, 5000, fx.err);
  ASSERT_TRUE(g4.has_value()) << fx.err;
  EXPECT_EQ(g4->kind, "window_announce");
  const auto* w4 = announceOf(*g4);
  ASSERT_NE(w4, nullptr);
  EXPECT_EQ(w4->window_id, id_d);  // the upsert target is D, not E
  ASSERT_TRUE(w4->owner_window_id.has_value());
  EXPECT_EQ(w4->owner_window_id.value(), id_e);  // REMOTE id, not HWND
  client.close();
}

// (c): window_remove is sent on destroy, with the registry's removal
// reason; a window that was never announced (unsessioned) produces no
// window_remove either.
TEST(WindowEmission, DestroySendsRemoveOnlyForAnnounced) {
  EmissionFixture fx;
  netns::SignalingClient client;
  ASSERT_TRUE(client.connectTo("127.0.0.1", fx.port(), fx.err)) << fx.err;
  ASSERT_TRUE(pairClient(client, fx.handler, fx.err)) << fx.err;

  fx.registry.registerSession("sess-017", 4242);
  auto ainfo = makeInfo("0xA0", 4242);
  ainfo.title = "Main";
  fx.drive(ev(core::WinEventKind::Create, ainfo));
  const std::string id_a =
      fx.registry.findByHwnd("0xA0").value().window_id;

  auto g1 = read(client, 5000, fx.err);
  ASSERT_TRUE(g1.has_value()) << fx.err;
  EXPECT_EQ(g1->kind, "window_announce");
  EXPECT_EQ(announceOf(*g1)->window_id, id_a);

  // B: outside the session (different pid, no structural hint) ->
  // never announced.
  auto binfo = makeInfo("0xB0", 9999);
  binfo.title = "Stray";
  fx.drive(ev(core::WinEventKind::Create, binfo));

  // Destroy A -> window_remove "closed".
  core::NativeWindowInfo bmin;
  bmin.hwnd = "0xA0";
  fx.drive(ev(core::WinEventKind::Destroy, bmin));
  auto g2 = read(client, 5000, fx.err);
  ASSERT_TRUE(g2.has_value()) << fx.err;
  EXPECT_EQ(g2->kind, "window_remove");
  const auto* wr = std::get_if<proto::WindowRemove>(&g2->payload);
  ASSERT_NE(wr, nullptr);
  EXPECT_EQ(wr->window_id, id_a);
  EXPECT_EQ(wr->reason, proto::WindowRemovalReason::CLOSED);

  // Destroy B -> Remove notification, but B was never announced -> no
  // emission at all (a client cannot remove a window it never saw).
  core::NativeWindowInfo bmin2;
  bmin2.hwnd = "0xB0";
  fx.drive(ev(core::WinEventKind::Destroy, bmin2));
  auto g3 = read(client, 800, fx.err);
  EXPECT_FALSE(g3.has_value());
  client.close();
}

// (d): an unpaired client receives NO window emission, while the paired
// client on the same host does.
TEST(WindowEmission, UnpairedClientReceivesNoWindowEmission) {
  EmissionFixture fx;
  netns::SignalingClient paired;
  netns::SignalingClient unpaired;
  ASSERT_TRUE(paired.connectTo("127.0.0.1", fx.port(), fx.err)) << fx.err;
  ASSERT_TRUE(pairClient(paired, fx.handler, fx.err)) << fx.err;
  ASSERT_TRUE(unpaired.connectTo("127.0.0.1", fx.port(), fx.err)) << fx.err;

  // Unpaired client: HELLO -> host HELLO + challenge; does NOT pair.
  proto::Envelope hello;
  hello.kind = "hello";
  proto::Hello h;
  h.product_name = "macos-client";
  h.app_version = "0.1.0";
  hello.payload = h;
  ASSERT_TRUE(unpaired.sendEnvelope(hello, fx.err)) << fx.err;
  std::string code;
  auto u1 = unpaired.readEnvelope(5000, fx.err, code);
  ASSERT_TRUE(u1.has_value()) << fx.err;
  EXPECT_EQ(u1->kind, "hello");
  auto u2 = unpaired.readEnvelope(5000, fx.err, code);
  ASSERT_TRUE(u2.has_value()) << fx.err;
  EXPECT_EQ(u2->kind, "pairing_challenge");

  // Announce a window: the paired client sees it, the unpaired one
  // must not.
  fx.registry.registerSession("sess-017", 4242);
  auto info = makeInfo("0xA0", 4242);
  info.title = "MainWindow";
  fx.drive(ev(core::WinEventKind::Create, info));

  auto p1 = read(paired, 5000, fx.err);
  ASSERT_TRUE(p1.has_value()) << fx.err;
  EXPECT_EQ(p1->kind, "window_announce");
  EXPECT_EQ(announceOf(*p1)->application_session_id, "sess-017");

  // Bounded negative read: no emission may arrive for the unpaired
  // client (800 ms is far beyond loopback delivery of a pushed frame).
  auto u3 = read(unpaired, 800, fx.err);
  EXPECT_FALSE(u3.has_value())
      << "unpaired client must not receive window emission, got: "
      << (u3 ? u3->kind : "<none>");
  paired.close();
  unpaired.close();
}

// (e) continued: wire state/modal mapping from the record — hidden,
// minimized, and window-modal (owned, owner enabled) all serialize to
// the documented wire values, each via a re-sent window_announce.
TEST(WindowEmission, ModalAndHiddenStatesMapToWire) {
  EmissionFixture fx;
  netns::SignalingClient client;
  ASSERT_TRUE(client.connectTo("127.0.0.1", fx.port(), fx.err)) << fx.err;
  ASSERT_TRUE(pairClient(client, fx.handler, fx.err)) << fx.err;

  fx.registry.registerSession("sess-017", 4242);
  auto minfo = makeInfo("0xA0", 4242);
  minfo.title = "Main";
  fx.drive(ev(core::WinEventKind::Create, minfo));
  auto g1 = read(client, 5000, fx.err);
  ASSERT_TRUE(g1.has_value()) << fx.err;
  EXPECT_EQ(g1->kind, "window_announce");
  EXPECT_EQ(announceOf(*g1)->state, proto::WindowState::NORMAL);
  EXPECT_FALSE(announceOf(*g1)->modal);

  // Owned window: owner enabled -> WindowModal -> modal=true.
  auto dinfo = makeInfo("0xD0", 4242);
  dinfo.title = "Dialog";
  dinfo.owner_hwnd = "0xA0";
  fx.drive(ev(core::WinEventKind::Create, dinfo));
  auto g2 = read(client, 5000, fx.err);
  ASSERT_TRUE(g2.has_value()) << fx.err;
  EXPECT_EQ(g2->kind, "window_announce");
  EXPECT_TRUE(announceOf(*g2)->modal);
  EXPECT_EQ(announceOf(*g2)->state, proto::WindowState::NORMAL);

  // Hide the dialog -> re-announced with visible=false, state=hidden.
  fx.drive(setVisible("0xD0", false));
  auto g3 = read(client, 5000, fx.err);
  ASSERT_TRUE(g3.has_value()) << fx.err;
  EXPECT_EQ(g3->kind, "window_announce");
  const auto* w3 = announceOf(*g3);
  ASSERT_NE(w3, nullptr);
  EXPECT_FALSE(w3->visible);
  EXPECT_EQ(w3->state, proto::WindowState::HIDDEN);
  EXPECT_TRUE(w3->modal);  // modality is independent of visibility

  // Minimize the main window -> state=minimized.
  fx.drive(setMinimized("0xA0", true));
  auto g4 = read(client, 5000, fx.err);
  ASSERT_TRUE(g4.has_value()) << fx.err;
  EXPECT_EQ(g4->kind, "window_announce");
  EXPECT_EQ(announceOf(*g4)->state, proto::WindowState::MINIMIZED);
  client.close();
}

// Pure builder checks (no channel): the envelope must only be built
// when the record is wire-expressible (protocol v0.1.0 validation),
// and removal reasons map to the wire enum.
TEST(WindowEmission, BuildersRejectInexpressibleRecords) {
  core::WindowRecord rec;
  rec.window_id = "11111111-2222-4333-8444-555555555555";
  rec.app_session_id = "sess-017";
  rec.title = "T";
  rec.x = 1;
  rec.y = 2;
  rec.width_px = 100;
  rec.height_px = 50;
  rec.dpi_scale_percent = 100;
  rec.visible = true;
  rec.role = core::WindowRole::Main;

  proto::Envelope e;
  EXPECT_TRUE(app::WindowSignalEmitter::buildAnnounce(rec, e));
  EXPECT_EQ(e.kind, "window_announce");
  const auto* wa = std::get_if<proto::WindowAnnounce>(&e.payload);
  ASSERT_NE(wa, nullptr);
  EXPECT_EQ(wa->role, proto::WindowRole::MAIN);
  EXPECT_EQ(wa->state, proto::WindowState::NORMAL);
  EXPECT_FALSE(wa->modal);

  // Wire REQUIRES a non-empty session id: uncorrelated -> no announce.
  core::WindowRecord nosess = rec;
  nosess.app_session_id = "";
  EXPECT_FALSE(app::WindowSignalEmitter::buildAnnounce(nosess, e));

  // Zero dimensions -> invalid_dimensions on the wire.
  core::WindowRecord zero = rec;
  zero.width_px = 0;
  EXPECT_FALSE(app::WindowSignalEmitter::buildAnnounce(zero, e));

  // DPI outside the wire range 25..400.
  core::WindowRecord dpi_lo = rec;
  dpi_lo.dpi_scale_percent = 10;
  EXPECT_FALSE(app::WindowSignalEmitter::buildAnnounce(dpi_lo, e));
  core::WindowRecord dpi_hi = rec;
  dpi_hi.dpi_scale_percent = 500;
  EXPECT_FALSE(app::WindowSignalEmitter::buildAnnounce(dpi_hi, e));

  // Title beyond the 512-char wire bound.
  core::WindowRecord long_title = rec;
  long_title.title = std::string(513, 'x');
  EXPECT_FALSE(app::WindowSignalEmitter::buildAnnounce(long_title, e));

  // Both modalities serialize as modal=true (Wire: single bool).
  core::WindowRecord modal_w = rec;
  modal_w.modality = core::WindowModality::WindowModal;
  EXPECT_TRUE(app::WindowSignalEmitter::buildAnnounce(modal_w, e));
  EXPECT_TRUE(std::get<proto::WindowAnnounce>(e.payload).modal);
  core::WindowRecord modal_a = rec;
  modal_a.modality = core::WindowModality::AppModal;
  EXPECT_TRUE(app::WindowSignalEmitter::buildAnnounce(modal_a, e));
  EXPECT_TRUE(std::get<proto::WindowAnnounce>(e.payload).modal);

  // Resolved REMOTE parent/owner ids pass through (never HWNDs).
  core::WindowRecord owned = rec;
  owned.parent_window_id = "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee";
  owned.owner_window_id = "99999999-8888-4777-8666-555555555555";
  EXPECT_TRUE(app::WindowSignalEmitter::buildAnnounce(owned, e));
  EXPECT_EQ(std::get<proto::WindowAnnounce>(e.payload).parent_window_id,
            std::string("aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee"));
  EXPECT_EQ(std::get<proto::WindowAnnounce>(e.payload).owner_window_id,
            std::string("99999999-8888-4777-8666-555555555555"));

  // Removal reasons: the registry's protocol names map to the enum.
  EXPECT_TRUE(app::WindowSignalEmitter::buildRemove(
      "11111111-2222-4333-8444-555555555555", "closed", e));
  EXPECT_EQ(e.kind, "window_remove");
  EXPECT_EQ(std::get<proto::WindowRemove>(e.payload).reason,
            proto::WindowRemovalReason::CLOSED);
  EXPECT_TRUE(app::WindowSignalEmitter::buildRemove(
      "11111111-2222-4333-8444-555555555555", "unavailable", e));
  EXPECT_EQ(std::get<proto::WindowRemove>(e.payload).reason,
            proto::WindowRemovalReason::UNAVAILABLE);
  EXPECT_FALSE(app::WindowSignalEmitter::buildRemove(
      "11111111-2222-4333-8444-555555555555", "bogus", e));
}
