// Multiplayer session over UDP (net.h): one phone hosts, up to 7 join.
//
// The host owns the truth: player health, deaths, PVP, kicks and bans. Each
// phone simulates its own body and sends its position 20 times a second; the
// host relays everyone's positions back as a snapshot. Shots, bombs and
// rockets are sent as "fire" events and replayed on every phone, so holes and
// explosions happen everywhere (debris physics still differs per phone).
// Hits are found by the shooter, who reports them. With PVP off nobody takes
// any damage (players, falls, own bombs) and the game shows no health. Join/leave, chat, fire, hits and kills use a small reliable
// channel (resent until acknowledged); positions are fire-and-forget.
//
// Engine independent, no C++ standard library: the shim links with -nostdlib++.
// tools/test_mp.cpp runs a host and clients over loopback with packet loss, and
// through server/relay.py for online play (relay.h).
#pragma once
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "damage.h"
#include "net.h"
#include "relay.h"

namespace mp {

const uint16_t kPort = 47015;
const uint32_t kMagic = 0x31504D54;  // "TMP1"
const uint8_t kProto = 7;  // 2: states carry the sender's clock; 3: cars and crash damage; 4: seats, car damage, fire; 5: spawned cars; 6: account passes; 7: no accounts
const int kMaxPlayers = 8, kNameLen = 20, kChatLen = 100, kMapLen = 40;
const double kStateInterval = 0.05, kTimeout = 45.0, kResend = 0.25, kGiveUp = 10.0;
const double kHelloInterval = 0.5, kJoinGiveUp = 20.0, kDiscoverInterval = 1.0, kServerExpiry = 4.0;
// Other players are drawn a little in the past, from a buffer of their states
// placed on the sender's own clock, so late or bunched packets (common through
// the online servers) don't make them stutter. The delay adapts to the jitter.
const double kMinDelay = 0.08, kMaxDelay = 0.5, kMaxExtrapolate = 0.25;
const int kHistory = 24;
const int kOutSlots = 48, kMsgs = 8, kEvents = 32, kServers = 8, kBans = 64;

enum Pkt : uint8_t { P_DISCOVER = 1, P_INFO, P_HELLO, P_WELCOME, P_REJECT, P_STATE, P_SNAPSHOT, P_REL, P_ACK, P_BYE };
enum Rel : uint8_t { R_JOIN = 1, R_LEAVE, R_CHAT, R_FIRE, R_HIT, R_SELFDMG, R_KILL, R_RESPAWN, R_KICK, R_CARVE, R_CAREV };
enum Reject : uint8_t { REJ_FULL = 1, REJ_BANNED, REJ_VERSION };
enum Leave : uint8_t { L_LEFT = 0, L_KICKED, L_BANNED, L_TIMEOUT };
enum Status { OFF, HOSTING, CONNECTING, JOINED, REJ_FULL_S, REJ_VERSION_S, KICKED, BANNED, CLOSED, TIMEOUT, FAILED };
enum EventType : uint8_t { EV_FIRE = 1, EV_CARVE, EV_CARHIT, EV_CARBOOM, EV_CARSPAWN };  // EV_CARVE: eye = centre, fwd[0] = radius
// EV_CARHIT: tool = car, fwd = {crash strength, car health after, burning}; EV_CARBOOM: tool = car, eye = where
// EV_CARSPAWN: tool = spawn menu entry, eye = the new chassis position, fwd[0] = its yaw

inline const char* statusName(int s) {
    static const char* const n[] = {"off", "hosting", "connecting", "joined", "full", "version",
                                    "kicked", "banned", "closed", "timeout", "failed"};
    return s >= 0 && s <= FAILED ? n[s] : "off";
}

// Printable ASCII only, trimmed, at most `cap` characters.
inline void cleanText(const char* in, char* out, int cap, const char* fallback) {
    int n = 0;
    for (const char* p = in ? in : ""; *p && n < cap; ++p)
        if ((unsigned char)*p >= 32 && (unsigned char)*p < 127) out[n++] = *p;
    while (n > 0 && out[n - 1] == ' ') --n;
    int start = 0;
    while (start < n && out[start] == ' ') ++start;
    if (start) memmove(out, out + start, (size_t)(n - start));
    n -= start;
    out[n] = 0;
    if (!n && fallback) { strncpy(out, fallback, (size_t)cap); out[cap] = 0; }
}

inline bool validMap(const char* m) {
    int n = 0;
    for (; m[n]; ++n) {
        char c = m[n];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    }
    return n > 0 && n <= kMapLen;
}

// ---- join codes ----------------------------------------------------------------
// "K7Q2-M9XD" instead of an address: the IPv4 address scrambled with a fixed
// 4-round Feistel network, plus an 8-bit check, in Crockford base32 (no I, L,
// O, U; typing them is forgiven). It keeps the address off the screen and out of
// chats, and catches typos. It is not real encryption: anyone with this game can
// turn a code back into the address, and on the same network addresses are
// visible anyway.
const char* const kCodeAlphabet = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

inline uint16_t codeRound(uint16_t r, int i) {
    static const uint16_t k[4] = {0x7A3D, 0xC915, 0x2E6B, 0x94F1};
    uint32_t x = (uint32_t)(r ^ k[i]) * 0x9E37u;
    return (uint16_t)((x >> 7) ^ (x << 3) ^ k[3 - i]);
}
inline uint8_t codeCheck(uint32_t v) {
    uint8_t c = 0x5A;
    for (int i = 0; i < 4; ++i) {
        c ^= (uint8_t)(v >> (8 * i));
        for (int b = 0; b < 8; ++b) c = (uint8_t)(c & 0x80 ? (c << 1) ^ 0x07 : c << 1);
    }
    return c;
}

// ip in network byte order -> "XXXX-XXXX" (out needs 10 bytes).
inline void makeCode(uint32_t ip, char* out) {
    uint32_t v = ntohl(ip);
    uint16_t L = (uint16_t)(v >> 16), R = (uint16_t)v;
    for (int i = 0; i < 4; ++i) { uint16_t t = R; R = (uint16_t)(L ^ codeRound(R, i)); L = t; }
    uint64_t bits = ((uint64_t)L << 24) | ((uint64_t)R << 8) | codeCheck(v);
    int o = 0;
    for (int i = 7; i >= 0; --i) {
        out[o++] = kCodeAlphabet[(bits >> (5 * i)) & 31];
        if (i == 4) out[o++] = '-';
    }
    out[o] = 0;
}

// A join code or a dotted address -> ip in network byte order, 0 if invalid.
inline uint32_t parseJoin(const char* text) {
    if (!text) return 0;
    int dots = 0;
    for (const char* p = text; *p; ++p) dots += *p == 0x2e;
    if (dots == 3) return net::parseIp(text);
    uint64_t bits = 0;
    int n = 0;
    for (const char* p = text; *p; ++p) {
        char c = *p;
        if (c == '-' || c == ' ') continue;
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        if (c == 'O') c = '0';
        if (c == 'I' || c == 'L') c = '1';
        if (c == 'U') c = 'V';
        const char* at = strchr(kCodeAlphabet, c);
        if (!at || !c) return 0;
        if (++n > 8) return 0;
        bits = (bits << 5) | (uint64_t)(at - kCodeAlphabet);
    }
    if (n != 8) return 0;
    uint16_t L = (uint16_t)(bits >> 24), R = (uint16_t)(bits >> 8);
    for (int i = 3; i >= 0; --i) { uint16_t t = L; L = (uint16_t)(R ^ codeRound(L, i)); R = t; }
    uint32_t v = ((uint32_t)L << 16) | R;
    if (codeCheck(v) != (uint8_t)bits) return 0;
    return htonl(v);
}

// ---- wire helpers -----------------------------------------------------------
struct Writer {
    uint8_t buf[600];
    int n = 0;
    void raw(const void* p, int k) { if (n + k <= (int)sizeof buf) { memcpy(buf + n, p, (size_t)k); n += k; } else n = (int)sizeof buf + 1; }
    void u8(uint8_t v) { raw(&v, 1); }
    void u16(uint16_t v) { raw(&v, 2); }
    void u32(uint32_t v) { raw(&v, 4); }
    void u64(uint64_t v) { raw(&v, 8); }
    void f32(float v) { raw(&v, 4); }
    void str(const char* s, int cap) {
        int k = (int)strnlen(s, (size_t)cap);
        u8((uint8_t)k);
        raw(s, k);
    }
    bool ok() const { return n <= (int)sizeof buf; }
    void header(uint8_t type) { u32(kMagic); u8(type); }
};

struct Reader {
    const uint8_t* p;
    int n, at = 0;
    bool ok = true;
    Reader(const uint8_t* d, int len) : p(d), n(len) {}
    bool raw(void* out, int k) { if (!ok || at + k > n) { ok = false; memset(out, 0, (size_t)k); return false; } memcpy(out, p + at, (size_t)k); at += k; return true; }
    uint8_t u8() { uint8_t v; raw(&v, 1); return v; }
    uint16_t u16() { uint16_t v; raw(&v, 2); return v; }
    uint32_t u32() { uint32_t v; raw(&v, 4); return v; }
    uint64_t u64() { uint64_t v; raw(&v, 8); return v; }
    float f32() { float v; raw(&v, 4); return v == v && fabsf(v) < 1e7f ? v : 0.0f; }
    void str(char* out, int cap) {
        int k = u8();
        if (k > cap) { ok = false; out[0] = 0; return; }
        raw(out, k);
        out[ok ? k : 0] = 0;
    }
};

// ---- reliable channel ---------------------------------------------------------
struct OutMsg { bool used; uint32_t id; uint16_t len; uint8_t data[240]; double first, last; };

struct Channel {
    net::Addr addr;
    uint32_t nextId = 1;
    OutMsg out[kOutSlots];
    uint32_t recvHigh = 0;
    uint64_t recvMask = 0;
    double lastHeard = 0;

    void reset(const net::Addr& a, double now) {
        addr = a; nextId = 1; recvHigh = 0; recvMask = 0; lastHeard = now;
        for (OutMsg& m : out) m.used = false;
    }
    // True the first time a reliable id is seen.
    bool accept(uint32_t id) {
        if (id == 0) return false;
        if (id > recvHigh) {
            uint32_t shift = id - recvHigh;
            recvMask = shift >= 64 ? 0 : recvMask << shift;
            recvMask |= 1;
            recvHigh = id;
            return true;
        }
        uint32_t back = recvHigh - id;
        if (back >= 64) return false;
        uint64_t bit = 1ull << back;
        if (recvMask & bit) return false;
        recvMask |= bit;
        return true;
    }
};

struct Player {
    bool used = false;
    uint8_t id = 0;
    char name[kNameLen + 1] = {};
    bool isHost = false;
    float pos[3] = {}, yaw = 0, pitch = 0;  // feet position, facing
    uint8_t tool = 2, flags = 0;
    float health = dmg::kMaxHealth;
    bool alive = true;
    // Received states on the sender's clock (seconds), oldest first.
    struct Sample { double t; float pos[3], yaw, pitch; };
    Sample hist[kHistory];
    int nHist = 0;
    uint32_t lastMs = 0;  // newest sender time, as sent (the host relays it)
    double msBase = 0;    // unwraps the 32-bit millisecond clock
    // Receive time minus sender time: its lowest value is the clock offset;
    // how far samples arrive above it is the jitter the delay must cover.
    double clockOff = 0, lateMean = 0, lateDev = 0;
    bool haveOff = false;
    // Playback clock (sender time being drawn): it runs up to 8 % fast or slow
    // to follow the target instead of jumping when the delay or offset changes.
    mutable double playT = 0, playAt = -1;
    // The car this player drives (-1 none): its pose, sampled when received.
    int car = -1, seat = 0;  // seat 0 drives, 1 rides along
    float carPos[3] = {}, carQ[4] = {0, 0, 0, 1}, carVel[3] = {}, carSteer = 0;
    double carAt = 0;
    // Host side: the peer behind this player.
    Channel ch;
    uint64_t uid = 0;
    double kickAt = -1;
};

struct Server { bool used; net::Addr addr; char name[kNameLen + 1], map[kMapLen + 1], code[10]; int players, max; bool pvp; double seen; };
struct Message { char text[160]; double t; uint8_t kind; };  // kind 0 chat, 1 system
struct Event { uint8_t type, id, tool; float eye[3], fwd[3]; uint32_t seed; };

struct Session {
    relay::Transport sock;  // a LAN socket, or the link to the online relay
    int status = OFF;
    bool isHost = false;
    uint8_t myId = 0;
    char myName[kNameLen + 1] = "Player";
    char map[kMapLen + 1] = "";
    bool pvp = true;
    uint64_t uid = 0;
    Player players[kMaxPlayers + 1];  // index = id (1..8), 0 unused
    Channel hostCh;                   // client side
    net::Addr hostAddr;
    double joinStart = 0, joinedAt = 0, lastHello = 0, lastState = 0;
    double lastUpdate = 0;
    // Why the last host/join failed, for the menu (empty when fine).
    char detail[120] = "";
    int hellos = 0;
    bool heardFromHost = false;
    bool relayNoted = false;
    // Local player (host and client).
    float lpos[3] = {}, lyaw = 0, lpitch = 0;
    uint8_t ltool = 2, lflags = 0;
    char deathText[96] = "";
    int deathSeq = 0;  // bumps on every local death
    // The car the local player drives (-1 none).
    int lcar = -1, lseat = 0;
    float lcarPos[3] = {}, lcarQ[4] = {0, 0, 0, 1}, lcarVel[3] = {}, lcarSteer = 0;
    // Host bans (device id and address).
    uint64_t banUid[kBans] = {};
    uint32_t banIp[kBans] = {};
    int nBans = 0;
    // Discovery (client side).
    Server servers[kServers];
    bool discovering = false;
    double lastDiscover = 0;
    // Feeds for the app.
    Message msgs[kMsgs];
    int msgHead = 0, msgCount = 0;
    Event events[kEvents];
    int nEvents = 0;
    // Tests only: drop this fraction of outgoing packets.
    float dropRate = 0;
    uint32_t rng = 0x9e3779b9u;

    // ---- helpers ---------------------------------------------------------
    bool rawSend(const net::Addr& to, const Writer& w) {
        if (!w.ok()) return false;
        if (dropRate > 0) {
            rng = rng * 1664525u + 1013904223u;
            if ((rng >> 8) % 1000 < (uint32_t)(dropRate * 1000)) return true;
        }
        if (sock.send(to, w.buf, w.n)) return true;
        if (sock.lastError && !isHost && to == hostAddr) snprintf(detail, sizeof detail, "Network error: %s", strerror(sock.lastError));
        return false;
    }
    void addMsg(uint8_t kind, double now, const char* fmt, ...) __attribute__((format(printf, 4, 5))) {
        Message& m = msgs[msgHead];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(m.text, sizeof m.text, fmt, ap);
        va_end(ap);
        m.t = now;
        m.kind = kind;
        msgHead = (msgHead + 1) % kMsgs;
        if (msgCount < kMsgs) ++msgCount;
    }
    void pushEvent(const Event& e) { if (nEvents < kEvents) events[nEvents++] = e; }
    Player* player(int id) { return id >= 1 && id <= kMaxPlayers && players[id].used ? &players[id] : nullptr; }
    const char* nameOf(int id) { Player* p = player(id); return p ? p->name : "someone"; }
    int count() const { int n = 0; for (int i = 1; i <= kMaxPlayers; ++i) n += players[i].used; return n; }

    void queueRel(Channel& ch, const Writer& body, double now) {
        for (OutMsg& m : ch.out) {
            if (m.used) continue;
            if (body.n > (int)sizeof m.data) return;
            m.used = true;
            m.id = ch.nextId++;
            m.len = (uint16_t)body.n;
            memcpy(m.data, body.buf, (size_t)body.n);
            m.first = now;
            m.last = -1;
            sendRel(ch, m, now);
            return;
        }
    }
    void sendRel(Channel& ch, OutMsg& m, double now) {
        Writer w;
        w.header(P_REL);
        w.u32(m.id);
        w.raw(m.data, m.len);
        m.last = now;
        rawSend(ch.addr, w);
    }
    void flushRel(Channel& ch, double now) {
        for (OutMsg& m : ch.out) {
            if (!m.used) continue;
            if (now - m.first > kGiveUp) { m.used = false; continue; }
            if (now - m.last >= kResend) sendRel(ch, m, now);
        }
    }
    // Reliable message to everyone (host) or to the host (client).
    void relAll(const Writer& body, double now, int except = 0) {
        if (isHost) {
            for (int i = 2; i <= kMaxPlayers; ++i)
                if (players[i].used && i != except && players[i].kickAt < 0) queueRel(players[i].ch, body, now);
        } else {
            queueRel(hostCh, body, now);
        }
    }

    // ---- lifecycle ---------------------------------------------------------
    void resetPlayers() { for (Player& p : players) p = Player(); }

    bool host(const char* name, const char* mapId, bool pvpOn, double now) {
        return startHost(name, mapId, pvpOn, nullptr, now);
    }
    // Online: through the relay at `relayAddr`, or with an empty address through a
    // free public broker (broker.h). The room code (sock.code) arrives
    // a moment later with sock.ready(); sock.state FAILED and sock.error if not.
    bool hostOnline(const char* name, const char* mapId, bool pvpOn, const char* relayAddr, double now) {
        return startHost(name, mapId, pvpOn, relayAddr ? relayAddr : "", now);
    }
    bool startHost(const char* name, const char* mapId, bool pvpOn, const char* relayAddr, double now) {
        stop(now);
        if (relayAddr) discovering = false;
        cleanText(name, myName, kNameLen, "Host");
        detail[0] = 0;
        relayNoted = false;
        if (!validMap(mapId)) { status = FAILED; return false; }
        strncpy(map, mapId, kMapLen);
        map[kMapLen] = 0;
        if (relayAddr) {
            bool opened = *relayAddr ? sock.openRelay(relayAddr, nullptr, seedFor(now), now) : sock.openPublic(nullptr, now);
            if (!opened) {
                status = FAILED;
                snprintf(detail, sizeof detail, "%s", sock.error);
                sock.close();
                return false;
            }
        } else if (!sock.open(kPort)) {
            status = FAILED;
            snprintf(detail, sizeof detail, "Could not open the game port %d: %s", kPort, strerror(sock.lastError));
            return false;
        }
        isHost = true;
        pvp = pvpOn;
        resetPlayers();
        myId = 1;
        Player& me = players[1];
        me.used = true; me.id = 1; me.isHost = true;
        strncpy(me.name, myName, kNameLen);
        status = HOSTING;
        msgCount = 0; nEvents = 0; deathText[0] = 0;
        addMsg(1, now, "Server started on %s", map);
        return true;
    }

    bool join(uint32_t ip, const char* name, uint64_t deviceUid, double now) {
        return startJoin(ip, nullptr, nullptr, name, deviceUid, now);
    }
    // Online: a public code (broker::parseCode, no server needed) or a relay room
    // code (relay::parseRoom) through the relay at `relayAddr`.
    bool joinOnline(const char* room, const char* relayAddr, const char* name, uint64_t deviceUid, double now) {
        return startJoin(0, room ? room : "", relayAddr ? relayAddr : "", name, deviceUid, now);
    }
    bool startJoin(uint32_t ip, const char* room, const char* relayAddr, const char* name, uint64_t deviceUid, double now) {
        stop(now);
        cleanText(name, myName, kNameLen, "Player");
        uid = deviceUid;
        detail[0] = 0;
        hellos = 0;
        heardFromHost = false;
        relayNoted = false;
        if (room) {
            discovering = false;
            char code[relay::kCodeLen + 1];
            int bi;
            uint64_t secret;
            bool pub = broker::parseCode(room, &bi, &secret);
            if (!pub && !relay::parseRoom(room, code)) { status = FAILED; snprintf(detail, sizeof detail, "That room code is not valid - check it for typos"); return false; }
            if (!(pub ? sock.openPublic(room, now) : sock.openRelay(relayAddr, code, seedFor(now), now))) {
                status = FAILED;
                snprintf(detail, sizeof detail, "%s", sock.error);
                sock.close();
                return false;
            }
            hostAddr = relay::peerAddr(0);
        } else {
            if (!ip) { status = FAILED; snprintf(detail, sizeof detail, "That join code is not valid"); return false; }
            if (!sock.open(0)) { status = FAILED; snprintf(detail, sizeof detail, "Could not start the network: %s", strerror(sock.lastError)); return false; }
            hostAddr.ip = ip;
            hostAddr.port = kPort;
        }
        isHost = false;
        hostCh.reset(hostAddr, now);
        resetPlayers();
        myId = 0;
        map[0] = 0;
        status = CONNECTING;
        joinStart = now;
        lastHello = -1;
        msgCount = 0; nEvents = 0; deathText[0] = 0;
        return true;
    }

    uint32_t seedFor(double now) {
        rng = rng * 1664525u + 1013904223u;
        return rng ^ (uint32_t)uid ^ (uint32_t)(uid >> 32) ^ (uint32_t)(now * 1000.0);
    }
    bool online() const { return sock.isRelay(); }

    void stop(double now) {
        if (sock.isOpen()) {
            Writer w;
            w.header(P_BYE);
            for (int k = 0; k < 3; ++k) {
                if (isHost) {
                    for (int i = 2; i <= kMaxPlayers; ++i) if (players[i].used) rawSend(players[i].ch.addr, w);
                } else if (status == JOINED || status == CONNECTING) {
                    rawSend(hostAddr, w);
                }
            }
        }
        (void)now;
        if (!discovering || sock.isRelay()) sock.close();
        if (status == HOSTING || status == JOINED || status == CONNECTING) status = OFF;
        isHost = false;
        myId = 0;
        resetPlayers();
    }

    void startDiscovery(double now) {
        if (status == HOSTING || sock.isRelay()) return;
        if (!sock.isOpen() && !sock.open(0)) return;
        discovering = true;
        lastDiscover = now - kDiscoverInterval;
    }
    void stopDiscovery() {
        discovering = false;
        if (status != JOINED && status != CONNECTING && status != HOSTING) sock.close();
    }

    // ---- local actions -------------------------------------------------------
    void setLocal(const float feet[3], float yaw, float pitch, int tool, int flags) {
        memcpy(lpos, feet, sizeof lpos);
        lyaw = yaw; lpitch = pitch; ltool = (uint8_t)tool; lflags = (uint8_t)flags;
        if (Player* me = player(myId)) {
            memcpy(me->pos, feet, sizeof lpos);
            me->yaw = yaw; me->pitch = pitch; me->tool = (uint8_t)tool; me->flags = (uint8_t)flags;
        }
    }

    void setLocalCar(int car, int seat, const float pos[3], const float q[4], const float vel[3], float steer) {
        lcar = car >= 0 && car < 16 ? car : -1;
        lseat = seat == 1 ? 1 : 0;
        if (lcar >= 0) {
            memcpy(lcarPos, pos, sizeof lcarPos); memcpy(lcarQ, q, sizeof lcarQ); memcpy(lcarVel, vel, sizeof lcarVel);
            lcarSteer = steer;
        }
        if (Player* me = player(myId)) { me->car = lcar; me->seat = lseat; }
    }
    static void writeCar(Writer& w, int car, int seat, const float* pos, const float* q, const float* vel, float steer) {
        w.u8(car < 0 ? 255 : (uint8_t)car);
        if (car < 0) return;
        w.u8((uint8_t)seat);
        if (seat != 0) return;  // a passenger has no say in where the car goes
        for (int i = 0; i < 3; ++i) w.f32(pos[i]);
        for (int i = 0; i < 4; ++i) w.f32(q[i]);
        for (int i = 0; i < 3; ++i) w.f32(vel[i]);
        w.f32(steer);
    }
    static void readCar(Reader& r, Player& p, double now) {
        uint8_t c = r.u8();
        if (c == 255) { p.car = -1; return; }
        if (c >= 16) { r.ok = false; return; }
        uint8_t seat = r.u8();
        if (seat > 1) { r.ok = false; return; }
        if (seat == 1) { if (r.ok) { p.car = c; p.seat = 1; } return; }
        float pos[3], q[4], vel[3];
        for (float& v : pos) v = r.f32();
        for (float& v : q) v = r.f32();
        for (float& v : vel) v = r.f32();
        float steer = r.f32();
        if (!r.ok) return;
        p.car = c;
        p.seat = 0;
        memcpy(p.carPos, pos, sizeof pos); memcpy(p.carQ, q, sizeof q); memcpy(p.carVel, vel, sizeof vel);
        p.carSteer = steer;
        p.carAt = now;
    }

    // Car damage, fire and explosion, decided by the phone that drove it: kind
    // EV_CARHIT (a = {strength, health, burning}), EV_CARBOOM (a = where) or
    // EV_CARSPAWN (car = spawn menu entry, a = {x, y, z, yaw}); a[3] is 0 for the others.
    void carEvent(int kind, int car, const float a[4], double now) {
        if (!active()) return;
        Writer b;
        b.u8(R_CAREV); b.u8(myId); b.u8((uint8_t)kind); b.u8((uint8_t)car);
        for (int i = 0; i < 4; ++i) b.f32(a[i]);
        relAll(b, now);
    }
    // The four numbers back from an event (the host relays them as they came).
    static void carEventArgs(const Event& e, float a[4]) {
        if (e.type == EV_CARHIT) { memcpy(a, e.fwd, 12); a[3] = 0; }
        else { memcpy(a, e.eye, 12); a[3] = e.fwd[0]; }
    }
    static bool carEventRead(Reader& r, uint8_t id, Event& e) {
        uint8_t kind = r.u8(), car = r.u8();
        float a[4];
        for (float& v : a) v = r.f32();
        if (!r.ok || (kind != EV_CARHIT && kind != EV_CARBOOM && kind != EV_CARSPAWN) || car >= 16) return false;
        for (float v : a) if (!(v == v) || fabsf(v) > 1e5f) return false;
        e = Event{};
        e.type = kind;
        e.id = id;
        e.tool = car;
        if (kind == EV_CARHIT) memcpy(e.fwd, a, 12);
        else { memcpy(e.eye, a, 12); e.fwd[0] = a[3]; }
        return true;
    }

    // Crash damage made by our car: everyone carves the same hole.
    void carve(const float pos[3], float radius, double now) {
        if (!active()) return;
        Writer b;
        b.u8(R_CARVE); b.u8(myId);
        for (int i = 0; i < 3; ++i) b.f32(pos[i]);
        b.f32(radius);
        relAll(b, now);
    }
    static bool carveEvent(Reader& r, uint8_t id, Event& e) {
        float pos[3];
        for (float& v : pos) v = r.f32();
        float radius = r.f32();
        if (!r.ok || !(radius > 0.05f && radius <= 1.5f)) return false;
        e = Event{};
        e.type = EV_CARVE;
        e.id = id;
        memcpy(e.eye, pos, sizeof pos);
        e.fwd[0] = radius;
        return true;
    }

    void fire(int tool, const float eye[3], const float fwd[3], uint32_t seed, double now) {
        if (!active()) return;
        Writer b;
        b.u8(R_FIRE); b.u8(myId); b.u8((uint8_t)tool);
        for (int i = 0; i < 3; ++i) b.f32(eye[i]);
        for (int i = 0; i < 3; ++i) b.f32(fwd[i]);
        b.u32(seed);
        relAll(b, now);
    }

    // A shot of ours hit player `target`.
    void hit(int target, float amount, int cause, double now) {
        if (!active() || !pvp || target == myId || amount <= 0) return;
        if (isHost) { applyDamage(target, amount, myId, cause, now); return; }
        Writer b;
        b.u8(R_HIT); b.u8((uint8_t)target); b.f32(amount); b.u8((uint8_t)cause);
        relAll(b, now);
    }

    void selfDamage(float amount, int cause, double now) {
        if (!active() || !pvp || amount <= 0) return;
        if (isHost) { applyDamage(myId, amount, myId, cause, now); return; }
        Writer b;
        b.u8(R_SELFDMG); b.f32(amount); b.u8((uint8_t)cause);
        relAll(b, now);
    }

    void respawn(double now) {
        if (!active()) return;
        if (isHost) { doRespawn(myId); return; }
        Writer b;
        b.u8(R_RESPAWN);
        relAll(b, now);
    }

    void chat(const char* text, double now) {
        if (!active()) return;
        char clean[kChatLen + 1];
        cleanText(text, clean, kChatLen, nullptr);
        if (!clean[0]) return;
        addMsg(0, now, "%s: %s", myName, clean);
        Writer b;
        b.u8(R_CHAT); b.u8(myId); b.str(clean, kChatLen);
        relAll(b, now);
    }

    void setPvp(bool on, double now) {
        if (!isHost || pvp == on) return;
        pvp = on;
        // Health is not used with PVP off: everyone alive is back to full.
        if (!on)
            for (Player& p : players)
                if (p.used && p.alive) p.health = dmg::kMaxHealth;
        addMsg(1, now, "PVP %s", on ? "on" : "off");
    }

    void kick(int id, bool ban, double now) {
        if (!isHost || id <= 1) return;
        Player* p = player(id);
        if (!p || p->kickAt >= 0) return;
        // Online every address is the relay's stand-in for a peer: ban the device only.
        if (ban && nBans < kBans) { banUid[nBans] = p->uid; banIp[nBans] = online() ? 0 : p->ch.addr.ip; ++nBans; }
        Writer k;
        k.u8(R_KICK); k.u8(ban ? 1 : 0);
        queueRel(p->ch, k, now);
        p->kickAt = now + 0.6;  // let the notice arrive, then drop the peer
        Writer l;
        l.u8(R_LEAVE); l.u8((uint8_t)id); l.u8(ban ? L_BANNED : L_KICKED);
        relAll(l, now, id);
        addMsg(1, now, "%s was %s", p->name, ban ? "banned" : "kicked");
    }

    bool active() const { return status == HOSTING || status == JOINED; }

    Player* me() { return player(myId); }
    float localHealth() { Player* p = me(); return p ? p->health : dmg::kMaxHealth; }
    bool localAlive() { Player* p = me(); return p ? p->alive : true; }

    // Where to draw another player now: its buffered states replayed renderDelay
    // behind, interpolated; briefly extrapolated when the next state is late.
    static double renderDelay(const Player& p) {
        double d = p.lateMean + 2.5 * p.lateDev + 0.05;
        return d < kMinDelay ? kMinDelay : (d > kMaxDelay ? kMaxDelay : d);
    }
    static float wrapAngle(float a) {
        while (a > 3.14159265f) a -= 6.2831853f;
        while (a < -3.14159265f) a += 6.2831853f;
        return a;
    }
    void renderPose(const Player& p, double now, float out[3], float* yaw, float* pitch) const {
        if (p.nHist == 0) { memcpy(out, p.pos, sizeof p.pos); *yaw = p.yaw; *pitch = p.pitch; return; }
        double target = now - p.clockOff - renderDelay(p);
        if (p.playAt < 0 || now < p.playAt) {
            p.playT = target;
        } else if (now > p.playAt) {
            double dt = now - p.playAt;
            double err = target - (p.playT + dt);
            if (err > 1.0 || err < -1.0) {
                p.playT = target;
            } else {
                double rate = err * 2.0;
                rate = rate > 0.08 ? 0.08 : (rate < -0.08 ? -0.08 : rate);
                p.playT += dt * (1.0 + rate);
            }
        }
        p.playAt = now;
        // Starved: wait at the end of the buffer instead of running on, so the
        // player resumes from where it stopped (then catches up) without a jump.
        if (p.playT > p.hist[p.nHist - 1].t + kMaxExtrapolate) p.playT = p.hist[p.nHist - 1].t + kMaxExtrapolate;
        double t = p.playT;
        const Player::Sample* h = p.hist;
        int n = p.nHist;
        const Player::Sample *a = &h[0], *b = &h[0];
        double f = 0;
        if (t <= h[0].t) {
            a = b = &h[0];
        } else if (t >= h[n - 1].t) {
            // Out of states: carry on at the last speed for a moment, then wait.
            a = &h[n - 1];
            b = a;
            if (n >= 2) {
                const Player::Sample& q = h[n - 2];
                double gap = a->t - q.t, ahead = t - a->t;
                if (ahead > kMaxExtrapolate) ahead = kMaxExtrapolate;
                if (gap > 0.001 && gap < 0.5) {
                    float s = (float)(ahead / gap);
                    float d2 = 0;
                    for (int i = 0; i < 3; ++i) { float d = a->pos[i] - q.pos[i]; d2 += d * d; }
                    if (d2 / (float)(gap * gap) < 30.0f * 30.0f) {  // not a teleport
                        for (int i = 0; i < 3; ++i) out[i] = a->pos[i] + (a->pos[i] - q.pos[i]) * s;
                        *yaw = a->yaw + wrapAngle(a->yaw - q.yaw) * s;
                        *pitch = a->pitch + (a->pitch - q.pitch) * s;
                        return;
                    }
                }
            }
        } else {
            int i = n - 1;
            while (i > 0 && h[i - 1].t > t) --i;
            a = &h[i - 1];
            b = &h[i];
            f = (t - a->t) / (b->t - a->t);
        }
        float k = (float)f;
        for (int i = 0; i < 3; ++i) out[i] = a->pos[i] + (b->pos[i] - a->pos[i]) * k;
        *yaw = a->yaw + wrapAngle(b->yaw - a->yaw) * k;
        *pitch = a->pitch + (b->pitch - a->pitch) * k;
    }

    // ---- host authority --------------------------------------------------------
    void applyDamage(int victim, float amount, int attacker, int cause, double now) {
        Player* v = player(victim);
        if (!v || !v->alive || !pvp) return;
        v->health -= amount;
        if (v->health > 0) return;
        v->health = 0;
        v->alive = false;
        Writer b;
        b.u8(R_KILL); b.u8((uint8_t)victim); b.u8((uint8_t)attacker); b.u8((uint8_t)cause);
        relAll(b, now);
        onKill(victim, attacker, cause, now);
    }
    void doRespawn(int id) {
        Player* p = player(id);
        if (!p || p->alive) return;
        p->alive = true;
        p->health = dmg::kMaxHealth;
    }
    void onKill(int victim, int killer, int cause, double now) {
        const char* vn = nameOf(victim);
        const char* w = dmg::causeName(cause);
        if (killer == victim || killer == 0) {
            if (cause == dmg::FALL) addMsg(1, now, "%s fell to their death", vn);
            else if (cause == dmg::CRASH) addMsg(1, now, "%s died in a crash", vn);
            else addMsg(1, now, "%s blew themselves up (%s)", vn, w);
        } else {
            addMsg(1, now, "%s killed %s (%s)", nameOf(killer), vn, w);
        }
        if (victim == myId) {
            if (killer == victim || killer == 0)
                snprintf(deathText, sizeof deathText, cause == dmg::FALL ? "You fell to your death" : cause == dmg::CRASH ? "You died in a crash" : "You killed yourself (%s)", w);
            else
                snprintf(deathText, sizeof deathText, "Killed by %s (%s)", nameOf(killer), w);
            ++deathSeq;
        }
    }

    // ---- per frame -------------------------------------------------------------
    // A long gap between updates means this phone stalled (a level loading, the
    // app in the background). Nobody else is to blame for the silence, so push
    // every timeout forward by the gap instead of dropping the connection.
    void forgiveStall(double gap) {
        joinStart += gap;
        sock.forgiveStall(gap);
        hostCh.lastHeard += gap;
        for (OutMsg& m : hostCh.out) if (m.used) m.first += gap;
        for (int i = 2; i <= kMaxPlayers; ++i) {
            if (!players[i].used) continue;
            players[i].ch.lastHeard += gap;
            for (OutMsg& m : players[i].ch.out) if (m.used) m.first += gap;
        }
    }

    void update(double now) {
        if (lastUpdate > 0 && now - lastUpdate > 2.0) forgiveStall(now - lastUpdate);
        lastUpdate = now;
        sock.pump(now);
        if (sock.isRelay() && sock.state == relay::FAILED && relayFailed(now)) return;
        uint8_t buf[700];
        net::Addr from;
        int n;
        while ((n = sock.recv(from, buf, sizeof buf)) > 0) handle(from, buf, n, now);

        if (discovering && now - lastDiscover >= kDiscoverInterval) {
            lastDiscover = now;
            sendDiscover();
            for (Server& s : servers) if (s.used && now - s.seen > kServerExpiry) s.used = false;
        }

        if (status == CONNECTING) {
            if (now - joinStart > kJoinGiveUp) {
                status = TIMEOUT;
                if (!detail[0])
                    snprintf(detail, sizeof detail, heardFromHost ? "The server answered but did not let us in"
                             : sock.viaBroker ? "No game with that code is running - check the code, and that the host is still in the game"
                             : online() ? "Found the online game, but its host did not answer - is the host still playing?"
                                        : "No answer from the server after %d tries - are both phones on the same Wi-Fi or hotspot?", hellos);
                sock.close();
                return;
            }
            if (lastHello < 0 || now - lastHello >= kHelloInterval) {
                lastHello = now;
                Writer w;
                w.header(P_HELLO); w.u8(kProto); w.u64(uid); w.str(myName, kNameLen);
                ++hellos;
                rawSend(hostAddr, w);
            }
            return;
        }
        if (status == JOINED) {
            flushRel(hostCh, now);
            if (now - hostCh.lastHeard > kTimeout) { status = TIMEOUT; addMsg(1, now, "Lost connection to the server"); sock.close(); return; }
            if (now - lastState >= kStateInterval) { lastState = now; sendState(); }
        }
        if (status == HOSTING) {
            for (int i = 2; i <= kMaxPlayers; ++i) {
                Player& p = players[i];
                if (!p.used) continue;
                flushRel(p.ch, now);
                if (p.kickAt >= 0 && now >= p.kickAt) { p = Player(); continue; }
                if (p.kickAt < 0 && now - p.ch.lastHeard > kTimeout) removePeer(i, L_TIMEOUT, now);
            }
            if (now - lastState >= kStateInterval) { lastState = now; sendSnapshots(now); }
        }
    }

    // The relay link failed or the online game is gone. True when the session ended.
    bool relayFailed(double now) {
        if (status == CONNECTING || (status == HOSTING && !sock.everReady)) {
            status = FAILED;
            snprintf(detail, sizeof detail, "%s", sock.error);
            sock.close();
            return true;
        }
        if (status == JOINED) {
            status = CLOSED;
            snprintf(detail, sizeof detail, "%s", sock.error);
            addMsg(1, now, "%s", sock.error);
            resetPlayers();
            myId = 0;
            sock.close();
            return true;
        }
        // The host's game goes on for whoever is still here, but nobody new can
        // reach it; say so once.
        if (status == HOSTING && !relayNoted) {
            relayNoted = true;
            snprintf(detail, sizeof detail, "%s", sock.error);
            if (sock.everReady) addMsg(1, now, "%s", sock.error);
        }
        return false;
    }

    void sendDiscover() {
        Writer w;
        w.header(P_DISCOVER); w.u8(kProto);
        net::Iface ifs[8];
        int n = net::interfaces(ifs, 8);
        net::Addr a;
        a.port = kPort;
        a.ip = 0xffffffffu;
        rawSend(a, w);
        for (int i = 0; i < n; ++i) { a.ip = ifs[i].broadcast; rawSend(a, w); }
        a.ip = htonl(0x7f000001);  // a server on this phone
        rawSend(a, w);
    }

    void sendState() {
        Writer w;
        w.header(P_STATE);
        for (float v : lpos) w.f32(v);
        w.f32(lyaw); w.f32(lpitch); w.u8(ltool); w.u8(lflags);
        w.u32(clockMs(lastUpdate));
        writeCar(w, lcar, lseat, lcarPos, lcarQ, lcarVel, lcarSteer);
        rawSend(hostAddr, w);
    }

    static uint32_t clockMs(double t) { return (uint32_t)(uint64_t)(t * 1000.0); }

    void sendSnapshots(double now) {
        Writer w;
        w.header(P_SNAPSHOT);
        w.u8(pvp ? 1 : 0);
        w.u8((uint8_t)count());
        for (int i = 1; i <= kMaxPlayers; ++i) {
            const Player& p = players[i];
            if (!p.used) continue;
            w.u8(p.id);
            for (float v : p.pos) w.f32(v);
            w.f32(p.yaw); w.f32(p.pitch); w.u8(p.tool); w.u8(p.flags);
            w.u8((uint8_t)(p.health < 0 ? 0 : (p.health > 255 ? 255 : p.health + 0.5f)));
            w.u8(p.alive ? 1 : 0);
            w.u32(p.id == myId ? clockMs(now) : p.lastMs);
            if (p.id == myId) writeCar(w, lcar, lseat, lcarPos, lcarQ, lcarVel, lcarSteer);
            else writeCar(w, p.car, p.seat, p.carPos, p.carQ, p.carVel, p.carSteer);
        }
        for (int i = 2; i <= kMaxPlayers; ++i)
            if (players[i].used && players[i].kickAt < 0) rawSend(players[i].ch.addr, w);
    }

    void removePeer(int id, int reason, double now) {
        Player& p = players[id];
        if (!p.used) return;
        static const char* const why[] = {"left", "was kicked", "was banned", "timed out"};
        addMsg(1, now, "%s %s", p.name, why[reason & 3]);
        Writer l;
        l.u8(R_LEAVE); l.u8((uint8_t)id); l.u8((uint8_t)reason);
        p = Player();
        relAll(l, now);
    }

    // A state of player p sent at sender time `ms`, received `now`. Repeats (the
    // host relays the last state until a new one comes) and stale ones are dropped.
    void sample(Player& p, uint32_t ms, const float pos[3], float yaw, float pitch, double now) {
        if (p.nHist > 0) {
            if (ms == p.lastMs) return;
            if ((uint32_t)(ms - p.lastMs) > 0x80000000u) return;  // older than the newest
            if (ms < p.lastMs) p.msBase += 4294967.296;            // the 32-bit clock wrapped
        }
        double t = p.msBase + ms / 1000.0;
        p.lastMs = ms;
        memcpy(p.pos, pos, sizeof p.pos);
        p.yaw = yaw; p.pitch = pitch;
        double off = now - t;
        if (!p.haveOff || p.nHist == 0) {
            p.clockOff = off; p.lateMean = 0.03; p.lateDev = 0.01; p.haveOff = true;
        } else {
            if (off < p.clockOff) p.clockOff = off;
            else p.clockOff += (off - p.clockOff) * 0.001;  // follow slow clock drift
            double late = off - p.clockOff;
            if (late < 2.0) {  // not a stall of this phone
                p.lateMean += (late - p.lateMean) * 0.02;
                double dev = late > p.lateMean ? late - p.lateMean : p.lateMean - late;
                p.lateDev += (dev - p.lateDev) * 0.02;
            }
        }
        if (p.nHist == kHistory) { memmove(p.hist, p.hist + 1, sizeof p.hist[0] * (kHistory - 1)); --p.nHist; }
        Player::Sample& s = p.hist[p.nHist++];
        s.t = t;
        memcpy(s.pos, pos, sizeof s.pos);
        s.yaw = yaw; s.pitch = pitch;
    }

    bool banned(uint64_t u, uint32_t ip) const {
        for (int i = 0; i < nBans; ++i) if ((u && banUid[i] == u) || (banIp[i] && banIp[i] == ip)) return true;
        return false;
    }

    int peerOf(const net::Addr& a) {
        for (int i = 2; i <= kMaxPlayers; ++i) if (players[i].used && players[i].ch.addr == a) return i;
        return 0;
    }

    void handle(const net::Addr& from, const uint8_t* data, int n, double now) {
        Reader r(data, n);
        if (r.u32() != kMagic) return;
        uint8_t type = r.u8();
        if (!r.ok) return;
        if (isHost) handleHost(from, type, r, now);
        else handleClient(from, type, r, now);
    }

    void handleHost(const net::Addr& from, uint8_t type, Reader& r, double now) {
        if (type == P_DISCOVER) {
            if (r.u8() != kProto) return;
            Writer w;
            w.header(P_INFO); w.str(myName, kNameLen); w.str(map, kMapLen);
            w.u8((uint8_t)count()); w.u8(kMaxPlayers); w.u8(pvp ? 1 : 0);
            rawSend(from, w);
            return;
        }
        if (type == P_HELLO) {
            uint8_t proto = r.u8();
            uint64_t u = r.u64();
            char name[kNameLen + 1];
            r.str(name, kNameLen);
            if (!r.ok) return;
            Writer rej;
            rej.header(P_REJECT);
            if (proto != kProto) { rej.u8(REJ_VERSION); rawSend(from, rej); return; }
            if (banned(u, from.ip)) { rej.u8(REJ_BANNED); rawSend(from, rej); return; }
            int id = peerOf(from);
            if (!id) {
                for (int i = 2; i <= kMaxPlayers && !id; ++i) if (!players[i].used) id = i;
                if (!id) { rej.u8(REJ_FULL); rawSend(from, rej); return; }
                Player& p = players[id];
                p = Player();
                p.used = true;
                p.id = (uint8_t)id;
                cleanText(name, p.name, kNameLen, "Player");
                uniqueName(p);
                p.uid = u;
                p.ch.reset(from, now);
                // Tell the newcomer who is here (itself included), and everyone else about it.
                for (int i = 1; i <= kMaxPlayers; ++i) {
                    if (!players[i].used) continue;
                    Writer j;
                    j.u8(R_JOIN); j.u8((uint8_t)i); j.u8(players[i].isHost ? 1 : 0); j.str(players[i].name, kNameLen);
                    queueRel(p.ch, j, now);
                }
                Writer j;
                j.u8(R_JOIN); j.u8((uint8_t)id); j.u8(0); j.str(p.name, kNameLen);
                relAll(j, now, id);
                addMsg(1, now, "%s joined", p.name);
            }
            Player& p = players[id];
            p.ch.lastHeard = now;
            Writer w;
            w.header(P_WELCOME); w.u8((uint8_t)id); w.str(map, kMapLen); w.u8(pvp ? 1 : 0); w.str(p.name, kNameLen);
            rawSend(from, w);
            return;
        }
        int id = peerOf(from);
        if (!id) return;
        Player& p = players[id];
        p.ch.lastHeard = now;
        if (p.kickAt >= 0) {
            if (type == P_ACK) ackOut(p.ch, r.u32());
            return;
        }
        switch (type) {
        case P_STATE: {
            float pos[3];
            for (float& v : pos) v = r.f32();
            float yaw = r.f32(), pitch = r.f32();
            uint8_t tool = r.u8(), flags = r.u8();
            uint32_t ms = r.u32();
            readCar(r, p, now);
            if (!r.ok) return;
            sample(p, ms, pos, yaw, pitch, now);
            p.tool = tool; p.flags = flags;
            break;
        }
        case P_ACK: ackOut(p.ch, r.u32()); break;
        case P_BYE: removePeer(id, L_LEFT, now); break;
        case P_REL: {
            uint32_t rid = r.u32();
            if (!r.ok) return;
            sendAck(from, rid);
            if (!p.ch.accept(rid)) return;
            hostRel(id, r, now);
            break;
        }
        default: break;
        }
    }

    void uniqueName(Player& p) {
        for (int tries = 2; tries < 10; ++tries) {
            bool clash = false;
            for (int i = 1; i <= kMaxPlayers; ++i)
                if (players[i].used && &players[i] != &p && !strcmp(players[i].name, p.name)) clash = true;
            if (!clash) return;
            char base[kNameLen + 1];
            strncpy(base, p.name, kNameLen - 2);
            base[kNameLen - 2] = 0;
            char* hash = strrchr(base, '#');
            if (hash) *hash = 0;
            char full[kNameLen + 8];
            snprintf(full, sizeof full, "%s#%d", base, tries);
            strncpy(p.name, full, kNameLen);
            p.name[kNameLen] = 0;
        }
    }

    void hostRel(int id, Reader& r, double now) {
        uint8_t kind = r.u8();
        switch (kind) {
        case R_CHAT: {
            r.u8();  // sender id as the client sees it; the host knows better
            char text[kChatLen + 1], clean[kChatLen + 1];
            r.str(text, kChatLen);
            if (!r.ok) return;
            cleanText(text, clean, kChatLen, nullptr);
            if (!clean[0]) return;
            addMsg(0, now, "%s: %s", players[id].name, clean);
            Writer b;
            b.u8(R_CHAT); b.u8((uint8_t)id); b.str(clean, kChatLen);
            relAll(b, now, id);
            break;
        }
        case R_FIRE: {
            r.u8();
            Event e;
            e.type = EV_FIRE;
            e.id = (uint8_t)id;
            e.tool = r.u8();
            for (float& v : e.eye) v = r.f32();
            for (float& v : e.fwd) v = r.f32();
            e.seed = r.u32();
            if (!r.ok || e.tool < 1 || e.tool > 6) return;
            pushEvent(e);
            Writer b;
            b.u8(R_FIRE); b.u8((uint8_t)id); b.u8(e.tool);
            for (float v : e.eye) b.f32(v);
            for (float v : e.fwd) b.f32(v);
            b.u32(e.seed);
            relAll(b, now, id);
            break;
        }
        case R_HIT: {
            uint8_t target = r.u8();
            float amount = r.f32();
            uint8_t cause = r.u8();
            if (!r.ok || amount <= 0 || amount > 200 || target == id) return;
            if (Player* shooter = player(id)) if (!shooter->alive) return;
            applyDamage(target, amount, id, cause, now);
            break;
        }
        case R_SELFDMG: {
            float amount = r.f32();
            uint8_t cause = r.u8();
            if (!r.ok || amount <= 0) return;
            applyDamage(id, amount, id, cause, now);
            break;
        }
        case R_RESPAWN: doRespawn(id); break;
        case R_CARVE: {
            r.u8();
            Event e;
            if (!carveEvent(r, (uint8_t)id, e)) return;
            pushEvent(e);
            Writer b;
            b.u8(R_CARVE); b.u8((uint8_t)id);
            for (float v : e.eye) b.f32(v);
            b.f32(e.fwd[0]);
            relAll(b, now, id);
            break;
        }
        case R_CAREV: {
            r.u8();
            Event e;
            if (!carEventRead(r, (uint8_t)id, e)) return;
            pushEvent(e);
            Writer b;
            b.u8(R_CAREV); b.u8((uint8_t)id); b.u8(e.type); b.u8(e.tool);
            float a[4];
            carEventArgs(e, a);
            for (int i = 0; i < 4; ++i) b.f32(a[i]);
            relAll(b, now, id);
            break;
        }
        default: break;
        }
    }

    void sendAck(const net::Addr& to, uint32_t id) {
        Writer w;
        w.header(P_ACK); w.u32(id);
        rawSend(to, w);
    }
    void ackOut(Channel& ch, uint32_t id) {
        for (OutMsg& m : ch.out) if (m.used && m.id == id) m.used = false;
    }

    void handleClient(const net::Addr& from, uint8_t type, Reader& r, double now) {
        if (type == P_INFO) {
            if (!discovering) return;
            Server s = {};
            s.used = true;
            s.addr = from;
            r.str(s.name, kNameLen);
            r.str(s.map, kMapLen);
            s.players = r.u8(); s.max = r.u8(); s.pvp = r.u8() != 0;
            s.seen = now;
            makeCode(from.ip, s.code);
            if (!r.ok) return;
            int slot = -1;
            for (int i = 0; i < kServers; ++i) if (servers[i].used && servers[i].addr.ip == from.ip) slot = i;
            for (int i = 0; i < kServers && slot < 0; ++i) if (!servers[i].used) slot = i;
            if (slot >= 0) servers[slot] = s;
            return;
        }
        if (!(from == hostAddr)) return;
        hostCh.lastHeard = now;
        heardFromHost = true;
        switch (type) {
        case P_WELCOME: {
            if (status != CONNECTING) return;
            uint8_t id = r.u8();
            char m[kMapLen + 1], name[kNameLen + 1];
            r.str(m, kMapLen);
            uint8_t pv = r.u8();
            r.str(name, kNameLen);
            if (!r.ok || id < 2 || id > kMaxPlayers || !validMap(m)) return;
            myId = id;
            strncpy(map, m, kMapLen);
            map[kMapLen] = 0;
            pvp = pv != 0;
            strncpy(myName, name, kNameLen);
            Player& me = players[id];
            me.used = true; me.id = id;
            strncpy(me.name, myName, kNameLen);
            status = JOINED;
            joinedAt = now;
            hostCh.lastHeard = now;
            addMsg(1, now, "Joined the server");
            break;
        }
        case P_REJECT: {
            if (status != CONNECTING) return;
            uint8_t why = r.u8();
            status = why == REJ_BANNED ? BANNED : why == REJ_FULL ? REJ_FULL_S : REJ_VERSION_S;
            sock.close();
            break;
        }
        case P_BYE:
            if (status == JOINED || status == CONNECTING) { status = CLOSED; addMsg(1, now, "The server was closed"); resetPlayers(); myId = 0; sock.close(); }
            break;
        case P_ACK: ackOut(hostCh, r.u32()); break;
        case P_SNAPSHOT: {
            if (status != JOINED) return;
            pvp = r.u8() != 0;
            int k = r.u8();
            for (int i = 0; i < k && r.ok; ++i) {
                uint8_t id = r.u8();
                float pos[3];
                for (float& v : pos) v = r.f32();
                float yaw = r.f32(), pitch = r.f32();
                uint8_t tool = r.u8(), flags = r.u8(), health = r.u8(), alive = r.u8();
                uint32_t ms = r.u32();
                Player scratch;
                Player& carInto = (id >= 1 && id <= kMaxPlayers && id != myId && players[id].used) ? players[id] : scratch;
                readCar(r, carInto, now);
                if (!r.ok || id < 1 || id > kMaxPlayers) break;
                Player& p = players[id];
                if (!p.used) continue;  // name arrives with R_JOIN
                if (id != myId) { sample(p, ms, pos, yaw, pitch, now); p.tool = tool; p.flags = flags; }
                p.health = health;
                p.alive = alive != 0;
            }
            break;
        }
        case P_REL: {
            uint32_t rid = r.u32();
            if (!r.ok) return;
            sendAck(from, rid);
            if (!hostCh.accept(rid)) return;
            clientRel(r, now);
            break;
        }
        default: break;
        }
    }

    void clientRel(Reader& r, double now) {
        uint8_t kind = r.u8();
        switch (kind) {
        case R_JOIN: {
            uint8_t id = r.u8(), host = r.u8();
            char name[kNameLen + 1];
            r.str(name, kNameLen);
            if (!r.ok || id < 1 || id > kMaxPlayers) return;
            Player& p = players[id];
            bool fresh = !p.used;
            if (fresh) p = Player();
            p.used = true; p.id = id; p.isHost = host != 0;
            strncpy(p.name, name, kNameLen);
            if (fresh && id != myId && status == JOINED) {
                // Players already here when we joined arrive in a burst; only announce later joins.
                if (now - joinedAt > 0.5) addMsg(1, now, "%s joined", p.name);
            }
            break;
        }
        case R_LEAVE: {
            uint8_t id = r.u8(), why = r.u8();
            if (!r.ok || !player(id) || id == myId) return;
            static const char* const text[] = {"left", "was kicked", "was banned", "timed out"};
            addMsg(1, now, "%s %s", players[id].name, text[why & 3]);
            players[id] = Player();
            break;
        }
        case R_CHAT: {
            uint8_t id = r.u8();
            char text[kChatLen + 1];
            r.str(text, kChatLen);
            if (!r.ok) return;
            addMsg(0, now, "%s: %s", nameOf(id), text);
            break;
        }
        case R_FIRE: {
            Event e;
            e.type = EV_FIRE;
            e.id = r.u8();
            e.tool = r.u8();
            for (float& v : e.eye) v = r.f32();
            for (float& v : e.fwd) v = r.f32();
            e.seed = r.u32();
            if (!r.ok || e.id == myId || e.tool < 1 || e.tool > 6) return;
            pushEvent(e);
            break;
        }
        case R_CARVE: {
            uint8_t id = r.u8();
            Event e;
            if (carveEvent(r, id, e) && id != myId) pushEvent(e);
            break;
        }
        case R_CAREV: {
            uint8_t id = r.u8();
            Event e;
            if (carEventRead(r, id, e) && id != myId) pushEvent(e);
            break;
        }
        case R_KILL: {
            uint8_t victim = r.u8(), killer = r.u8(), cause = r.u8();
            if (!r.ok) return;
            if (Player* v = player(victim)) { v->alive = false; v->health = 0; }
            onKill(victim, killer, cause, now);
            break;
        }
        case R_KICK: {
            uint8_t ban = r.u8();
            status = ban ? BANNED : KICKED;
            addMsg(1, now, ban ? "You were banned from the server" : "You were kicked from the server");
            resetPlayers();
            myId = 0;
            sock.close();
            break;
        }
        default: break;
        }
    }
};

}  // namespace mp
