#ifndef RWH_NETWORK_TCP_CONNECTION_STATS_HPP
#define RWH_NETWORK_TCP_CONNECTION_STATS_HPP

// P8a (H-NET): the transport-connection stats seam for the media push
// loop (P8 design note §4/§5 Lane B — TCP retransmitted segments, the
// HOST send side). The media_stats event carries these counters as a
// DISTINCT family from the app-layer obsolete-drop counters
// (anti-conflation rule 2: never merged into one "packet loss"
// number).
//
// T4 PROBE VERDICT (2026-12-18, Windows 11 build 26300.10253, SDK
// 10.0.26100.0; read-only probe on the runner PC, live host process
// untouched): Lane B is NOT OBSERVABLE on the production host.
// GetPerTcpConnectionEStats (iphlpapi.h) is callable non-elevated
// (rc=0) in session 1, but its ROD buffers contain unrelated memory
// (pointers + UTF-16 strings; values change randomly between calls)
// UNLESS per-connection eStats collection was enabled first via
// SetPerTcpConnectionEStats(EnableCollection=TRUE) — and that Set
// call is DENIED with ERROR_ACCESS_DENIED (rc=5) for the non-elevated
// session-1 (asInvoker) process the Windows Host runs as. With
// elevation (session 0) the counters work and track traffic exactly
// (a 1 MiB send moved DataBytesOut by exactly 1048576; retransmits 0
// on clean LAN), so the seam is retained for a future elevated
// runner; the production default is the unavailable seam below, and
// the media_stats event then carries the honest tcp_retransmits=NA
// marker — NEVER a fabricated zero (design note §5 Lane B: "report
// NOT OBSERVABLE ... never a fabricated zero").
//
// Exact SDK names confirmed against Windows SDK 10.0.26100.0
// (shared\tcpestats.h + shared\Iprtrmib.h + shared\tcpmib.h):
// TCP_ESTATS_TYPE.{TcpConnectionEstatsData, TcpConnectionEstatsPath};
// TCP_ESTATS_DATA_ROD_v0 {DataBytesOut, DataSegsOut, DataBytesIn,
// DataSegsIn, SegsOut, SegsIn, SoftErrors, ...}; TCP_ESTATS_PATH_
// ROD_v0 {FastRetran, Timeouts, SubsequentTimeouts, CurTimeoutCount,
// AbruptTimeouts, PktsRetrans, BytesRetrans, DupAcksIn, ...} — the
// retransmit counters (PktsRetrans/BytesRetrans) live in the PATH
// class, NOT the Data class the design note assumed; TCP_TABLE_
// OWNER_PID_ALL (the design note's "TcpTableOwnerPidClass" is a
// Wine/mingw-style name, not the SDK enum); MIB_TCP_STATE_ESTAB == 5.

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

namespace remotewindows::net {

// Snapshot of the OS transport counters for ONE TCP connection (the
// media connection). Cumulative for the connection's lifetime as
// reported by the platform; consumers compute deltas. available ==
// false means the platform cannot report transport counters for this
// connection — the consumer must report NOT OBSERVABLE (never
// zero-fill).
struct TcpConnectionStats {
  bool available = false;
  uint64_t retransmit_count = 0;  // TCP segments retransmitted (OS counter)
  uint64_t segments_sent = 0;     // TCP segments sent (rate denominator)
};

// Seam interface (design note §4): injected into MediaServer exactly
// like setSourceIpAdmission / setKeyframeRequestHook (BEFORE start()).
// Implementations must be read-only with respect to the connection
// and must never fabricate counters.
class ITcpConnectionStats {
 public:
  virtual ~ITcpConnectionStats() = default;
  // Query the connection identified by (local_port, peer_ip,
  // peer_port). Returns available=false when the platform cannot
  // report (never throws; must not block meaningfully).
  virtual TcpConnectionStats query(uint16_t local_port,
                                   const std::string& peer_ip,
                                   uint16_t peer_port) = 0;
};

// The default seam: reports available=false on EVERY platform (T4
// probe verdict above — the Win32 eStats path is unusable for the
// non-elevated production host). This is the only real implementation
// until a platform probe shows usable counters; the Win32
// GetPerTcpConnectionEStats implementation is intentionally NOT
// shipped (design note §10 risk 1 resolved by the T4 probe).
std::shared_ptr<ITcpConnectionStats> makeDefaultTcpConnectionStats();

// Test fake (design note §6.1 T2): deterministic snapshot + query
// recording. Tests-only (shipped in the production header per the P8a
// packet contract; never injected by production code).
class FakeTcpConnectionStats : public ITcpConnectionStats {
 public:
  // The snapshot query() returns. Written by the test BEFORE
  // server.start() (happens-before via thread creation), read by the
  // push-loop worker thread.
  TcpConnectionStats next;

  TcpConnectionStats query(uint16_t local_port, const std::string& peer_ip,
                           uint16_t peer_port) override;

  // Query recording (thread-safe; queries run on the push-loop worker
  // thread; reads are safe after server.stop() joined the workers).
  uint64_t queryCount() const;
  uint16_t lastLocalPort() const;
  std::string lastPeerIp() const;
  uint16_t lastPeerPort() const;

 private:
  mutable std::mutex mu_;
  uint64_t query_count_ = 0;
  uint16_t last_local_port_ = 0;
  std::string last_peer_ip_;
  uint16_t last_peer_port_ = 0;
};

}  // namespace remotewindows::net

#endif  // RWH_NETWORK_TCP_CONNECTION_STATS_HPP