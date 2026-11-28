#!/usr/bin/env python3
"""Check that an online relay answers: creates a room, joins it, sends a packet
through it, then leaves. Run from any computer with Python 3.

  python3 relay_check.py <address>[:port]
"""
import os
import socket
import struct
import sys
import time

MAGIC, PROTO = 0x314C5254, 1
CREATE, CREATED, JOIN, JOINED, DATA, LEAVE, ERROR = 1, 2, 3, 4, 5, 8, 9


def ask(sock, server, packet, want):
    for _ in range(6):
        sock.sendto(packet, server)
        deadline = time.time() + 0.5
        while time.time() < deadline:
            try:
                data, _ = sock.recvfrom(2048)
            except socket.timeout:
                break
            if len(data) >= 5 and struct.unpack_from("<IB", data) == (MAGIC, want):
                return data[5:]
            if len(data) >= 5 and struct.unpack_from("<IB", data) == (MAGIC, ERROR):
                sys.exit("relay refused: reason %d" % data[9])
    return None


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    host, _, port = sys.argv[1].partition(":")
    server = (socket.gethostbyname(host), int(port or 47016))
    a = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    b = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    for s in (a, b):
        s.settimeout(0.5)
    start = time.time()
    nonce = int.from_bytes(os.urandom(4), "little") | 1
    r = ask(a, server, struct.pack("<IBBI", MAGIC, CREATE, PROTO, nonce), CREATED)
    if r is None:
        sys.exit("no answer from %s:%d - is the relay running and UDP %d open in both firewalls?" % (server + (server[1],)))
    host_token, code = struct.unpack_from("<Q", r, 4)[0], r[13:19].decode()
    ms = (time.time() - start) * 1000
    r = ask(b, server, struct.pack("<IBBIB", MAGIC, JOIN, PROTO, nonce + 2, 6) + code.encode(), JOINED)
    if r is None:
        sys.exit("room %s created but joining it got no answer" % code)
    guest_token, peer = struct.unpack_from("<QH", r, 4)
    b.sendto(struct.pack("<IBQH", MAGIC, DATA, guest_token, 0) + b"hello", server)
    data, _ = a.recvfrom(2048)
    ok = data[5:7] == struct.pack("<H", peer) and data[7:] == b"hello"
    for s, t in ((b, guest_token), (a, host_token)):
        s.sendto(struct.pack("<IBQ", MAGIC, LEAVE, t), server)
    if not ok:
        sys.exit("relay answered but did not forward a packet")
    print("relay OK at %s:%d - room %s, round trip %.0f ms" % (server + (code, ms)))


if __name__ == "__main__":
    main()
