#!/usr/bin/env python3
# Copyright (c) 2026 Dang Khoa (dangkhoa116). All rights reserved.
# SPDX-License-Identifier: LicenseRef-Proprietary
"""tpms-cmd.lua's WebSocket feed (GET /ws) on the car's own BusyBox tcpsvd and
Lua 5.1, run as ARM binaries through binfmt/QEMU with the CMU rootfs as the
loader prefix (no root needed). Linux/WSL only.

  CMU_FIRMWARE_ROOT=/path/to/rootfs python3 tpms/daemon/test_ws_service.py

The rootfs must keep its symlinks (the one unpacked on Windows does not).
Checks: the RFC 6455 handshake, a frame per new seq, 400 without the key or
the upgrade, the handler gone with its client and at the disabled flag, a ping
while data.json stands still, 30 clients gone leaving no handler while /data
and /swap still answer, a pong for a client's ping, 30 clients that send
Close and hold their TCP answered and gone, and one handler instead of one
per poll.
"""
import os
import re
import socket
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
CMD = os.path.join(HERE, "tpms-cmd.lua")
FW = os.environ.get("CMU_FIRMWARE_ROOT", "/home/linux/mazda/firmware/rootfs")
PORT = int(os.environ.get("TPMS_WS_TEST_PORT", "8796"))
KEY, ACCEPT = "dGhlIHNhbXBsZSBub25jZQ==", "s3pPLMBiTxaQ9kYGzzhZRbK+xOo="

FAILED = []


def check(name, ok, detail=""):
    print("%-72s %s" % (name, "ok" if ok else "FAIL"))
    if not ok:
        FAILED.append(name)
        if detail:
            print("    " + str(detail)[:600])


class Data:
    """data.json the way tpmsd.lua writes it: a whole new file renamed over."""

    def __init__(self, path):
        self.path, self.seq, self.run = path, 0, False

    def put(self, seq=None):
        self.seq = self.seq + 1 if seq is None else seq
        tmp = self.path + ".tmp"
        with open(tmp, "w") as f:
            f.write('{"connected":true,"seq":%d,"tyres":{"fl":{"p":2.4,"temp":30}}}\n' % self.seq)
        os.rename(tmp, self.path)

    def ticking(self, on):
        self.run = on
        if on:
            def loop():
                while self.run:
                    self.put()
                    time.sleep(1)
            threading.Thread(target=loop, daemon=True).start()


def handlers():
    """tpms-cmd.lua processes that are not tcpsvd itself."""
    n = 0
    for pid in os.listdir("/proc"):
        if not pid.isdigit():
            continue
        try:
            with open("/proc/%s/cmdline" % pid, "rb") as f:
                c = f.read()
        except OSError:
            continue
        if b"tpms-cmd.lua" in c and b"tcpsvd" not in c and b"test_ws_service" not in c:
            n += 1
    return n


def ws_open(key=KEY, upgrade=True):
    s = socket.create_connection(("127.0.0.1", PORT), timeout=10)
    h = "GET /ws HTTP/1.1\r\nHost: 127.0.0.1:%d\r\n" % PORT
    if upgrade:
        h += "Upgrade: websocket\r\nConnection: Upgrade\r\n"
    if key:
        h += "Sec-WebSocket-Key: %s\r\n" % key
    h += "Sec-WebSocket-Version: 13\r\n\r\n"
    s.sendall(h.encode())
    return s


def read_for(s, secs):
    s.settimeout(0.2)
    buf, end = b"", time.time() + secs
    while time.time() < end:
        try:
            b = s.recv(65536)
            if not b:
                break
            buf += b
        except socket.timeout:
            pass
    return buf


def frames(raw):
    """(opcode, payload) of each server frame after the HTTP head."""
    if b"\r\n\r\n" not in raw:
        return []
    b, out = raw.split(b"\r\n\r\n", 1)[1], []
    while len(b) >= 2:
        op, n, i = b[0] & 0x0F, b[1] & 0x7F, 2
        if n == 126:
            n, i = int.from_bytes(b[2:4], "big"), 4
        elif n == 127:
            n, i = int.from_bytes(b[2:10], "big"), 10
        if len(b) < i + n:
            break
        out.append((op, b[i:i + n]))
        b = b[i + n:]
    return out


def client_frame(op, payload=b"", mask=b"\x1f\x2e\x3d\x4c"):
    """One masked frame, client to server (RFC 6455 5.3)."""
    body = bytes(b ^ mask[i % 4] for i, b in enumerate(payload))
    return bytes([0x80 | op, 0x80 | len(payload)]) + mask + body


def http(path):
    s = socket.create_connection(("127.0.0.1", PORT), timeout=10)
    s.sendall(("GET %s HTTP/1.0\r\nHost: x\r\n\r\n" % path).encode())
    r = read_for(s, 3)
    s.close()
    return r.decode(errors="replace")


def main():
    lua, bb = FW + "/usr/bin/lua", FW + "/bin/busybox"
    if not (os.path.exists(lua) and os.path.islink(FW + "/lib/ld-linux.so.3")):
        print("needs a CMU rootfs with its symlinks: CMU_FIRMWARE_ROOT=%s" % FW)
        return 2
    d = tempfile.mkdtemp(prefix="tpms-ws-")
    data = Data(os.path.join(d, "data.json"))
    data.put(1)
    dis = os.path.join(d, "disabled")
    env = dict(os.environ, QEMU_LD_PREFIX=FW)
    log = open(os.path.join(d, "tcpsvd.log"), "w")
    srv = subprocess.Popen([bb, "tcpsvd", "-v", "-E", "127.0.0.1", str(PORT), lua, CMD,
                            "--data", data.path, "--disabled", dis, "--map", os.path.join(d, "map"),
                            "--cfg", os.path.join(d, "cfg"), "--log", os.path.join(d, "hmi.log"),
                            "--last", os.path.join(d, "last"), "--sensors", os.path.join(d, "sensors")],
                           stdout=log, stderr=log, env=env)
    try:
        time.sleep(2)
        print("car Lua:", subprocess.run([lua, "-v"], env=env, capture_output=True, text=True).stderr.strip())

        # the handshake, then a frame per new seq
        data.ticking(True)
        s = ws_open()
        raw = read_for(s, 6)
        head = raw.split(b"\r\n\r\n", 1)[0].decode(errors="replace")
        check("handshake: 101 Switching Protocols", head.startswith("HTTP/1.1 101 Switching Protocols"), head)
        check("handshake: the RFC 6455 example key gives its accept", "Sec-WebSocket-Accept: " + ACCEPT in head, head)
        f = frames(raw)
        texts = [p for op, p in f if op == 1]
        seqs = [int(m) for m in re.findall(rb'"seq":(\d+)', b"".join(texts))]
        check("the first frame is data.json, as text (0x81)",
              raw.split(b"\r\n\r\n", 1)[1][:1] == b"\x81" and texts and texts[0].startswith(b'{"connected"'), f[:2])
        check("one frame per new seq, none repeated", len(seqs) >= 4 and len(seqs) == len(set(seqs)), seqs)
        check("one handler for the connection", handlers() == 1, handlers())
        s.close()
        time.sleep(4)
        check("the client gone: its handler ends within 4 s", handlers() == 0, handlers())

        # refusals
        r = ws_open(key=None)
        out = read_for(r, 2).decode(errors="replace"); r.close()
        check("no Sec-WebSocket-Key: 400, no upgrade", out.startswith("HTTP/1.0 400"), out[:80])
        r = ws_open(upgrade=False)
        out = read_for(r, 2).decode(errors="replace"); r.close()
        check("no Upgrade: websocket: 400", out.startswith("HTTP/1.0 400"), out[:80])

        # the disabled flag ends an open handler
        s = ws_open()
        read_for(s, 2)
        before = handlers()
        open(dis, "w").close()
        time.sleep(2)
        tail = read_for(s, 1)
        check("the disabled flag ends an open handler, with a close frame",
              before == 1 and handlers() == 0 and b"\x88\x00" in tail, (before, handlers(), tail[-8:]))
        os.remove(dis)
        s.close()

        # data.json standing still (the bridge down): pings keep the handler honest
        data.ticking(False)
        time.sleep(1.5)
        data.put()
        s = ws_open()
        raw = read_for(s, 8)
        pings = [op for op, p in frames(raw) if op == 9]
        check("data standing still: a client that stays gets a ping every ~3 s", len(pings) >= 2, frames(raw))
        s.close()
        time.sleep(4)
        socks = []
        for _ in range(30):
            socks.append(ws_open())
        time.sleep(4)
        opened = handlers()
        for c in socks:
            c.close()
        time.sleep(8)
        check("30 clients that stay: 30 handlers", opened == 30, opened)
        check("...gone: no handler left within 8 s", handlers() == 0, handlers())
        check("...and /data still answers", '"seq":' in http("/data"), http("/data")[:120])
        check("...and /swap still answers", http("/swap?a=fl&b=fl").startswith("HTTP/1.0 200"), http("/swap?a=fl&b=fl")[:80])

        # a ping from the client: a pong with its payload
        s = ws_open()
        read_for(s, 1.5)
        s.sendall(client_frame(9, b"hi"))
        pongs = [p for op, p in frames(b"x\r\n\r\n" + read_for(s, 2)) if op == 10]
        check("a ping from the client: a pong with the same payload", pongs == [b"hi"], pongs)
        s.close()
        time.sleep(4)

        # half a frame: the handler keeps sending, keeps its disabled check,
        # drops it after ~10 s; a frame in two pieces is still one frame
        data.ticking(True)
        ping = client_frame(9, b"two")
        s = ws_open()
        read_for(s, 1.5)
        s.sendall(ping[:4])
        mid = frames(b"x\r\n\r\n" + read_for(s, 4))
        check("half a frame sent: data frames still go out", len([1 for op, p in mid if op == 1]) >= 2, mid[:3])
        s.sendall(ping[4:])
        pongs = [p for op, p in frames(b"x\r\n\r\n" + read_for(s, 2)) if op == 10]
        check("...the rest sent: the frame is whole, its pong comes", pongs == [b"two"], pongs)
        s.close()
        s = ws_open()
        read_for(s, 1.5)
        s.sendall(ping[:3])
        time.sleep(1)
        before = handlers()
        open(dis, "w").close()
        time.sleep(2)
        tail = read_for(s, 1)
        check("half a frame held: the disabled flag still ends the handler",
              before >= 1 and handlers() == 0 and b"\x88\x00" in tail, (before, handlers(), tail[-8:]))
        os.remove(dis)
        s.close()
        time.sleep(1)
        s = ws_open()
        read_for(s, 1)
        s.sendall(ping[:3])
        t = time.time()
        while handlers() and time.time() - t < 20:
            time.sleep(0.5)
        took = time.time() - t
        check("...and is dropped on its own after ~10 s", handlers() == 0 and 9 <= took <= 14, round(took, 1))
        s.close()
        data.ticking(False)
        time.sleep(1)

        # a Close from the client that keeps its TCP open, waiting for ours:
        # answered and its handler gone at once, 30 of them leave tcpsvd free
        socks = []
        for _ in range(30):
            socks.append(ws_open())
        time.sleep(4)
        opened = handlers()
        for c in socks:
            read_for(c, 0.05)
            c.sendall(client_frame(8, b"\x03\xe8"))
        time.sleep(3)
        gone = handlers()
        replies = [frames(b"x\r\n\r\n" + read_for(c, 0.3)) for c in socks]
        closed = sum(1 for f in replies if any(op == 8 for op, p in f))
        check("30 clients send Close and hold their TCP: 30 handlers before", opened == 30, opened)
        check("...each gets our Close back", closed == 30, closed)
        check("...no handler left within 3 s, the TCP still open", gone == 0, gone)
        check("...and /data still answers", '"seq":' in http("/data"), http("/data")[:120])
        for c in socks:
            c.close()
        time.sleep(1)

        # against polling: handlers started in 20 s
        log.flush()
        n0 = open(log.name).read().count("start")
        data.ticking(True)
        for i in range(20):
            http("/data.js?_=%d" % i)
            time.sleep(1)
        n1 = open(log.name).read().count("start")
        s = ws_open()
        raw = read_for(s, 20)
        s.close()
        n2 = open(log.name).read().count("start")
        data.ticking(False)
        nf = len([1 for op, p in frames(raw) if op == 1])
        check("20 s polled: 20 handlers; over a WebSocket: 1, with a frame a second",
              n1 - n0 >= 20 and n2 - n1 == 1 and nf >= 15, (n1 - n0, n2 - n1, nf))
        print("COMPARE 20 s: polling %d Lua starts / %d requests, WebSocket %d Lua start / %d frames"
              % (n1 - n0, 20, n2 - n1, nf))
    finally:
        srv.terminate()
        srv.wait()
        log.close()
    print("FAILED %d: %s" % (len(FAILED), ", ".join(FAILED)) if FAILED else "all WebSocket service tests passed")
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
