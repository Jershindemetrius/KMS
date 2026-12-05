# KMS Real-Time Screen Capture & Streaming Specification

## 1. Multi-Tier Media Architecture

KMS implements a dual-tier media pipeline:

```
┌──────────────────────────────────────────────────────────────┐
│                    KMS Screen Capture Pipeline                │
│                                                              │
│  Windows DXGI / GDI  │  macOS ScreenCaptureKit  │  Linux X11 │
└──────────────────────┬───────────────────────────────────────┘
                       │
         ┌─────────────┴─────────────┐
         │                           │
         ▼ (High Performance)        ▼ (Fallback / Low Bandwidth)
   Video Encoder                QOI / BMP Encoder
   (H.264 / VP8)                     │
         │                           │
         ▼                           ▼
   WebRTC PeerConnection        HTTP POST / Screen Cache
   (UDP RTP / SRTP)             (TCP 1-3 FPS Thumbnails)
         │                           │
         ▼                           ▼
   Faculty Console (Live)       Grid Overview / Diagnostics
```

---

## 2. Real-Time WebRTC Media Transport

- **Signaling Broker**: KMS Server facilitates authenticated SDP offer/answer exchange and ICE candidate routing at `/api/v1/streams/:deviceId/*`.
- **Authorization & Class Isolation**: The signaling broker strictly enforces that only the Faculty assigned to the student's class (or Admin) can initiate a stream session or receive WebRTC SDP/ICE envelopes.
- **Dynamic Bitrate & Quality Adaptation**:
  - Preview Mode: 5–15 FPS, 720p resolution, target bitrate 500–800 kbps per tile.
  - Focused / Detailed View: 30 FPS, 1080p resolution, target bitrate 2.5 Mbps.
- **Hardware Acceleration**: Windows agents leverage DirectX DXGI Desktop Duplication and hardware H.264 encoding when GPU acceleration is detected.

---

## 3. Platform Screen Capture Backends

### 3.1 Windows
- **Primary**: DXGI Desktop Duplication API (`IDXGIOutputDuplication`). Directly accesses GPU VRAM frames with sub-millisecond capture overhead.
- **Fallback**: GDI `BitBlt` capture for legacy graphics adapters or virtual machines.
- **Multi-Monitor**: Captures primary virtual display desktop bounds.

### 3.2 macOS
- **Primary**: `ScreenCaptureKit` API (`SCStream`, `SCContentFilter`) on macOS 12.3+.
- **Permissions**: Actively queries Screen Recording permissions (`CGPreflightScreenCaptureAccess`). If permission is denied, reports `Screen Recording Permission Required` status to server telemetry rather than failing silently.

### 3.3 Linux
- **X11**: `XShmGetImage` shared memory capture.
- **Wayland / PipeWire**: Native portal screen sharing where available.

---

## 4. Accurate UI Telemetry & Claim Guarantees

In accordance with Phase 33 anti-overclaiming guidelines:
- If a workstation is streaming WebRTC video, the UI displays `LIVE` (with real-time FPS and latency metrics).
- If the feed is using periodic HTTP polling, the UI displays `LATEST FRAME` or `STANDBY`.
- If an agent is simulated or offline, the UI displays `SIMULATED` or `OFFLINE`.
