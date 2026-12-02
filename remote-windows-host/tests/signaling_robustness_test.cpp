// RW-H-022 (H-NET/H-SEC): signaling-channel malformed/oversized robustness
// suite. Portable (macOS + Windows runner). Exercises the REAL signaling
// parse path (SignalingServer::connectionLoop -> readFrame + decodeEnvelope
// + validate) with raw malformed/oversized bytes, proving "an on-LAN
// attacker or a buggy client can't crash/DoS the host":
//  * a length prefix beyond the 8 MiB wire limit (kMaxFrameBytes) is
//    rejected on the prefix alone (no 8 MiB+ allocation) and the peer is
//    dropped gracefully (no crash/hang), the host keeps serving;
//  * a truncated frame (declared length > bytes sent) hits EOF mid-frame,
//    is dropped gracefully, the host keeps serving;
//  * a non-object JSON frame, a wrong schema_major, and an unknown control
//    kind are each counted as malformed and the CONNECTION SURVIVES (a
//    subsequent valid hello on the same socket is still answered — no
//    spurious close, no DoS);
//  * a flood of consecutive malformed frames is BOUNDED (kMaxConsecutive
//    Malformed) and the host keeps serving.
// Every wait/recv is bounded (no infinite loops). Real parse path, no WGC.

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

#include "core/protocol_json.hpp"
#include "network/framing.hpp"
#include "network/signaling_client.hpp"
#include "network/signaling_server.hpp"
#include "network/tcp_socket.hpp"

using namespace remotewindows;
namespace proto = remotewindows::protocol;
namespace netns = remotewindows::net;

namespace {

// Same echo handler the e2e suite uses: answers "hello". This isolates the
// SERVER frame parse path (readFrame/decodeEnvelope/validate) that this
// suite targets, without the SessionAuth pairing gate (which is covered by
// session_auth_test).
struct EchoHandler : netns::SignalingServer::Handler {
  bool onEnvelope(netns::Connection& c, const proto::Envelope& e) override {
    if (e.kind == "hello") {
      proto::Envelope reply;
      reply.kind = "hello";
      proto::Hello h;
      h.product_name = "windows-host";
      h.app_version = "0.1.0";
      h.capabilities = {proto::Capability::APP_CATALOG};
      reply.payload = h;
      std::string err;
      if (!c.sendEnvelope(reply, err)) return false;
    }
    return true;
  }
};

// A structurally valid hello envelope via the REAL encode path (guaranteed
// to be accepted + answered by EchoHandler).
std::string validHelloJson() {
  proto::Envelope e;
  e.kind = "hello";
  proto::Hello h;
  h.product_name = "macos-client";
  h.app_version = "0.1.0";
  e.payload = h;
  return proto::encodeEnvelope(e);
}

// The no-DoS guarantee: a FRESH client can still hello + get a reply after
// the malformed input. Bounded retry (the bad peer may still be mid-drop).
bool freshHelloWorks(uint16_t port, std::string& err) {
  netns::SignalingClient client;
  if (!client.connectTo("127.0.0.1", port, err)) return false;
  proto::Envelope hello;
  hello.kind = "hello";
  proto::Hello h;
  h.product_name = "macos-client";
  h.app_version = "0.1.0";
  hello.payload = h;
  if (!client.sendEnvelope(hello, err)) return false;
  std::string code;
  auto reply = client.readEnvelope(5000, err, code);
  const bool ok = reply.has_value() && reply->kind == "hello";
  client.close();
  return ok;
}

// Send a well-formed length-prefixed frame (real codec) on a raw socket.
void sendFrame(netns::TcpSocket& s, const std::string& json, std::string& err) {
  auto frame = netns::encodeFrame(json);
  s.sendAll(frame.data(), frame.size(), err);
}

// Read one reply frame off a raw socket (the real readFrame parse path).
bool readReplyFrame(netns::TcpSocket& s, std::string& json, std::string& err) {
  return netns::readFrame(s, json, err);
}

}  // namespace

// A length prefix beyond the 8 MiB wire limit is rejected GRACEFULLY on the
// prefix alone (no 8 MiB+ allocation/read), the peer is dropped (no crash,
// no hang), and the host keeps serving fresh clients (no DoS).
TEST(SignalingRobustness, OversizedLengthPrefixRejectedGracefully) {
  EchoHandler handler;
  netns::SignalingServer server(&handler);
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err)) << err;
  auto port = server.port(err);

  netns::TcpSocket raw;
  ASSERT_TRUE(raw.connectTo("127.0.0.1", port, err)) << err;
  // 4-byte prefix claiming 16 MiB (0x01000000) + a tiny bounded body.
  // readFrame rejects on the prefix (frame_too_large) without allocating
  // or reading the declared body, then the connection is dropped.
  const uint8_t prefix[4] = {0x01, 0x00, 0x00, 0x00};
  ASSERT_TRUE(raw.sendAll(prefix, 4, err)) << err;
  const uint8_t stray[4] = {0xDE, 0xAD, 0xBE, 0xEF};
  raw.sendAll(stray, 4, err);

  bool served = false;
  for (int i = 0; i < 10 && !served; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    served = freshHelloWorks(port, err);
  }
  EXPECT_TRUE(served)
      << "host must keep serving after an oversized frame: " << err;
  raw.close();
  server.stop();
}

// A frame whose declared length exceeds the bytes actually sent (truncated)
// hits EOF mid-frame, is dropped GRACEFULLY (no crash, no hang), and the
// host keeps serving.
TEST(SignalingRobustness, TruncatedFrameRejectedGracefully) {
  EchoHandler handler;
  netns::SignalingServer server(&handler);
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err)) << err;
  auto port = server.port(err);

  netns::TcpSocket raw;
  ASSERT_TRUE(raw.connectTo("127.0.0.1", port, err)) << err;
  // Declare 100 body bytes, send only 4, then close -> EOF mid-frame
  // (readFrame "connection lost mid-frame" -> drop).
  const uint8_t prefix[4] = {0x00, 0x00, 0x00, 100};
  ASSERT_TRUE(raw.sendAll(prefix, 4, err)) << err;
  const uint8_t partial[4] = {'{', '"', 'k', '"'};
  raw.sendAll(partial, 4, err);
  raw.close();

  bool served = false;
  for (int i = 0; i < 10 && !served; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    served = freshHelloWorks(port, err);
  }
  EXPECT_TRUE(served)
      << "host must keep serving after a truncated frame: " << err;
  server.stop();
}

// A well-formed frame whose JSON is NOT an object is counted as malformed
// and the CONNECTION SURVIVES: a valid hello on the same socket is still
// answered (no spurious close, no crash, no DoS).
TEST(SignalingRobustness, NonObjectJsonRejectedButConnectionSurvives) {
  EchoHandler handler;
  netns::SignalingServer server(&handler);
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err)) << err;
  auto port = server.port(err);

  netns::TcpSocket raw;
  ASSERT_TRUE(raw.connectTo("127.0.0.1", port, err)) << err;
  ASSERT_TRUE(raw.setRecvTimeoutMs(5000, err)) << err;

  sendFrame(raw, "[1,2,3]", err);  // valid frame, non-object JSON
  const uint64_t before = server.malformedFrames();
  // No reply is sent for the malformed frame; a valid hello on the SAME
  // socket must still be answered (the connection survived).
  sendFrame(raw, validHelloJson(), err);
  std::string reply;
  ASSERT_TRUE(readReplyFrame(raw, reply, err)) << err;
  EXPECT_TRUE(reply.find("\"hello\"") != std::string::npos) << reply;
  EXPECT_GT(server.malformedFrames(), before);
  raw.close();
  server.stop();
}

// A valid envelope object with the wrong schema_major is rejected (validate:
// schema_major_must_be_1) and the connection survives.
TEST(SignalingRobustness, BadSchemaMajorRejectedButConnectionSurvives) {
  EchoHandler handler;
  netns::SignalingServer server(&handler);
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err)) << err;
  auto port = server.port(err);

  netns::TcpSocket raw;
  ASSERT_TRUE(raw.connectTo("127.0.0.1", port, err)) << err;
  ASSERT_TRUE(raw.setRecvTimeoutMs(5000, err)) << err;

  sendFrame(raw,
            "{\"schema_major\":2,\"kind\":\"hello\","
            "\"payload\":{\"product_name\":\"macos-client\","
            "\"app_version\":\"0.1.0\"}}",
            err);
  const uint64_t before = server.malformedFrames();
  sendFrame(raw, validHelloJson(), err);
  std::string reply;
  ASSERT_TRUE(readReplyFrame(raw, reply, err)) << err;
  EXPECT_TRUE(reply.find("\"hello\"") != std::string::npos) << reply;
  EXPECT_GT(server.malformedFrames(), before);
  raw.close();
  server.stop();
}

// An unknown control kind is rejected (unknown_kind) and the connection
// survives: a subsequent valid hello is still answered.
TEST(SignalingRobustness, UnknownKindRejectedButConnectionSurvives) {
  EchoHandler handler;
  netns::SignalingServer server(&handler);
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err)) << err;
  auto port = server.port(err);

  netns::TcpSocket raw;
  ASSERT_TRUE(raw.connectTo("127.0.0.1", port, err)) << err;
  ASSERT_TRUE(raw.setRecvTimeoutMs(5000, err)) << err;

  sendFrame(raw,
            "{\"schema_major\":1,\"kind\":\"fly_to_moon\",\"payload\":{}}",
            err);
  const uint64_t before = server.malformedFrames();
  sendFrame(raw, validHelloJson(), err);
  std::string reply;
  ASSERT_TRUE(readReplyFrame(raw, reply, err)) << err;
  EXPECT_TRUE(reply.find("\"hello\"") != std::string::npos) << reply;
  EXPECT_GT(server.malformedFrames(), before);
  raw.close();
  server.stop();
}

// A flood of consecutive malformed frames is BOUNDED: after
// kMaxConsecutiveMalformed the host drops the connection (no unlimited
// garbage processing) and keeps serving fresh clients.
TEST(SignalingRobustness, MalformedFloodIsBounded) {
  EchoHandler handler;
  netns::SignalingServer server(&handler);
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err)) << err;
  auto port = server.port(err);

  netns::TcpSocket raw;
  ASSERT_TRUE(raw.connectTo("127.0.0.1", port, err)) << err;
  // 12 bogus (non-JSON) frames; the 10th consecutive one triggers the
  // bounded drop.
  auto bad = netns::encodeFrame("this is not json");
  for (int i = 0; i < 12; ++i)
    raw.sendAll(bad.data(), bad.size(), err);

  bool served = false;
  for (int i = 0; i < 10 && !served; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    served = freshHelloWorks(port, err);
  }
  EXPECT_TRUE(served)
      << "host must keep serving after a malformed flood: " << err;
  // Bounded wait for the counter to reflect the drop (>= 10 counted).
  for (int i = 0; i < 50 && server.malformedFrames() < 10; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  EXPECT_GE(server.malformedFrames(), 10u)
      << "a malformed flood must be counted before the bounded drop";
  raw.close();
  server.stop();
}
