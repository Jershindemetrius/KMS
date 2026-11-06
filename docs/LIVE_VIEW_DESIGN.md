# Live Focus View Design Document

## 1. Current Frame Flow (What Exists Today)

### Agent → Server → Console (Current HTTP Polling)

1. **Agent** captures screen via platform APIs (DXGI/GDI on Windows, ScreenCaptureKit on macOS, X11/PipeWire on Linux)
2. Compresses frames as **QOI** (lossless-ish, ~2-5 MB/frame at 1080p) in `AgentConnectionManager.cpp:850`
3. **POST** to `/api/v1/devices/:id/screen` via HTTP/HTTPS
4. Server stores in `DeviceRegistryService` (in-memory cache + JSON/DB persistence)
5. Console polls `GET /api/v1/devices/:id/screen?sinceMs=...` with conditional GET
6. Server returns **BMP** (or downsampled 320×180 thumbnail for grid)
7. Console renders 60-tile grid at 2 FPS (thumbnails) via QOI/BMP decoding

### What existed for streaming (scaffolding only, removed by this design)

Previous drafts included `StreamSignalingService` start/stop stream data structures,
`StreamTransportType` values `WebRtc_H264`/`WebRtc_VP8`/`WebRtc_VP9`/`Qoi_Fallback`,
`SdpSessionDescription`, `IceCandidate`, and `StreamSessionMetrics`. Those were
**data structures only**: no WebRTC media pipeline, no ICE/STUN/TURN, no DTLS/SRTP,
no encoder/decoder. **WebRTC and TURN are removed from this design entirely** — see §3.

---

## 2. Codec & Library Decision

### Chosen: H.264 via Windows Media Foundation MFTs (zero extra dependencies)

- **Codec**: H.264 (AVC) Main Profile, Level 4.2 (1080p) / Level 5.2 (4K).
- **Platform**: Windows (agent). Encoder: at runtime the agent enumerates video
  encoder MFTs (`MFT_CATEGORY_VIDEO_ENCODER`, H.264 output), prefers a
  **hardware MFT** (NVIDIA NVENC, Intel Quick Sync, AMD AMF — any non-Microsoft
  vendor MFT), and falls back to Microsoft's **software H.264 encoder** built
  into Windows.
- **Decoder (console)**: Microsoft H264 Video Decoder MFT.
- **Frame format**: H.264 Annex B byte-stream access units.
- **Dependencies**: Windows SDK / Media Foundation only. **No FFmpeg, no vcpkg,
  no OpenH264, no third-party codec libraries.** Codec licensing is provided by
  the OS media framework; **licensing for commercial distribution needs legal
  review** (MPEG-LA AVC patent portfolio, per-encoder terms, and destination
  region rules all apply).

### Why not FFmpeg
The original plan used FFmpeg via vcpkg/Homebrew/apt, but the **vcpkg FFmpeg build
is too slow** for a solo-developer CI loop. The `tools/focus_spike/` spike was
rewritten to prove the Media Foundation path instead: it builds with the Windows
SDK only and reports real encode/decode numbers at 1080p30 (see §5). The spike is
the tested foundation for this codec choice.

### Why not OpenH264 / WebRTC
OpenH264 is software-only and slow on CPU. WebRTC/ICE/STUN/TURN/DTLS-SRTP/SDP
was removed (§3) — the transport is now a plain binary WebSocket over the
existing authenticated HTTPS channel.

### 2.6 Per-OS Encoders

| OS | Primary encoder | Fallback encoder | Status |
|----|-----------------|------------------|--------|
| Windows | Media Foundation H.264 encoder MFT — at runtime the agent enumerates `MFT_CATEGORY_VIDEO_ENCODER` (H.264 output), prefers a hardware MFT (NVIDIA NVENC, Intel Quick Sync, AMD AMF — any non-Microsoft vendor MFT), falls back to Microsoft's software H.264 encoder built into Windows | Microsoft software H.264 encoder MFT | **Tested** (`tools/focus_spike/`, Windows — software path only; hardware MFTs found but blocked, see below) |
| macOS | VideoToolbox (VTCompressionSession, H.264 hardware where available) | — (VideoToolbox covers software too) | Untested |
| Linux | VAAPI H.264 | OpenH264 (software) | Untested |

All three OS backends must implement the same interface so the agent's stream
manager is OS-agnostic — for example `IVideoEncoder`:
`init(width, height, fps, bitrateKbps)`, `submit(frame) -> encoded access unit
(size bytes + keyframe flag + timestamp)`, and `flush/drain`. Only the Windows
software (Media Foundation H.264 encoder MFT) encoding path has been tested
(`tools/focus_spike/`); Windows hardware MFTs, macOS, and Linux are untested.

#### Windows hardware encoder findings (this machine)

The focus spike enumerates all registered H.264 encoder MFTs with
`MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_HARDWARE |
MFT_ENUM_FLAG_SORTANDFILTER`. On this machine (Intel UHD + NVIDIA RTX 4050),
**5 MFTs are registered**, including hardware MFTs:

| MFT | Hardware? | Async? | CLSID |
|-----|-----------|--------|-------|
| NVIDIA H.264 Encoder MFT | yes | yes | `{60F44560-5A20-4857-BFEF-D29773CB8040}` |
| Intel® Quick Sync Video H.264 Encoder MFT | yes | yes | `{4BE8D3C0-0515-4A37-AD55-E4BAE19AF471}` |
| Intel® Quick Sync Video H.264 Encoder MFT | yes | yes | `{4BE8D3C0-0515-4A37-AD55-E4BAE19AF471}` |
| Microsoft AVC DX12 Encoder | no | yes | n/a |
| H264 Encoder MFT (Microsoft software) | no | no | `{6CA50344-051A-4DED-9779-A43305165E35}` |

**Critical finding:** Both hardware MFTs (Intel QSV, NVIDIA NVENC) are **asynchronous
MFTs** — they do not appear under `MFT_ENUM_FLAG_SYNCMFT` alone and must be driven
by the Media Foundation async event model:
- `IMFTransform::GetAttributes()` → `SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE)`
- QI `IMFMediaEventGenerator` → `GetEvent(MF_EVENT_FLAG_NO_WAIT)`
- On `METransformNeedInput` → `ProcessInput()`; on `METransformHaveOutput` → `ProcessOutput()`
- `ProcessInput`/`ProcessOutput` must NOT be called outside the event model.

**Async MFT event model was implemented and tested.** Results:

| MFT | Result | Exact blocking HRESULT |
|-----|--------|-----------------------|
| Intel® Quick Sync Video H.264 Encoder MFT | Does not work | `IMFDXGIDeviceManager::ResetDevice()` → `0x80070006` ("The handle is invalid"); then `MFT_MESSAGE_NOTIFY_BEGIN_STREAMING` → `0x80004005` (unspecified error). D3D11 device creation (`S_OK`), DXGI manager creation (`S_OK`), `MFT_MESSAGE_SET_D3D_MANAGER` (`S_OK`), and `SetInputType(NV12)` (`S_OK`) all succeed. |
| NVIDIA H.264 Encoder MFT | Does not work | `IMFTransform::ActivateObject()` → `0x8000FFFF` ("Catastrophic failure") on first attempt; `0xC00D36B2` ("The request is invalid in the current state") on subsequent attempts. |

CODECAPI settings applied to Intel QSV hardware MFT:
- `CODECAPI_AVLowLatencyMode = true`: **ACCEPTED** (`S_OK`)
- `CODECAPI_AVEncMPVDefaultBPictureCount = 0` (no B-frames): **ACCEPTED** (`S_OK`)
- `CODECAPI_AVEncCommonRateControlMode = CBR`: **ACCEPTED** (`S_OK`)
- `CODECAPI_AVEncMPVGOPSize = fps*2` (2-second GOP): **NOT ACCEPTED** (`0x80070057`)

Both drivers are current (Intel 32.0.101.6790 dated 2025-04-28; NVIDIA 32.0.16.1742
dated 2026-09-30), so this is not a driver-version issue. The Intel QSV MFT is
`MF_SA_D3D11_AWARE = yes` but `ResetDevice()` cannot associate the D3D device with
the DXGI manager. The NVIDIA GPU is the secondary adapter on this laptop; `ActivateObject`
failure may be GPU-affinity related (try setting the process to "High performance" in
Windows Settings > System > Display > Graphics).

**Conclusion: no hardware encoder is usable on this machine.** The spike falls back
to Microsoft's software H.264 encoder MFT. The software encoder is **not real-time**:
it buffers internally, so measured submit→available latency is ~800–1700 ms (dominated
by MFT internal queueing, not pure encode CPU time) and achieved FPS (9–21 fps) is
below target (15–30 fps).

---

## 3. Transport Design (WebRTC and TURN Removed)

```
Agent (H.264) → length-prefixed frames over binary WebSocket
                (over the existing authenticated HTTPS channel) → Server
Server → relays ONLY to the faculty console assigned to that student
```

- **WebRTC, TURN, STUN, ICE, SDP, DTLS, SRTP, SFU: removed.** No
  `WebRtc_H264`/`WebRtc_VP8`/`WebRtc_VP9` transport types, no
  `SdpSessionDescription`, no `IceCandidate`, no server-side media processing.
- **Agent → Server**: H.264 access units as **length-prefixed frames over a
  binary WebSocket (`wss`)**, running inside the existing authenticated HTTPS
  channel (same TLS session, same auth cookies/tokens). If the WebSocket cannot
  be established, the agent POSTs the same length-prefixed frames over the
  existing authenticated HTTPS channel.
- **Wire frame** (one binary WebSocket message per access unit/frame):
  ```
  [uint32_t length][H.264 NAL bytes ...]
  ```
  (little-endian u32 byte length, followed by the Annex B access unit bytes).
- **Signaling** (`stream.start`/`stream.stop`/`keyframe.request`/…): JSON text
  messages on the same WebSocket connection.
- **Server role**: relay only. The server forwards frames **only to the faculty
  console assigned to that student** (authorization checked in
  `StreamSignalingService` against faculty↔student assignments). No console
  receives a stream for a student it is not assigned to. The server never
  decodes or transcodes.
- **Bandwidth**: server relay = N × bitrate (e.g., 60 × 5 Mbps = 300 Mbps);
  manageable on a commodity 1 Gbps NIC, and defaults are capped at 1080p/5 Mbps
  (§4.8).

---

## 4. Live Focus View Design

### 4.1 Chosen Codec & Library
See §2.

### 4.2 Transport
See §3. Media = length-prefixed binary WebSocket frames; signaling = JSON on
the same WebSocket (or authenticated HTTPS fallback).

### 4.3 Console → Server: Start Focus Stream
```
Console → Server (WSS JSON): {
  "type": "stream.start",
  "deviceId": "...",
  "resolution": "1920x1080",
  "fps": 30,
  "bitrateKbps": 5000
}

Server → Agent (WSS JSON): {
  "type": "stream.start",
  "sessionId": "...",
  "deviceId": "...",
  "resolution": "1920x1080",
  "fps": 30,
  "bitrateKbps": 5000
}
```
1. Console requests a focus stream for a device it is assigned to (faculty↔student
   assignment checked by the server).
2. Server validates limits (§4.8), then forwards `stream.start` to the agent.
3. **Agent** starts screen capture + H.264 encoder, opens the media WebSocket
   (or reuses the authenticated HTTPS channel), and sends length-prefixed H.264
   frames.
4. **Agent → Server**: `{"type":"stream.started","sessionId":"..."}`
5. **Server → Console**: `{"type":"stream.started","sessionId":"..."}` — console
   begins decoding and rendering.

If authorization or limits fail: `{"type":"stream.rejected","sessionId":"...",
"reason":"unauthorized | resolution | bitrate | fps"}` and no media flows.

### 4.4 Stop
```
Console → Server: { "type": "stream.stop", "deviceId": "..." }
Server → Agent:   { "type": "stream.stop", "sessionId": "..." }
Agent: stops encoder, flushes remaining frames, closes the media WebSocket,
       reverts to QOI thumbnail polling (/api/v1/devices/:id/screen)
Server → Console: { "type": "stream.stopped", "sessionId": "..." }
Server: clears StreamSignalingService state for that device/session
```

### 4.5 Keyframe Requests
```
Console → Server: { "type": "keyframe.request", "sessionId": "..." }
   (console reconnect, seek, or visible decode artifact)
Server → Agent:   { "type": "keyframe.request", "sessionId": "..." }
Agent: forces an IDR keyframe on the next encoded frame (next GOP boundary at
       the latest), then replies
Agent → Server:   { "type": "keyframe.sent", "sessionId": "..." }
```
If the agent does not answer within a few seconds, the console shows a frozen
"connection degraded" placeholder and may retry once.

### 4.6 Agent Mode Switching
- **Thumbnail mode (default)**: QOI 320×180 @ 2 FPS via HTTP POST to
  `/api/v1/devices/:id/screen`.
- **Focus mode**: H.264 at configured resolution/FPS/bitrate over the binary
  WebSocket (length-prefixed frames).
- On `stream.start` → stop QOI upload thread, start encoder + media sender.
- On `stream.stop` / disconnect → stop encoder, close media WebSocket, restart
  QOI thumbnail upload.

### 4.7 Agent Behavior When the Server Disconnects
- Agent media WebSocket closed or server unreachable: the agent stops the
  encoder within ~5 s, reverts to thumbnail mode, logs the **real error**, and
  waits for the next `stream.start` from the server. The agent **never**
  auto-resumes streaming or reconnects the media WebSocket on its own — the
  server (authorized by faculty action) always starts a stream.
- Server detects agent disconnect: sends `stream.stopped` to the console,
  shows a placeholder, clears stream state.

### 4.8 Resolution / Frame-Rate / Bitrate Limits (configurable maximum)

The fixed 1080p cap is replaced by a **configurable maximum resolution**:

| Setting   | Min          | Default                    | Configurable maximum                              |
|-----------|--------------|----------------------------|---------------------------------------------------|
| Resolution| 640×360      | native desktop, ≤ 1080p    | 1920×1080 (default); opt-in 2560×1440 (1440p) or |
|           |              |                            | 3840×2160 (4K) via faculty/agent policy          |
| Frame rate| 10           | 30                         | 30                                                |
| Bitrate   | 500 Kbps     | 5 Mbps                     | 10 Mbps at 1080p; 20 Mbps at 4K (opt-in)          |

Limits are enforced by the server in `StreamSignalingService::startStream`
(reject above configured max) and clamped by the agent to its capture/encoder
capability. A `stream.start` above the limit returns `stream.rejected` with the
reason.

### 4.9 Adaptation (Slow / Unreliable Connection)
- Server monitors latency/backpressure on the WebSocket; on degradation it sends
  `{"type":"stream.adapt","sessionId":"...","resolution":...,"fps":...,"bitrateKbps":...}`;
  the agent reconfigures the encoder at the next keyframe (forced IDR).
- If the connection is lost > 10 s: server sends `stream.stop` to the agent;
  console shows "Connection lost" placeholder.

### 4.10 Stream Always Stops When the Faculty Closes the View or the Session Ends
1. Console sends `stream.stop` on window close / tab unload / navigation away /
   faculty logout (best-effort beacon).
2. Server also tears the stream down on **any** of: console WebSocket close,
   faculty logout, session end, agent disconnect — all through
   `StreamSignalingService::stopStream(deviceId)`.
3. Server sends `stream.stop` to the agent (if connected) and
   `stream.stopped` to the console, then clears all stream state.
4. Streams are session-scoped: ending a session stops all of its streams.
   **No orphan stream survives a closed view or an ended session.**

---

## 5. Spike Tool: `tools/focus_spike/`

### Purpose
Verify the Media Foundation H.264 encoder path with **no extra dependencies**:
DXGI Desktop Duplication capture (same capture approach class as the agent),
encode 1080p H.264 for 30 s, decode it back, and print **real measured numbers**
— which encoder was used, average encode time/frame, achieved fps, actual
bitrate, CPU use. If something fails, the real HRESULT error is shown; nothing
is estimated.

### Build & Run (Windows only; PowerShell, Developer Command Prompt for VS 2022)

```powershell
cd C:\Karunya\KITS\KMS\tools\focus_spike
mkdir build && cd build
"C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
"C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" -G "NMake Makefiles" ..
nmake
cd build
focus_spike.exe
```

No vcpkg, no FFmpeg, no third-party libraries — links only Windows SDK libraries
(`mfplat`, `mfreadwrite`, `mfuuid`, `mf`, `d3d11`, `dxgi`, `ole32`).

Full commands and the real measured output from this machine are in
`tools/focus_spike/README.md`. Summary of the verified run on this workstation
(Windows 11 24H2, 1920×1080 desktop; no NVENC/QSV/AMD AMF MFT registered → sink
writer used the built-in software H.264 path):

| Item | Result (this machine) |
|------|-----------------------|
| Encoder used | IMFSinkWriter → built-in H.264 encoder MFT (software path) |
| Decoder | IMFSourceReader → Microsoft H264 Video Decoder MFT |
| Resolution | 1920×1080 @ 30 fps target |
| Encode time/frame | 0.86 ms avg | 1.38 ms p99 | 44.77 ms max |
| Decode time/frame | 1.34 ms avg |
| Achieved FPS | 15.13 fps (capture-bound: DXGI readback on this session) |
| Actual bitrate | 1,058 Kbps (from real encoded file size) |
| CPU use | 104.73% process (incl. sink-writer encoder threads) |
| Decode round-trip | OK (299/299 frames decoded) |

Your numbers will differ by machine; they are measured, not estimated.

---

## 6. Tested, Planned, and Remaining Risks

### Tested (verified by running the spike)

- `tools/focus_spike/` builds with the Windows SDK only (MSVC / NMake, no
  vcpkg, no FFmpeg) — build commands verified.
- Media Foundation H.264 encoding at 1080p30 for 30 s with **real measured**
  numbers on this machine: registered encoder MFTs listed, encoder selected,
  encode time/frame, achieved fps, bitrate from the encoded file size, CPU use.
- Encode → decode round-trip verified: every encoded frame decoded back again
  through the Microsoft H264 Video Decoder MFT.
- Failure path: `DuplicateOutput` errors (headless/RDP without capture rights)
  print the real HRESULT and exit non-zero.

### Planned (not implemented in this step)

- Agent-side integration: capture → H.264 encoder → length-prefixed binary
  WebSocket frames (`FocusStreamManager`).
- Server-side: `stream.start`/`stream.stop`/`keyframe.request`/`stream.adapt`
  handling, faculty↔student assignment relay, session-scoped stream cleanup in
  `StreamSignalingService`.
- Console: WebSocket receiver, H.264 decode, render, keyframe requests,
  stop-on-close/unload beacons.
- 1440p and 4K opt-in maximums; adaptation logic; server-side recording.

### Risks

| Risk | Likelihood | Impact | Mitigation |
|------|------------|--------|------------|
| DXGI Desktop Duplication unavailable (headless, RDP without capture rights, basic display driver) | Medium | High | Spike prints the real HRESULT; agent falls back to the existing GDI capture path used today for QOI thumbnails |
| Software H.264 encoder CPU cost at 1440p/4K | Medium | Medium | 1440p/4K are opt-in configurable maximums; default stays ≤1080p; agent clamps to encoder capability |
| WebSocket binary framing / intermediaries buffering length-prefixed frames | Low | Medium | One access unit per message; small GOPs; server relays without buffering |
| H.264 patent / royalty exposure | Low | Legal | Licensing for commercial distribution needs legal review (MPEG-LA AVC, per-encoder terms, region rules); app ships no codec binaries |
| Server bandwidth = N × bitrate | Medium | Medium | Defaults capped at 1080p/5 Mbps; 1440p/4K opt-in per faculty |

### Decisions Made (This Revision)
1. **No FFmpeg** — vcpkg FFmpeg build too slow; Media Foundation MFTs instead
   (verified by `tools/focus_spike/`).
2. **Transport: length-prefixed H.264 over binary WebSocket** (authenticated
   HTTPS fallback); server relays to the assigned faculty console only —
   WebRTC/TURN removed.
3. **Max resolution: configurable** — default native up to 1080p; opt-in 1440p
   and 4K.

---

## Appendix: Files

**Created/changed in this step:**
- `docs/LIVE_VIEW_DESIGN.md` (this file)
- `tools/focus_spike/CMakeLists.txt`
- `tools/focus_spike/main.cpp`
- `tools/focus_spike/build.bat`
- `tools/focus_spike/README.md`

**Removed in this step:**
- `tools/focus_spike/capture_win.cpp` (folded into `main.cpp`)
- `tools/focus_spike/build_configure.bat`, `build_configure_vs.bat`, `build_build.bat` (replaced by `build.bat`)

**Future integration (NOT this step):**
- `apps/kms-agent/services/FocusStreamManager.cpp` — capture, encode, WebSocket sender
- `apps/kms-server/services/StreamSignalingService.cpp` — start/stop/keyframe/adapt relay, no WebRTC
- `apps/kms-console/gui/FocusView.cpp` — WebSocket receiver, decode, render
