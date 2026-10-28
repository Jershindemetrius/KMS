#!/usr/bin/env python3
"""
QOI frame size measurement tool for KMS focus view planning.

Generates synthetic frames approximating:
  - Idle desktop: large solid areas + small UI elements (taskbar, icons)
  - Scrolling web page: text columns + images + variation (higher entropy)

Encodes each with the QOI algorithm (pure Python, matches QOI spec) and
prints byte sizes plus projected bandwidth at 5/8/10 fps.
"""

import struct
import random
import time
import sys

QOI_OP_INDEX = 0x00
QOI_OP_DIFF  = 0x40
QOI_OP_LUMA  = 0x80
QOI_OP_RUN   = 0xc0
QOI_OP_RGB   = 0xfe
QOI_OP_RGBA  = 0xff
QOI_MASK_2   = 0xc0

def qoi_color_hash(c):
    return (c[0] * 3 + c[1] * 5 + c[2] * 7 + c[3] * 11) % 64

def encode_qoi(pixels, width, height):
    """Encode BGRA pixels to QOI format (pure Python, spec-compliant)."""
    out = bytearray()
    out.extend(b'qoif')
    out.extend(struct.pack('>IIBB', width, height, 4, 0))  # 4 channels, sRGB

    index = [(0, 0, 0, 255)] * 64
    px_prev = (0, 0, 0, 255)
    run = 0
    total = width * height

    for i in range(total):
        # BGRA order
        b = pixels[i * 4 + 0]
        g = pixels[i * 4 + 1]
        r = pixels[i * 4 + 2]
        a = pixels[i * 4 + 3]
        px = (r, g, b, a)

        if px == px_prev:
            run += 1
            if run == 62 or i == total - 1:
                out.append(QOI_OP_RUN | (run - 1))
                run = 0
        else:
            if run > 0:
                out.append(QOI_OP_RUN | (run - 1))
                run = 0

            idx = qoi_color_hash(px)
            if index[idx] == px:
                out.append(QOI_OP_INDEX | idx)
            else:
                index[idx] = px
                if px[3] == px_prev[3]:
                    vr = px[0] - px_prev[0]
                    vg = px[1] - px_prev[1]
                    vb = px[2] - px_prev[2]
                    vg_r = vr - vg
                    vg_b = vb - vg

                    if -3 < vr < 2 and -3 < vg < 2 and -3 < vb < 2:
                        out.append(QOI_OP_DIFF | ((vr + 2) << 4) | ((vg + 2) << 2) | (vb + 2))
                    elif -9 < vg_r < 8 and -33 < vg < 32 and -9 < vg_b < 8:
                        out.append(QOI_OP_LUMA | (vg + 32))
                        out.append(((vg_r + 8) << 4) | (vg_b + 8))
                    else:
                        out.append(QOI_OP_RGB)
                        out.extend([px[0], px[1], px[2]])
                else:
                    out.append(QOI_OP_RGBA)
                    out.extend([px[0], px[1], px[2], px[3]])
        px_prev = px

    if run > 0:
        out.append(QOI_OP_RUN | (run - 1))

    out.extend(b'\x00' * 7 + b'\x01')
    return bytes(out)


def clamp(v):
    return max(0, min(255, v))

def make_idle_desktop(w, h):
    """Idle desktop: solid wallpaper + taskbar + a few icon-like blocks."""
    px = bytearray(w * h * 4)
    # Wallpaper: light blue-grey gradient (low entropy -> QOI compresses well)
    for y in range(h):
        for x in range(w):
            idx = (y * w + x) * 4
            # Very subtle vertical gradient
            v = clamp(int(200 + (y / h) * 40))
            px[idx + 0] = clamp(v)      # B
            px[idx + 1] = clamp(v + 10) # G
            px[idx + 2] = clamp(v + 20) # R
            px[idx + 3] = 255    # A
    # Taskbar at bottom (dark, solid -> great QOI compression)
    taskbar_h = max(40, h // 20)
    for y in range(h - taskbar_h, h):
        for x in range(w):
            idx = (y * w + x) * 4
            px[idx + 0] = 50   # B
            px[idx + 1] = 50   # G
            px[idx + 2] = 50   # R
            px[idx + 3] = 255  # A
    # Start button (small colored block)
    for y in range(h - taskbar_h + 5, h - taskbar_h + 35):
        for x in range(5, 40):
            idx = (y * w + x) * 4
            px[idx + 0] = 0    # B
            px[idx + 1] = 120  # G
            px[idx + 2] = 215  # R (Windows blue)
            px[idx + 3] = 255
    # A few desktop icons (small squares)
    for cx in range(50, w, 100):
        for cy in range(50, min(h - taskbar_h - 20, 200)):
            for y in range(cy, cy + 32):
                for x in range(cx, cx + 32):
                    if y < h and x < w:
                        idx = (y * w + x) * 4
                        px[idx + 0] = 100   # B
                        px[idx + 1] = 150   # G
                        px[idx + 2] = 200   # R
                        px[idx + 3] = 255
    return px


def make_scrolling_webpage(w, h, scroll_offset=0):
    """Scrolling web page: text columns + image blocks + variation (higher entropy)."""
    px = bytearray(w * h * 4)
    # White background
    for i in range(0, w * h * 4, 4):
        px[i + 0] = 255  # B
        px[i + 1] = 255  # G
        px[i + 2] = 255  # R
        px[i + 3] = 255  # A

    rng = random.Random(42)  # deterministic

    # Text blocks (dark grey rectangles)
    for para_y in range(100, h - 200, 60):
        for x in range(60, w - 60, 120):
            para_h = rng.randint(14, 28)
            for y in range(para_y, min(para_y + para_h, h - 100)):
                for xx in range(x, min(x + 100, w - 60)):
                    idx = (y * w + xx) * 4
                    # 60% ink coverage within text block
                    if rng.random() < 0.6:
                        px[idx + 0] = 60   # B
                        px[idx + 1] = 60   # G
                        px[idx + 2] = 60   # R
                        px[idx + 3] = 255

    # Image blocks (colorful rectangles)
    for img_y in range(150, h - 300, 250):
        for img_x in range(100, w - 100, 300):
            img_w = rng.randint(100, 250)
            img_h = rng.randint(80, 180)
            base_r = rng.randint(0, 255)
            base_g = rng.randint(0, 255)
            base_b = rng.randint(0, 255)
            for y in range(img_y, min(img_y + img_h, h - 50)):
                for x in range(img_x, min(img_x + img_w, w - 50)):
                    idx = (y * w + x) * 4
                    px[idx + 0] = max(0, min(255, base_b + rng.randint(-30, 30)))
                    px[idx + 1] = max(0, min(255, base_g + rng.randint(-30, 30)))
                    px[idx + 2] = max(0, min(255, base_r + rng.randint(-30, 30)))
                    px[idx + 3] = 255

    # Horizontal scroll line (thin active indicator)
    line_y = (h // 2 + scroll_offset) % h
    for x in range(w):
        idx = (line_y * w + x) * 4
        px[idx + 0] = 0      # B
        px[idx + 1] = 120    # G
        px[idx + 2] = 215    # R
        px[idx + 3] = 255

    return px


def measure(label, width, height, scene_maker, fps_list=(5, 8, 10)):
    pixels = scene_maker(width, height)
    raw_bytes = width * height * 4
    qoi_bytes = encode_qoi(pixels, width, height)
    qoi_size = len(qoi_bytes)
    ratio = qoi_size / raw_bytes

    print(f"\n=== {label} ({width}x{height}) ===")
    print(f"  Raw BGRA:      {raw_bytes:,} bytes ({raw_bytes/1024:.1f} KB)")
    print(f"  QOI encoded:   {qoi_size:,} bytes ({qoi_size/1024:.1f} KB)")
    print(f"  Compression:   {ratio:.1%} of raw")
    print(f"  QOI per frame: {qoi_size:,} bytes")

    print(f"  Bandwidth projection:")
    for fps in fps_list:
        bps = qoi_size * fps * 8  # bits per second
        mbps = bps / 1_000_000
        print(f"    {fps} fps: {bps:>12,} bps = {mbps:>6.2f} Mbps")
    return qoi_size


def main():
    print("QOI Frame Size Measurement (synthetic lab-like desktop)")
    print("=" * 60)

    resolutions = [
        (960, 540),
        (1280, 720),
        (1920, 1080),
    ]

    idle_sizes = {}
    scroll_sizes = {}

    for w, h in resolutions:
        idle_sizes[(w, h)] = measure(f"Idle desktop", w, h, make_idle_desktop)
        scroll_sizes[(w, h)] = measure(f"Scrolling web page", w, h, make_scrolling_webpage)

    # Bandwidth summary table
    print("\n\n" + "=" * 60)
    print("BANDWIDTH SUMMARY (QOI per single focus stream)")
    print("=" * 60)
    print(f"\n{'Resolution':<16} {'Scene':<20} {'QOI/frame':<14} {'5fps':<10} {'8fps':<10} {'10fps':<10}")
    print("-" * 80)
    for w, h in resolutions:
        for scene_name, sizes in [("Idle", idle_sizes), ("Scrolling", scroll_sizes)]:
            q = sizes[(w, h)]
            row = f"{w}x{h:<10} {scene_name:<20} {q:<14,} {q*5*8/1e6:<10.2f} {q*8*8/1e6:<10.2f} {q*10*8/1e6:<10.2f}"
            print(row)

    # Multi-stream analysis
    print("\n\n" + "=" * 60)
    print("MULTI-STREAM LAN ANALYSIS (1 Gbps = 1000 Mbps)")
    print("=" * 60)
    lan_mbps = 1000
    safe_mbps = lan_mbps * 0.7  # 70% utilization headroom

    for w, h in resolutions:
        q_scroll = scroll_sizes[(w, h)]
        mbps_10fps = q_scroll * 10 * 8 / 1e6
        max_streams = int(safe_mbps / mbps_10fps) if mbps_10fps > 0 else 0
        print(f"\n{w}x{h} scrolling @ 10 fps: {mbps_10fps:.2f} Mbps/stream")
        print(f"  Max concurrent focus streams on 1 Gbps (70%): {max_streams}")
        if mbps_10fps > 50:
            print(f"  WARNING: Single stream at {mbps_10fps:.1f} Mbps is heavy for a shared 1 Gbps LAN")

    # Verdict
    print("\n" + "=" * 60)
    print("VERDICT")
    print("=" * 60)
    worst = max(scroll_sizes.values())
    worst_mbps = worst * 10 * 8 / 1e6
    res_key = max(scroll_sizes, key=scroll_sizes.get)
    print(f"Worst case: {res_key[0]}x{res_key[1]} scrolling @ 10 fps = {worst_mbps:.2f} Mbps")
    if worst_mbps > 100:
        print("QOI at 1080p scrolling IS too heavy for multiple concurrent focus streams on a 1 Gbps LAN.")
        print("Recommendation: Add a hardware H.264 encoder (Windows Media Foundation,")
        print("macOS VideoToolbox, Linux VAAPI) for focus view, keeping QOI only for")
        print("the thumbnail grid. H.264 at 1080p30 typically needs 1-3 Mbps vs QOI's")
        print(f"{worst_mbps:.0f}+ Mbps at the same resolution.")
    else:
        print("QOI at these sizes is manageable for a few concurrent focus streams on 1 Gbps.")
    print("(Note: synthetic frames may underestimate real-world complexity.)")


if __name__ == "__main__":
    main()
