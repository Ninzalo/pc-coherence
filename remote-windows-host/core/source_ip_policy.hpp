#ifndef RWH_CORE_SOURCE_IP_POLICY_HPP
#define RWH_CORE_SOURCE_IP_POLICY_HPP

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <set>
#include <string>

namespace remotewindows::core {

// RW-H-022 (H-NET/H-SEC): LAN-only source-IP hardening for the 0.0.0.0
// bind. A shared, thread-safe admission policy consulted by BOTH the
// signaling (47987) and media (47988) accept loops BEFORE a per-connection
// worker/handshake is spawned (a rejected peer's socket is closed
// immediately — bounded, no worker, no DoS).
//
// admit(ip) is true iff either:
//   (a) ip is in the trusted set — a client that completed pairing in this
//       process. The session handler records the peer's IP on the Paired
//       transition, so that client's later reconnects AND the separately-
//       opened media channel (PROTOCOL §9.2 / §7.6: pairing persists across
//       a signaling disconnect) stay admitted; OR
//   (b) pairing admission is currently OPEN (a fresh, unexpired one-time
//       code is active) — so a not-yet-paired client on the LAN can still
//       connect and pair.
//
// Consequence: a NEW source IP is admitted only while a pairing code is
// open. Once the code is consumed or expired and no later epoch has
// re-opened it, connections from IPs that have never paired are rejected at
// accept time (before any worker or handshake). This is the LAN hardening
// for the 0.0.0.0 bind: an on-LAN attacker from a new IP cannot probe, and
// (critically) cannot start a §9.2 media handshake — with the 6-digit
// pairing code being the media secret and the signaling channel being
// plaintext (the ADR-0001 v0.x lightweight path) — after the pairing
// window closes. It does NOT break pairing, a paired client's reconnects,
// multi-client pairing, or DHCP-stable clients: each pairing adds to the
// trusted set, a code rotation re-opens admission, and the trusted client's
// IP is honored for its lifetime.
//
// Default-off: an unset policy (nullptr at the server) means "accept all" —
// every portable test and the selftest keep their byte-identical behavior.
// Only the production GUI host (app/AppController::runGui) installs it.
// Lock order note: admit() copies the open predicate under the policy lock
// and evaluates it WITHOUT holding it, so the handler's
// PairingHost (which the open predicate locks) can never deadlock against
// this mutex.
class SourceIpPolicy {
 public:
  // True while a fresh, unexpired one-time pairing code is active.
  using OpenFn = std::function<bool()>;

  SourceIpPolicy() = default;

  // Called once by the owner (the session handler) with the predicate that
  // reports whether pairing admission is currently open.
  void setAdmissionOpenFn(OpenFn fn) {
    std::lock_guard<std::mutex> lk(mu_);
    open_ = std::move(fn);
  }

  // Record a paired client's source IP (idempotent; empty is ignored).
  void addTrusted(const std::string& ip) {
    if (ip.empty()) return;
    std::lock_guard<std::mutex> lk(mu_);
    trusted_.insert(ip);
  }

  // Drop every trusted IP (e.g. on a re-pairing epoch supersedion).
  void clearTrusted() {
    std::lock_guard<std::mutex> lk(mu_);
    trusted_.clear();
  }

  size_t trustedCount() const {
    std::lock_guard<std::mutex> lk(mu_);
    return trusted_.size();
  }

  bool isTrusted(const std::string& ip) const {
    std::lock_guard<std::mutex> lk(mu_);
    return trusted_.count(ip) > 0;
  }

  // The admission decision the accept loops consult.
  bool admit(const std::string& ip) const {
    {
      std::lock_guard<std::mutex> lk(mu_);
      if (trusted_.count(ip) > 0) return true;
    }
    OpenFn open;
    {
      std::lock_guard<std::mutex> lk(mu_);
      open = open_;
    }
    return open ? open() : false;
  }

 private:
  mutable std::mutex mu_;
  std::set<std::string> trusted_;
  OpenFn open_;
};

// The structured, secret-free startup posture line (Option A of the LAN
// hardening): states the host is listening on ALL interfaces, that control
// is gated by pairing (an unpaired client can only pair / heartbeat), that
// the media channel is AES-256-GCM encrypted with an authenticated §9.2
// handshake, that the source-IP allow-list is active, and the RECOMMENDED
// firewall restriction (allow inbound to the two product ports from
// private/LAN ranges only, default-deny elsewhere). Pure + deterministic
// (unit-tested).
std::string lanPostureBanner(const std::string& addr, uint16_t signaling_port,
                             uint16_t media_port);

}  // namespace remotewindows::core

#endif  // RWH_CORE_SOURCE_IP_POLICY_HPP
