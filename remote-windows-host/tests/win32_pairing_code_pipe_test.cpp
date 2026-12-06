// Win32 named-pipe transport test (HI-BOX-PAIRING-CODE-QUERY, H-FOUND).
// Created ONLY on Windows: app/Win32PairingCodePipe.cpp (and this test)
// must NOT compile on macOS. Hermetic: a TEST pipe name (never the
// production pipe — a running host is never touched or collided with), a
// fake code provider (never a real pairing code path), and bounded waits
// (the test can never hang).
//
// SAFETY (same shape as win32_power_smoke_test): no real host process is
// started or stopped; no registry or settings are touched; the only
// kernel object is a test-named pipe created and destroyed by the test
// itself. The portable request/response + mint-if-absent logic is covered
// on any host by pairing_code_query_test.

#include <gtest/gtest.h>

#ifndef _WIN32
#error "win32_pairing_code_pipe_test must only compile on Windows"
#endif

#include <string>

#include "app/Win32PairingCodePipe.hpp"

using namespace remotewindows;

namespace {

// A TEST pipe name — never the production kPairingCodePipeName, so a
// running host is never touched or collided with.
const std::wstring kTestPipe = L"\\\\.\\pipe\\rwh-pairing-code-test";

TEST(Win32PairingCodePipe, RoundTripReturnsTheCode) {
  app::Win32PairingCodePipeServer server([] { return std::string("654321"); },
                                         kTestPipe);
  std::string err;
  ASSERT_TRUE(server.start(err)) << err;
  std::string code, qerr;
  ASSERT_TRUE(app::QueryPairingCodeViaPipe(code, qerr, kTestPipe)) << qerr;
  EXPECT_EQ(code, "654321");
  server.stop();
}

TEST(Win32PairingCodePipe, RepeatedQueriesOnOneServerWork) {
  // Exercises the DisconnectNamedPipe instance reset: three sequential
  // queries on ONE server instance all succeed.
  app::Win32PairingCodePipeServer server([] { return std::string("246810"); },
                                         kTestPipe);
  std::string err;
  ASSERT_TRUE(server.start(err)) << err;
  for (int i = 0; i < 3; ++i) {
    std::string code, qerr;
    ASSERT_TRUE(app::QueryPairingCodeViaPipe(code, qerr, kTestPipe)) << qerr;
    EXPECT_EQ(code, "246810");
  }
  server.stop();
}

TEST(Win32PairingCodePipe, GarbageClientGetsNoAnswer) {
  app::Win32PairingCodePipeServer server([] { return std::string("111111"); },
                                         kTestPipe);
  std::string err;
  ASSERT_TRUE(server.start(err)) << err;
  // Raw client: connect, send garbage, then a bounded read. The server
  // must answer NOTHING (no mint, no code on a stray connect) and drop
  // the connection. Overlapped + bounded so the test can never hang.
  HANDLE pipe = CreateFileW(kTestPipe.c_str(), GENERIC_READ | GENERIC_WRITE,
                            0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED,
                            nullptr);
  ASSERT_NE(pipe, INVALID_HANDLE_VALUE);
  const char junk[] = "JUNK\n";
  OVERLAPPED wov = {};
  wov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  ASSERT_TRUE(wov.hEvent != nullptr);
  DWORD sent = 0;
  const BOOL wpending = WriteFile(pipe, junk, sizeof(junk) - 1, &sent, &wov);
  if (!wpending && GetLastError() == ERROR_IO_PENDING) {
    if (WaitForSingleObject(wov.hEvent, 2000) != WAIT_OBJECT_0)
      CancelIoEx(pipe, &wov);
    DWORD t = 0;
    GetOverlappedResult(pipe, &wov, &t, TRUE);
  }
  CloseHandle(wov.hEvent);
  // Bounded read: collect whatever (if anything) comes back.
  char buf[64] = {};
  DWORD got = 0;
  OVERLAPPED rov = {};
  rov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  ASSERT_TRUE(rov.hEvent != nullptr);
  const BOOL rpending = ReadFile(pipe, buf, sizeof(buf), &got, &rov);
  bool got_bytes = false;
  if (rpending) {
    got_bytes = got > 0;  // completed at once
  } else if (GetLastError() == ERROR_IO_PENDING) {
    if (WaitForSingleObject(rov.hEvent, 3000) == WAIT_OBJECT_0) {
      DWORD transferred = 0;
      if (GetOverlappedResult(pipe, &rov, &transferred, FALSE))
        got_bytes = transferred > 0;
    }
  }
  // pending==FALSE with a non-PENDING error == the server dropped us
  // without answering (the expected outcome for a stray connect).
  EXPECT_FALSE(got_bytes) << "a garbage client must never receive an answer";
  CloseHandle(rov.hEvent);
  CloseHandle(pipe);
  server.stop();
}

TEST(Win32PairingCodePipe, QueryWithNoServerFailsCleanly) {
  // A pipe name nobody serves: the client must fail cleanly with a
  // secret-free "host not running" error and an EMPTY code_out (a failed
  // query never learned a code).
  const std::wstring absent = L"\\\\.\\pipe\\rwh-pairing-code-test-absent";
  std::string code = "sentinel", qerr;
  EXPECT_FALSE(app::QueryPairingCodeViaPipe(code, qerr, absent));
  EXPECT_TRUE(code.empty());  // a failed query learned nothing
  EXPECT_NE(qerr.find("not running"), std::string::npos) << qerr;
}

}  // namespace