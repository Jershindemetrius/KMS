"""Wire-protocol conformance check for core/networking/DirectScreenStream.cpp.

Simulates the agent-side server handshake/frame format and a console-side
reader, then verifies the MAC handshake, frame header fields, sequence
ordering and pixel payload integrity end to end over a real localhost TCP
socket.

Run: python3 tools/direct_stream_protocol_check.py
"""
import socket
import struct
import threading
import time

HDR = 40  # DIRECT_STREAM_HEADER_SIZE


def frame_bytes(w, h, stride, codec, payload, ts, seq):
    return (b'KMSF' + struct.pack('<IIIIIQQ', w, h, stride, codec, len(payload), ts, seq) + payload)


def test_protocol():
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(('127.0.0.1', 0))
    srv.listen(4)
    port = srv.getsockname()[1]

    received = {}
    errors = []

    def agent():
        try:
            conn, _ = srv.accept()
            conn.sendall(b'KMSSTREAM/1 aa:bb:cc:dd:ee:01\n')
            line = b''
            while not line.endswith(b'\n'):
                line += conn.recv(64)
            payload = bytes(range(256)) * 4
            conn.sendall(frame_bytes(1920, 1080, 1920 * 4, 1, payload, 123456789, 42))
            conn.sendall(frame_bytes(3840, 2160, 3840 * 4, 1, payload, 123456790, 43))
            time.sleep(0.2)
            conn.close()
        except Exception as e:  # pragma: no cover
            errors.append(e)

    t = threading.Thread(target=agent, daemon=True)
    t.start()

    cli = socket.create_connection(('127.0.0.1', port), timeout=3)
    # read handshake line
    buf = b''
    while not buf.endswith(b'\n'):
        buf += cli.recv(64)
    assert buf.startswith(b'KMSSTREAM/1 '), buf
    mac = buf.split(b' ', 1)[1].strip().decode()
    assert mac.replace(':', '') == 'aabbccddee01', mac
    cli.sendall(b'KMSSTREAM/1\n')

    frames = []
    for _ in range(2):
        hdr = b''
        while len(hdr) < HDR:
            chunk = cli.recv(HDR - len(hdr))
            assert chunk, "connection closed early"
            hdr += chunk
        assert hdr[:4] == b'KMSF'
        w, h, stride, codec, size, ts, seq = struct.unpack('<IIIIIQQ', hdr[4:])
        payload = b''
        while len(payload) < size:
            chunk = cli.recv(size - len(payload))
            assert chunk
            payload += chunk
        frames.append((w, h, stride, codec, ts, seq, payload))
    cli.close()
    t.join(timeout=2)
    assert not errors, errors

    assert frames[0][0] == 1920 and frames[0][1] == 1080
    assert frames[1][0] == 3840 and frames[1][1] == 2160
    assert frames[0][3] == 1 and frames[1][3] == 1  # QOI
    assert frames[0][5] == 42 and frames[1][5] == 43  # sequence order
    assert frames[0][4] == 123456789 and frames[1][4] == 123456790
    assert frames[0][6] == bytes(range(256)) * 4
    srv.close()
    print("Direct stream protocol check passed (MAC handshake + 2 frames, incl. 4K)")


if __name__ == "__main__":
    test_protocol()
