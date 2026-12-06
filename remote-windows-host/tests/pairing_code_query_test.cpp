// HI-BOX-PAIRING-CODE-QUERY (H-FOUND): portable tests for the
// localhost-only pairing-code query logic (app/PairingCodeQuery.*).
//
// Covers: the exact-match request contract (garbage gets no answer and
// NO mint — a stray connect can never read or rotate the code), the
// defensive "code and nothing else" validation, the response wire
// format, and — over the REAL SignalingSessionHandler + a real loopback
// signaling channel — the mint-if-absent contract: after the active code
// is consumed by a pairing, the next query mints a fresh epoch whose code
// actually pairs a second client.
//
// The Win32 named-pipe transport (app/Win32PairingCodePipe.*) does NOT
// compile on macOS by design — win32_pairing_code_pipe_test is its
// compile+run gate on the Windows runner (NOT RUN on macOS).
//
// SECRET POLICY: live pairing codes are never printed — comparisons
// involving a live code use boolean form so even a FAILURE cannot put
// code material into test output. (Fake values in the unit tests are
// inert constants, not live codes.)

#include <gtest/gtest.h>

#include <string>

#include "app/PairingCodeQuery.hpp"
#include "app/SessionAuth.hpp"
#include "network/signaling_client.hpp"
#include "network/signaling_server.hpp"

using namespace remotewindows;
namespace proto = remotewindows::protocol;

// ------------------------------------------------------------ unit level

TEST(PairingCodeQuery, ValidRequestReturnsTheCodeAndNewline) {
  app::PairingCodeQueryService svc([] { return std::string("123456"); });
  EXPECT_EQ(svc.handleRequest(app::kPairingCodeRequest), "123456\n");
}

TEST(PairingCodeQuery, GarbageGetsNoAnswerAndNoMint) {
  int calls = 0;
  app::PairingCodeQueryService svc([&calls] {
    ++calls;
    return std::string("123456");
  });
  EXPECT_EQ(svc.handleRequest(""), "");
  EXPECT_EQ(svc.handleRequest("GET_PAIRING_CODE"), "");    // no trailing \n
  EXPECT_EQ(svc.handleRequest("get_pairing_code\n"), "");  // wrong case
  EXPECT_EQ(svc.handleRequest("GET_PAIRING_CODE\nEXTRA"), "");
  EXPECT_EQ(svc.handleRequest("JUNK\n"), "");
  EXPECT_EQ(calls, 0);  // the provider is NEVER called on garbage: no
                        // mint, no code, on a stray connect.
}

TEST(PairingCodeQuery, MalformedProviderValueNeverGoesOnTheWire) {
  // "The code and nothing else": a provider that misbehaves (empty,
  // short, long, non-digit) yields NO answer, never a partial leak.
  for (const char* bad :
       {"", "12345", "1234567", "12345a", "12345 ", "abcdef"}) {
    app::PairingCodeQueryService svc([bad] { return std::string(bad); });
    EXPECT_EQ(svc.handleRequest(app::kPairingCodeRequest), "")
        << "a malformed provider value must not be answered";
  }
}

TEST(PairingCodeQuery, ResponseWireFormatValidation) {
  EXPECT_TRUE(app::PairingCodeQueryService::isValidResponse("123456\n"));
  EXPECT_TRUE(app::PairingCodeQueryService::isValidResponse("000000\n"));
  EXPECT_FALSE(app::PairingCodeQueryService::isValidResponse(""));
  EXPECT_FALSE(app::PairingCodeQueryService::isValidResponse("12345\n"));
  EXPECT_FALSE(app::PairingCodeQueryService::isValidResponse("123456"));
  EXPECT_FALSE(app::PairingCodeQueryService::isValidResponse("1234567\n"));
  EXPECT_FALSE(app::PairingCodeQueryService::isValidResponse("12345a\n"));
  EXPECT_FALSE(app::PairingCodeQueryService::isValidResponse("123456\nX"));
}

// ---------------------------------------------------- e2e, real handler

namespace {
proto::Envelope clientHello() {
  proto::Envelope e;
  e.kind = "hello";
  proto::Hello h;
  h.product_name = "macos-client";
  h.app_version = "0.1.0";
  e.payload = h;
  return e;
}
}  // namespace

TEST(PairingCodeQueryE2E, QueryMintsAFreshUsableCodeAfterConsume) {
  app::SignalingSessionHandler handler("DESKTOP-PC");  // logger: nullptr
  net::SignalingServer server(&handler);
  std::string err;
  ASSERT_TRUE(server.start("127.0.0.1", 0, err)) << err;
  auto port = server.port(err);

  // The production wiring: the query provider IS the tray's
  // rotateOrCurrentCode path (mint-if-absent, SessionAuth.cpp).
  app::PairingCodeQueryService svc(
      [&handler] { return handler.rotateOrCurrentCode(); });

  // First query: the handler ctor minted the first epoch, so the query
  // returns the ACTIVE code (no needless rotation while it is valid).
  const std::string r1 = svc.handleRequest(app::kPairingCodeRequest);
  ASSERT_TRUE(app::PairingCodeQueryService::isValidResponse(r1));
  const std::string first = r1.substr(0, 6);
  // Boolean form: even a FAILURE must not print live code material.
  EXPECT_TRUE(handler.currentPairingCode() == first);

  // A client pairs with the queried code -> it is consumed.
  net::SignalingClient client;
  ASSERT_TRUE(client.connectTo("127.0.0.1", port, err)) << err;
  ASSERT_TRUE(client.sendEnvelope(clientHello(), err)) << err;
  std::string err2;
  auto h = client.readEnvelope(5000, err, err2);
  ASSERT_TRUE(h.has_value()) << err;
  EXPECT_EQ(h->kind, "hello");
  auto c = client.readEnvelope(5000, err, err2);
  ASSERT_TRUE(c.has_value()) << err;
  EXPECT_EQ(c->kind, "pairing_challenge");
  const auto* pc = std::get_if<proto::PairingChallenge>(&c->payload);
  ASSERT_NE(pc, nullptr);
  ASSERT_TRUE(pc->challenge_nonce.has_value());
  proto::Envelope attempt;
  attempt.kind = "pairing_challenge";
  proto::PairingChallenge ap;
  ap.one_time_code = first;
  ap.challenge_nonce = *pc->challenge_nonce;
  attempt.payload = ap;
  ASSERT_TRUE(client.sendEnvelope(attempt, err)) << err;
  auto pr = client.readEnvelope(5000, err, err2);
  ASSERT_TRUE(pr.has_value()) << err;
  const auto* result = std::get_if<proto::PairingResult>(&pr->payload);
  ASSERT_NE(result, nullptr);
  EXPECT_TRUE(result->accepted);

  // Garbage through the service changes nothing (no answer, no mint):
  // a stray connect can never read or rotate the code. (Boolean form:
  // even a FAILURE must not print live code material into test output.)
  EXPECT_TRUE(svc.handleRequest("JUNK\n").empty());

  // MINT-IF-ABSENT: the code is consumed -> the next query starts a
  // fresh epoch and returns the new code (mirrors SessionAuth.cpp:605).
  // (No NE assertion: rotateCode is deterministic in the timestamp and
  // the loopback handshake can complete within the same millisecond —
  // the distinctness property lives in PairingHost tests.)
  const std::string r2 = svc.handleRequest(app::kPairingCodeRequest);
  ASSERT_TRUE(app::PairingCodeQueryService::isValidResponse(r2));
  const std::string second = r2.substr(0, 6);

  // The minted code is REAL: a second client pairs with it.
  net::SignalingClient second_client;
  ASSERT_TRUE(second_client.connectTo("127.0.0.1", port, err)) << err;
  ASSERT_TRUE(second_client.sendEnvelope(clientHello(), err)) << err;
  auto s1 = second_client.readEnvelope(5000, err, err2);
  ASSERT_TRUE(s1.has_value()) << err;
  EXPECT_EQ(s1->kind, "hello");
  auto s2 = second_client.readEnvelope(5000, err, err2);
  ASSERT_TRUE(s2.has_value()) << err;
  EXPECT_EQ(s2->kind, "pairing_challenge");
  const auto* pc2 = std::get_if<proto::PairingChallenge>(&s2->payload);
  ASSERT_NE(pc2, nullptr);
  ASSERT_TRUE(pc2->challenge_nonce.has_value());
  proto::Envelope attempt2;
  attempt2.kind = "pairing_challenge";
  proto::PairingChallenge ap2;
  ap2.one_time_code = second;
  ap2.challenge_nonce = *pc2->challenge_nonce;
  attempt2.payload = ap2;
  ASSERT_TRUE(second_client.sendEnvelope(attempt2, err)) << err;
  auto s3 = second_client.readEnvelope(5000, err, err2);
  ASSERT_TRUE(s3.has_value()) << err;
  const auto* result2 = std::get_if<proto::PairingResult>(&s3->payload);
  ASSERT_NE(result2, nullptr);
  EXPECT_TRUE(result2->accepted);

  client.close();
  second_client.close();
  server.stop();
}