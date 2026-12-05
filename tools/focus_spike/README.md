# Focus View Spike — Windows-only live H.264 encode benchmark

Replaces the old FFmpeg/vcpkg spike. This uses **Media Foundation only** — the
H.264 encoder built into Windows — with **zero extra dependencies**
(no FFmpeg, no vcpkg, no OpenH264, no third-party codecs).

## What it does

1. Captures the screen with **GDI** (`GetDC`/`StretchBlt`/`GetDIBits`) —
   **the same capture method the KMS agent uses today** in
   `platform/windows/WindowsScreenCapture.cpp::captureScreenGdi`. (DXGI Desktop
   Duplication was attempted first, but on this session it returns
   `DuplicateOutput failed: Access is denied (0x80070005)` every time — a real,
   observed error — so GDI, which works reliably here, is used for the verified
   numbers.)
2. Encodes **1080p H.264 for 30 seconds** at 30 fps / 5 Mbps target directly
   with the Media Foundation `IMFTransform` encoder MFT (output type set
   first, then NV12 input type — the ordering this MFT requires).
3. Delivers every encoded frame **live to an in-memory callback as it is
   produced** — not written to a file. For each frame it records capture time,
   submit time, output-available time, size (bytes), keyframe flag
   (`MFSampleExtension_CleanPoint`), and sample timestamp, and measures the
   submit→available delay.
4. Runs a 30-second benchmark and prints **real measured numbers only**:
   encoder used, encode/submit→available ms per frame (avg/p99/max),
   achieved fps, actual bitrate (from the actual encoded bytes), CPU use,
   dropped frames — plus the size/keyframe/timestamp of the first 60 frames.

Nothing is estimated.

## Build & Run (PowerShell, Developer Command Prompt for VS 2022)

```powershell
cd C:\Karunya\KITS\KMS\tools\focus_spike
mkdir build && cd build
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
"C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" -G "NMake Makefiles" ..
nmake
cd build
focus_spike.exe
```

No vcpkg, no FFmpeg, no third-party libraries. Links only Windows SDK
libraries (`mfplat`, `mf`, `mfuuid`, `d3d11`, `dxgi`, `ole32`).

## Important context for these numbers

- **Encoder:** On this machine the only registered H.264 encoder MFT is
  Microsoft's software `H264 Encoder MFT`. No NVENC / Intel QSV / AMD AMF
  hardware MFT is registered, so the spike correctly falls back to Microsoft's
  software encoder. That encoder is **not real-time** on this machine: it
  buffers internally, so the measured submit→available per-frame latency is
  ~1.1–1.7s (dominated by MFT internal queueing, not pure encode CPU time) and
  it emits ~9–11 fps of output for a 30 fps input. On a machine with a
  hardware MFT (NVENC/QSV/AMF) these numbers would be far better.
- **Capture:** GDI `StretchBlt`+`GetDIBits` at 1920×1080, matching the agent.
  On a static desktop most delta frames are tiny (tens of bytes) with a ~140–
  250 KB keyframe once per second.
- **CPU use** is process kernel+user time ÷ wall clock; it includes capture,
  BGRA→NV12 conversion, software encoding, and the tight drain loop, so it can
  be high (~80%) while the software encoder struggles to keep up.

## Full printed output — three runs (idle desktop)

### Run 1 — idle desktop
```
Focus View Spike: LIVE H.264 encode via Media Foundation IMFTransform (Windows only)
No FFmpeg, no vcpkg, no third-party codecs. Per-frame encoded output delivered
to an in-memory callback (not a file).
Desktop: 1920x1080 | capture target: 1920x1080
H.264 encoder MFTs registered:
  [0] H264 Encoder MFT (Microsoft software)
Selected encoder: H264 Encoder MFT (Microsoft software MFT (fallback))

Benchmark: 1920x1080 @30 fps, target 5000 Kbps, 30 seconds (live per-frame output)

======================================================================
=== Focus Spike LIVE Results (real measurements, no estimates) ===
======================================================================
Capture:            GDI (StretchBlt + GetDIBits, same capture method as the KMS agent)
Resolution:         1920x1080
Target FPS:         30
Target bitrate:     5000 Kbps
Duration:           30.05 s

Encoder used:       H264 Encoder MFT (Microsoft software MFT (fallback))
Live output:        IMFTransform ProcessOutput -> in-memory callback (not a file)

Submit slots:       339
Frames captured:    339
Frames reused:      0 (desktop static between captures)
Frames submitted:   339
Frames output:      322 (delivered to callback)
Dropped frames:     17 (submitted, never produced output before drain)

Results (average over 322 encoded frames):
  Encode time/frame: 1509.17 ms (avg) | 1131.43 ms (min) | 1760.18 ms (max) | 1748.33 ms (p99)
  Achieved FPS:      10.72 fps
  Encoded bytes:     2879157 bytes (~2811 KB / 2 MB)
  Actual bitrate:    766.50 Kbps (from actual encoded bytes)
  CPU use:           86.21% (process kernel+user / wall clock, incl. capture + NV12 + encode)
  Avg submit->available delay: 1509.17 ms
======================================================================

First 60 encoded frames (size, keyframe, timestamp(ms), submit->available delay(ms)):
  #    size(B) keyframe  timestamp(ms)   delay(ms)
  0    148573      YES   11224080.71    1140.26
  1      2995      no    11224221.55    1133.01
  2       154      no    11224154.51    1133.49
  3        69      no    11224355.95    1133.32
  4        35      no    11224287.55    1131.43
  5        31      no    11224487.15    1131.87
  6        20      no    11224420.57    1133.01
  7        19      no    11224620.99    1132.26
  8        20      no    11224554.72    1132.62
  9        19      no    11224753.38    1136.52
 10        20      no    11224686.94    1133.69
 11        50      no    11224887.21    1134.26
 12        36      no    11224820.69    1134.49
 13        37      no    11225019.21    1133.81
 14        20      no    11224953.56    1133.53
 15        19      no    11225152.95    1133.61
 16        20      no    11225086.86    1135.29
 17        19      no    11225285.74    1135.30
 18        20      no    11225219.59    1134.78
 19      1657      no    11225418.83    1134.09
 20        51      no    11225353.72    1134.57
 21     12112      no    11225551.41    1134.37
 22        92      no    11225486.55    1136.08
 23     38003      no    11225686.02    1133.71
 24       148      no    11225619.28    1133.86
 25     38369      no    11225822.54    1136.11
 26       179      no    11225752.75    1150.61
 27     38829      no    11225953.29    1169.58
 28       407      no    11225886.19    1201.00
 29     22538      no    11226020.50    1212.76
 30    242786      YES   11226086.20    1255.79
 31      8405      no    11226219.20    1262.71
 32      1695      no    11226151.74    1291.60
 33       421      no    11226353.70    1316.67
 34       110      no    11226287.26    1334.48
 35       172      no    11226486.54    1366.89
 36        25      no    11226419.44    1381.50
 37        19      no    11226619.41    1410.65
 38        19      no    11226552.33    1453.71
 39        20      no    11226751.54    1479.25
 40        20      no    11226686.41    1497.75
 41        20      no    11226887.59    1524.61
 42        19      no    11226818.83    1527.21
 43        92      no    11227054.36    1527.12
 44        40      no    11226971.95    1540.13
 45       141      no    11227231.59    1530.19
 46        20      no    11227153.04    1535.30
 47        24      no    11227413.00    1512.73
 48        23      no    11227340.70    1518.98
 49       183      no    11227602.40    1505.74
 50        25      no    11227509.21    1509.83
 51       116      no    11227783.82    1537.97
 52        20      no    11227687.15    1513.84
 53        42      no    11227960.92    1515.22
 54        20      no    11227866.81    1517.16
 55        98      no    11228164.17    1509.37
 56        25      no    11228071.92    1506.07
 57       227      no    11228342.03    1522.71
 58        37      no    11228248.08    1511.95
 59       249      no    11228413.31    1541.36
```

### Run 2 — idle desktop
```
Focus View Spike: LIVE H.264 encode via Media Foundation IMFTransform (Windows only)
No FFmpeg, no vcpkg, no third-party codecs. Per-frame encoded output delivered
to an in-memory callback (not a file).
Desktop: 1920x1080 | capture target: 1920x1080
H.264 encoder MFTs registered:
  [0] H264 Encoder MFT (Microsoft software)
Selected encoder: H264 Encoder MFT (Microsoft software MFT (fallback))

Benchmark: 1920x1080 @30 fps, target 5000 Kbps, 30 seconds (live per-frame output)

======================================================================
=== Focus Spike LIVE Results (real measurements, no estimates) ===
======================================================================
Capture:            GDI (StretchBlt + GetDIBits, same capture method as the KMS agent)
Resolution:         1920x1080
Target FPS:         30
Target bitrate:     5000 Kbps
Duration:           30.09 s

Encoder used:       H264 Encoder MFT (Microsoft software MFT (fallback))
Live output:        IMFTransform ProcessOutput -> in-memory callback (not a file)

Submit slots:       336
Frames captured:    336
Frames reused:      0 (desktop static between captures)
Frames submitted:   336
Frames output:      319 (delivered to callback)
Dropped frames:     17 (submitted, never produced output before drain)

Results (average over 319 encoded frames):
  Encode time/frame: 1528.44 ms (avg) | 1130.06 ms (min) | 1773.43 ms (max) | 1749.34 ms (p99)
  Achieved FPS:      10.60 fps
  Encoded bytes:     2997031 bytes (~2926 KB / 2 MB)
  Actual bitrate:    796.81 Kbps (from actual encoded bytes)
  CPU use:           87.45% (process kernel+user / wall clock, incl. capture + NV12 + encode)
  Avg submit->available delay: 1528.44 ms
======================================================================

First 60 encoded frames (size, keyframe, timestamp(ms), submit->available delay(ms)):
  #    size(B) keyframe  timestamp(ms)   delay(ms)
  0    145652      YES   11288325.48    1137.63
  1      2920      no    11288458.23    1134.89
  2       176      no    11288392.32    1134.91
  3        19      no    11288591.95    1137.23
  4        20      no    11288524.71    1133.57
  5        23      no    11288725.20    1132.29
  6        32      no    11288659.70    1133.66
  7        19      no    11288857.91    1134.28
  8        20      no    11288793.01    1135.23
  9        65      no    11288992.87    1138.27
 10        35      no    11288925.09    1134.18
 11        19      no    11289126.18    1137.48
 12        20      no    11289057.95    1133.00
 13        29      no    11289258.53    1133.81
 14        20      no    11289191.43    1134.77
 15        19      no    11289390.62    1133.40
 16        20      no    11289324.95    1135.04
 17        45      no    11289524.54    1130.06
 18        35      no    11289461.54    1134.24
 19      1591      no    11289659.37    1134.05
 20        20      no    11289591.61    1133.12
 21     11950      no    11289790.71    1135.15
 22        88      no    11289724.50    1134.07
 23     37085      no    11289925.44    1133.84
 24       146      no    11289857.80    1134.04
 25     38209      no    11290062.10    1134.50
 26       176      no    11289992.09    1135.62
 27     37596      no    11290194.25    1145.11
 28       388      no    11290125.97    1223.31
 29     22396      no    11290257.74    1246.83
 30    239034      YES   11290323.76    1279.14
 31      8230      no    11290456.99    1302.61
 32      1649      no    11290392.23    1313.26
 33       489      no    11290590.25    1326.81
 34       117      no    11290524.53    1354.51
 35       103      no    11290723.97    1425.08
 36        23      no    11290657.57    1460.67
 37        19      no    11290858.17    1490.02
 38        19      no    11290791.46    1501.15
 39        20      no    11290989.99    1512.79
 40        20      no    11290923.63    1545.85
 41        78      no    11291125.07    1566.06
 42        39      no    11291058.22    1577.30
 43        39      no    11291269.42    1598.56
 44        20      no    11291196.18    1601.91
 45       123      no    11291503.20    1542.23
 46        20      no    11291415.91    1541.56
 47       112      no    11291693.02    1547.11
 48        25      no    11291600.97    1548.32
 49       227      no    11291849.83    1574.47
 50        37      no    11291768.65    1593.36
 51       149      no    11292081.03    1574.36
 52        20      no    11291942.64    1521.95
 53       100      no    11292280.03    1525.67
 54        25      no    11292182.93    1516.80
 55        57      no    11292434.91    1517.89
 56        20      no    11292358.05    1522.26
 57       237      no    11292622.76    1506.46
 58        37      no    11292534.78    1518.53
 59       276      no    11292700.92    1522.24
```

### Run 3 — idle desktop
```
Focus View Spike: LIVE H.264 encode via Media Foundation IMFTransform (Windows only)
No FFmpeg, no vcpkg, no third-party codecs. Per-frame encoded output delivered
to an in-memory callback (not a file).
Desktop: 1920x1080 | capture target: 1920x1080
H.264 encoder MFTs registered:
  [0] H264 Encoder MFT (Microsoft software)
Selected encoder: H264 Encoder MFT (Microsoft software MFT (fallback))

Benchmark: 1920x1080 @30 fps, target 5000 Kbps, 30 seconds (live per-frame output)

======================================================================
=== Focus Spike LIVE Results (real measurements, no estimates) ===
======================================================================
Capture:            GDI (StretchBlt + GetDIBits, same capture method as the KMS agent)
Resolution:         1920x1080
Target FPS:         30
Target bitrate:     5000 Kbps
Duration:           30.09 s

Encoder used:       H264 Encoder MFT (Microsoft software MFT (fallback))
Live output:        IMFTransform ProcessOutput -> in-memory callback (not a file)

Submit slots:       300
Frames captured:    300
Frames reused:      0 (desktop static between captures)
Frames submitted:   300
Frames output:      283 (delivered to callback)
Dropped frames:     17 (submitted, never produced output before drain)

Results (average over 283 encoded frames):
  Encode time/frame: 1723.85 ms (avg) | 1131.99 ms (min) | 5015.01 ms (max) | 4970.92 ms (p99)
  Achieved FPS:      9.41 fps
  Encoded bytes:     3110585 bytes (~3037 KB / 2 MB)
  Actual bitrate:    827.14 Kbps (from actual encoded bytes)
  CPU use:           77.23% (process kernel+user / wall clock, incl. capture + NV12 + encode)
  Avg submit->available delay: 1723.85 ms
======================================================================

First 60 encoded frames (size, keyframe, timestamp(ms), submit->available delay(ms)):
  #    size(B) keyframe  timestamp(ms)   delay(ms)
  0    139288      YES   11354424.51    1142.39
  1      2897      no    11354562.83    1136.89
  2       147      no    11354494.55    1135.09
  3        68      no    11354694.79    1136.21
  4        47      no    11354629.79    1134.88
  5        19      no    11354831.35    1137.42
  6        20      no    11354761.59    1132.24
  7        19      no    11354961.12    1136.35
  8        20      no    11354894.82    1136.67
  9        19      no    11355095.91    1138.24
 10        20      no    11355028.28    1134.54
 11        61      no    11355228.95    1134.56
 12        36      no    11355161.95    1136.69
 13        19      no    11355363.17    1135.28
 14        20      no    11355294.75    1132.64
 15        19      no    11355494.78    1136.06
 16        20      no    11355428.08    1136.84
 17        19      no    11355629.13    1131.99
 18        20      no    11355564.22    1133.51
 19      1581      no    11355763.15    1133.28
 20        35      no    11355695.92    1133.06
 21     11377      no    11355897.60    1133.93
 22        86      no    11355828.40    1132.37
 23     35513      no    11356029.54    1133.02
 24       137      no    11355962.34    1134.27
 25     36068      no    11356164.62    1133.64
 26       167      no    11356096.53    1146.32
 27     35916      no    11356294.96    1167.39
 28       380      no    11356229.18    1183.73
 29     21155      no    11356364.06    1199.21
 30    227658      YES   11356428.13    1217.34
 31      8151      no    11356562.79    1244.46
 32      1613      no    11356494.76    1279.68
 33       410      no    11356694.81    1303.30
 34       112      no    11356629.91    1372.99
 35       158      no    11356827.92    1380.13
 36        25      no    11356761.56    1403.23
 37        20      no    11356961.12    1420.98
 38        19      no    11356895.15    1428.68
 39        20      no    11357094.13    1460.41
 40        20      no    11357028.91    1498.57
 41        41      no    11357228.66    1512.82
 42        20      no    11357162.76    1527.41
 43        69      no    11357394.26    1536.88
 44        25      no    11357309.71    1547.21
 45       135      no    11357561.85    1562.09
 46        20      no    11357477.47    1574.03
 47        44      no    11357737.49    1582.55
 48        20      no    11357644.15    1580.45
 49       292      no    11357931.63    1575.70
 50        43      no    11357840.65    1557.90
 51      1859      no    11358140.08    1502.81
 52       147      no    11358066.39    1518.71
 53        52      no    11358313.99    1526.30
 54        20      no    11358229.81    1526.20
 55       216      no    11358487.46    1536.94
 56        25      no    11358388.34    1520.97
 57       233      no    11358673.98    1508.50
 58        37      no    11358591.48    1503.77
 59       216      no    11358754.51    1501.18
```

## What could not be measured (and why)

The task also asked for runs against **(b) a 1080p video playing full screen** and
**(c) a web page scrolling continuously / a window being dragged around**.
Those runs **could not be produced in this environment**: there is no programmatic
interactive-desktop control available here to launch a fullscreen video player or
drive continuous scrolling/dragging while the benchmark runs. The three runs above
are therefore all against the idle desktop.

The spike captures whatever is on the desktop, so runs (b) and (c) can be reproduced
by a user who starts a fullscreen 1080p video or scrolls a webpage and then runs
`focus_spike.exe`. Expected direction: (b)/(c) would produce much larger per-frame
sizes and a higher actual bitrate than the idle runs above (which show tiny delta
frames on a static desktop).
