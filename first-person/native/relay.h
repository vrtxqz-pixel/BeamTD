// Online play for phones that are not on one Wi-Fi, two ways: free public MQTT
// brokers (broker.h, the default, no server of our own), or a relay server
// (server/relay.py) when the players set one up. The relay, for phones that are not
// on one Wi-Fi: mobile-data networks put phones behind carrier NAT, so neither
// can reach the other directly. Both phones talk to the relay instead; it
// forwards the game's own packets unchanged between the host and its players.
//
// relay::Transport has the same send/recv/open/close surface as net::Socket, so
// mp::Session runs the identical game protocol over LAN or relay. Relay peers
// appear to the session as fake addresses in 240.0.0.0/8 (reserved, never a real
// peer); the host is peer 0.
//
// Wire format (little endian), every packet starts with u32 magic "TRL1", u8 type:
//   CREATE  proto u8, nonce u32                    -> CREATED nonce u32, token u64, code (u8 len + chars)
//   JOIN    proto u8, nonce u32, code              -> JOINED  nonce u32, token u64, peer u16
//   DATA    token u64, to u16, payload             -> DATA    from u16, payload
//   PING    token u64                              -> PONG
//   LEAVE   token u64
//   ERROR   nonce u32, reason u8  (nonce 0: the token is unknown, the game is gone)
// The token, not the sender's address, identifies a peer, so a phone whose
// carrier changes its public port (or that moves from Wi-Fi to mobile data)
// keeps its seat.
#pragma once
#include <netdb.h>
#include <pthread.h>
#include <stdlib.h>

#include "broker.h"
#include "net.h"

namespace relay {

const uint32_t kMagic = 0x314C5254;  // "TRL1"
const uint8_t kProto = 1;
const uint16_t kDefaultPort = 47016;
const int kCodeLen = 6, kMaxPayload = 700;
const double kRetry = 0.5, kGiveUp = 12.0, kPing = 10.0;
const uint32_t kVirtualNet = 0xF0000000u;

enum Type : uint8_t { CREATE = 1, CREATED, JOIN, JOINED, DATA, PING, PONG, LEAVE, ERROR };
enum Err : uint8_t { E_NOROOM = 1, E_FULL, E_VERSION, E_BUSY, E_RATE, E_GONE };
enum State { IDLE, RESOLVING, REGISTERING, READY, FAILED };

inline net::Addr peerAddr(uint32_t peer) {
    net::Addr a;
    a.ip = htonl(kVirtualNet | (peer & 0xFFFFFF));
    a.port = 1;
    return a;
}
inline bool isPeerAddr(const net::Addr& a) { return (ntohl(a.ip) & 0xFF000000u) == kVirtualNet; }
inline uint32_t peerOf(const net::Addr& a) { return ntohl(a.ip) & 0xFFFFFF; }

// Room codes: 6 characters of the join-code alphabet (no I, L, O, U; typing them
// is forgiven, as are dashes and spaces). LAN join codes have 8, so one text
// field takes both. out needs kCodeLen + 1 bytes.
inline bool parseRoom(const char* in, char* out) {
    static const char* const abc = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
    int n = 0;
    for (const char* p = in ? in : ""; *p; ++p) {
        char c = *p;
        if (c == '-' || c == ' ') continue;
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        if (c == 'O') c = '0';
        if (c == 'I' || c == 'L') c = '1';
        if (c == 'U') c = 'V';
        if (!strchr(abc, c) || n >= kCodeLen) return false;
        out[n++] = c;
    }
    out[n] = 0;
    return n == kCodeLen;
}

// "relay.example.com", "1.2.3.4:47016" -> host and port. False when malformed.
inline bool parseServer(const char* in, char* host, int cap, uint16_t* port) {
    while (in && *in == ' ') ++in;
    if (!in || !*in) return false;
    int n = 0;
    *port = kDefaultPort;
    for (const char* p = in; *p && *p != ' '; ++p) {
        char c = *p;
        if (c == ':') {
            long v = strtol(p + 1, nullptr, 10);
            if (v <= 0 || v > 65535) return false;
            *port = (uint16_t)v;
            break;
        }
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-';
        if (!ok || n >= cap - 1) return false;
        host[n++] = c;
    }
    host[n] = 0;
    return n > 0;
}

// getaddrinfo blocks for seconds on a bad network, so it runs on its own
// thread. The record is shared by the thread and the transport; whichever lets
// go last frees it.
struct Lookup {
    char host[96];
    int state;  // 0 pending, 1 found, 2 failed (atomic)
    uint32_t ip;
    int refs;   // atomic
};
inline void release(Lookup* l) {
    if (l && __atomic_sub_fetch(&l->refs, 1, __ATOMIC_ACQ_REL) == 0) free(l);
}
inline void* lookupMain(void* arg) {
    Lookup* l = (Lookup*)arg;
    addrinfo hints;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* res = nullptr;
    int st = 2;
    if (getaddrinfo(l->host, nullptr, &hints, &res) == 0 && res) {
        l->ip = ((sockaddr_in*)res->ai_addr)->sin_addr.s_addr;
        st = 1;
    }
    if (res) freeaddrinfo(res);
    __atomic_store_n(&l->state, st, __ATOMIC_RELEASE);
    release(l);
    return nullptr;
}

inline void put32(uint8_t* b, uint32_t v) { memcpy(b, &v, 4); }
inline uint32_t get32(const uint8_t* b) { uint32_t v; memcpy(&v, b, 4); return v; }

struct Transport {
    net::Socket s;
    int lastError = 0;
    bool relay = false;  // false: plain LAN socket
    bool viaBroker = false;  // online through a public broker (link) instead of the relay
    bool everReady = false;
    broker::Link link;
    int state = IDLE;
    bool hosting = false;
    char host[96] = "";
    net::Addr server;
    Lookup* lookup = nullptr;
    char code[12] = "";  // relay room (6) or public code (XXXXX-XXXXX)
    uint64_t token = 0;
    uint16_t myPeer = 0;
    uint32_t nonce = 0;
    double started = 0, lastReq = -1, lastPing = 0;
    char error[120] = "";

    int fd() const { return viaBroker ? link.fd : s.fd; }
    bool isOpen() const { return viaBroker ? link.state != broker::IDLE : s.isOpen(); }
    bool isRelay() const { return relay; }
    bool ready() const { return relay ? state == READY : s.isOpen(); }

    // Online through a free public broker: host (joinCode == nullptr) or join.
    bool openPublic(const char* joinCode, double now) {
        close();
        relay = true;
        viaBroker = true;
        hosting = joinCode == nullptr;
        error[0] = 0;
        if (!link.open(joinCode, now)) {
            snprintf(error, sizeof error, "%s", link.error);
            state = FAILED;
            return false;
        }
        snprintf(code, sizeof code, "%s", link.code);
        state = REGISTERING;
        return true;
    }

    bool open(uint16_t port) {
        close();
        bool ok = s.open(port);
        lastError = s.lastError;
        return ok;
    }

    // Host (room == nullptr) or join a room through the relay at `addr`.
    bool openRelay(const char* addr, const char* room, uint32_t seed, double now) {
        close();
        relay = true;
        hosting = room == nullptr;
        error[0] = 0;
        code[0] = 0;
        if (room) { strncpy(code, room, kCodeLen); code[kCodeLen] = 0; }
        uint16_t port;
        if (!parseServer(addr, host, sizeof host, &port)) {
            fail(addr && *addr ? "The online server address is not valid" : "Set the online server address first");
            return false;
        }
        if (!s.open(0)) {
            lastError = s.lastError;
            snprintf(error, sizeof error, "Could not start the network: %s", strerror(s.lastError));
            state = FAILED;
            return false;
        }
        nonce = seed | 1;
        started = now;
        lastReq = -1;
        server.port = port;
        server.ip = net::parseIp(host);
        if (server.ip) {
            state = REGISTERING;
            return true;
        }
        Lookup* l = (Lookup*)calloc(1, sizeof(Lookup));
        if (!l) { fail("Out of memory"); return false; }
        strncpy(l->host, host, sizeof l->host - 1);
        l->refs = 2;
        pthread_t t;
        if (pthread_create(&t, nullptr, lookupMain, l) != 0) { free(l); fail("Could not look up the online server"); return false; }
        pthread_detach(t);
        lookup = l;
        state = RESOLVING;
        return true;
    }

    void fail(const char* why) {
        snprintf(error, sizeof error, "%s", why);
        state = FAILED;
    }

    void close() {
        if (relay && state == READY) {
            uint8_t b[13];
            put32(b, kMagic); b[4] = LEAVE; memcpy(b + 5, &token, 8);
            for (int k = 0; k < 2; ++k) s.send(server, b, sizeof b);
        }
        release(lookup);
        lookup = nullptr;
        s.close();
        link.close();
        viaBroker = false;
        everReady = false;
        relay = false;
        hosting = false;
        state = IDLE;
        token = 0;
        code[0] = 0;
    }

    void sendRequest() {
        uint8_t b[32];
        put32(b, kMagic);
        int n = 5;
        b[4] = hosting ? CREATE : JOIN;
        b[n++] = kProto;
        put32(b + n, nonce); n += 4;
        if (!hosting) {
            b[n++] = kCodeLen;
            memcpy(b + n, code, kCodeLen); n += kCodeLen;
        }
        s.send(server, b, n);
    }

    // Once per session update: name lookup, (re)sending the create/join request,
    // keepalives so the carrier's NAT keeps the path open while nobody plays.
    void pump(double now) {
        if (!relay) return;
        if (viaBroker) {
            link.pump(now);
            snprintf(code, sizeof code, "%s", link.code);
            if (link.state == broker::READY && state != READY) { state = READY; everReady = true; }
            if (link.state == broker::FAILED && state != FAILED) { snprintf(error, sizeof error, "%s", link.error); state = FAILED; }
            return;
        }
        if (state == RESOLVING) {
            int st = __atomic_load_n(&lookup->state, __ATOMIC_ACQUIRE);
            if (st == 1) { server.ip = lookup->ip; state = REGISTERING; }
            if (st == 2) {
                snprintf(error, sizeof error, "Could not find the online server %.40s - check the address and the internet", host);
                state = FAILED;
            }
            if (st) { release(lookup); lookup = nullptr; }
        }
        if ((state == RESOLVING || state == REGISTERING) && now - started > kGiveUp) {
            snprintf(error, sizeof error, "No answer from the online server %.40s - is it running?", host);
            state = FAILED;
            return;
        }
        if (state == REGISTERING && (lastReq < 0 || now - lastReq >= kRetry)) {
            lastReq = now;
            sendRequest();
        }
        if (state == READY && now - lastPing >= kPing) {
            lastPing = now;
            uint8_t b[13];
            put32(b, kMagic); b[4] = PING; memcpy(b + 5, &token, 8);
            s.send(server, b, sizeof b);
        }
    }

    // Long app stall (level load, background): don't count it against the server.
    void forgiveStall(double gap) { started += gap; link.forgiveStall(gap); }

    bool send(const net::Addr& to, const void* data, int n) {
        if (!relay) {
            bool ok = s.send(to, data, n);
            lastError = s.lastError;
            return ok;
        }
        // Not registered yet (join hellos are retried), or a LAN-only address.
        if (state != READY || !isPeerAddr(to) || n > kMaxPayload) return true;
        if (viaBroker) return link.send(peerOf(to), data, n);
        uint8_t b[16 + kMaxPayload];
        put32(b, kMagic);
        b[4] = DATA;
        memcpy(b + 5, &token, 8);
        uint16_t dst = (uint16_t)peerOf(to);
        memcpy(b + 13, &dst, 2);
        memcpy(b + 15, data, (size_t)n);
        bool ok = s.send(server, b, 15 + n);
        lastError = s.lastError;
        return ok;
    }

    void onError(uint32_t forNonce, uint8_t why) {
        if (why == E_GONE && forNonce == 0 && state == READY) {
            fail(hosting ? "The online server dropped this game (it restarted, or this phone was offline too long)"
                         : "The online game ended");
            return;
        }
        if (state != REGISTERING || forNonce != nonce) return;
        switch (why) {
        case E_NOROOM: snprintf(error, sizeof error, "No online game with code %s - check the code", code); break;
        case E_FULL: fail("That online game is full"); break;
        case E_VERSION: fail("The online server runs a different version of the game"); break;
        case E_BUSY: fail("The online server is busy - try again later"); break;
        case E_RATE: fail("Too many tries - wait a minute and try again"); break;
        default: fail("The online server refused"); break;
        }
        state = FAILED;
    }

    // Like net::Socket::recv: a game packet with its sender, 0 when none is waiting.
    int recv(net::Addr& from, void* buf, int cap) {
        if (!relay) return s.recv(from, buf, cap);
        if (viaBroker) {
            uint32_t id = 0;
            int got = link.recv(&id, buf, cap);
            if (got > 0) from = peerAddr(id);
            if (link.state == broker::FAILED && state != FAILED) { snprintf(error, sizeof error, "%s", link.error); state = FAILED; }
            return got;
        }
        uint8_t b[32 + kMaxPayload];
        net::Addr a;
        int n;
        while ((n = s.recv(a, b, sizeof b)) > 0) {
            if (!(a == server) || n < 5 || get32(b) != kMagic) continue;
            const uint8_t* p = b + 5;
            int left = n - 5;
            switch (b[4]) {
            case CREATED: {
                if (left < 13 || state != REGISTERING || !hosting || get32(p) != nonce) break;
                int len = p[12];
                if (len != kCodeLen || left < 13 + len) break;
                memcpy(&token, p + 4, 8);
                memcpy(code, p + 13, (size_t)len);
                code[len] = 0;
                myPeer = 0;
                state = READY;
                everReady = true;
                lastPing = lastReq;
                break;
            }
            case JOINED:
                if (left < 14 || state != REGISTERING || hosting || get32(p) != nonce) break;
                memcpy(&token, p + 4, 8);
                memcpy(&myPeer, p + 12, 2);
                state = READY;
                everReady = true;
                lastPing = lastReq;
                break;
            case ERROR:
                if (left >= 5) onError(get32(p), p[4]);
                break;
            case DATA: {
                if (left < 2 || state != READY) break;
                uint16_t src;
                memcpy(&src, p, 2);
                int len = left - 2;
                if (len > cap) break;
                memcpy(buf, p + 2, (size_t)len);
                from = peerAddr(src);
                return len;
            }
            default: break;
            }
        }
        return 0;
    }
};

}  // namespace relay
