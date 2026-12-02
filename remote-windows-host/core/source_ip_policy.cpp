#include "core/source_ip_policy.hpp"

namespace remotewindows::core {

std::string lanPostureBanner(const std::string& addr, uint16_t signaling_port,
                             uint16_t media_port) {
  const bool all_ifaces = addr.empty() || addr == "0.0.0.0";
  std::string s;
  s += "LAN posture: listening on ";
  s += all_ifaces ? "all interfaces (0.0.0.0)" : addr;
  s += "; signaling " + std::to_string(signaling_port) +
       " (pairing-gated: an unpaired client can only pair / heartbeat, every "
       "control kind is denied not_paired)";
  s += "; media " + std::to_string(media_port) +
       " (AES-256-GCM encrypted, authenticated HMAC handshake)";
  s += "; source-IP allow-list active (trusted paired clients + the open "
       "pairing window)";
  s += "; RECOMMENDED firewall: allow inbound TCP " +
       std::to_string(signaling_port) + " and " + std::to_string(media_port) +
       " from private/LAN ranges only (10.0.0.0/8, 172.16.0.0/12, "
       "192.168.0.0/16), default-deny elsewhere (the host must never be "
       "reachable from the internet/WAN)";
  return s;
}

}  // namespace remotewindows::core
