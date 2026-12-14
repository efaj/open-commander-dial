#!/usr/bin/env python3
"""End-to-end 4-dial UDP mesh + Host HTTP/WebSocket phone bridge test."""

import base64
import gzip
import json
import os
import socket
import struct
import subprocess
import sys
import time
import urllib.request


def ws_connect(host: str, port: int, path: str):
    s = socket.create_connection((host, port), timeout=3.0)
    key = base64.b64encode(os.urandom(16)).decode()
    req = (
        f"GET {path} HTTP/1.1\r\n"
        f"Host: {host}:{port}\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        f"Sec-WebSocket-Key: {key}\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n"
    ).encode()
    s.sendall(req)
    buf = b""
    while b"\r\n\r\n" not in buf:
        chunk = s.recv(1024)
        if not chunk:
            raise RuntimeError("EOF during WS handshake")
        buf += chunk
    hdr_end = buf.index(b"\r\n\r\n")
    assert b"101 Switching Protocols" in buf[:hdr_end], buf[:hdr_end]
    return s, bytearray(buf[hdr_end + 4:])


def ws_recv_frame(s: socket.socket, rx_buf: bytearray):
    def read_exact(n: int) -> bytes:
        while len(rx_buf) < n:
            chunk = s.recv(4096)
            if not chunk:
                return b""
            rx_buf.extend(chunk)
        out = bytes(rx_buf[:n])
        del rx_buf[:n]
        return out

    hdr = read_exact(2)
    if len(hdr) < 2:
        return None, b""
    opcode = hdr[0] & 0x0F
    plen = hdr[1] & 0x7F
    if plen == 126:
        ext = read_exact(2)
        if len(ext) < 2:
            return None, b""
        plen = struct.unpack("!H", ext)[0]
    payload = read_exact(plen)
    if len(payload) < plen:
        return None, b""
    return opcode, payload


def ws_send_text(s: socket.socket, text: str) -> None:
    data = text.encode()
    mask = os.urandom(4)
    hdr = bytearray([0x81])
    if len(data) < 126:
        hdr.append(0x80 | len(data))
    else:
        hdr.append(0x80 | 126)
        hdr.extend(struct.pack("!H", len(data)))
    hdr.extend(mask)
    masked = bytes(b ^ mask[i % 4] for i, b in enumerate(data))
    s.sendall(bytes(hdr) + masked)


def main() -> int:
    sim_bin = sys.argv[1]
    http_port = 18080
    udp_port = 44446
    state_files = [f"/tmp/e2e_s{i}.txt" for i in range(4)]
    for p in state_files:
        if os.path.exists(p):
            os.remove(p)

    procs = [
        subprocess.Popen([
            sim_bin, "--seat", "0", "--res", "360", "--pin", "1234",
            "--host", "--ws-server", "--port", str(http_port), "--udp-port", str(udp_port),
            "--auto-delta", "-4", "--headless-ticks", "240", "--dump-state", state_files[0]
        ]),
        subprocess.Popen([
            sim_bin, "--seat", "1", "--res", "360", "--pin", "1234",
            "--udp-port", str(udp_port), "--headless-ticks", "240", "--dump-state", state_files[1]
        ]),
        subprocess.Popen([
            sim_bin, "--seat", "2", "--res", "240", "--pin", "1234", "--no-psram",
            "--udp-port", str(udp_port), "--headless-ticks", "240", "--dump-state", state_files[2]
        ]),
        subprocess.Popen([
            sim_bin, "--seat", "3", "--res", "240", "--pin", "1234", "--no-encoder",
            "--udp-port", str(udp_port), "--headless-ticks", "240", "--dump-state", state_files[3]
        ]),
    ]

    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))

    try:
        # Wait for Host HTTP/WS server
        for _ in range(30):
            try:
                with opener.open(f"http://127.0.0.1:{http_port}/api/device-info", timeout=1.0) as r:
                    info = json.loads(r.read().decode())
                    assert info["pod_id"] == 1234, info
                    break
            except Exception:
                time.sleep(0.1)
        else:
            raise RuntimeError("Host HTTP server did not become ready")

        # Verify GET / returns gzipped SPA <= 16 KB
        with opener.open(f"http://127.0.0.1:{http_port}/", timeout=2.0) as r:
            raw_gz = r.read()
            assert len(raw_gz) <= 16384, f"HTML gz too big: {len(raw_gz)}"
            html = gzip.decompress(raw_gz).decode("utf-8")
            assert "Commander Dial" in html and "WebSocket" in html

        # Verify wrong PIN is rejected with close code 4003
        bad_ws, bad_buf = ws_connect("127.0.0.1", http_port, "/ws?pin=9999")
        op, payload = ws_recv_frame(bad_ws, bad_buf)
        assert op == 0x8 and struct.unpack("!H", payload[:2])[0] == 4003, (op, payload)
        bad_ws.close()

        # Connect with valid PIN=1234, observe initial/dial state, push phone updates
        ws, ws_buf = ws_connect("127.0.0.1", http_port, "/ws?pin=1234")
        op, payload = ws_recv_frame(ws, ws_buf)
        assert op == 0x1
        st = json.loads(payload.decode())
        assert st["pod_id"] == 1234

        # Phone updates Seat 3 life -> 29 and Seat 2 cmdr dmg from Seat 0 -> 6 (auto-life -> 34)
        ws_send_text(ws, json.dumps({"op": "set", "seat": 3, "field": "life", "sub": 0, "val": 29}))
        ws_send_text(ws, json.dumps({"op": "set", "seat": 2, "field": "cmd", "sub": 0, "val": 6}))

        # Wait until WS sees converged updates
        deadline = time.time() + 2.5
        st = None
        while time.time() < deadline:
            op, payload = ws_recv_frame(ws, ws_buf)
            if op == 0x1:
                msg = json.loads(payload.decode())
                if "seats" in msg:
                    st = msg
                    if st["seats"][0]["life"] == 36 and st["seats"][3]["life"] == 29 and st["seats"][2]["life"] == 34:
                        break
        assert st is not None and st["seats"][0]["life"] == 36, st
        assert st["seats"][3]["life"] == 29, st
        assert st["seats"][2]["life"] == 34, st
        assert st["seats"][2]["cmd"][0] == 6, st
        ws.close()

        for p in procs:
            assert p.wait(timeout=8) == 0

        # Assert all 4 dials converged identically
        dumped = [open(p, "r", encoding="utf-8").read() for p in state_files]
        for idx in range(1, 4):
            assert dumped[idx] == dumped[0], f"Mismatch seat {idx}:\n{dumped[idx]}\nvs\n{dumped[0]}"
        assert "seat0_life=36\n" in dumped[0]
        assert "seat2_life=34\n" in dumped[0]
        assert "seat3_life=29\n" in dumped[0]
        assert "cmd_2_0=6\n" in dumped[0]
        print("e2e_pod_ws_test: ALL 4 DIALS + PHONE WEBSOCKET CONVERGED!")
        return 0
    finally:
        for p in procs:
            if p.poll() is None:
                p.kill()


if __name__ == "__main__":
    raise SystemExit(main())
