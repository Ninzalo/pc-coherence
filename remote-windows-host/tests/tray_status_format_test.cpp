// HI-BOX-GEOMETRY-AND-TRAY-FIX (#10, app/resources): the tray status
// format regression pin. The 2026-12-09 live symptom: the tray status
// MessageBox rendered the values EMPTY —
//   "Windows Host running on port  (connections: , pairing sessions: )"
// Root cause: en-US.rc IDS_STATUS_FORMAT used POSITIONAL %1/%2/%3 (a
// .NET / Qt / StringCchPrintfExS convention) while
// TrayController::showStatus (app/TrayController.cpp) formats with
// wsprintfW(text, format, (UINT)port, (UINT)connections,
// (UINT)pairing_sessions). wsprintfW understands ONLY the documented
// %[flags][width][.precision][length]conversion grammar (%u/%d/%s/...)
// — it has NO positional specifiers. "%1 (" parses as width-1 followed
// by an invalid conversion character -> the values render empty
// (undefined behavior). The underlying data was correct and live.
//
// This test reads the REAL resource file (app/resources/en-US.rc —
// plain text, no Win32 resource compile; runs on any host, house
// pattern cf. protocol_json_test.cpp reading the real test vectors)
// and pins:
//   1. no positional %N specifiers,
//   2. exactly three wsprintf conversions, all %u (the call site
//      passes three (UINT) args — arity verified by reading
//      TrayController.cpp; wsprintfW is variadic, no compile check),
//   3. a wsprintf-grammar formatter renders the three UINT args into
//      the real numbers (the exact status string).
#include <gtest/gtest.h>

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

namespace {

// Loads the IDS_STATUS_FORMAT string value from the REAL en-US.rc.
// Handles CRLF checkouts (the Windows runner).
std::optional<std::string> LoadStatusFormat() {
  const std::string path = std::string(RWH_TEST_RESOURCES_DIR) + "/en-US.rc";
  std::ifstream in(path);
  if (!in) return std::nullopt;
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.find("IDS_STATUS_FORMAT") == std::string::npos) continue;
    const auto q1 = line.find('"');
    const auto q2 = line.rfind('"');
    if (q1 == std::string::npos || q2 == std::string::npos || q2 <= q1)
      return std::nullopt;
    return line.substr(q1 + 1, q2 - q1 - 1);
  }
  return std::nullopt;
}

// A minimal wsprintf-compatible formatter over the documented wsprintf
// grammar: %[flags][width][.precision][length]conversion. flags = -+ #0
// (space); width = digits or *; precision = .digits or .*; length = h/l
// (wsprintf's subset); conversions = c d i o u x X e E f g G p s %.
// POSITIONAL specifiers (%1, %1$) are NOT part of wsprintf — that is
// StringCchPrintfExS / .NET / Qt convention. A '%' sequence that does
// not complete a valid conversion is MALFORMED: wsprintf's behavior
// there is undefined (the live symptom: the values render EMPTY). The
// model stops at the first malformed sequence and reports it (the
// conservative reading of the symptom).
struct WsprintfScan {
  std::string out;               // rendered output up to the first problem
  std::vector<char> conversions; // conversion chars of the valid sequences
  bool malformed = false;        // a '%' sequence did NOT complete
  bool unsupported = false;      // a valid conversion this renderer lacks
  size_t problem_at = 0;         // offset of the offending '%'
};

WsprintfScan ScanWsprintf(const std::string& fmt,
                          const std::vector<uint32_t>& args) {
  WsprintfScan r;
  size_t i = 0;
  size_t arg = 0;
  const size_t n = fmt.size();
  while (i < n) {
    if (fmt[i] != '%') {
      r.out += fmt[i];
      ++i;
      continue;
    }
    const size_t start = i;
    ++i;  // skip '%'
    while (i < n && std::strchr("-+ #0", fmt[i]) != nullptr) ++i;  // flags
    if (i < n && fmt[i] == '*') {  // width * (consumes an arg)
      ++arg;
      ++i;
    } else {
      while (i < n && std::isdigit(static_cast<unsigned char>(fmt[i]))) ++i;
    }
    if (i < n && fmt[i] == '.') {  // precision
      ++i;
      if (i < n && fmt[i] == '*') {
        ++arg;
        ++i;
      } else {
        while (i < n && std::isdigit(static_cast<unsigned char>(fmt[i]))) ++i;
      }
    }
    if (i < n && (fmt[i] == 'h' || fmt[i] == 'l')) ++i;  // length subset
    if (i >= n) {  // truncated sequence
      r.malformed = true;
      r.problem_at = start;
      break;
    }
    const char conv = fmt[i];
    if (conv == '%') {  // literal '%%'
      r.out += '%';
      r.conversions.push_back('%');
      ++i;
      continue;
    }
    if (std::strchr("cdiouxXeEfgGps", conv) == nullptr) {
      // e.g. "%1 (": width "1" then ' ' — NOT a conversion character.
      r.malformed = true;
      r.problem_at = start;
      break;
    }
    r.conversions.push_back(conv);
    switch (conv) {
      case 'u':
      case 'd':
      case 'i': {
        if (arg >= args.size()) {
          r.unsupported = true;
          r.problem_at = start;
          break;
        }
        r.out += std::to_string(args[arg]);
        ++arg;
        break;
      }
      case 'x':
      case 'X': {
        if (arg >= args.size()) {
          r.unsupported = true;
          r.problem_at = start;
          break;
        }
        char buf[16];
        std::snprintf(buf, sizeof(buf), conv == 'x' ? "%x" : "%X", args[arg]);
        r.out += buf;
        ++arg;
        break;
      }
      default:
        // c/s/p/e/f/g/G/o: valid for wsprintf but not used by this
        // table's status format — reported, not guessed.
        r.unsupported = true;
        r.problem_at = start;
        break;
    }
    if (r.unsupported) break;
    ++i;
  }
  return r;
}

// THE REGRESSION (#10): positional %1/%2/%3 are NOT wsprintf
// specifiers — wsprintfW renders the values EMPTY (2026-12-09 live
// symptom). The format must use ordered conversions only.
TEST(TrayStatusFormat, HasNoPositionalSpecifiers) {
  const auto f = LoadStatusFormat();
  ASSERT_TRUE(f.has_value())
      << "IDS_STATUS_FORMAT not found under " << RWH_TEST_RESOURCES_DIR;
  EXPECT_EQ(f->find("%1"), std::string::npos)
      << "positional specifier %1 — wsprintfW has no positional args";
  EXPECT_EQ(f->find("%2"), std::string::npos)
      << "positional specifier %2";
  EXPECT_EQ(f->find("%3"), std::string::npos)
      << "positional specifier %3";
}

// The format must consume EXACTLY the three (UINT) args the call site
// passes (port, connections, pairing sessions), all as %u — the
// wsprintf-correct conversion for unsigned ints.
TEST(TrayStatusFormat, UsesExactlyThreeWsprintfUnsignedConversions) {
  const auto f = LoadStatusFormat();
  ASSERT_TRUE(f.has_value())
      << "IDS_STATUS_FORMAT not found under " << RWH_TEST_RESOURCES_DIR;
  const WsprintfScan scan = ScanWsprintf(*f, {0u, 0u, 0u});  // values pinned in the test below
  EXPECT_FALSE(scan.malformed)
      << "malformed '%' sequence at offset " << scan.problem_at
      << " — wsprintfW drops/misrenders the values there (undefined)";
  ASSERT_EQ(scan.conversions.size(), 3u)
      << "the status format must consume exactly the three UINT args";
  for (const char c : scan.conversions) {
    EXPECT_EQ(c, 'u')
        << "conversion must be %u — the call site passes (UINT) args";
  }
}

// THE USER-VISIBLE PIN: formatting the real resource string with the
// three (UINT) args TrayController::showStatus passes must produce the
// REAL numbers — pre-fix the positional %1/%2/%3 rendered them EMPTY.
TEST(TrayStatusFormat, FormatsTheRealNumbersIntoTheStatusString) {
  const auto f = LoadStatusFormat();
  ASSERT_TRUE(f.has_value())
      << "IDS_STATUS_FORMAT not found under " << RWH_TEST_RESOURCES_DIR;
  const WsprintfScan scan = ScanWsprintf(*f, {47987u, 1u, 2u});
  EXPECT_FALSE(scan.malformed)
      << "malformed '%' sequence at offset " << scan.problem_at;
  EXPECT_FALSE(scan.unsupported) << "unimplemented conversion";
  EXPECT_EQ(scan.out,
            "Windows Host running on port 47987 "
            "(connections: 1, pairing sessions: 2)")
      << "the status must contain the REAL numbers — pre-fix the "
         "positional %1/%2/%3 rendered them EMPTY";
}

}  // namespace