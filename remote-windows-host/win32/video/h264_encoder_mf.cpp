// RW-H-012 (H-MEDIA): in-box Media Foundation H.264 encoder backend.
//
// Design notes (measured against SDK 10.0.26100 on the dev PC - see the
// header and docs/STATUS.md):
//  * Candidate selection BY BEHAVIOR: start() probes each in-box H.264
//    encoder MFT (activate -> unlock -> negotiate -> bounded 2-frame
//    smoke encode) and selects the first that actually PRODUCES output
//    in this process/session. Measured on the dev PC 2026-11-28
//    (RTX 5080, Win11 26H2, interactive session): the "Microsoft AVC
//    DX12 Encoder" produces valid annex-B (SEI+SPS+PPS+IDR in the
//    first access unit) from system-memory NV12 input WITH a D3D12
//    device manager set (D3D12CreateDevice works; D3D11 device
//    creation is dead - E_INVALIDARG on every adapter incl. WARP,
//    which also takes the NVIDIA MFT out: it rejects CPU input with
//    MF_E_UNSUPPORTED_D3D_TYPE). Intel QSV: START_OF_STREAM fails or
//    dead NO_SAMPLE state; the sync MSH264 shim: 0 bytes across 9
//    probe variants. A failed start is therefore honest (the pipeline
//    reports "start_failed") instead of a silent zero-byte stream.
//  * Candidate fail discipline: any failure AFTER START_OF_STREAM
//    sends MFT_MESSAGE_NOTIFY_END_OF_STREAM + bounded drain before
//    the MFT is released. Measured: releasing a started NVIDIA MFT
//    without that teardown kills the process (0xC0000409, driver
//    fault); with it the same sequence survives (probe exit 0).
//  * HI-BOX-ENCODER-SYNC-FALLBACK (2026-12-07): the in-box software
//    "H264 Encoder MFT" (mfh264enc.dll) is a SYNC transform — QI for
//    IMFMediaEventGenerator answers E_NOINTERFACE (0x80004002) even
//    though negotiation fully succeeds. It is now adopted and driven
//    via synchronous ProcessInput/ProcessOutput polling (probe-
//    verified: 47 outputs / 30574 bytes / valid Annex-B IDR+SPS+PPS
//    first AU, in session 0 AND interactive); its smoke burst is 24
//    frames because it buffers ~18 inputs of lookahead before the
//    first output. The async event-model path for the hardware MFTs
//    is unchanged.
//  * HI-BOX-SPARSE-STREAM-FLUSH (2026-12-11): setupMft sets
//    MF_LOW_LATENCY=TRUE on EVERY candidate before the media types.
//    Measured against the real software MFT on this PC: the ~18-input
//    lookahead collapses to ONE input (1 fed frame -> 1 access unit
//    with in-band SPS/PPS + IDR, 2640 bytes at 320x200), which is what
//    makes a SPARSE stream (a static window's initial composite, or an
//    interaction frame after an idle gap) deliver at all — pre-fix such
//    a stream emitted NOTHING until ~18 further inputs or teardown.
//    CODECAPI low-latency/real-time are NOT supported by that MFT
//    (SetValue E_NOTIMPL) and MFT_MESSAGE_COMMAND_DRAIN re-primes the
//    lookahead, so the attribute is the fix; the 24-frame sync smoke
//    burst stays as a conservative envelope (harmless under 1:1).
//  * Output layout (pinned to the merged client decode pipeline,
//    remote-windows-client/Sources/RemoteWindowsApp/Video/VideoPipeline.swift:
//    10-16, 131-166, 226, 277-282): annex-B access unit per EncodedFrame;
//    SPS+PPS in-band in the first keyframe access unit; 3- and 4-byte
//    start codes both accepted client-side; the client converts to AVCC
//    itself. No host-side re-framing: the framing layer
//    (media/media_framing.hpp:16-21) carries the payload opaque.
//  * On-demand keyframe: MFT_MESSAGE_COMMAND_FLUSH (mftransform.h, SDK
//    26100) + best-effort CODECAPI_AVEncVideoForceKeyFrame attribute.
//    After a mid-stream flush the MFT restarts the stream, so the next
//    encoded frame is an IDR with fresh in-band SPS/PPS.
//  * No detached threads (RW-H-013 lesson): all MFT calls run on the
//    calling thread; the only foreign entry point is the MFT's async
//    callback, which only touches a critical-section-guarded slot.
//
// Win32/MSVC only - NOT RUN on macOS by design (AGENTS.md).

#include "win32/video/h264_encoder_mf.hpp"

#include "core/encoder_candidates.hpp"
#include "core/encoder_fallback.hpp"
#include "core/encoder_geometry.hpp"
#include "core/nv12_convert.hpp"

#include <mferror.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mftransform.h>
#include <d3d11.h>
#include <d3d12.h>
#include <codecapi.h>
#include <icodecapi.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <utility>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

namespace remotewindows::win32 {
namespace {

using core::CapturedFrame;
using core::EncodedFrame;

constexpr HRESULT kMfNotAccepting = static_cast<HRESULT>(0xC00D36B5);

// Internal sentinel: "bounded pump timed out, no output sample". NOT an
// MFT HRESULT (MF_E_NOTFOUND was removed from mferror.h in SDK 26100;
// MF_E_NOT_FOUND 0xC00D36D5 is a different, unrelated status).
constexpr HRESULT kNoSample = static_cast<HRESULT>(0x00E00001);

// MF_E_TRANSFORM_NEED_MORE_INPUT (0xC00D6D72): a SYNC software encoder
// with input lookahead answers ProcessOutput with this while it buffers
// inputs before its first output — keep polling, NOT an error
// (probe-verified on the dev PC 2026-12-07, C:\rwh\mf_probe.cpp
// drain_sync: 47 outputs / 30574 bytes / valid Annex-B IDR+SPS+PPS
// first AU). Hardcoded like kMfNotAccepting (SDK constant churn; the
// probe hardcodes it too).
constexpr HRESULT kMfNeedMoreInput = static_cast<HRESULT>(0xC00D6D72);

// Internal sentinel (same convention as kNoSample — NOT an MFT
// HRESULT): the sync drain gave up after repeated hard ProcessOutput
// results (the probe's drain_sync fails<5 cap).
constexpr HRESULT kSyncDrainFailed = static_cast<HRESULT>(0x00E00002);

DWORD now_ms() {
  return static_cast<DWORD>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

// Pack a (num, den) ratio into the SDK 26100 MF_MT_FRAME_RATE format:
// packed UINT64 (num << 32 | den). The classic MFVideoFrameRate{N,D}
// GUIDs are ABSENT from SDK 26100 headers; the probe phase negotiated
// successfully with this packed form (verified on both working MFTs).
UINT64 pack_rate(UINT32 num, UINT32 den) {
  return (static_cast<UINT64>(num) << 32) | den;
}

UINT32 clamp_fps(UINT32 fps) {
  if (fps == 0) return 30;
  return std::min<UINT32>(std::max<UINT32>(fps, 1), 120);
}

// Bitrate heuristic: ~0.04 bpp, clamped to [200k, 8M] bps.
UINT32 bitrate_heuristic(uint32_t w, uint32_t h, uint32_t fps) {
  const uint64_t bps = static_cast<uint64_t>(w) * h * fps * 4 / 100;
  return static_cast<UINT32>(
      std::min<uint64_t>(std::max<uint64_t>(bps, 200000), 8000000));
}

// HI-BOX-NO-VIDEO-FIX (Fix 6): process-scoped candidate smoke cache.
// The behavior smoke (tryCandidate) runs AT MOST ONCE per candidate
// name per process — the dead/alive state is machine state, stable
// within a host-process lifetime (a restart re-probes). Bounded leak:
// one smoke COM set per candidate per process (leakSetup below).
// Guarded because start() runs on the manager thread (first start) and
// the session worker thread (recycles); a concurrent first smoke of
// the same candidate is harmless (bounded duplicate, identical result).
struct SmokeCacheEntry {
  bool ok = false;
  std::string detail;  // reject token when !ok
};
struct SmokeCache {
  std::mutex mu;
  std::map<std::string, SmokeCacheEntry> entries;
};
SmokeCache& candidateSmokeCache() {
  static SmokeCache c;
  return c;
}

// Annex-B scan: does the access unit contain an IDR slice (NAL type 5)?
// Accepts 3- and 4-byte start codes (the client accepts both too).
bool has_idr_nal(const uint8_t* p, size_t n) {
  for (size_t i = 0; i + 4 <= n; i++) {
    if (p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 1 &&
        (p[i + 3] & 0x1F) == 5) {
      return true;
    }
    if (i + 4 < n && p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 0 &&
        p[i + 3] == 1 && (p[i + 4] & 0x1F) == 5) {
      return true;
    }
  }
  return false;
}

// Does the access unit carry SPS(7) and PPS(8) in-band? The client
// requires both in the FIRST keyframe (VideoPipeline.swift:159-166).
bool has_sps_pps_nals(const uint8_t* p, size_t n) {
  bool sps = false, pps = false;
  for (size_t i = 0; i + 4 <= n && !(sps && pps); i++) {
    if (p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 1) {
      const uint32_t t = p[i + 3] & 0x1F;
      if (t == 7) sps = true;
      if (t == 8) pps = true;
    } else if (i + 4 < n && p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 0 &&
               p[i + 3] == 1) {
      const uint32_t t = p[i + 4] & 0x1F;
      if (t == 7) sps = true;
      if (t == 8) pps = true;
    }
  }
  return sps && pps;
}

// BT.601 limited-range BGRA -> NV12 conversion (the MFT's input type):
// extracted to core/nv12_convert.hpp (HI-BOX-ENCODE-CRASH-FIX-V2) so the
// pure arithmetic — and its buffer-sizing fix for ODD width/height (the
// 2026-12-06 rwh-host 0xC0000374 encode crash) — is unit-testable on any
// host (tests/nv12_convert_test.cpp). encodeFrame calls
// core::bgra_to_nv12; the conversion stays free of Win32/MF dependencies.

// Build one NV12 input sample; returns an added ref on success.
HRESULT make_nv12_sample(uint32_t w, uint32_t h, uint32_t fps, uint64_t seq,
                         const std::vector<uint8_t>& nv12,
                         IMFSample** out) {
  IMFMediaBuffer* buf = nullptr;
  if (FAILED(MFCreateMemoryBuffer(static_cast<DWORD>(nv12.size()), &buf)))
    return E_OUTOFMEMORY;
  BYTE* pp = nullptr;
  DWORD ml = 0, cl = 0;
  if (SUCCEEDED(buf->Lock(&pp, &ml, &cl)) && pp) {
    memcpy(pp, nv12.data(), nv12.size());
    buf->Unlock();
  } else {
    buf->Release();
    return E_FAIL;
  }
  buf->SetCurrentLength(static_cast<DWORD>(nv12.size()));
  IMFSample* sample = nullptr;
  if (FAILED(MFCreateSample(&sample))) {
    buf->Release();
    return E_OUTOFMEMORY;
  }
  sample->AddBuffer(buf);
  buf->Release();
  sample->SetSampleTime(static_cast<LONGLONG>(10000000 / fps) *
                        static_cast<LONGLONG>(seq));
  sample->SetSampleDuration(static_cast<LONGLONG>(10000000 / fps));
  *out = sample;
  return S_OK;
}

// Copy a contiguous sample's bytes into a vector (for NAL scanning /
// delivery). Returns false if the sample is empty or not contiguous.
bool sample_bytes(IMFSample* sample, std::vector<uint8_t>* out) {
  DWORD len = 0;
  if (FAILED(sample->GetTotalLength(&len)) || len == 0) return false;
  out->resize(len);
  IMFMediaBuffer* rb = nullptr;
  if (FAILED(sample->ConvertToContiguousBuffer(&rb)) || !rb) return false;
  BYTE* d = nullptr;
  DWORD ml = 0, cl = 0;
  bool ok = false;
  if (SUCCEEDED(rb->Lock(&d, &ml, &cl)) && d) {
    memcpy(out->data(), d, std::min<DWORD>(len, cl));
    rb->Unlock();
    ok = true;
  }
  rb->Release();
  return ok;
}

// Pull ONE ready output sample through the bounded event loop, WITHOUT
// delivering it (smoke phase). Measured MFT behavior: ProcessOutput
// returns S_OK with pSample==NULL (NO_SAMPLE) when the MFT is not
// ready — that is not an error; the next event will say. Ticking or
// re-calling ProcessOutput in that state corrupts the MFT.
HRESULT pull_one_output(IMFTransform* t, IMFMediaEventGenerator* gen,
                        EventSink* sink, DWORD deadline_ms,
                        IMFSample** out_sample) {
  *out_sample = nullptr;
  while (now_ms() < deadline_ms) {
    DWORD wr = WaitForSingleObject(sink->have_event(), 25);
    if (wr != WAIT_OBJECT_0) continue;  // silence: wait until deadline
    IMFAsyncResult* ar = sink->take_pending();
    if (!ar) continue;
    IMFMediaEvent* ev = nullptr;
    HRESULT he = gen->EndGetEvent(ar, &ev);
    ar->Release();
    // Every consumed event must be replaced with a fresh BeginGetEvent
    // BEFORE this function returns, or the MFT's next event has no
    // registered callback. Measured 2026-11-28 (Microsoft AVC DX12,
    // dev PC): the old code re-armed only at the loop tail, so the
    // S_OK early-return below left the subscription dead after the
    // smoke's first sample — no events were ever delivered again, the
    // MFT looked "stalled", and releasing it in that state killed the
    // host process (exit 3). Re-arm here, right after EndGetEvent.
    if (SUCCEEDED(he) && FAILED(gen->BeginGetEvent(sink, nullptr))) {
      if (ev) ev->Release();
      return E_FAIL;  // the event stream is gone
    }
    if (FAILED(he)) return he;
    if (!ev) continue;
    DWORD met = 0;
    ev->GetType(&met);
    HRESULT status = S_OK;
    ev->GetStatus(&status);
    if (met == static_cast<DWORD>(METransformHaveOutput)) {
      IMFSample* oSample = nullptr;
      MFCreateSample(&oSample);
      IMFMediaBuffer* oBuf = nullptr;
      MFCreateMemoryBuffer(8 * 1024 * 1024, &oBuf);
      oSample->AddBuffer(oBuf);
      oBuf->Release();
      MFT_OUTPUT_DATA_BUFFER odb;
      memset(&odb, 0, sizeof(odb));
      odb.dwStreamID = 0;
      odb.pSample = oSample;
      DWORD ost = 0;
      HRESULT ho = t->ProcessOutput(0, 1, &odb, &ost);
      if (SUCCEEDED(ho) && odb.pSample) {
        IMFSample* rs = odb.pSample;
        if (rs != oSample) oSample->Release();
        ev->Release();
        *out_sample = rs;
        return S_OK;  // subscription re-armed above
      }
      oSample->Release();  // S_OK + NO_SAMPLE: keep waiting
    } else if (met == static_cast<DWORD>(MEError)) {
      ev->Release();
      return (status == S_OK) ? E_FAIL : status;
    }
    // METransformNeedInput etc.: nothing to feed from here.
    ev->Release();
  }
  return kNoSample;  // bounded timeout, no sample
}

// HI-BOX-ENCODER-SYNC-FALLBACK: synchronous single-output poll for
// SYNC MFTs (the in-box software "H264 Encoder MFT" — no event model;
// QI(IMFMediaEventGenerator) = E_NOINTERFACE). Mirrors the probe's
// VERIFIED drain_sync (C:\rwh\mf_probe.cpp, dev PC 2026-12-07):
//   S_OK + sample   -> *out_sample set (caller releases)
//   deadline hit    -> kMfNeedMoreInput (keep polling; the software
//                      encoder buffers ~18 inputs of lookahead before
//                      its first output)
//   5 hard results  -> kSyncDrainFailed (S_OK with a NULL sample
//                      counts as hard, exactly as the probe's
//                      drain_sync did; NEED_MORE_INPUT never does).
//                      Like kNoSample this is NOT a FAILED() HRESULT
//                      — callers must check for it explicitly.
// Note: the async path's "re-calling ProcessOutput in the NO_SAMPLE
// state corrupts the MFT" warning does NOT apply here — the probe
// polled the sync MFT with exactly this loop and produced 47 valid
// outputs. All waits bounded by deadline_ms; the caller owns the
// outer bound.
HRESULT pull_one_output_sync(IMFTransform* t, DWORD deadline_ms,
                             IMFSample** out_sample) {
  *out_sample = nullptr;
  int fails = 0;  // hard results since the last output (probe: <5 cap)
  while (now_ms() < deadline_ms && fails < 5) {
    IMFSample* os = nullptr;
    if (FAILED(MFCreateSample(&os))) return E_OUTOFMEMORY;
    IMFMediaBuffer* ob = nullptr;
    if (FAILED(MFCreateMemoryBuffer(8 * 1024 * 1024, &ob))) {
      os->Release();
      return E_OUTOFMEMORY;
    }
    os->AddBuffer(ob);
    ob->Release();
    MFT_OUTPUT_DATA_BUFFER odb;
    memset(&odb, 0, sizeof(odb));
    odb.dwStreamID = 0;
    odb.pSample = os;
    DWORD ost = 0;
    const HRESULT ho = t->ProcessOutput(0, 1, &odb, &ost);
    if (SUCCEEDED(ho) && odb.pSample) {
      IMFSample* rs = odb.pSample;
      if (rs != os) os->Release();  // defensive (AddBuffer takes ownership)
      *out_sample = rs;
      return S_OK;
    }
    os->Release();  // S_OK + NO_SAMPLE: keep polling (bounded)
    if (ho != kMfNeedMoreInput) ++fails;  // hard result (probe semantics)
    Sleep(ho == kMfNeedMoreInput ? 10 : 5);  // probe's drain_sync cadence
  }
  return fails >= 5 ? kSyncDrainFailed : kMfNeedMoreInput;
}

// HI-BOX-NO-VIDEO-FIX-V5: ONE ProcessOutput attempt, no polling, no
// sleep — the cost model for the continuous-feed pump. The software
// MFT's steady state is ~1 ready output per fed frame; this returns
// it immediately, and when nothing is ready it returns in ~0.1-1 ms
// (the probe-verified single-attempt poll; pull_one_output_sync's
// Sleep(10)/deadline cadence is for bounded DRAINS, not for a pump
// that must fit inside a 33 ms feed budget). Returns the sample on
// S_OK+sample (caller releases); the underlying HRESULT otherwise
// (kMfNeedMoreInput / kSyncDrainFailed-style hard results included).
HRESULT pull_ready_output_once(IMFTransform* t, IMFSample** out_sample) {
  *out_sample = nullptr;
  IMFSample* os = nullptr;
  if (FAILED(MFCreateSample(&os))) return E_OUTOFMEMORY;
  IMFMediaBuffer* ob = nullptr;
  if (FAILED(MFCreateMemoryBuffer(8 * 1024 * 1024, &ob))) {
    os->Release();
    return E_OUTOFMEMORY;
  }
  os->AddBuffer(ob);
  ob->Release();
  MFT_OUTPUT_DATA_BUFFER odb;
  memset(&odb, 0, sizeof(odb));
  odb.dwStreamID = 0;
  odb.pSample = os;
  DWORD ost = 0;
  const HRESULT ho = t->ProcessOutput(0, 1, &odb, &ost);
  if (SUCCEEDED(ho) && odb.pSample) {
    IMFSample* rs = odb.pSample;
    if (rs != os) os->Release();  // defensive (AddBuffer takes ownership)
    *out_sample = rs;
    return S_OK;
  }
  os->Release();
  return ho;
}

// LEAK teardown for a SMOKED candidate (HI-BOX-NO-VIDEO-FIX Fix 6):
// EOS + bounded drain (quiesce the MFT's worker thread), then LEAK the
// whole COM set — deliberately NOT released. Measured fault model: the
// second-instance fault requires a previously RELEASED MFT instance in
// the process (the 2026-12-01 throwaway-smoke sequence — see the
// candidate-selection comment in startInner); a leaked predecessor + a
// fresh instance is measured green (the stop() wedge-leak path leaks
// the same set, bounded). One set per candidate per process.
void leakSetup(MftSetup* s) {
  if (s->t && s->started) {
    (void)s->t->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
    IMFSample* o = nullptr;
    if (s->gen && s->sink)
      (void)pull_one_output(s->t, s->gen, s->sink, now_ms() + 2000, &o);
    if (o) o->Release();
  }
  // Deliberately leaked: the added refs on t/gen/attrs/mgr/dev12/
  // out/in/sink stay held. Null the struct so no caller double-releases.
  s->t = nullptr;
  s->gen = nullptr;
  s->attrs = nullptr;
  s->mgr = nullptr;
  s->dev12 = nullptr;
  s->out = nullptr;
  s->in = nullptr;
  s->sink = nullptr;
  s->started = false;
}

// Bounded teardown of a stream that has already been STARTED:
// send END_OF_STREAM, drain briefly, and stop. Measured on the dev
// PC (NVIDIA H.264 MFT, interactive session, 2026-11-28): releasing
// a started MFT WITHOUT this teardown kills the host process (
// 0xC0000409 STATUS_STACK_BUFFER_OVERRUN, a driver fault in the
// NVIDIA MFT destructor); with END_OF_STREAM first the same
// sequence survives cleanly (probe: endofstream S_OK, drain 0
// bytes, release, process exit 0).
void tear_down_started_stream(IMFTransform* t,
                              IMFMediaEventGenerator* gen,
                              EventSink* sink) {
  if (!t) return;
  (void)t->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
  DWORD d = now_ms() + 300;
  int idle = 0;  // consecutive 100 ms windows with no new event
  while (now_ms() < d && idle < 2) {
    IMFSample* o = nullptr;
    HRESULT hr = pull_one_output(t, gen, sink, now_ms() + 100, &o);
    if (hr == S_OK) {
      if (o) o->Release();
      idle = 0;
    } else {
      ++idle;
    }
  }
}

}  // namespace

// --------------------------------------------------------------- EventSink

EventSink::EventSink() {
  have_ev_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);  // auto-reset
  InitializeCriticalSection(&cs_);
}

EventSink::~EventSink() {
  for (IMFAsyncResult* ar : pending_) {
    if (ar) ar->Release();
  }
  DeleteCriticalSection(&cs_);
  if (have_ev_) CloseHandle(have_ev_);
}

HRESULT EventSink::QueryInterface(REFIID riid, void** pp) {
  if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFAsyncCallback)) {
    *pp = static_cast<IUnknown*>(this);
    AddRef();
    return S_OK;
  }
  *pp = nullptr;
  return E_NOINTERFACE;
}

ULONG EventSink::AddRef() {
  return static_cast<ULONG>(InterlockedIncrement(&ref_));
}

ULONG EventSink::Release() {
  LONG r = InterlockedDecrement(&ref_);
  if (r == 0) delete this;
  return static_cast<ULONG>(r);
}

// SDK 26100 vtable (mfobjects.h): GetParameters + Invoke.
// QUEUE: MFASYNC_CALLBACK_QUEUE_MULTITHREADED (measured value 5,
// mfobjects.h:4060-4068) - the callback lands on an MF worker thread;
// no message pump needed. Measured: MFASYNC_CALLBACK_QUEUE_STANDARD
// (1) on a bare MTA thread (no pump) never delivered Invoke, so the
// smoke encode always timed out ("no_output_in_smoke") even with a
// working NVIDIA MFT - the queue had to be MULTITHREADED.
HRESULT EventSink::GetParameters(DWORD* flags, DWORD* queue) {
  if (flags) *flags = 0;
  if (queue) *queue = MFASYNC_CALLBACK_QUEUE_MULTITHREADED;
  return S_OK;
}

HRESULT EventSink::Invoke(IMFAsyncResult* ar) {
  // Runs on an MF worker thread, called from inside the MFT: a C++
  // exception escaping here terminates the whole process outside any
  // of our handlers. Contain it (measured 2026-11-28, exit 3).
  HRESULT hr = S_OK;
  try {
    EnterCriticalSection(&cs_);
    if (ar) {
      ar->AddRef();  // hand a ref to the pump thread
      pending_.push_back(ar);
    }
    LeaveCriticalSection(&cs_);
  } catch (...) {
    hr = E_FAIL;
  }
  if (SUCCEEDED(hr) && have_ev_) SetEvent(have_ev_);
  return hr;
}

HANDLE EventSink::have_event() const { return have_ev_; }

IMFAsyncResult* EventSink::take_pending() {
  EnterCriticalSection(&cs_);
  IMFAsyncResult* ar = pending_.empty() ? nullptr : pending_.front();
  if (ar) pending_.erase(pending_.begin());
  LeaveCriticalSection(&cs_);
  return ar;
}

// ------------------------------------------------------------- MfH264Encoder

MfH264Encoder::MfH264Encoder(std::string window_id,
                             core::IEncodedFrameConsumer& sink,
                             uint32_t initial_frame_seq)
    : window_id_(std::move(window_id)), sink_(sink),
      // HI-BOX-NO-VIDEO-FIX-V5: seed the output frame_seq counter so
      // a re-established MFT continues the stream's sequence instead
      // of restarting at 0 (the reset starved the MediaServer
      // gap-drop: see the header comment).
      out_frame_seq_(initial_frame_seq) {
  InitializeCriticalSection(&q_cs_);
  q_cs_inited_ = true;
}

MfH264Encoder::~MfH264Encoder() {
  stop();
  // Lifecycle invariant (HI-BOX-ENCODE-CRASH-FIX): the D3D12 device +
  // DXGI device manager may be released here ONLY when stop() released
  // the MFT COM set (releaseOwned() ran the non-leak path). When
  // wedged_leaked_ is set, stop() LEAKED the whole COM set — including
  // the MFT, whose async worker thread (spawned at START_OF_STREAM)
  // may still reference the D3D12 device through the device manager
  // (the manager holds the device; the MFT holds the manager). The
  // device therefore leaks TOGETHER with the leaked MFT so it outlives
  // any leaked MFT worker thread. Releasing it while the leaked MFT
  // is still alive is a use-after-free of D3D12/DXGI objects — the
  // 2026-12-06 live crash (event 1000, 0xc0000374
  // STATUS_HEAP_CORRUPTION in ntdll, DETECTED at the next NV12
  // allocation on the capture worker, ~6 s after the first encode).
  // This replaces the pre-fix comment's premise ("stop() released the
  // MFT last"): since RW-H-012 (58e9978, 2026-12-01) stop() leaks the
  // COM set in BOTH branches — the measured caller-driven-release AV
  // (the 2026-12-01 comment in stop()'s clean branch below, and the
  // D3D12 comment in releaseOwned() below) applies to the clean
  // branch too — so the old UNCONDITIONAL release here freed the
  // device under a leaked (still-alive) MFT. Bounded growth: one
  // device pair per stopped encoder session — the same rate as the
  // already-documented COM-set leak (one session = one 8-frame batch
  // under PacedMfH264Encoder; see that file's LEAK MODEL header).
  // The paths that still release here: the encoder was never started,
  // or its MFT died (dead_) before stop() — releaseOwned() released
  // the COM set, so no leaked MFT worker can reference the device.
  //
  // HI-BOX-NO-VIDEO-FIX-V2: guarded. A destructor is noexcept: a C++
  // exception from a COM release here (the documented exit-3 family on
  // this PC — releaseOwned()'s 2026-11-28 note) would std::terminate
  // the process with no gtest verdict. The all-fail start path reaches
  // this destructor with d3d_mgr_/d3d12_ SET (the MS-AVC candidate
  // created the pair and sent it to its MFT via SET_D3D_MANAGER before
  // that MFT failed negotiation and was released) — one of the
  // unguarded sites in the 2026-12-06 runner's crash window
  // (MediaE2E). Contain a throw and LEAK the pair (bounded: one device
  // pair per encoder instance that never started) — the
  // releaseOwned() discipline. The handle is nulled either way so a
  // double release is impossible.
  if (!wedged_leaked_) {
    if (d3d_mgr_) {
      try {
        d3d_mgr_->Release();
      } catch (...) {
        // Leaked by design (bounded).
      }
      d3d_mgr_ = nullptr;
    }
    if (d3d12_) {
      try {
        d3d12_->Release();
      } catch (...) {
        // Leaked by design (bounded).
      }
      d3d12_ = nullptr;
    }
  }
  if (q_cs_inited_) DeleteCriticalSection(&q_cs_);
}

void MfH264Encoder::releaseOwned() {
  // A wedged MFT can throw C++ across the COM boundary on release
  // (measured 2026-11-28: releasing a stalled Microsoft AVC DX12 MFT
  // killed the host process — exit 3, no WER record). Catch-all: drop
  // the handles and leak the objects (bounded: one set per encoder
  // session) instead of dying. If stop() already marked a wedged set
  // (wedged_leaked_) there is nothing to release — releasing it would
  // terminate the process.
  if (!wedged_leaked_) {
    try {
      // Consume any events still queued so the MFT holds no pending
      // callback operation before it is released.
      if (event_sink_ && gen_) {
        for (int guard = 0; guard < 64; guard++) {
          IMFAsyncResult* ar = event_sink_->take_pending();
          if (!ar) break;
          IMFMediaEvent* ev = nullptr;
          if (SUCCEEDED(gen_->EndGetEvent(ar, &ev))) {
            if (ev) ev->Release();
          }
          ar->Release();
        }
      }
      if (event_sink_) {
        event_sink_->Release();  // our ref; MFT holds its own ref
        event_sink_ = nullptr;
      }
      if (gen_) {
        gen_->Release();
        gen_ = nullptr;
      }
      if (out_type_) {
        out_type_->Release();
        out_type_ = nullptr;
      }
      if (in_type_) {
        in_type_->Release();
        in_type_ = nullptr;
      }
      if (mft_attrs_) {
        mft_attrs_->Release();
        mft_attrs_ = nullptr;
      }
      // D3D12 device/manager are SHARED instance members (created once,
      // reused across setups). Do NOT release them here: the MFT holds
      // a ref (via the DXGI device manager), and releasing OUR ref
      // before the MFT means the MFT's destruction frees the device
      // while its async worker thread may still be using it
      // (measured 2026-12-01: AV in mft_->Release(), exit 3). Keep our
      // ref so the device survives the MFT's teardown (one device per
      // instance, reused by the next start()).
      if (mft_) {
        mft_->Release();
        mft_ = nullptr;
      }
    } catch (...) {
      // The MFT object (and possibly a few companions) leak; everything
      // else in this instance is either released above or raw state.
      mft_ = nullptr;
      gen_ = nullptr;
      event_sink_ = nullptr;
      mft_attrs_ = nullptr;
      out_type_ = nullptr;
      in_type_ = nullptr;
      d3d_mgr_ = nullptr;
      d3d12_ = nullptr;
    }
  }
  input_seqs_.clear();
  flush_pending_ = false;
  streaming_ = false;
  sync_mft_ = false;  // HI-BOX-ENCODER-SYNC-FALLBACK: no adopted MFT
}

void MfH264Encoder::stop() {
  if (!started_) return;
  // CALLER-DRIVEN (RW-H-013 lesson + 2026-11-28 incident fix): the
  // backend owns NO thread, so there is no pump thread to join. The
  // calling thread is the only MFT caller from here on. A wedged MFT
  // can hard-stall mid-stream and releasing it from an MFT worker
  // thread terminates the host process (exit 3, no WER event); the
  // pump-thread design's bounded join was a 4-minute hang on a wedged
  // MFT, so stop() does no join and relies on the wedge-leak below.
  if (!dead_ && mft_) {
    bool pending = false;
    EnterCriticalSection(&q_cs_);
    pending = !input_seqs_.empty();
    LeaveCriticalSection(&q_cs_);
    const bool wedged = pending && last_output_ms_ != 0 &&
                        now_ms() - last_output_ms_ > 10000;
    if (wedged) {
      // Measured 2026-11-28 (Microsoft AVC DX12, dev PC, 4/4 runs):
      // the MFT can HARD-STALL mid-stream (no MEError, no events,
      // input still pending) and releasing a wedged MFT terminates
      // the process. On a wedge the owned COM set is leaked (bounded:
      // one set per wedged session) instead of released; the session
      // is unusable either way, and the leak is the only teardown
      // that does not kill the host.
      wedged_leaked_ = true;
      sink_.onEncoderError(window_id_, "encoder_wedged_leaked");
    } else {
      // End of stream + bounded drain (probe7e clean release: all
      // outputs consumed, EOS, drain, release, process exit 0).
      try {
        mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
        pumpUntil(2000);
      } catch (...) {
        markMftAbort();
      }
      // RW-H-012 2026-12-01 (interactive session, Microsoft AVC DX12,
      // Win11 26H2 build 26300): releasing this MFT after a caller-driven
      // encode+drain FAULTS the host (SEH 0xc0000005 / std::terminate,
      // exit 3, no WER) — the MFT's async worker thread races its own
      // destruction (measured: the AV is in mft_->Release() itself,
      // independent of the companion release order and of whether the
      // D3D12 device is kept alive). The throwaway smoke MFT (pulled via
      // pull_one_output, caller idle at release) tears down cleanly, so
      // the fault is specific to the caller-driven pump lifecycle. The
      // wedge-leak (do not release the owned COM set) is the only
      // teardown that does not kill the host: bounded — one MFT set per
      // encoder session. The session is over either way (stop() is
      // terminal); the app layer recreates the encoder on the next
      // session/size change.
      wedged_leaked_ = true;
    }
  }
  releaseOwned();
  started_ = false;
  if (com_inited_here_ && GetCurrentThreadId() == com_thread_id_) {
    CoUninitialize();
    com_inited_here_ = false;
  }
}

bool MfH264Encoder::start(uint32_t width, uint32_t height,
                          uint32_t fps_hint) {
  if (started_) return true;
  try {
    return startInner(width, height, fps_hint);
  } catch (...) {
    // MFT exception during candidate negotiation / adoption: contain
    // it, tear down whatever was adopted, report the failure.
    markMftAbort();
    releaseOwned();
    started_ = false;
    // HI-BOX-ENC-FIX (C): the exception unwound before startInner could
    // record the per-candidate detail — name it so the file log can
    // distinguish a C++ exception from a clean setup failure.
    start_detail_ = "mft_cxx_exception";
    if (com_inited_here_ && GetCurrentThreadId() == com_thread_id_) {
      CoUninitialize();
      com_inited_here_ = false;
    }
    return false;
  }
}

bool MfH264Encoder::startInner(uint32_t width, uint32_t height,
                               uint32_t fps_hint) {
  if (started_) return true;
  if (width == 0 || height == 0) {
    start_detail_ = "invalid_geometry";
    return false;
  }
  // HI-BOX-NO-VIDEO-FIX-V3 (Fix 3): normalize the DECLARED geometry to
  // EVEN before any media-type construction. Live DIAG 2026-12-07: the
  // UGREEN main's visible rect was 913x607 (odd x odd); the raw
  // geometry flowed into MF_MT_FRAME_SIZE / MF_MT_DEFAULT_STRIDE and
  // the in-box 4:2:0 H.264 MFTs rejected it (Microsoft AVC DX12:
  // negotiate_failed=C00D3702 MF_E_OUT_OF_RANGE; H264 Encoder MFT:
  // negotiate_failed=C00D36B4 MF_E_INVALIDMEDIATYPE) while the same
  // binaries pass in isolation at even sizes. PAD, never crop (see
  // core/encoder_geometry.hpp): the declared geometry is even_up of
  // the input, and encodeFrame pads the fed NV12 to match — the
  // declared media type == the ACTUAL fed buffers. Rebinding the
  // parameters here keeps EVERY downstream consumer (the candidate
  // loop's smoke + the production setupMft call) on the normalized
  // geometry.
  width = core::even_up(width);
  height = core::even_up(height);
  width_ = width;
  height_ = height;
  fps_ = clamp_fps(fps_hint);

  if (!com_inited_here_) {
    if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
      com_inited_here_ = true;
      com_thread_id_ = GetCurrentThreadId();
    }
    // Else: COM already initialized on this thread (any mode is fine —
    // the async MFT event model needs no message pumping).
  }

  MFT_REGISTER_TYPE_INFO filter;
  memset(&filter, 0, sizeof(filter));
  filter.guidMajorType = MFMediaType_Video;
  filter.guidSubtype = MFVideoFormat_H264;
  IMFActivate** arr = nullptr;
  UINT32 count = 0;
  HRESULT he = MFTEnum2(MFT_CATEGORY_VIDEO_ENCODER,
                        MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT |
                            MFT_ENUM_FLAG_HARDWARE,
                        nullptr, &filter, nullptr, &arr, &count);
  if (FAILED(he) || !arr) {
    // HI-BOX-ENCODE-CRASH-FIX: name the failure — before this fix this
    // early return left start_detail_ EMPTY, so a failed start() could
    // reach the file log as capture.encoder_start_failed detail=""
    // (the 2026-12-06 live run). The token carries the MFTEnum2
    // HRESULT (0x00000000 = the S_OK-but-null-array case).
    char buf[64];
    snprintf(buf, sizeof(buf), "mft_enum_failed 0x%08X",
             static_cast<unsigned>(he));
    start_detail_ = buf;
    return false;
  }

  // Measured on the dev PC 2026-11-28 (SDK 26100, Win11 26H2, RTX 5080):
  // the NVIDIA MFT activates and negotiates, rejects system-memory NV12
  // input (MF_E_UNSUPPORTED_D3D_TYPE) after START_OF_STREAM — it wants
  // D3D11-texture input, and D3D11 device creation is dead on this PC
  // (E_INVALIDARG on every adapter incl. WARP). Worse, releasing that
  // MFT after the START_OF_STREAM + rejected-input sequence crashes the
  // host process (unpreventable from client code). Fatal AND
  // non-functional here: skipped by name — the behavior smoke cannot
  // reject it safely.
  struct Cand {
    IMFActivate* act;
    std::string name;
  };
  std::vector<Cand> order;
  for (UINT32 i = 0; i < count; i++) {
    LPWSTR nm = nullptr;
    UINT32 nlen = 0;
    if (FAILED(arr[i]->GetAllocatedString(MFT_FRIENDLY_NAME_Attribute, &nm,
                                          &nlen)) ||
        !nm) {
      continue;
    }
    std::string name(nlen, '\0');
    for (UINT32 k = 0; k < nlen; k++) name[k] = static_cast<char>(nm[k]);
    CoTaskMemFree(nm);
    // HI-BOX-NO-VIDEO-FIX (Fix 5): keep EVERY enumerated H.264
    // encoder MFT except the measured-fatal NVIDIA one (the pure
    // rule, core::isKeptEncoderCandidate). The previous filter also
    // dropped every other activatable candidate — "H264 Encoder MFT"
    // among them (the 2026-12-06 DIAG's third candidate) — so a
    // working fallback could never be reached after the preferred
    // ones died.
    if (!core::isKeptEncoderCandidate(name)) continue;
    order.push_back({arr[i], std::move(name)});
  }
  // (Candidate order: enumeration order — the NVIDIA-first sort was
  // dropped with the NVIDIA skip; QSV before MS-AVC by preference.)

  // CANDIDATE SELECTION (RW-H-012 2026-12-01): select by name —
  // Microsoft AVC DX12 preferred, Intel Quick Sync as fallback.
  //
  // The original design used a THROWAWAY behavior-smoke: probe each
  // candidate on a FRESH disposable MFT (8-frame burst -> 8 outputs,
  // verify the first AU is the stream-start IDR + in-band SPS/PPS, then
  // EOS + release), then adopt a SEPARATE fresh MFT for production. That
  // is NOT viable on this in-box MFT (measured 2026-12-01, DESKTOP-PC,
  // Win11 26H2 build 26300, interactive session): the SECOND "Microsoft
  // AVC DX12" MFT instance — the adopted production MFT, created after
  // the throwaway smoke MFT was set up, encoded, and released — FAULTS in
  // IMFTransform::SetInputType (SEH 0xc0000005), independent of the D3D12
  // device (shared or per-MFT). The production MFT must therefore be the
  // FIRST "Microsoft AVC DX12" MFT instance in the process, so the
  // throwaway smoke (which would create a discarded 1st instance) is
  // skipped and the candidate is chosen by name. On this PC the name
  // preference (MS-AVC over QSV) matches the measured behavior selection
  // (only MS-AVC produces output; QSV negotiates to a dead state).
  // HI-BOX-ENC-FIX (B): CANDIDATE FALLBACK on setup failure. Before
  // this fix the SINGLE name-chosen candidate (Microsoft AVC DX12
  // preferred, Quick Sync fallback) was adopted with NO retry: its
  // setup failure hard-failed start() even though the next kept
  // candidate existed (measured 2026-12-04, this PC: D3D12CreateDevice
  // failed after the 12-04 reboot -> every share logged
  // share_failed reason="internal_error", zero frames, consent never
  // reached). The loop now tries the kept candidates in preference
  // order — Microsoft AVC first, Quick Sync second (the existing
  // selection semantics) — with AT MOST ONE attempt each: no
  // re-creation storms, and never a second "Microsoft AVC DX12" MFT
  // instance in the process (that would hit the measured 0xc0000005
  // double-instance fault in SetInputType, the reason the throwaway
  // behavior-smoke is skipped above). It stops at the first success
  // and, on exhaustion, accumulates the per-candidate failure detail
  // (the pure decision, core::decideEncoderFallback — tested in
  // tests/capture_pipeline_test.cpp).
  // HI-BOX-NO-VIDEO-FIX (Fix 5/6, 2026-12-06 DIAG) UPDATES the above:
  //  * The kept-candidate set is broadened (core::isKeptEncoderCandidate):
  //    every enumerated H.264 encoder MFT except the measured-fatal
  //    NVIDIA one — "H264 Encoder MFT" (the DIAG's third activatable
  //    candidate) is now reachable as an additional fallback. The
  //    preference order is unchanged for the two known candidates
  //    (core::encoderCandidatePreference: MS-AVC first, QSV second,
  //    the rest in enumeration order).
  //  * The behavior smoke (tryCandidate) is RE-WIRED for every
  //    candidate EXCEPT "Microsoft AVC DX12" (the measured
  //    first-instance constraint above applies to that MFT type only —
  //    core::candidateNeedsBehaviorSmoke). The smoke instance is
  //    LEAKED, never released (leakSetup): the measured 2026-12-01
  //    fault required a previously RELEASED smoke instance in the
  //    process; a leaked predecessor + a fresh instance is the
  //    measured-green state (the stop() wedge-leak model). A
  //    candidate that starts with S_OK but produces no output (the
  //    measured dead QSV state: ~2-3 frames then MEError status 0) is
  //    now REJECTED instead of adopted, and the next fallback is
  //    tried; if none produces output, start() fails honestly (the
  //    session never looks "running" at ~0 fps). The smoke result is
  //    cached per candidate per process (candidateSmokeCache).
  // HI-BOX-NO-VIDEO-FIX-V5 (2026-12-08) UPDATES the preference order:
  //    the in-box SOFTWARE "H264 Encoder MFT" is now FIRST
  //    (core::encoderCandidatePreference), then Microsoft AVC, then
  //    Quick Sync, then the rest. Measured on this platform the
  //    hardware candidates are broken (MS-AVC: cannot be adopted on a
  //    clean boot — negotiate_failed=80004005 — and dies mid-stream
  //    with 0x887A0005 -> D3D12 0x887A0020; QSV: smoke_queue_full),
  //    while the software MFT sustained 30.16 fps @466x538 for 120 s
  //    with zero backpressure and flat memory (C:\rwh\diag\
  //    enc_probe.cpp sus mode). The hardware candidates remain as
  //    smoke-gated fallbacks; the software MFT's smoke uses the
  //    sync-candidate 24-frame burst (tryCandidate: ~18 inputs of
  //    lookahead would wrongly reject an 8-frame burst).
  std::vector<std::string> names;
  names.reserve(order.size());
  for (const auto& c : order) names.push_back(c.name);
  std::vector<int> pref = core::encoderCandidatePreference(names);

  std::vector<core::EncoderCandidateAttempt> attempts;
  attempts.reserve(pref.size());
  bool ok = false;
  for (size_t ci = 0; ci < pref.size(); ci++) {
    const int c = pref[ci];
    const std::string label = core::encoderCandidateLabel(order[c].name);
    selected_ = order[c].name;  // the candidate currently being adopted
                                // (on all-fail this is the last tried)
    std::fprintf(stderr, "[h264-enc] selected=%s\n",
                 order[c].name.c_str());

    // HI-BOX-NO-VIDEO-FIX (Fix 6): BEHAVIOR SMOKE before adoption for
    // every candidate except "Microsoft AVC DX12" (the measured
    // first-instance constraint — core::candidateNeedsBehaviorSmoke;
    // see the candidate-selection comment above). Pre-fix the loop
    // adopted on setupMft S_OK alone: the measured dead QSV state on
    // this PC (negotiates, starts, ~2-3 frames then MEError status 0)
    // looked "running" while emitting ~0 fps, and the DIAG's third
    // candidate was never reached. The smoke (tryCandidate: 8-frame
    // burst on a FRESH disposable MFT, verify the first AU is the
    // stream-start IDR + in-band SPS/PPS) runs AT MOST ONCE per
    // candidate per process (the cache); a rejected candidate is
    // recorded as a failed attempt and the next fallback is tried.
    // The smoke instance is LEAKED, never released (leakSetup — the
    // released-predecessor condition the measured second-instance
    // fault requires).
    if (core::candidateNeedsBehaviorSmoke(order[c].name)) {
      bool have_cached = false;
      bool smoke_ok = false;
      std::string smoke_detail;
      {
        // Never hold the cache mutex across the smoke — it can run
        // for the full bounded wait (feed pump + pull deadline).
        auto& cache = candidateSmokeCache();
        std::lock_guard<std::mutex> lk(cache.mu);
        auto hit = cache.entries.find(order[c].name);
        if (hit != cache.entries.end()) {
          have_cached = true;
          smoke_ok = hit->second.ok;
          smoke_detail = hit->second.detail;
        }
      }
      if (!have_cached) {
        smoke_ok = tryCandidate(order[c].act, order[c].name, width, height,
                                fps_, &smoke_detail);
        auto& cache = candidateSmokeCache();
        std::lock_guard<std::mutex> lk(cache.mu);
        cache.entries[order[c].name] =
            SmokeCacheEntry{smoke_ok, smoke_detail};
      }
      if (!smoke_ok) {
        std::fprintf(stderr,
                     "[h264-enc] smoke rejected candidate=%s detail=%s\n",
                     order[c].name.c_str(), smoke_detail.c_str());
        attempts.push_back({label, false, smoke_detail});
        continue;  // the dead candidate is NOT adopted
      }
      std::fprintf(stderr, "[h264-enc] smoke ok candidate=%s\n",
                   order[c].name.c_str());
    }

    // ADOPT A FRESH MFT for production: a brand-new instance whose
    // FIRST stream is the production stream. The client's first frame
    // is the first input, and its first output (IDR + in-band SPS/PPS)
    // is the client's first packet — the PROTOCOL §9.5 first-packet
    // rule, structurally satisfied, with no retained/dropped smoke
    // frames. ActivateObject is safe to call again on the same
    // activate object (each call returns a new MFT instance).
    MftSetup s = {};
    std::string detail;
    if (setupMft(order[c].act, order[c].name, width, height, fps_, &s,
                 &detail)) {
      mft_ = s.t;
      gen_ = s.gen;  // NULL when s.sync (sync transform, no event model)
      mft_attrs_ = s.attrs;
      // d3d12_/d3d_mgr_ are already set by setupMft (instance-shared
      // device, created once and reused across smoke + production).
      out_type_ = s.out;
      in_type_ = s.in;
      event_sink_ = s.sink;  // NULL when s.sync
      sync_mft_ = s.sync;  // HI-BOX-ENCODER-SYNC-FALLBACK
      streaming_ = true;
      stream_fresh_ = true;  // first client frame -> first IDR
      attempts.push_back({label, true, ""});
      ok = true;
      break;  // first success wins: later candidates are never tried
    }
    std::fprintf(stderr,
                 "[h264-enc] adopt failed candidate=%s detail=%s\n",
                 order[c].name.c_str(), detail.c_str());
    releaseSetup(&s);
    attempts.push_back({label, false, detail});
  }

  // The portable decision re-derives the loop's outcome from the
  // recorded attempts (first success wins; exhausted -> accumulated
  // per-candidate detail) and drives the error path.
  const core::EncoderFallbackDecision decision =
      core::decideEncoderFallback(attempts);
  if (!ok) {
    start_detail_ = decision.all_fail_detail.empty()
                        ? "no_candidate_kept"
                        : decision.all_fail_detail;
    if (pref.empty())
      std::fprintf(stderr, "[h264-enc] no candidate kept\n");
    else
      std::fprintf(stderr, "[h264-enc] start failed detail=%s\n",
                   start_detail_.c_str());
  } else {
    start_detail_.clear();
    // HI-BOX-NO-VIDEO-FIX (Fix 7): report the ADOPTION through the
    // sink chain (the app layer logs capture.encoder_selected) — the
    // adopted encoder's friendly name + the per-candidate failure
    // detail of the candidates tried and rejected BEFORE it ("" when
    // the first preference won). Pre-fix the selection was
    // stderr-only ("[h264-enc] selected=") and the file log could not
    // say WHICH encoder a session adopted or why. Short tokens only —
    // never payload or OS error text.
    std::string fallback_detail;
    for (int i = 0; i < decision.adopted; i++) {
      if (!fallback_detail.empty()) fallback_detail += "; ";
      fallback_detail += attempts[i].label + ": " +
                         (attempts[i].detail.empty() ? "unknown"
                                                     : attempts[i].detail);
    }
    try {
      sink_.onEncoderAdopted(window_id_, selected_, fallback_detail);
    } catch (...) {
      // Reporting is best-effort: the encoder is adopted and streaming
      // regardless (the markMftAbort discipline — a sink failure must
      // never take the process down).
    }
  }

  // ActivateObject hands out new objects; the enumeration's activate
  // objects are ours to release in ALL cases (the selected MFT's
  // lifetime is independent of its activate object).
  //
  // HI-BOX-NO-VIDEO-FIX-V2: guarded release. This loop was the ONLY
  // unguarded COM release sequence on the start() failure path, and
  // the 2026-12-06 Windows runner gate died in this window on the
  // dead-encoder PC (exit 3, no gtest verdict, no WER — the documented
  // exit-3 family: a COM release against a dead/abnormal MFT-related
  // object can throw C++ across the boundary or abort; measured
  // 2026-11-28 / 2026-12-01, see releaseOwned()'s note). On the
  // all-fail path these activate objects' MFT instances are dead or
  // leaked (the behavior smoke's leaked set) — exactly the state the
  // family was measured in. Contain a throw per-object and LEAK it
  // (bounded: one activate object per candidate per start — the
  // releaseOwned() discipline) instead of unwinding through the
  // failure path; null the handle either way so a double release is
  // impossible.
  for (auto& c : order) {
    if (!c.act) continue;
    try {
      c.act->Release();
    } catch (...) {
      // Leaked by design (bounded). Keep releasing the rest.
    }
    c.act = nullptr;
  }
  CoTaskMemFree(arr);

  if (!ok) {
    releaseOwned();  // defensive: nothing should be running
    return false;
  }
  started_ = true;
  return true;
}

// Full setup of one candidate MFT: activate + async unlock + (D3D12 for
// "Microsoft AVC") + output/input negotiation + BeginGetEvent +
// START_OF_STREAM. On success the whole COM set is handed to `*s` (an
// added ref on each object; `releaseSetup` is the only teardown). On
// failure `*s` stays all-null and `*detail` carries a short token.
bool MfH264Encoder::setupMft(IMFActivate* act, const std::string& name,
                             uint32_t w, uint32_t h, uint32_t fps,
                             MftSetup* s, std::string* detail) {
  *s = MftSetup{};  // zeroed on every exit; filled only on success
  IMFTransform* t = nullptr;
  HRESULT ha = act->ActivateObject(IID_PPV_ARGS(&t));
  if (FAILED(ha)) {
    char buf[32];
    snprintf(buf, sizeof(buf), "activate=%08X", static_cast<unsigned>(ha));
    *detail = buf;
    return false;
  }

  // Async MFTs require the unlock attribute (verified: both working
  // candidates are MF_TRANSFORM_ASYNC and refuse negotiation without
  // MF_TRANSFORM_ASYNC_UNLOCK=1).
  IMFAttributes* attrs = nullptr;
  t->GetAttributes(&attrs);
  if (attrs) {
    attrs->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, 1);
    // HI-BOX-SPARSE-STREAM-FLUSH (2026-12-11): LOW-LATENCY mode, set
    // BEFORE the media types (the documented order for an encoder
    // attribute) and for EVERY candidate. Remote desktop favors latency
    // over compression: a sparse stream (one frame, or interaction
    // frames after an idle gap) must emit its access unit NOW, not after
    // the encoder's lookahead fills.
    //
    // Probe-measured on this PC against the REAL in-box software
    // "H264 Encoder MFT" (C:\rwh\sparse\sparse_probe.cpp, session 0,
    // 2026-12-11, 320x200@30):
    //   no attribute        -> 1 input: 0 outputs in 2000 ms; the first
    //                          output appears at input 18 (the ~18-input
    //                          lookahead this attribute removes);
    //   MF_LOW_LATENCY=TRUE -> 1 input: 1 output (IDR + in-band SPS/PPS,
    //                          2640 bytes) within the same poll; the
    //                          stream then runs 1 input -> 1 output, and
    //                          a post-idle frame is emitted the same way.
    // CODECAPI_AVEncCommonLowLatency / CODECAPI_AVEncCommonRealTime were
    // tried FIRST and do NOT work on this MFT (IsSupported S_FALSE,
    // SetValue E_NOTIMPL 0x80004001); MFT_MESSAGE_COMMAND_DRAIN does
    // emit the held AU but re-primes the lookahead (the next single
    // input yields nothing again), so it is strictly worse.
    // The stderr mirror (structured values only) lets a future field
    // diagnosis see whether the adopted MFT honored the attribute.
    const HRESULT hll = attrs->SetUINT32(MF_LOW_LATENCY, TRUE);
    std::fprintf(stderr, "[h264-enc] low_latency candidate=%s hr=%08X\n",
                 name.c_str(), static_cast<unsigned>(hll));
  }
  // D3D11 manager: NOT SET. Measured on the dev PC 2026-11-28:
  // D3D11CreateDevice fails E_INVALIDARG for the NVIDIA RTX 5080, the
  // Intel iGPU, Microsoft Basic Render, the default (nullptr) adapter
  // AND WARP — the D3D11 stack is dead on this machine, while
  // D3D12CreateDevice succeeds.
  //
  // "Microsoft AVC" (DX12) candidate: measured 2026-11-28 to REQUIRE a
  // D3D12 device manager before negotiation (probes 7d/7e: without one
  // SetOutputType fails E_FAIL; with one, plain system-memory NV12 input
  // works and produces valid annex-B — no D3D texture plumbing needed).
  //
  // ROOT-CAUSE FIX (RW-H-012, 2026-12-01, interactive-session encode
  // crash): the D3D12 device + DXGI device manager is created ONCE per
  // encoder instance (the d3d12_/d3d_mgr_ members) and SHARED across the
  // throwaway smoke MFT and the adopted production MFT. Measured
  // 2026-12-01 (this PC, interactive session, instrumented setupMft):
  // creating a SECOND D3D12 device — one per setupMft call, so the
  // smoke MFT uses device #1 and the production MFT uses device #2 —
  // faults the Microsoft AVC DX12 MFT with 0xc0000005 (access
  // violation) inside IMFTransform::SetInputType (decorated NV12 input
  // type) on the PRODUCTION MFT, while the smoke MFT (device #1)
  // succeeds the identical call. Sharing one device removes the
  // second-device fault and matches the intended one-GPU-device-per-
  // encoder-session design. The device is owned by the instance
  // (released by releaseOwned), NOT by an individual setup.
  IMFDXGIDeviceManager* mgr = nullptr;
  if (name.find("Microsoft AVC") != std::string::npos) {
    // HI-BOX-ENC-FIX (A): capture WHICH call failed + its HRESULT.
    // Before this fix every failure in this block collapsed to the
    // bare "d3d12_unavailable" token (with an EMPTY else — no HRESULT
    // captured anywhere), so host.log forensics could not say whether
    // D3D12CreateDevice, MFCreateDXGIDeviceManager, or ResetDevice was
    // the failing call (measured 2026-12-04: D3D12CreateDevice failed
    // after the 12-04 reboot on this PC — the log could not prove it).
    // The device/manager remain instance-shared (created once, reused
    // across setups — the 2026-12-01 single-device design).
    std::string d3d_detail;
    if (!d3d12_) {
      HRESULT hdev = D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0,
                                       IID_PPV_ARGS(&d3d12_));
      if (FAILED(hdev)) {
        d3d12_ = nullptr;  // explicit: no device on failure (never
                           // release a possibly-unset pointer later)
        char buf[64];
        snprintf(buf, sizeof(buf), "d3d12_create_device_failed 0x%08X",
                 static_cast<unsigned>(hdev));
        d3d_detail = buf;
      }
    }
    if (d3d12_ && !d3d_mgr_) {
      UINT token = 0;
      HRESULT hmgr = MFCreateDXGIDeviceManager(&token, &d3d_mgr_);
      if (FAILED(hmgr) || !d3d_mgr_) {
        char buf[64];
        snprintf(buf, sizeof(buf), "dxgi_device_manager_failed 0x%08X",
                 static_cast<unsigned>(hmgr));
        d3d_detail = buf;
      } else {
        // ResetDevice's HRESULT was silently dropped before this fix:
        // a manager created but never (successfully) reset leaves the
        // MFT without a usable device, indistinguishable from a
        // working pair.
        HRESULT hreset = d3d_mgr_->ResetDevice(d3d12_, token);
        if (FAILED(hreset)) {
          // No MFT holds the manager yet (SET_D3D_MANAGER runs after
          // this block): release it so a later attempt recreates a
          // fresh pair instead of reusing a broken one.
          d3d_mgr_->Release();
          d3d_mgr_ = nullptr;
          char buf[64];
          snprintf(buf, sizeof(buf), "dxgi_reset_device_failed 0x%08X",
                   static_cast<unsigned>(hreset));
          d3d_detail = buf;
        }
      }
    }
    // (d3d12_ && d3d_mgr_ already set: the pair was created + reset on
    // a previous setup of this instance — reuse it, as before.)
    mgr = d3d_mgr_;
    if (!mgr || !d3d_detail.empty()) {
      if (attrs) attrs->Release();
      t->Release();
      // "d3d12_unavailable" is kept only for the truly-ambiguous case
      // (no manager and no captured HRESULT — defensive).
      *detail = d3d_detail.empty() ? "d3d12_unavailable" : d3d_detail;
      return false;
    }
  }

  auto fail = [t, attrs](std::string* d, const char* msg, HRESULT hr) {
    char buf[64];
    snprintf(buf, sizeof(buf), "%s=%08X", msg, static_cast<unsigned>(hr));
    *d = buf;
    // The D3D12 device/manager (d3d12_/d3d_mgr_) are instance-shared and
    // are deliberately NOT released here — they outlive any single setup
    // and are released by releaseOwned.
    if (attrs) attrs->Release();
    t->Release();
  };

  if (mgr) {
    HRESULT hset = t->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER,
                                     (ULONG_PTR)mgr);
    if (FAILED(hset)) {
      fail(detail, "set_d3d_manager", hset);
      return false;
    }
  }

  // --- Output type: the advertised (possibly template) type, filled --
  IMFMediaType* out = nullptr;
  HRESULT ho0 = t->GetOutputAvailableType(0, 0, &out);
  if (FAILED(ho0) || !out) {
    fail(detail, "negotiate_failed", ho0);
    return false;
  }
  UINT64 fs = 0, fr = 0;
  if (FAILED(out->GetUINT64(MF_MT_FRAME_SIZE, &fs)) ||
      (fs & 0xFFFFFFFF) == 0) {
    out->SetUINT64(MF_MT_FRAME_SIZE, (static_cast<UINT64>(w) << 32) | h);
  } else {
    // Advertised a concrete size; ask for ours (measured: both working
    // MFTs accept a custom-built type at the requested size).
    out->SetUINT64(MF_MT_FRAME_SIZE, (static_cast<UINT64>(w) << 32) | h);
  }
  if (FAILED(out->GetUINT64(MF_MT_FRAME_RATE, &fr)) || (fr & 0xFFFFFFFF) == 0) {
    out->SetUINT64(MF_MT_FRAME_RATE, pack_rate(fps, 1));
  }
  UINT32 u32 = 0;
  if (FAILED(out->GetUINT32(MF_MT_DEFAULT_STRIDE, &u32)) || u32 == 0) {
    out->SetUINT32(MF_MT_DEFAULT_STRIDE, w);
  }
  if (FAILED(out->GetUINT32(MF_MT_AVG_BITRATE, &u32)) || u32 == 0) {
    out->SetUINT32(MF_MT_AVG_BITRATE, bitrate_heuristic(w, h, fps));
  }
  out->SetUINT32(MF_MT_INTERLACE_MODE,
                 static_cast<UINT32>(MFVideoInterlace_Progressive));
  out->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, 1);
  HRESULT hos = t->SetOutputType(0, out, 0);
  if (FAILED(hos)) {
    // Measured on the dev PC 2026-11-28 (probe 7d): the Microsoft AVC
    // DX12 encoder accepts a template output type carrying EXACTLY
    // size+rate, and rejects it with extra attributes (interlace mode,
    // all-samples-independent, ...) or with size alone. Retry with a
    // minimal type before rejecting the candidate. (For the other
    // candidates the decorated type is what the probes measured
    // accepted, so this is a no-op there.)
    IMFMediaType* outm = nullptr;
    HRESULT hm = t->GetOutputAvailableType(0, 0, &outm);
    if (SUCCEEDED(hm) && outm) {
      outm->SetUINT64(MF_MT_FRAME_SIZE,
                      (static_cast<UINT64>(w) << 32) | h);
      outm->SetUINT64(MF_MT_FRAME_RATE, pack_rate(fps, 1));
      HRESULT hm2 = t->SetOutputType(0, outm, 0);
      if (SUCCEEDED(hm2)) {
        out->Release();
        out = outm;
        hos = S_OK;
      } else {
        outm->Release();
      }
    }
  }
  if (FAILED(hos)) {
    fail(detail, "negotiate_failed", hos);
    out->Release();
    return false;
  }

  // --- Input type: first advertised NV12, filled ---------------------
  IMFMediaType* in = nullptr;
  HRESULT his = E_FAIL;
  if (SUCCEEDED(hos)) {
    for (DWORD i = 0;; i++) {
      IMFMediaType* cand = nullptr;
      HRESULT h = t->GetInputAvailableType(0, i, &cand);
      if (h == MF_E_NO_MORE_TYPES || FAILED(h)) break;
      GUID sub;
      cand->GetGUID(MF_MT_SUBTYPE, &sub);
      if (IsEqualGUID(sub, MFVideoFormat_NV12)) {
        UINT64 cfs = 0, cfr = 0;
        if (FAILED(cand->GetUINT64(MF_MT_FRAME_SIZE, &cfs)) ||
            (cfs & 0xFFFFFFFF) == 0) {
          cand->SetUINT64(MF_MT_FRAME_SIZE,
                          (static_cast<UINT64>(w) << 32) | h);
        }
        if (FAILED(cand->GetUINT64(MF_MT_FRAME_RATE, &cfr)) ||
            (cfr & 0xFFFFFFFF) == 0) {
          cand->SetUINT64(MF_MT_FRAME_RATE, pack_rate(fps, 1));
        }
        UINT32 s32 = 0;
        if (FAILED(cand->GetUINT32(MF_MT_DEFAULT_STRIDE, &s32)) || s32 == 0) {
          cand->SetUINT32(MF_MT_DEFAULT_STRIDE, w);
        }
        if (FAILED(cand->GetUINT32(MF_MT_AVG_BITRATE, &s32)) || s32 == 0) {
          cand->SetUINT32(MF_MT_AVG_BITRATE, bitrate_heuristic(w, h, fps));
        }
        cand->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, 1);
        his = t->SetInputType(0, cand, 0);
        if (SUCCEEDED(his)) in = cand;
        cand->Release();
        if (SUCCEEDED(his)) break;
      } else {
        cand->Release();
      }
    }
  }
  if (FAILED(his) || !in) {
    // Measured on the dev PC 2026-11-28 (probes 7d/7e): the Microsoft
    // AVC DX12 encoder rejects the decorated NV12 input type (the
    // attribute set above) but accepts a minimal one carrying only the
    // frame size; retry minimally before rejecting the candidate.
    for (DWORD i = 0; i < 8 && (FAILED(his) || !in); i++) {
      IMFMediaType* cand = nullptr;
      HRESULT h = t->GetInputAvailableType(0, i, &cand);
      if (h == MF_E_NO_MORE_TYPES || FAILED(h) || !cand) break;
      GUID sub;
      cand->GetGUID(MF_MT_SUBTYPE, &sub);
      if (IsEqualGUID(sub, MFVideoFormat_NV12)) {
        cand->SetUINT64(MF_MT_FRAME_SIZE,
                        (static_cast<UINT64>(w) << 32) | h);
        HRESULT hm = t->SetInputType(0, cand, 0);
        if (SUCCEEDED(hm)) {
          in = cand;
          his = S_OK;
          break;
        }
      }
      cand->Release();
    }
  }
  if (FAILED(his) || !in) {
    fail(detail, "negotiate_failed", his);
    out->Release();
    return false;
  }
  // --- Event generator + start of stream -----------------------------
  // HI-BOX-ENCODER-SYNC-FALLBACK: E_NOINTERFACE here means the MFT is
  // a SYNC transform, NOT a broken candidate. The in-box software
  // "H264 Encoder MFT" (mfh264enc.dll, CPU-only) fully negotiates both
  // types but has no event model; the dev-PC probe (2026-12-07) drove
  // it via synchronous ProcessInput/ProcessOutput polling and got 47
  // outputs / 30574 bytes / a valid Annex-B IDR+SPS+PPS first AU in
  // BOTH session 0 and interactive. The old code rejected it here
  // ("negotiate_failed=80004002") — discarding a working encoder. Any
  // OTHER QI failure still rejects (unchanged).
  IMFMediaEventGenerator* gen = nullptr;
  HRESULT hq = t->QueryInterface(IID_PPV_ARGS(&gen));
  bool sync_mft = false;
  if (FAILED(hq) || !gen) {
    if (hq == E_NOINTERFACE) {
      sync_mft = true;  // sync transform: gen stays NULL, no sink, no events
    } else {
      // HI-BOX-ENC-FIX (A): this is the token that fired on the dev PC for
      // every candidate ("h264_other: negotiate_failed=80004002" =
      // E_NOINTERFACE on the QI). Distinct from input_rejected so the
      // start log shows WHERE negotiation died.
      fail(detail, "negotiate_failed", hq);
      out->Release();
      in->Release();
      return false;
    }
  }

  EventSink* sink = nullptr;  // NULL for a sync MFT (no event model)
  if (!sync_mft) {
    sink = new EventSink();  // ref 1 (ours); the MFT takes its own
    if (FAILED(gen->BeginGetEvent(sink, nullptr))) {
      sink->Release();
      // HI-BOX-ENC-FIX (A): distinct token (was "negotiate_failed" — the
      // log could not say the event subscription itself failed).
      fail(detail, "begin_get_event", E_FAIL);
      gen->Release();
      out->Release();
      in->Release();
      return false;
    }
  }
  HRESULT hsos = t->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
  if (FAILED(hsos)) {
    // HI-BOX-ENC-FIX (A): release sink/gen BEFORE fail() — fail()
    // releases attrs + t, and a sync MFT may touch its input attrs
    // during ProcessMessage; releasing t first was use-after-free.
    // (Both are NULL on the sync path — guarded, same order.)
    if (sink) sink->Release();
    fail(detail, "start_of_stream", hsos);
    if (gen) gen->Release();
    out->Release();
    in->Release();
    return false;
  }
  // Success: hand the whole set to the caller (an added ref on each).
  // The D3D12 device/manager are NOT handed over: they are instance
  // members (d3d12_/d3d_mgr_) shared across setups and released by
  // releaseOwned — s->mgr/s->dev12 stay null so releaseSetup does not
  // touch them.
  s->t = t;
  s->gen = gen;  // NULL when sync_mft
  s->attrs = attrs;
  s->out = out;
  s->in = in;
  s->sink = sink;  // NULL when sync_mft
  s->started = true;
  s->sync = sync_mft;
  return true;
}

// Release everything setupMft handed out. Post-START_OF_STREAM:
// END_OF_STREAM + one bounded drain pull FIRST — releasing a started
// MFT without EOS can crash the host process (measured 2026-11-28:
// 0xC0000409 on the restart path, 0xC0000005 on the NVIDIA path).
void MfH264Encoder::releaseSetup(MftSetup* s) {
  if (s->t && s->started) {
    (void)s->t->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
    IMFSample* o = nullptr;
    if (s->gen && s->sink) {
      (void)pull_one_output(s->t, s->gen, s->sink, now_ms() + 5000, &o);
    }
    if (o) o->Release();
  }
  if (s->sink) s->sink->Release();
  if (s->gen) s->gen->Release();
  if (s->out) s->out->Release();
  if (s->in) s->in->Release();
  if (s->attrs) s->attrs->Release();
  if (s->mgr) s->mgr->Release();
  if (s->dev12) s->dev12->Release();
  if (s->t) s->t->Release();
  s->t = nullptr;
  s->gen = nullptr;
  s->attrs = nullptr;
  s->mgr = nullptr;
  s->dev12 = nullptr;
  s->out = nullptr;
  s->in = nullptr;
  s->sink = nullptr;
  s->started = false;
}

// THROWAWAY CANDIDATE VERIFICATION (the probe7e cycle): an 8-frame burst
// into a FRESH, disposable MFT, pull its outputs, verify the first
// access unit is the guaranteed stream-start IDR + in-band SPS/PPS
// (probe7e: first AU = SEI+SPS+PPS+IDR), then END_OF_STREAM + release.
// probe7e (2026-11-28, dev PC, Microsoft AVC DX12) measured this exact
// sequence as the ONE reliably healthy state for this in-box encoder:
// 8 accepted -> 8 outputs, valid annex-B, clean release, process exit 0.
// Measured 2026-11-28, same PC, every deviation from that state wedges
// the encoder (silent, no MEError) or kills the host process (exit 3,
// no WER event): pulling the first output early while feeding more
// input, a mid-stream COMMAND_FLUSH (empty or with in-flight data), a
// mid-lifetime END_OF_STREAM + START_OF_STREAM restart, draining the
// smoke tail before the client stream, or sustained input interleaved
// with output pulling beyond ~24 outputs. The throwaway therefore keeps
// the production MFT's first stream INTACT: startInner adopts a FRESH
// MFT for the client, so the client's first frame is the first input
// and its first output (IDR + in-band SPS/PPS) is the client's first
// packet — the PROTOCOL §9.5 first-packet rule with no retained/dropped
// smoke frames. A candidate that negotiates but never produces output
// (QSV: START_OF_STREAM fails on the dev PC; the sync MSH264 shim: 0
// bytes) fails here and is rejected — start() stays honest about the
// environment instead of delivering a silent zero-byte stream.
bool MfH264Encoder::tryCandidate(IMFActivate* act, const std::string& name,
                                 uint32_t w, uint32_t h, uint32_t fps,
                                 std::string* detail) {
  MftSetup s = {};
  if (!setupMft(act, name, w, h, fps, &s, detail)) return false;
  auto* t = s.t;
  auto* gen = s.gen;    // NULL for a SYNC MFT (no event model)
  auto* sink = s.sink;  // NULL for a SYNC MFT
  const bool sync = s.sync;  // HI-BOX-ENCODER-SYNC-FALLBACK

  // The first output pulled anywhere (feed back-pressure or the pull
  // loop below) must be the stream-start AU: SPS + PPS + IDR.
  bool first_au_ok = false;
  bool saw_first = false;
  auto consume = [&](IMFSample* o) {
    if (!saw_first) {
      std::vector<uint8_t> bytes;
      if (sample_bytes(o, &bytes)) {
        first_au_ok =
            has_sps_pps_nals(bytes.data(), bytes.size()) &&
            has_idr_nal(bytes.data(), bytes.size());
      }
      saw_first = true;
    }
    o->Release();
  };

  // --- Feed the measured healthy burst -------------------------------
  // feed_count: 8 frames for async candidates (the measured accept limit /
  // probe7e burst); 24 for SYNC candidates — historically because the
  // software MFT buffered ~18 inputs of lookahead before its first output
  // (probe-verified 2026-12-07). Since HI-BOX-SPARSE-STREAM-FLUSH
  // (MF_LOW_LATENCY, setupMft) that lookahead is gone (1 input -> 1
  // output), but the 24-frame budget stays as a conservative envelope: it
  // is harmless under 1:1 and keeps the smoke honest on an MFT that
  // ignores the attribute. NOTACCEPTING at depth ~18 is normal for the
  // sync MFT and is cleared by drain + retry, same as the async path
  // below.
  const DWORD feed_count = sync ? 24 : 8;
  const DWORD plane = w * h;
  // HI-BOX-NO-VIDEO-FIX-V3 (Fix 3): size to the ACTUAL NV12 footprint
  // (Y plane + ceil(w/2)*ceil(h/2) UV pairs) — the classic
  // plane+plane/2 under-allocates for ODD geometry (the 0xC0000374
  // heap-corruption class, HI-BOX-ENCODE-CRASH-FIX-V2). startInner now
  // normalizes to even so the two formulas agree for every current
  // caller; the correct sizing keeps the smoke safe for any future one.
  const DWORD cb = static_cast<DWORD>(core::nv12_buffer_size(w, h));
  std::vector<uint8_t> nv12(cb);
  for (DWORD f = 0; f < feed_count; f++) {
    for (DWORD y = 0; y < h; y++) {
      for (DWORD x = 0; x < w; x++) {
        nv12[y * w + x] = static_cast<uint8_t>((x + y + f * 32) & 0xFF);
      }
    }
    for (DWORD i = 0; i < plane / 2; i++) {
      nv12[plane + i] = static_cast<uint8_t>(
          0x80 + static_cast<int>((i + f * 16) % 32) - 16);
    }
    IMFSample* sp = nullptr;
    if (FAILED(make_nv12_sample(w, h, fps, f, nv12, &sp))) {
      leakSetup(&s);
      *detail = "smoke_alloc_failed";
      return false;
    }
    HRESULT hp = t->ProcessInput(0, sp, 0);
    if (hp == kMfNotAccepting) {
      // Queue full: pump until the MFT frees room (bounded — absorbs
      // the cold start), then retry. Sync MFTs drain via direct
      // ProcessOutput polling (the probe's feed loop did exactly this
      // on NOTACCEPTING: drain + retry).
      const DWORD d = now_ms() + 8000;
      bool fed = false;
      while (now_ms() < d && !fed) {
        IMFSample* o = nullptr;
        if (sync) {
          (void)pull_one_output_sync(t, now_ms() + 50, &o);
        } else {
          (void)pull_one_output(t, gen, sink, now_ms() + 50, &o);
        }
        if (o) consume(o);
        if (SUCCEEDED(t->ProcessInput(0, sp, 0))) fed = true;
      }
      if (!fed) {
        sp->Release();
        leakSetup(&s);
        *detail = "smoke_queue_full";
        return false;
      }
    } else if (FAILED(hp)) {
      // Input rejected with a hard error (measured on the dev PC: the
      // NVIDIA MFT answers MF_E_UNSUPPORTED_D3D_TYPE to system-memory
      // NV12). releaseSetup tears down BEFORE release — a started MFT
      // released without END_OF_STREAM can crash the process.
      sp->Release();
      char buf[48];
      snprintf(buf, sizeof(buf), "input_rejected=%08X",
               static_cast<unsigned>(hp));
      leakSetup(&s);
      *detail = buf;
      return false;
    }
    sp->Release();
  }

  // --- Pull up to 8 outputs (the measured 1:1 pattern) ---------------
  // Sync candidates poll ProcessOutput directly (the probe's
  // drain_sync); NEED_MORE_INPUT is the lookahead signal — keep
  // polling until the deadline, never a rejection.
  int got = 0;
  const DWORD deadline = now_ms() + 20000;
  while (got < 8 && now_ms() < deadline) {
    IMFSample* o = nullptr;
    HRESULT hr = sync ? pull_one_output_sync(t, now_ms() + 200, &o)
                      : pull_one_output(t, gen, sink, now_ms() + 100, &o);
    if (hr == kNoSample || (sync && hr == kMfNeedMoreInput)) {
      continue;  // no sample yet; bounded by deadline
    }
    // kSyncDrainFailed is NOT a FAILED() HRESULT (sentinel convention,
    // like kNoSample) — it must be checked explicitly here or it would
    // fall through to consume(nullptr).
    if (FAILED(hr) || (sync && hr == kSyncDrainFailed)) {
      leakSetup(&s);
      *detail = saw_first ? "smoke_pull_error" : "no_output_in_smoke";
      return false;
    }
    consume(o);
    ++got;
  }

  // EOS + bounded drain + LEAK (HI-BOX-NO-VIDEO-FIX Fix 6): the smoke
  // instance is deliberately never released — the measured
  // second-instance fault requires a previously RELEASED MFT instance
  // in the process; a leaked predecessor + a fresh instance is the
  // measured-green state (the stop() wedge-leak model). One leaked set
  // per candidate per process (the smoke cache).
  leakSetup(&s);

  if (!saw_first) {
    // Negotiated and started but never produced output (measured on the
    // dev PC: the QSV MFT dead state). Honest rejection.
    *detail = "no_output_in_smoke";
    return false;
  }
  if (!first_au_ok) {
    *detail = "first_au_missing_sps_pps_idr";
    return false;
  }
  return true;
}

void MfH264Encoder::markMftAbort() {
  bool expected = false;
  if (!dead_.compare_exchange_strong(expected, true)) return;
  try {
    sink_.onEncoderError(window_id_, "mft_cxx_exception");
  } catch (...) {
    // Reporting is best-effort: dead_ is set; the instance is unusable
    // either way, and this may run inside a catch block where a second
    // throw would terminate the process.
  }
}

void MfH264Encoder::pumpUntil(uint32_t timeout_ms) {
  // HI-BOX-ENCODER-SYNC-FALLBACK: sync branch — no event generator
  // exists, so poll ProcessOutput directly on the calling thread (the
  // probe-verified sync pattern, C:\rwh\mf_probe.cpp drain_sync).
  // NEED_MORE_INPUT (lookahead) and hard results simply keep polling
  // until the deadline; a persistently failing MFT goes silent (the
  // documented in-box envelope) — the adoption-time smoke is the
  // rejection point for dead candidates and the app layer owns stream
  // re-establish, so this branch never marks dead_ on its own.
  if (sync_mft_) {
    if (!mft_ || dead_) return;
    const DWORD sync_deadline = now_ms() + timeout_ms;
    while (now_ms() < sync_deadline && !dead_) {
      IMFSample* o = nullptr;
      const HRESULT hr = pull_one_output_sync(mft_, now_ms() + 50, &o);
      if (hr == S_OK && o) {
        try {
          deliverOutput(o);
        } catch (...) {
          // Same containment as the async pump below: a MFT C++
          // exception unwinding across the COM boundary here would
          // std::terminate the process.
          o->Release();
          markMftAbort();
          return;
        }
        o->Release();
        continue;
      }
      if (o) o->Release();  // defensive: helpers return a sample only on S_OK
    }
    return;
  }
  // Caller-driven event pump: the ONLY way the MFT's outputs reach the
  // sink. The backend owns NO thread — the caller drives this from the
  // session worker thread. Pumps (dispatches) events until now_ms()
  // reaches `now + timeout_ms`. Re-arming BeginGetEvent after every
  // EndGetEvent is the MFT contract (measured 2026-11-28: failing to
  // re-arm leaves the event stream dead).
  if (!event_sink_ || !gen_ || !mft_ || dead_) return;
  const DWORD deadline = now_ms() + timeout_ms;
  while (now_ms() < deadline && !dead_) {
    DWORD wr = WaitForSingleObject(event_sink_->have_event(), 25);
    if (wr != WAIT_OBJECT_0) continue;  // idle: keep pumping to deadline
    try {
      IMFAsyncResult* ar = event_sink_->take_pending();
      if (!ar) continue;
      dispatchEvent(ar);
    } catch (...) {
      // A MFT C++ exception unwinds across the COM boundary here
      // (measured 2026-11-28); uncaught it would std::terminate the
      // whole process. Mark dead and stop pumping.
      markMftAbort();
      return;
    }
  }
}

void MfH264Encoder::pumpReadyOutputs() {
  // HI-BOX-NO-VIDEO-FIX-V5: continuous-feed pump — deliver the
  // outputs that are READY NOW and return (no deadline spin). This is
  // the production counterpart of the probe-verified interleave
  // (C:\rwh\diag\enc_probe.cpp sustain_diag: feed one frame -> pump
  // the ready outputs -> pace; 30.16 fps sustained @466x538, 120 s,
  // zero backpressure, flat memory). The bounded pumpUntil cadence
  // (~50 ms per call) would eat the 33 ms frame budget of a 30 fps
  // feed loop; this call costs ~0.1-1 ms when nothing is ready.
  if (!started_ || dead_ || !mft_) return;
  try {
    if (sync_mft_) {
      // Bounded: at most 8 ready outputs per call (steady state is
      // ~1 per fed frame; the bound contains a pathological burst
      // without unbounding the feed loop).
      for (int i = 0; i < 8; ++i) {
        IMFSample* o = nullptr;
        const HRESULT hr = pull_ready_output_once(mft_, &o);
        if (hr != S_OK || !o) break;  // nothing more ready (or hard)
        deliverOutput(o);
        o->Release();
        if (dead_) break;  // deliverOutput -> markMftAbort containment
      }
      return;
    }
    // Async MFT: dispatch whatever events are pending RIGHT NOW
    // (no wait — the envelope path keeps using pumpUntil). Bounded
    // like every event loop here.
    int dispatched = 0;
    while (event_sink_ && gen_ && !dead_ && dispatched < 16) {
      IMFAsyncResult* ar = event_sink_->take_pending();
      if (!ar) break;
      dispatchEvent(ar);
      ++dispatched;
    }
  } catch (...) {
    // Same containment as pumpUntil: a MFT C++ exception unwinding
    // across the COM boundary here would std::terminate the process.
    markMftAbort();
  }
}

void MfH264Encoder::dispatchEvent(IMFAsyncResult* ar) {
  if (!gen_ || !mft_) {
    ar->Release();
    return;
  }
  IMFMediaEvent* ev = nullptr;
  HRESULT he = gen_->EndGetEvent(ar, &ev);
  ar->Release();
  // Re-arm EARLY — right after EndGetEvent, BEFORE processing (the
  // working pull_one_output pattern, ~line 251). Measured 2026-11-28
  // (this PC, Microsoft AVC DX12): re-arming only at the loop tail and
  // ResetEvent-ing the have-event slot after processing let a concurrent
  // Invoke's SetEvent be lost (stall), and the pull-while-feeding
  // interleaving hard-faulted the MFT (SEH 0xc0000005 in the test body).
  // Re-arm here, before touching the event.
  if (SUCCEEDED(he)) {
    if (FAILED(gen_->BeginGetEvent(event_sink_, nullptr))) {
      dead_ = true;  // the MFT event stream is gone
      if (ev) ev->Release();
      return;
    }
  }
  if (FAILED(he) || !ev) return;
  DWORD met = 0;
  ev->GetType(&met);
  if (met == static_cast<DWORD>(METransformHaveOutput)) {
    IMFSample* oSample = nullptr;
    MFCreateSample(&oSample);
    IMFMediaBuffer* oBuf = nullptr;
    MFCreateMemoryBuffer(8 * 1024 * 1024, &oBuf);
    oSample->AddBuffer(oBuf);
    oBuf->Release();
    MFT_OUTPUT_DATA_BUFFER odb;
    memset(&odb, 0, sizeof(odb));
    odb.dwStreamID = 0;
    odb.pSample = oSample;
    DWORD ost = 0;
    HRESULT ho = mft_->ProcessOutput(0, 1, &odb, &ost);
    if (SUCCEEDED(ho) && odb.pSample) {
      IMFSample* rs = odb.pSample;
      if (rs != oSample) oSample->Release();
      deliverOutput(rs);
      rs->Release();
    } else {
      // Measured: S_OK + null sample == NO_SAMPLE (the MFT is not
      // ready); wait for the NEXT event. Ticking or re-calling
      // ProcessOutput here corrupts the MFT state (probe phase).
      oSample->Release();
    }
  } else if (met == static_cast<DWORD>(METransformDrainComplete)) {
    // Flush completed: the in-flight inputs were discarded and the next
    // output is a fresh-stream IDR.
    EnterCriticalSection(&q_cs_);
    const bool was_flush = flush_pending_;
    flush_pending_ = false;
    if (was_flush) input_seqs_.clear();  // discarded inputs
    LeaveCriticalSection(&q_cs_);
    if (was_flush) {
      stream_fresh_ = true;
      last_output_ms_ = now_ms();  // restart the wedge timer
    }
  } else if (met == static_cast<DWORD>(MEError)) {
    HRESULT st = S_OK;
    ev->GetStatus(&st);
    char buf[64];
    snprintf(buf, sizeof(buf), "mft_error_%08X", static_cast<unsigned>(st));
    sink_.onEncoderError(window_id_, buf);
    dead_ = true;
  }
  // (METransformNeedInput: ignored — inputs are submitted by
  // encodeFrame, not from the event handler.)
  ev->Release();
  // NO ResetEvent here: it races with Invoke's SetEvent and can lose a
  // concurrent event's notification (stall). The auto-reset event is
  // consumed by pumpUntil's WaitForSingleObject; the re-arm already
  // happened at the top (before processing).
}

void MfH264Encoder::deliverOutput(IMFSample* sample) {
  std::vector<uint8_t> payload;
  if (!sample_bytes(sample, &payload) || payload.empty()) return;
  bool keyframe = false;
  UINT32 cp = 0;
  if (SUCCEEDED(sample->GetUINT32(MFSampleExtension_CleanPoint, &cp))) {
    keyframe = (cp != 0);
  }
  if (!keyframe) {
    keyframe = has_idr_nal(payload.data(), payload.size());
  }
  EncodedFrame ef;
  ef.window_id = window_id_;
  ef.keyframe = keyframe;
  ef.payload = std::move(payload);
  stream_fresh_ = false;  // the stream has output now; a mid-stream
                          // keyframe request needs a real flush
  last_output_ms_ = now_ms();
  // The MFT emits outputs in submission order (1:1, measured): the next
  // submitted input's seq is this output's source_seq.
  EnterCriticalSection(&q_cs_);
  if (!input_seqs_.empty()) {
    ef.source_seq = input_seqs_.front();
    input_seqs_.erase(input_seqs_.begin());
  }
  LeaveCriticalSection(&q_cs_);
  ef.frame_seq = out_frame_seq_++;
  sink_.onEncodedFrame(ef);
}

bool MfH264Encoder::encodeFrame(const CapturedFrame& frame) {
  if (!started_ || dead_ || !mft_) return false;
  if (frame.format != core::CaptureFrameFormat::Bgra8 || frame.width == 0 ||
      frame.height == 0 ||
      frame.pixels.size() <
          static_cast<size_t>(frame.width) * frame.height * 4) {
    return false;
  }
  try {
    // NO pre-pump here (measured 2026-11-28, this PC, Microsoft AVC
    // DX12): pulling an output while more input is still being fed
    // ("pull while feeding") is how this in-box MFT hard-faults (SEH
    // 0xc0000005 in the test body). Feed first; only pull when the MFT
    // says NOTACCEPTING (queue full, below) or when the caller pumps
    // (pumpUntil during its waits). This matches the throwaway smoke
    // (tryCandidate), the one measured-healthy control flow.
    // BGRA -> NV12 (measured seam format: tight B8G8R8A8).
    // HI-BOX-NO-VIDEO-FIX-V3 (Fix 3): the fed NV12 must match the
    // DECLARED (normalized, even) geometry EXACTLY — startInner
    // normalized width_/height_, so a frame at odd capture geometry is
    // padded to the declared size (at most a 1 px neutral edge; see
    // core/nv12_convert.hpp bgra_to_nv12_padded) and the sample
    // carries the DECLARED dims. A frame LARGER than the declared type
    // is a seam violation (stale geometry across a resize) — drop it
    // rather than feed a buffer the MFT would read against the wrong
    // stride.
    if (frame.width > width_ || frame.height > height_) return false;
    std::vector<uint8_t> nv12 =
        (frame.width == width_ && frame.height == height_)
            ? core::bgra_to_nv12(frame)
            : core::bgra_to_nv12_padded(frame, width_, height_);
    IMFSample* sample = nullptr;
    if (FAILED(make_nv12_sample(width_, height_, fps_, frame.seq,
                                nv12, &sample))) {
      return false;
    }
    HRESULT hp = mft_->ProcessInput(0, sample, 0);
    if (hp == kMfNotAccepting) {
      // Queue full (MF_E_NOTACCEPTING): pump until the MFT frees room
      // (bounded 8 s — absorbs the cold start and one slow window),
      // then retry. A persistently full queue drops the frame (seam
      // contract: false = the pipeline counts the error and keeps the
      // session alive). Measured 2026-11-28 (Microsoft AVC DX12, dev
      // PC): the first frame of a fresh stream takes several seconds
      // (SPS/PPS + D3D12 setup) and the encoder sustains ~1-2 fps at
      // 320x200 with multi-second slow windows.
      const DWORD deadline = now_ms() + 8000;
      bool fed = false;
      while (!fed && now_ms() < deadline && !dead_) {
        pumpUntil(50);
        if (SUCCEEDED(mft_->ProcessInput(0, sample, 0))) fed = true;
      }
      if (!fed) {
        sample->Release();
        return false;
      }
    } else if (FAILED(hp)) {
      sample->Release();
      // HI-BOX-NO-VIDEO-FIX-V4 (Fix 3): carry the ProcessInput HRESULT.
      // Pre-fix this path reported the bare "encode_failed" token — the
      // 2026-12-07 live media run hit it 9x (encoded=0, manager_errors=9)
      // with NO way to tell WHICH MFT rejection it was from the log.
      // House token convention: "mft_enum_failed 0x%08X" /
      // "input_rejected=%08X" — short structured tokens only (never
      // payload/OS text); the logger quotes the reason value, so the
      // space-separated suffix is safe. The "encode_failed" prefix is
      // kept verbatim (the only reason-comparing consumer filters on
      // "start_failed"; everything else prints the token).
      char buf[64];
      snprintf(buf, sizeof(buf), "encode_failed 0x%08X",
               static_cast<unsigned>(hp));
      sink_.onEncoderError(window_id_, buf);
      return false;
    }
    // Accepted: record the seq for the next output's source_seq.
    EnterCriticalSection(&q_cs_);
    input_seqs_.push_back(frame.seq);
    LeaveCriticalSection(&q_cs_);
    sample->Release();
    return true;
  } catch (...) {
    // MFT exception across the COM boundary (or an allocation failure
    // in the conversion path): contain it — the seam reports the error
    // and the session stays alive.
    markMftAbort();
    return false;
  }
}

void MfH264Encoder::requestKeyframe() {
  if (!started_ || dead_ || !mft_) return;
  try {
    // P1 (delivery-layer gap-episode fix, D1a CONFIRMED 2026-12-16):
    // the gap-episode keyframe request resolves IN-STREAM — the next
    // ProcessInput emits an IDR whose first AU carries in-band SPS+PPS.
    // Probe-verified 2026-12-16 (probe_p1, run_force_codecapi_session0.txt,
    // live software MFT mfh264enc.dll 10.0.26100.9818): the ICodecAPI
    // SetValue below answers S_OK, the key is CONSUMED (readback 0), the
    // IDR lands on the NEXT input AU with no stream break
    // (fed=delivered=120, 0 hard errors) and the GOP re-anchors. The
    // attribute-store SetUINT32 call the pre-P1 code made is a PROVEN
    // SILENT NO-OP on this MFT (S_OK but the key is IGNORED —
    // run_force_attr_session0.txt) and is REMOVED.
    //
    // Fresh stream: the next output is already going to be an IDR with
    // fresh in-band SPS/PPS — skip the in-stream request. Measured
    // 2026-11-28 (dev PC): an empty COMMAND_FLUSH right after
    // START_OF_STREAM leaves the Microsoft AVC DX12 encoder producing
    // no output at all. The result line reports the skip (unavailable —
    // no mechanism applied; the IDR is coming anyway).
    if (stream_fresh_) {
      sink_.onKeyframeInstream(window_id_, "unavailable");
      return;
    }
    // Preferred mechanism: ICodecAPI::SetValue(CODECAPI_AVEncVideoForce-
    // KeyFrame, VT_UI4=1) — QI per call (the probe's proven sequence;
    // no cached member: the codec API is a request-time concern and the
    // MFT may be replaced by a re-establishment). Probe-proven one-shot,
    // consumed-on-use semantics.
    ICodecAPI* codec_api = nullptr;
    const HRESULT hq = mft_->QueryInterface(IID_PPV_ARGS(&codec_api));
    if (SUCCEEDED(hq) && codec_api) {
      VARIANT v;
      VariantInit(&v);
      v.vt = VT_UI4;
      v.ulVal = 1;
      const HRESULT hr =
          codec_api->SetValue(&CODECAPI_AVEncVideoForceKeyFrame, &v);
      VariantClear(&v);
      codec_api->Release();
      if (SUCCEEDED(hr)) {
        sink_.onKeyframeInstream(window_id_, "codecapi");
        return;
      }
      // SetValue failed (e.g. E_NOTIMPL) — fall through to the FLUSH
      // fallback below.
    } else if (codec_api) {
      codec_api->Release();
    }
    // Fallback: the existing FLUSH path (probe-verified: the same
    // IDR-on-next-input-AU result on the software MFT). Sync transform
    // processes COMMAND_FLUSH inline; async follows the DrainComplete
    // shape with the bounded wait.
    if (sync_mft_) {
      // HI-BOX-ENCODER-SYNC-FALLBACK: a sync transform processes
      // COMMAND_FLUSH inline — there is no DrainComplete EVENT to wait
      // for, so the async wait below would stall the full 2 s and
      // clear the flag anyway. Send the flush (best effort: an MFT
      // that does not support it answers a failed HRESULT, ignored),
      // then apply the same state transition the async DrainComplete
      // handler applies (dispatchEvent): in-flight inputs were
      // discarded, the next output is a fresh-stream IDR.
      (void)mft_->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
      EnterCriticalSection(&q_cs_);
      input_seqs_.clear();
      LeaveCriticalSection(&q_cs_);
      stream_fresh_ = true;
      last_output_ms_ = now_ms();  // restart the wedge timer
      sink_.onKeyframeInstream(window_id_, "flush");
      return;
    }
    // Data in flight: MFT_MESSAGE_COMMAND_FLUSH (verified mftransform.h
    // SDK 26100) discards encoder state; the NEXT encoded output starts
    // a new stream -> IDR with fresh in-band SPS/PPS. The client's
    // VideoPipeline resets its decoder before a keyframe after a gap
    // and accepts in-band SPS/PPS in mid-stream access units.
    //
    // Measured 2026-11-28 (dev PC, Microsoft AVC DX12): a mid-stream
    // COMMAND_FLUSH with in-flight data WEDGES the in-box encoder (no
    // DrainComplete, no output for 20 s). The wait below is bounded;
    // on timeout the stream continues (re-establish is the app layer's
    // job). A stuck flush must not wedge the backend.
    mft_->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
    EnterCriticalSection(&q_cs_);
    flush_pending_ = true;
    LeaveCriticalSection(&q_cs_);
    const DWORD deadline = now_ms() + 2000;
    while (now_ms() < deadline && !dead_) {
      bool fp = false;
      EnterCriticalSection(&q_cs_);
      fp = flush_pending_;
      LeaveCriticalSection(&q_cs_);
      if (!fp) break;
      pumpUntil(50);  // DrainComplete arrives via the event pump
    }
    if (flush_pending_) {
      // Stuck flush: clear the flag so the backend does not wedge.
      EnterCriticalSection(&q_cs_);
      flush_pending_ = false;
      LeaveCriticalSection(&q_cs_);
    }
    sink_.onKeyframeInstream(window_id_, "flush");
  } catch (...) {
    markMftAbort();
  }
}

std::vector<MfEncoderCandidate> MfH264Encoder::surveyCandidates() {
  std::vector<MfEncoderCandidate> out;
  // ActivateObject is a COM call: the calling thread needs an
  // apartment. Measured (dev PC, interactive session, SDK 26100): on
  // a bare gtest main thread (no CoInitializeEx) every candidate
  // (including the working NVIDIA MFT) reported activate=0x800401F0
  // (CO_E_NOTINITIALIZED), masking real availability. Same pattern as
  // start(): init here only when this call did.
  bool com_here = false;
  if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
    com_here = true;
  }
  MFT_REGISTER_TYPE_INFO filter;
  memset(&filter, 0, sizeof(filter));
  filter.guidMajorType = MFMediaType_Video;
  filter.guidSubtype = MFVideoFormat_H264;
  IMFActivate** arr = nullptr;
  UINT32 count = 0;
  HRESULT he = MFTEnum2(MFT_CATEGORY_VIDEO_ENCODER,
                        MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT |
                            MFT_ENUM_FLAG_HARDWARE,
                        nullptr, &filter, nullptr, &arr, &count);
  if (FAILED(he) || !arr) {
    if (com_here) CoUninitialize();
    return out;
  }
  for (UINT32 i = 0; i < count; i++) {
    MfEncoderCandidate c;
    // HI-BOX-NO-VIDEO-FIX-V2: every COM call below is guarded. The
    // survey runs right after a failed start() on the dead-encoder PC,
    // where ActivateObject/Release against the remaining dead or
    // leaked MFT instances can throw C++ across the boundary or abort
    // (the documented exit-3 family — releaseOwned()'s note; a survey
    // test on this PC crashed once in a full-suite run and passed 290
    // ms later directly — STATUS.md 2026-12-04). A diagnostic must
    // never take the process down: on a throw the candidate is
    // reported with an exception token and the object is LEAKED
    // (bounded: one set per survey) — the file-wide leak-on-throw
    // discipline.
    try {
      LPWSTR nm = nullptr;
      UINT32 nlen = 0;
      if (SUCCEEDED(arr[i]->GetAllocatedString(MFT_FRIENDLY_NAME_Attribute,
                                               &nm, &nlen)) &&
          nm) {
        c.friendly_name.assign(nlen, '\0');
        for (UINT32 k = 0; k < nlen; k++)
          c.friendly_name[k] = static_cast<char>(nm[k]);
        CoTaskMemFree(nm);
      }
      IMFTransform* t = nullptr;
      HRESULT ha = arr[i]->ActivateObject(IID_PPV_ARGS(&t));
      if (SUCCEEDED(ha) && t) {
        // Set BEFORE the release: a throw there must still report the
        // candidate as activatable (the instance leaks, bounded).
        c.activatable = true;
        t->Release();
      } else {
        char buf[32];
        snprintf(buf, sizeof(buf), "activate=%08X",
                 static_cast<unsigned>(ha));
        c.detail = buf;
      }
    } catch (...) {
      c.detail = "survey_exception";
    }
    try {
      arr[i]->Release();
    } catch (...) {
      // Leaked by design (bounded); keep surveying.
    }
    out.push_back(std::move(c));
  }
  CoTaskMemFree(arr);
  if (com_here) CoUninitialize();
  return out;
}


}  // namespace remotewindows::win32
