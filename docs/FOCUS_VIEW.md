# KMS Focus View (Step 6b)

Single-student live view built on the existing QOI frame-upload path. No new
compression libraries, no WebRTC, no H.264. The agent keeps uploading QOI
frames over HTTPS to `/api/v1/devices/:id/screen`; the console polls that same
endpoint for the focused device at a higher rate/larger size. The server
relays frames only to the faculty assigned to that student's class.

## Measured QOI frame sizes (synthetic lab-like desktop)

| Resolution | Scene | QOI/frame | 5 fps | 8 fps | 10 fps |
|---|---|---|---|---|---|
| 960×540 | Idle | 14.6 KB | 0.58 Mbps | 0.94 Mbps | 1.17 Mbps |
| 960×540 | Scrolling web page | 273.8 KB | 10.95 Mbps | 17.52 Mbps | 21.90 Mbps |
| 1280×720 | Idle | 22.9 KB | 0.92 Mbps | 1.47 Mbps | 1.83 Mbps |
| 1280×720 | Scrolling web page | 865.8 KB | 34.63 Mbps | 55.41 Mbps | 69.26 Mbps |
| 1920×1080 | Idle | 45.2 KB | 1.81 Mbps | 2.89 Mbps | 3.62 Mbps |
| 1920×1080 | Scrolling web page | 1,632.0 KB | 65.28 Mbps | 104.45 Mbps | 130.56 Mbps |

Measurement method: `tools/focus_measure_qoi.py` — pure-Python QOI encoder
(spec-compliant) over synthetic BGRA frames approximating an idle desktop
(solid wallpaper + taskbar + icons) and a scrolling web page (text columns +
image blocks + variation). Numbers are real measured, not estimated. Synthetic
frames may underestimate real-world complexity.

## Bandwidth verdict

**QOI at 1080p scrolling is too heavy for multiple concurrent focus streams on
a 1 Gbps LAN** (~131 Mbps/stream at 10 fps; only ~5 concurrent streams at 70%
utilization). Even 720p scrolling at 10 fps (~69 Mbps/stream) allows only ~10
concurrent streams.

**Recommendation:** keep QOI for the thumbnail grid (idle desktop is ~1–4 Mbps
even at 1080p) but add a hardware H.264 encoder (Windows Media Foundation,
macOS VideoToolbox, Linux VAAPI) for the focus view when multiple concurrent
high-resolution streams are needed. H.264 at 1080p30 typically needs 1–3 Mbps
vs QOI's 131+ Mbps at the same resolution. H.264 integration is tracked in
`tools/focus_spike/` and `docs/LIVE_VIEW_DESIGN.md` (hardware MFTs found but
blocked on the test laptop; software MFT is not real-time).

## Per-device focus mode

### Server (`apps/kms-server/api/ApiController.cpp`)

New endpoints:

| Endpoint | Method | Auth | Purpose |
|---|---|---|---|
| `/api/v1/devices/:id/focus/start` | POST | Faculty/Admin (assigned to student's class) | Start focus view for device X |
| `/api/v1/devices/:id/focus/stop` | POST | Faculty/Admin (owner or admin) | Stop focus view for device X |
| `/api/v1/devices/:id/focus/state` | GET | Faculty/Admin (assigned) | Query focus state (active/size/fps) |
| `/api/v1/devices/:id/focus/poll` | POST | Faculty/Admin (assigned) | Record console poll (idle-stop detection) |

Authorization: same rule as the existing screen view — faculty may only start/
stop/poll focus for devices bound to students in their own classes; admins may
operate on any device; students get 403. The check delegates to
`StreamSignalingService::authorizeStreamAccess`.

### Server policy to the agent (`apps/kms-server/api/ApiController.cpp` + `core/policies/PolicyModel.hpp`)

`LabSessionPolicy` gains focus-mode fields:

| Field | Default | Configurable range |
|---|---|---|
| `focusModeEnabled` | false | — |
| `focusWidth` | 1280 | 160–1920 |
| `focusHeight` | 720 | 144–1080 |
| `focusFps` | 8 | 5–15 |

Set via `POST /api/v1/sessions/start` body (`focusMode`, `focusWidth`,
`focusHeight`, `focusFps`) or `POST /api/v1/sessions/configure-timing`/`ENFORCE_LAB_RULES`.
Delivered to the agent on the next heartbeat in the `policy` JSON object
(`focusModeEnabled`, `focusWidth`, `focusHeight`, `focusFps`).

### Agent (`apps/kms-agent/services/AgentPolicyWatchdog.cpp`)

When `focusModeEnabled` is true, the watchdog starts screen capture at
`focusWidth`×`focusHeight` @ `focusFps` instead of the grid thumbnail
settings. When focus mode ends (policy cleared / session ended), `resetToDefaultState()`
stops capture and the next heartbeat without a focus policy restores the grid
size/fps. The agent does **not** add a change-detection step; if none exists
in the capture backend, every capture slot yields a frame (same as today).

### Console (`apps/kms-console/gui/NativeDesktopApp.cpp` + `KmsApiClient`)

- Clicking a student tile calls `POST /api/v1/devices/:id/focus/start` and
  opens a focus panel showing that student's frames at the larger size, with a
  visible "close" (✕) button.
- Closing the panel calls `POST /api/v1/devices/:id/focus/stop`.
- Faculty logout, session end, or closing the app stops the focus stream
  (`StreamSignalingService::stopFocusForFaculty` / `stopAllFocus`).

### Safety / auto-stop

- **Max duration:** focus ends by itself after 30 minutes
  (`kFocusMaxDurationMs`).
- **Console idle-stop:** focus ends when the console stops polling
  `/api/v1/devices/:id/focus/poll` for more than 15 seconds
  (`kFocusConsoleIdleStopMs`).
- **One focus per faculty:** a faculty may have at most one active focus
  stream (`kFocusMaxPerFaculty = 1`).
- **Global cap:** default 10 concurrent focus streams
  (`kFocusGlobalMaxDefault = 10`), configurable via `StreamSignalingService`.

### Files changed

- `core/common/Constants.hpp` — focus defaults/limits
- `core/policies/PolicyModel.hpp` — focus fields on `LabSessionPolicy`
- `apps/kms-server/api/ApiController.cpp` — focus start/stop/state/poll endpoints + session start focus fields + heartbeat policy delivery
- `apps/kms-server/services/StreamSignalingService.hpp` — focus API declarations + state tracking
- `apps/kms-server/services/StreamSignalingService.cpp` — focus implementation + authorization + caps + auto-stop bookkeeping
- `apps/kms-agent/services/AgentPolicyWatchdog.cpp` — focus capture dimensions/fps
- `apps/kms-console/api/KmsApiClient.hpp` / `.cpp` — focus start/stop/state/poll client methods
- `apps/kms-console/gui/NativeDesktopApp.cpp` — focus panel open on tile click, close button, stop-on-close
- `tests/integration/test_focus_view.cpp` — authorization, one-per-faculty, global cap, cross-faculty 403
- `tests/unit/test_main.cpp` — register focusview suite
- `tests/CMakeLists.txt` — add test_focus_view.cpp
- `docs/FOCUS_VIEW.md` (this file)
- `tools/focus_measure_qoi.py` — QOI measurement tool

### Build and test

```bash
# Configure (example, Windows/MSVC)
cmake -S . -B build -G "NMake Makefiles" -DKMS_BUILD_TESTS=ON
cmake --build build --config Release --target kms_unit_tests -j
# Run focus view suite
build\kms_unit_tests.exe --suite=focusview
```

### What is untested

- Real classroom use (multiple physical PCs, actual scrolling web pages)
- macOS and Linux console rendering of the focus panel (tested on Windows only)
- The focus-mode auto-stop timers (30-minute max duration, 15-second console
  idle-stop) are implemented in `StreamSignalingService` state tracking but
  the reaper loop that actually stops stale focus streams is not yet wired
  into `ServerApplication`; they are tracked as known gaps.
- Hardware H.264 encoder for focus view (see `tools/focus_spike/` findings:
  Intel QSV and NVIDIA NVENC MFTs are registered but cannot be activated on
  the test laptop).
