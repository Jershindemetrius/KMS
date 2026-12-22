"""Python reference check of the QOI encode/decode contract in core/media/QoiCodec.hpp.

Run: python3 tools/qoi_roundtrip_check.py
"""
import struct


def encode_qoi(pixels, w, h, is_bgra=True):
    out = bytearray(b'qoif') + struct.pack('>II', w, h) + bytes([4, 0])
    index = [(0, 0, 0, 0)] * 64
    prev = (0, 0, 0, 255)
    run = 0
    n = w * h

    def hsh(c):
        return (c[0] * 3 + c[1] * 5 + c[2] * 7 + c[3] * 11) % 64

    for i in range(n):
        p = pixels[i * 4:i * 4 + 4]
        px = (p[2], p[1], p[0], p[3]) if is_bgra else (p[0], p[1], p[2], p[3])
        if px == prev:
            run += 1
            if run == 62 or i == n - 1:
                out.append(0xc0 | (run - 1)); run = 0
        else:
            if run:
                out.append(0xc0 | (run - 1)); run = 0
            idx = hsh(px)
            if index[idx] == px:
                out.append(idx)
            else:
                index[idx] = px
                if px[3] == prev[3]:
                    def s8(v):
                        v &= 0xff
                        return v - 256 if v > 127 else v
                    vr = s8(px[0] - prev[0]); vg = s8(px[1] - prev[1]); vb = s8(px[2] - prev[2])
                    vg_r = s8(vr - vg); vg_b = s8(vb - vg)
                    if -2 < vr < 2 and -2 < vg < 2 and -2 < vb < 2:
                        out.append(0x40 | ((vr + 2) << 4) | ((vg + 2) << 2) | (vb + 2))
                    elif -8 < vg_r < 8 and -32 < vg < 32 and -8 < vg_b < 8:
                        out.append(0x80 | (vg + 32)); out.append(((vg_r + 8) << 4) | (vg_b + 8))
                    else:
                        out += bytes([0xfe, px[0], px[1], px[2]])
                else:
                    out += bytes([0xff, px[0], px[1], px[2], px[3]])
        prev = px
    out += bytes([0] * 7 + [1])
    return bytes(out)


def decode_qoi(data):
    assert data[:4] == b'qoif'
    w, h = struct.unpack('>II', data[4:12])
    n = w * h
    pix = bytearray()
    index = [(0, 0, 0, 0)] * 64
    px = (0, 0, 0, 255)
    p = 14
    while len(pix) // 4 < n:
        b1 = data[p]; p += 1
        if b1 == 0xfe:
            px = (data[p], data[p + 1], data[p + 2], px[3]); p += 3
        elif b1 == 0xff:
            px = (data[p], data[p + 1], data[p + 2], data[p + 3]); p += 4
        elif b1 & 0xc0 == 0x00:
            px = index[b1 & 0x3f]
        elif b1 & 0xc0 == 0x40:
            px = ((px[0] + ((b1 >> 4) & 3) - 2) & 0xff, (px[1] + ((b1 >> 2) & 3) - 2) & 0xff,
                  (px[2] + (b1 & 3) - 2) & 0xff, px[3])
        elif b1 & 0xc0 == 0x80:
            b2 = data[p]; p += 1
            vg = (b1 & 0x3f) - 32
            px = ((px[0] + vg + ((b2 >> 4) & 0xf) - 8) & 0xff, (px[1] + vg) & 0xff,
                  (px[2] + vg + (b2 & 0xf) - 8) & 0xff, px[3])
        else:
            for _ in range((b1 & 0x3f) + 1):
                pix += bytes([px[2], px[1], px[0], px[3]])
            continue
        pix += bytes([px[2], px[1], px[0], px[3]])
    assert p == len(data) - 8 and data[-8:] == bytes([0] * 7 + [1])
    return w, h, bytes(pix)


if __name__ == "__main__":
    for (w, h) in [(320, 180), (640, 360), (1920, 1080), (3840, 2160), (17, 5), (1, 1)]:
        px = bytearray(w * h * 4)
        for i in range(w * h):
            x, y = i % w, i // w
            px[i * 4 + 0] = (x * 7 + y * 3) & 0xff
            px[i * 4 + 1] = (x ^ y) & 0xff
            px[i * 4 + 2] = (x + y * 5) & 0xff
            px[i * 4 + 3] = 0xff
        enc = encode_qoi(px, w, h)
        dw, dh, dec = decode_qoi(enc)
        assert (dw, dh) == (w, h)
        assert dec == bytes(px)
        print(f"OK {w}x{h} -> {len(enc)} bytes")
    print("QOI round-trip tests passed")
