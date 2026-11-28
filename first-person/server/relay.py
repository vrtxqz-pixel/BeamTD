#!/usr/bin/env python3
"""Online relay for Breakdown first-person multiplayer.

Phones on different networks (mobile data, different Wi-Fi) cannot reach each
other, so both talk to this server: the host creates a room and gets a 6-letter
code, players join with the code, and the game's packets are forwarded between
them unchanged. The wire format is documented in native/relay.h.

  python3 relay.py [--port 47016] [--bind 0.0.0.0]

Standard library only (Python 3.8+). Needs UDP port 47016 open. Packet contents
are never logged or stored; only counts are printed.
"""
import argparse
import asyncio
import logging
import os
import struct
import time

MAGIC = 0x314C5254  # "TRL1"
PROTO = 1
CREATE, CREATED, JOIN, JOINED, DATA, PING, PONG, LEAVE, ERROR = range(1, 10)
E_NOROOM, E_FULL, E_VERSION, E_BUSY, E_RATE, E_GONE = range(1, 7)
ALPHABET = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"
CODE_LEN = 6
MAX_PAYLOAD = 700
HEAD = struct.Struct("<IB")

log = logging.getLogger("relay")


class Limits:
    max_rooms = 2000
    max_peers = 8              # host included, as in the game
    idle = 90.0                # seconds without a packet before a peer is dropped
    peer_rate = 200.0          # packets per second per peer (the game sends ~20-60)
    peer_burst = 400.0
    requests_per_minute = 30   # create/join attempts per IP address


class Peer:
    __slots__ = ("token", "room", "id", "addr", "seen", "allow", "stamp")

    def __init__(self, token, room, pid, addr, now, limits):
        self.token, self.room, self.id, self.addr, self.seen = token, room, pid, addr, now
        self.allow, self.stamp = limits.peer_burst, now

    def take(self, now, limits):
        self.allow = min(limits.peer_burst, self.allow + (now - self.stamp) * limits.peer_rate)
        self.stamp = now
        if self.allow < 1:
            return False
        self.allow -= 1
        return True


class Room:
    __slots__ = ("code", "peers", "next_id")

    def __init__(self, code):
        self.code, self.peers, self.next_id = code, {}, 1


class Relay(asyncio.DatagramProtocol):
    def __init__(self, limits=Limits(), clock=time.monotonic):
        self.limits, self.clock = limits, clock
        self.rooms = {}       # code -> Room
        self.tokens = {}      # token -> Peer
        self.requests = {}    # ip -> (window start, count)
        self.recent = {}      # (addr, nonce) -> reply, so a resent request gets the same answer
        self.stats = {"rx": 0, "fwd": 0, "dropped": 0, "rooms_made": 0}
        self.transport = None

    # ---- asyncio -------------------------------------------------------------
    def connection_made(self, transport):
        self.transport = transport

    def datagram_received(self, data, addr):
        self.stats["rx"] += 1
        try:
            self.handle(data, addr, self.clock())
        except (struct.error, ValueError, IndexError):
            self.stats["dropped"] += 1

    def send(self, addr, data):
        self.transport.sendto(data, addr)

    # ---- protocol --------------------------------------------------------------
    def handle(self, data, addr, now):
        if len(data) < 5:
            return
        magic, kind = HEAD.unpack_from(data)
        if magic != MAGIC:
            return
        body = data[5:]
        if kind in (CREATE, JOIN):
            self.request(kind, body, addr, now)
        elif kind in (DATA, PING, LEAVE):
            if len(body) < 8:
                return
            (token,) = struct.unpack_from("<Q", body)
            peer = self.tokens.get(token)
            if peer is None:
                self.send(addr, HEAD.pack(MAGIC, ERROR) + struct.pack("<IB", 0, E_GONE))
                return
            peer.addr, peer.seen = addr, now  # follows a phone whose public address changed
            if kind == LEAVE:
                self.remove(peer)
            elif kind == PING:
                self.send(addr, HEAD.pack(MAGIC, PONG))
            else:
                self.forward(peer, body[8:], now)

    def request(self, kind, body, addr, now):
        if len(body) < 5:
            return
        proto, nonce = struct.unpack_from("<BI", body)
        key = (addr, nonce)
        if key in self.recent:
            self.send(addr, self.recent[key][0])
            return
        start, count = self.requests.get(addr[0], (now, 0))
        if now - start > 60:
            start, count = now, 0
        self.requests[addr[0]] = (start, count + 1)
        if count >= self.limits.requests_per_minute:
            return self.reply(key, addr, now, HEAD.pack(MAGIC, ERROR) + struct.pack("<IB", nonce, E_RATE))
        if proto != PROTO:
            return self.reply(key, addr, now, HEAD.pack(MAGIC, ERROR) + struct.pack("<IB", nonce, E_VERSION))
        if kind == CREATE:
            if len(self.rooms) >= self.limits.max_rooms:
                return self.reply(key, addr, now, HEAD.pack(MAGIC, ERROR) + struct.pack("<IB", nonce, E_BUSY))
            code = self.new_code()
            room = Room(code)
            self.rooms[code] = room
            peer = self.add_peer(room, 0, addr, now)
            self.stats["rooms_made"] += 1
            reply = HEAD.pack(MAGIC, CREATED) + struct.pack("<IQB", nonce, peer.token, CODE_LEN) + code.encode()
            return self.reply(key, addr, now, reply)
        n = body[5] if len(body) > 5 else 0
        code = body[6:6 + n].decode("ascii", "replace")
        room = self.rooms.get(code)
        if room is None or n != CODE_LEN:
            return self.reply(key, addr, now, HEAD.pack(MAGIC, ERROR) + struct.pack("<IB", nonce, E_NOROOM))
        if len(room.peers) >= self.limits.max_peers:
            return self.reply(key, addr, now, HEAD.pack(MAGIC, ERROR) + struct.pack("<IB", nonce, E_FULL))
        pid = room.next_id
        while pid in room.peers:
            pid = pid % 65535 + 1
        room.next_id = pid % 65535 + 1
        peer = self.add_peer(room, pid, addr, now)
        reply = HEAD.pack(MAGIC, JOINED) + struct.pack("<IQH", nonce, peer.token, pid)
        self.reply(key, addr, now, reply)

    def reply(self, key, addr, now, data):
        self.recent[key] = (data, now)
        self.send(addr, data)

    def new_code(self):
        while True:
            raw = os.urandom(CODE_LEN)
            code = "".join(ALPHABET[b & 31] for b in raw)
            if code not in self.rooms:
                return code

    def add_peer(self, room, pid, addr, now):
        while True:
            token = int.from_bytes(os.urandom(8), "little")
            if token and token not in self.tokens:
                break
        peer = Peer(token, room, pid, addr, now, self.limits)
        room.peers[pid] = peer
        self.tokens[token] = peer
        return peer

    def remove(self, peer):
        self.tokens.pop(peer.token, None)
        room = peer.room
        room.peers.pop(peer.id, None)
        if peer.id == 0:
            # The host left: the game is over. Players learn it from E_GONE on their next packet.
            for other in list(room.peers.values()):
                self.tokens.pop(other.token, None)
            room.peers.clear()
            self.rooms.pop(room.code, None)

    def forward(self, peer, rest, now):
        if len(rest) < 2 or len(rest) - 2 > MAX_PAYLOAD or not peer.take(now, self.limits):
            self.stats["dropped"] += 1
            return
        (dst,) = struct.unpack_from("<H", rest)
        # Players only talk to the host; the host talks to anyone in its room.
        if peer.id != 0 and dst != 0:
            self.stats["dropped"] += 1
            return
        target = peer.room.peers.get(dst)
        if target is None:
            self.stats["dropped"] += 1
            return
        self.send(target.addr, HEAD.pack(MAGIC, DATA) + struct.pack("<H", peer.id) + rest[2:])
        self.stats["fwd"] += 1

    def expire(self, now):
        for peer in [p for p in self.tokens.values() if now - p.seen > self.limits.idle]:
            if peer.token in self.tokens:
                self.remove(peer)
        self.recent = {k: v for k, v in self.recent.items() if now - v[1] < 30}
        self.requests = {ip: v for ip, v in self.requests.items() if now - v[0] <= 60}


async def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--port", type=int, default=47016)
    ap.add_argument("--bind", default="0.0.0.0")
    ap.add_argument("--idle", type=float, default=Limits.idle, help="seconds before a silent phone is dropped")
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()
    logging.basicConfig(level=logging.WARNING if args.quiet else logging.INFO, format="%(asctime)s %(message)s")
    limits = Limits()
    limits.idle = args.idle
    loop = asyncio.get_running_loop()
    relay = Relay(limits)
    await loop.create_datagram_endpoint(lambda: relay, local_addr=(args.bind, args.port))
    log.info("relay listening on UDP %s:%d", args.bind, args.port)
    tick = 0
    while True:
        await asyncio.sleep(min(1.0, limits.idle / 4))
        relay.expire(relay.clock())
        tick += 1
        if tick % 300 == 0:
            log.info("rooms %d, phones %d, %s", len(relay.rooms), len(relay.tokens), relay.stats)


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        pass
