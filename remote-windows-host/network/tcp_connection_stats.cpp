// P8a (H-NET): the transport-connection stats seam implementations.
// See network/tcp_connection_stats.hpp for the T4 probe verdict (the
// Win32 GetPerTcpConnectionEStats path is NOT shipped: unusable for
// the non-elevated session-1 production host — Lane B is honestly
// NOT OBSERVABLE; the unavailable default is the only real impl).

#include "network/tcp_connection_stats.hpp"

namespace remotewindows::net {
namespace {

// The unavailable default: reports available=false for every
// connection — the honest NOT-OBSERVABLE signal; never zero-fills
// (design note §5 Lane B).
class UnavailableTcpConnectionStats : public ITcpConnectionStats {
 public:
  TcpConnectionStats query(uint16_t local_port, const std::string& peer_ip,
                           uint16_t peer_port) override {
    (void)local_port;
    (void)peer_ip;
    (void)peer_port;
    return TcpConnectionStats{};  // available == false
  }
};

}  // namespace

std::shared_ptr<ITcpConnectionStats> makeDefaultTcpConnectionStats() {
  return std::make_shared<UnavailableTcpConnectionStats>();
}

TcpConnectionStats FakeTcpConnectionStats::query(
    uint16_t local_port, const std::string& peer_ip, uint16_t peer_port) {
  std::lock_guard<std::mutex> lk(mu_);
  query_count_++;
  last_local_port_ = local_port;
  last_peer_ip_ = peer_ip;
  last_peer_port_ = peer_port;
  return next;
}

uint64_t FakeTcpConnectionStats::queryCount() const {
  std::lock_guard<std::mutex> lk(mu_);
  return query_count_;
}

uint16_t FakeTcpConnectionStats::lastLocalPort() const {
  std::lock_guard<std::mutex> lk(mu_);
  return last_local_port_;
}

std::string FakeTcpConnectionStats::lastPeerIp() const {
  std::lock_guard<std::mutex> lk(mu_);
  return last_peer_ip_;
}

uint16_t FakeTcpConnectionStats::lastPeerPort() const {
  std::lock_guard<std::mutex> lk(mu_);
  return last_peer_port_;
}

}  // namespace remotewindows::net