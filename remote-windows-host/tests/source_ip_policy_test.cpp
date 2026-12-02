// RW-H-022 (H-NET/H-SEC): unit tests for the LAN-only source-IP admission
// policy (Option C) + the structured startup posture banner (Option A).
// Portable (runs on macOS AND the Windows runner): the policy is a pure
// decision component (no sockets), so the security-critical admit() logic
// is fully exercised here; the socket-level accept-loop wiring (the
// signaling/media robustness tests) demonstrates the admit path end-to-end
// over loopback, and the reject path is driven directly by the decision
// logic below (loopback has a single source IP, so a second real source IP
// cannot be produced on the wire — the decision, not the transport, is the
// hardening).

#include <gtest/gtest.h>

#include <atomic>
#include <string>
#include <thread>
#include <vector>

#include "core/source_ip_policy.hpp"

using namespace remotewindows::core;

TEST(SourceIpPolicy, UntrustedAndClosedIsRejected) {
  SourceIpPolicy p;
  p.setAdmissionOpenFn([] { return false; });
  EXPECT_FALSE(p.admit("203.0.113.7"));
}

TEST(SourceIpPolicy, UntrustedButOpenIsAdmitted) {
  SourceIpPolicy p;
  p.setAdmissionOpenFn([] { return true; });
  EXPECT_TRUE(p.admit("203.0.113.7"));
}

TEST(SourceIpPolicy, TrustedOverridesClosedWindow) {
  SourceIpPolicy p;
  p.setAdmissionOpenFn([] { return false; });
  p.addTrusted("192.168.1.50");
  EXPECT_TRUE(p.admit("192.168.1.50"));
  EXPECT_FALSE(p.admit("192.168.1.51"));
}

TEST(SourceIpPolicy, TrustedAndOpenBothAdmit) {
  SourceIpPolicy p;
  p.setAdmissionOpenFn([] { return true; });
  p.addTrusted("10.0.0.4");
  EXPECT_TRUE(p.admit("10.0.0.4"));
  EXPECT_TRUE(p.admit("10.0.0.9"));  // new IP, open window
}

TEST(SourceIpPolicy, NoOpenFnDefaultsToClosed) {
  SourceIpPolicy p;  // open_ never set
  EXPECT_FALSE(p.admit("10.0.0.4"));
  p.addTrusted("10.0.0.4");
  EXPECT_TRUE(p.admit("10.0.0.4"));
}

TEST(SourceIpPolicy, AddTrustedIsIdempotentAndCountsDistinct) {
  SourceIpPolicy p;
  p.addTrusted("192.168.100.139");
  p.addTrusted("192.168.100.139");  // idempotent
  EXPECT_EQ(p.trustedCount(), 1u);
  p.addTrusted("192.168.100.140");
  EXPECT_EQ(p.trustedCount(), 2u);
  EXPECT_TRUE(p.isTrusted("192.168.100.139"));
  EXPECT_FALSE(p.isTrusted("192.168.100.141"));
}

TEST(SourceIpPolicy, EmptyIpIsIgnored) {
  SourceIpPolicy p;
  p.addTrusted("");
  EXPECT_EQ(p.trustedCount(), 0u);
  EXPECT_FALSE(p.admit(""));
}

TEST(SourceIpPolicy, ClearTrustedDropsAll) {
  SourceIpPolicy p;
  p.setAdmissionOpenFn([] { return false; });
  p.addTrusted("10.0.0.1");
  p.addTrusted("10.0.0.2");
  p.clearTrusted();
  EXPECT_EQ(p.trustedCount(), 0u);
  EXPECT_FALSE(p.admit("10.0.0.1"));
}

TEST(SourceIpPolicy, OpenPredicateIsLiveNotSnapshot) {
  std::atomic<bool> open{true};
  SourceIpPolicy p;
  p.setAdmissionOpenFn([&open] { return open.load(); });
  EXPECT_TRUE(p.admit("203.0.113.9"));  // open
  open.store(false);                     // code consumed/expired
  EXPECT_FALSE(p.admit("203.0.113.9"));  // now rejected (not trusted)
  p.addTrusted("203.0.113.9");           // but pairing recorded it
  EXPECT_TRUE(p.admit("203.0.113.9"));   // trusted overrides the closed window
}

TEST(SourceIpPolicy, ConcurrentAdmitAndAddTrustedNoCrash) {
  SourceIpPolicy p;
  p.setAdmissionOpenFn([] { return true; });
  std::atomic<int> alive{0};
  std::vector<std::thread> ts;
  for (int i = 0; i < 8; ++i)
    ts.emplace_back([&, i] {
      for (int j = 0; j < 2000; ++j) {
        if (p.admit("10.0." + std::to_string(i % 4) + "." + std::to_string(j)))
          ++alive;
        p.addTrusted("10.0.255." + std::to_string(j % 7));
      }
    });
  for (auto& t : ts) t.join();
  EXPECT_GT(alive.load(), 0);
  EXPECT_TRUE(p.trustedCount() > 0);
}

TEST(LanPosture, BannerStatesThePosture) {
  const std::string b = lanPostureBanner("0.0.0.0", 47987, 47988);
  // All-interfaces + the two product ports.
  EXPECT_NE(b.find("all interfaces (0.0.0.0)"), std::string::npos);
  EXPECT_NE(b.find("47987"), std::string::npos);
  EXPECT_NE(b.find("47988"), std::string::npos);
  // Control gated by pairing (unpaired can only pair/heartbeat).
  EXPECT_NE(b.find("pairing-gated"), std::string::npos);
  // Media is AES-256-GCM encrypted.
  EXPECT_NE(b.find("AES-256-GCM"), std::string::npos);
  // The source-IP allow-list is active.
  EXPECT_NE(b.find("allow-list"), std::string::npos);
  // The recommended firewall restriction to private ranges.
  EXPECT_NE(b.find("10.0.0.0/8"), std::string::npos);
  EXPECT_NE(b.find("172.16.0.0/12"), std::string::npos);
  EXPECT_NE(b.find("192.168.0.0/16"), std::string::npos);
}

TEST(LanPosture, BannerReflectsASpecificBind) {
  const std::string b = lanPostureBanner("192.168.100.139", 47987, 47988);
  EXPECT_NE(b.find("192.168.100.139"), std::string::npos);
  EXPECT_EQ(b.find("all interfaces (0.0.0.0)"), std::string::npos);
}
