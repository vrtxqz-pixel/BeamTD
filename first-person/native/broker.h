// Online play with no server of our own: phones meet on a free public MQTT
// broker (HiveMQ, Eclipse Mosquitto, mqtt.cool). The host and its players never
// connect to each other, so no player sees another's IP address; the broker
// sees each phone's address as any website would.
//
// Topics and contents are derived from a 10-character code (XXXXX-XXXXX) that
// only the host and its players know: 2 bits pick the broker, 43 random bits
// are the room secret, 5 bits catch typos. Every packet is encrypted with
// ChaCha20 under a key derived from the secret, so others on the public broker
// see only random bytes. It hides the game from bystanders; it is not
// authenticated encryption, and a 43-bit secret would not stop a determined
// offline attack.
//
//   host   subscribes trdn/v1/<room>/h,         publishes to trdn/v1/<room>/p/<peer>
//   player subscribes trdn/v1/<room>/p/<peer>,  publishes to trdn/v1/<room>/h
// payload: u8 version 1, u32 sender peer (host 0, players a random 24-bit id),
//          u64 counter (the ChaCha20 nonce with the sender), ciphertext.
//
// MQTT 3.1.1, QoS 0, plain TCP 1883 (the contents are encrypted above), no
// libraries. Non-blocking; a dropped connection is retried for kReconnect s.
#pragma once
#include <netdb.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <stdlib.h>

#include "net.h"

namespace broker {

struct Host { const char* name; uint16_t port; };
// Index = the 2 broker bits of a code; keep the order (old codes point into it).
// Each delivered 100 % at 80 messages/s in tests (2026-11-15). broker.emqx.io is
// left out: it passes at most 10 messages/s per connection, and the game sends 20+.
inline Host gHosts[4] = {{"broker.hivemq.com", 1883}, {"test.mosquitto.org", 1883}, {"broker.mqtt.cool", 1883}, {nullptr, 0}};
const int kCodeLen = 10, kMaxPayload = 700;
const double kConnectGiveUp = 6.0, kJoinRetry = 15.0, kReconnect = 30.0, kPing = 20.0;
const uint16_t kKeepAlive = 60;

enum State { IDLE, RESOLVING, CONNECTING, HANDSHAKE, READY, FAILED };

// ---- ChaCha20 (RFC 8439), little-endian hosts -----------------------------------
inline uint32_t rotl(uint32_t v, int c) { return (v << c) | (v >> (32 - c)); }
inline void chachaBlock(const uint32_t key[8], uint32_t counter, const uint32_t nonce[3], uint8_t out[64]) {
    uint32_t s[16] = {0x61707865, 0x3320646e, 0x79622d32, 0x6b206574, key[0], key[1], key[2], key[3],
                      key[4], key[5], key[6], key[7], counter, nonce[0], nonce[1], nonce[2]};
    uint32_t x[16];
    memcpy(x, s, sizeof x);
#define TRDN_QR(a, b, c, d) x[a] += x[b]; x[d] = rotl(x[d] ^ x[a], 16); x[c] += x[d]; x[b] = rotl(x[b] ^ x[c], 12); \
                            x[a] += x[b]; x[d] = rotl(x[d] ^ x[a], 8);  x[c] += x[d]; x[b] = rotl(x[b] ^ x[c], 7);
    for (int i = 0; i < 10; ++i) {
        TRDN_QR(0, 4, 8, 12) TRDN_QR(1, 5, 9, 13) TRDN_QR(2, 6, 10, 14) TRDN_QR(3, 7, 11, 15)
        TRDN_QR(0, 5, 10, 15) TRDN_QR(1, 6, 11, 12) TRDN_QR(2, 7, 8, 13) TRDN_QR(3, 4, 9, 14)
    }
#undef TRDN_QR
    for (int i = 0; i < 16; ++i) { uint32_t v = x[i] + s[i]; memcpy(out + 4 * i, &v, 4); }
}
inline void chachaXor(const uint32_t key[8], const uint32_t nonce[3], uint8_t* data, int n) {
    uint8_t ks[64];
    for (uint32_t blk = 1; n > 0; ++blk) {
        chachaBlock(key, blk, nonce, ks);
        int k = n < 64 ? n : 64;
        for (int i = 0; i < k; ++i) data[i] ^= ks[i];
        data += k;
        n -= k;
    }
}

// ---- codes ----------------------------------------------------------------------
const char* const kAlphabet = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
inline uint8_t codeCheck(uint64_t v) {  // 5 bits over broker + secret
    uint32_t h = 0x811C9DC5u;
    for (int i = 0; i < 6; ++i) { h ^= (uint8_t)(v >> (8 * i)); h *= 16777619u; }
    return (uint8_t)((h ^ (h >> 5) ^ (h >> 10) ^ (h >> 15)) & 31);
}
// out needs 12 bytes: "XXXXX-XXXXX".
inline void makeCode(int brokerIdx, uint64_t secret, char* out) {
    uint64_t v = ((uint64_t)(brokerIdx & 3) << 43) | (secret & ((1ull << 43) - 1));
    uint64_t bits = (v << 5) | codeCheck(v);
    int o = 0;
    for (int i = 9; i >= 0; --i) {
        out[o++] = kAlphabet[(bits >> (5 * i)) & 31];
        if (i == 5) out[o++] = '-';
    }
    out[o] = 0;
}
// Forgives case, dashes, spaces and O/I/L/U lookalikes. False if not a valid code.
inline bool parseCode(const char* in, int* brokerIdx, uint64_t* secret) {
    uint64_t bits = 0;
    int n = 0;
    for (const char* p = in ? in : ""; *p; ++p) {
        char c = *p;
        if (c == '-' || c == ' ') continue;
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        if (c == 'O') c = '0';
        if (c == 'I' || c == 'L') c = '1';
        if (c == 'U') c = 'V';
        const char* at = strchr(kAlphabet, c);
        if (!at || !c || ++n > kCodeLen) return false;
        bits = (bits << 5) | (uint64_t)(at - kAlphabet);
    }
    if (n != kCodeLen) return false;
    uint64_t v = bits >> 5;
    if (codeCheck(v) != (bits & 31)) return false;
    *brokerIdx = (int)(v >> 43);
    *secret = v & ((1ull << 43) - 1);
    return gHosts[*brokerIdx].name != nullptr;
}

inline bool randomBytes(void* out, int n) {
    int fd = ::open("/dev/urandom", O_RDONLY);
    if (fd < 0) return false;
    bool ok = ::read(fd, out, (size_t)n) == n;
    ::close(fd);
    return ok;
}

// getaddrinfo can block for seconds; run it on a detached thread. Whoever lets
// go of the record last frees it.
struct Lookup { char host[96]; int state; uint32_t ip; int refs; };  // state 0 pending, 1 found, 2 failed
inline void release(Lookup* l) { if (l && __atomic_sub_fetch(&l->refs, 1, __ATOMIC_ACQ_REL) == 0) free(l); }
inline void* lookupMain(void* arg);

// ---- the link -------------------------------------------------------------------
struct Link {
    int state = IDLE;
    bool hosting = false, everReady = false;
    int brokerIdx = 0, firstBroker = 0;
    uint64_t secret = 0;
    uint32_t myPeer = 0;
    uint32_t key[8] = {};
    char room[17] = "";  // topic id, hex
    char code[12] = "";
    char error[120] = "";
    int fd = -1;
    uint32_t ip = 0;
    Lookup* lookup = nullptr;
    double stepStart = 0, lostAt = -1, lastSent = 0, openedAt = 0;
    uint64_t counter = 0;
    uint16_t nextPacketId = 1;
    uint8_t out[65536];
    int outLen = 0;
    uint8_t in[4096];
    int inLen = 0;

    bool ready() const { return state == READY; }

    void fail(const char* why) { snprintf(error, sizeof error, "%s", why); state = FAILED; disconnect(); }

    // Host (code == nullptr) or join. False with `error` set when the code or the
    // phone's network makes it impossible right away.
    bool open(const char* joinCode, double now) {
        close();
        error[0] = 0;
        hosting = joinCode == nullptr;
        uint64_t rnd[2] = {0, 0};
        if (!randomBytes(rnd, sizeof rnd)) { fail("Could not get random numbers for the room code"); return false; }
        if (hosting) {
            secret = rnd[0] & ((1ull << 43) - 1);
            brokerIdx = firstBroker = 0;
            myPeer = 0;
        } else {
            if (!parseCode(joinCode, &brokerIdx, &secret)) { fail("That online code is not valid - check it for typos"); return false; }
            myPeer = (uint32_t)(rnd[0] >> 40) & 0xFFFFFF;
            if (!myPeer) myPeer = 1;
        }
        counter = rnd[1];
        openedAt = now;
        derive();
        makeCode(brokerIdx, secret, code);
        resolve(now);
        return true;
    }

    void derive() {
        uint32_t k[8] = {};
        memcpy(k, &secret, sizeof secret);
        memcpy(k + 2, "TRDN-public-v1\0\0", 16);
        uint32_t nonce[3] = {0, 0, 0};
        uint8_t blk[64];
        chachaBlock(k, 0, nonce, blk);
        for (int i = 0; i < 8; ++i) snprintf(room + 2 * i, 3, "%02x", blk[i]);
        memcpy(key, blk + 32, 32);
    }

    void resolve(double now) {
        release(lookup);
        lookup = nullptr;
        disconnect();
        stepStart = now;
        const Host& h = gHosts[brokerIdx];
        uint32_t lit = net::parseIp(h.name);
        if (lit) { ip = lit; startConnect(now); return; }
        Lookup* l = (Lookup*)calloc(1, sizeof(Lookup));
        if (!l) { fail("Out of memory"); return; }
        strncpy(l->host, h.name, sizeof l->host - 1);
        l->refs = 2;
        pthread_t t;
        if (pthread_create(&t, nullptr, lookupMain, l) != 0) { free(l); fail("Could not start the network lookup"); return; }
        pthread_detach(t);
        lookup = l;
        state = RESOLVING;
    }

    void startConnect(double now) {
        disconnect();
        stepStart = now;
        fd = ::socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) { fail("Could not start the network"); return; }
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        sockaddr_in sa;
        memset(&sa, 0, sizeof sa);
        sa.sin_family = AF_INET;
        sa.sin_port = htons(gHosts[brokerIdx].port);
        sa.sin_addr.s_addr = ip;
        if (::connect(fd, (sockaddr*)&sa, sizeof sa) != 0 && errno != EINPROGRESS) {
            // No network right now: let pump's timeout move on (calling tryNext
            // here could recurse while reconnecting).
            disconnect();
            state = CONNECTING;
            return;
        }
        outLen = inLen = 0;
        // CONNECT, clean session, client id "trdn" + 16 hex.
        char cid[24];
        uint32_t r[2];
        randomBytes(r, sizeof r);
        snprintf(cid, sizeof cid, "trdn%08x%08x", r[0], r[1]);
        uint8_t body[64];
        int n = 0;
        n += str16(body + n, "MQTT", 4);
        body[n++] = 4;     // protocol level 3.1.1
        body[n++] = 0x02;  // clean session
        body[n++] = (uint8_t)(kKeepAlive >> 8); body[n++] = (uint8_t)kKeepAlive;
        n += str16(body + n, cid, (int)strlen(cid));
        queue(0x10, body, n, nullptr, 0);
        char topic[64];
        topicFor(hosting ? -1 : (int64_t)myPeer, topic);
        uint8_t sub[80];
        int m = 0;
        sub[m++] = (uint8_t)(nextPacketId >> 8); sub[m++] = (uint8_t)nextPacketId;
        ++nextPacketId;
        m += str16(sub + m, topic, (int)strlen(topic));
        sub[m++] = 0;  // QoS 0
        queue(0x82, sub, m, nullptr, 0);
        state = CONNECTING;
    }

    // The host falls back to the next broker while it has no code to show yet;
    // a player must use the code's broker, and a reconnect keeps its broker.
    void tryNext(double now) {
        disconnect();
        if (hosting && !everReady) {
            int next = (brokerIdx + 1) % 4;
            while (!gHosts[next].name) next = (next + 1) % 4;
            if (next != firstBroker) {
                brokerIdx = next;
                makeCode(brokerIdx, secret, code);
                resolve(now);
                return;
            }
            fail("Could not reach any free online server - is the internet on?");
            return;
        }
        if (everReady && lostAt >= 0 && now - lostAt < kReconnect) { startConnect(now); return; }
        // A player has only the code's broker; busy public brokers sometimes turn
        // a connection away, so keep trying it for a while.
        if (!hosting && !everReady && now - openedAt < kJoinRetry) {
            if (ip) startConnect(now);
            else resolve(now);
            return;
        }
        if (everReady) { fail(hosting ? "Lost the connection to the online server" : "Lost the connection to the online game"); return; }
        char why[120];
        snprintf(why, sizeof why, "Could not reach the online server %.40s - is the internet on?", gHosts[brokerIdx].name);
        fail(why);
    }

    void topicFor(int64_t peer, char* out) {
        if (peer < 0) snprintf(out, 64, "trdn/v1/%s/h", room);
        else snprintf(out, 64, "trdn/v1/%s/p/%06x", room, (unsigned)peer);
    }

    static int str16(uint8_t* b, const char* s, int n) {
        b[0] = (uint8_t)(n >> 8); b[1] = (uint8_t)n;
        memcpy(b + 2, s, (size_t)n);
        return n + 2;
    }

    // MQTT packet into the send buffer; dropped (as UDP would) when it is full.
    bool queue(uint8_t type, const uint8_t* a, int an, const uint8_t* b, int bn) {
        int len = an + bn;
        uint8_t hdr[5];
        int h = 0;
        hdr[h++] = type;
        int v = len;
        do { uint8_t d = v % 128; v /= 128; hdr[h++] = d | (v ? 0x80 : 0); } while (v);
        if (outLen + h + len > (int)sizeof out) return false;
        memcpy(out + outLen, hdr, (size_t)h); outLen += h;
        if (an) { memcpy(out + outLen, a, (size_t)an); outLen += an; }
        if (bn) { memcpy(out + outLen, b, (size_t)bn); outLen += bn; }
        return true;
    }

    void flush(double now) {
        while (outLen > 0 && fd >= 0) {
            ssize_t k = ::send(fd, out, (size_t)outLen, MSG_NOSIGNAL);
            if (k <= 0) {
                if (k < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
                lost(now);
                return;
            }
            memmove(out, out + k, (size_t)(outLen - k));
            outLen -= (int)k;
            lastSent = now;
        }
    }

    void lost(double now) {
        if (state == READY) { lostAt = now; state = CONNECTING; }
        tryNext(now);
    }

    void pump(double now) {
        if (state == IDLE || state == FAILED) return;
        if (state == RESOLVING) {
            int st = __atomic_load_n(&lookup->state, __ATOMIC_ACQUIRE);
            if (st == 1) { ip = lookup->ip; release(lookup); lookup = nullptr; startConnect(now); }
            else if (st == 2) { release(lookup); lookup = nullptr; tryNext(now); return; }
            else if (now - stepStart > kConnectGiveUp) { tryNext(now); return; }
        }
        if (state == CONNECTING) {
            pollfd p = {fd, POLLOUT, 0};
            if (poll(&p, 1, 0) > 0) {
                int err = 0;
                socklen_t el = sizeof err;
                getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el);
                if (err) { tryNext(now); return; }
                state = HANDSHAKE;
            } else if (now - stepStart > kConnectGiveUp) { tryNext(now); return; }
        }
        if (state == HANDSHAKE && now - stepStart > kConnectGiveUp) { tryNext(now); return; }
        if (state == HANDSHAKE || state == READY) {
            flush(now);
            if (state == READY && now - lastSent > kPing) { uint8_t z = 0; queue(0xC0, &z, 0, nullptr, 0); flush(now); }
        }
    }

    // Long app stall (level load, background): don't count it against the broker.
    void forgiveStall(double gap) { stepStart += gap; openedAt += gap; if (lostAt >= 0) lostAt += gap; }

    bool send(uint32_t toPeer, const void* data, int n) {
        if (state != READY || n > kMaxPayload) return true;
        uint8_t pkt[13 + kMaxPayload];
        pkt[0] = 1;
        memcpy(pkt + 1, &myPeer, 4);
        uint64_t ctr = ++counter;
        memcpy(pkt + 5, &ctr, 8);
        memcpy(pkt + 13, data, (size_t)n);
        uint32_t nonce[3] = {myPeer, (uint32_t)ctr, (uint32_t)(ctr >> 32)};
        chachaXor(key, nonce, pkt + 13, n);
        char topic[64];
        topicFor(hosting ? (int64_t)toPeer : -1, topic);
        uint8_t th[72];
        int tn = str16(th, topic, (int)strlen(topic));
        uint8_t joined[72 + 13 + kMaxPayload];
        memcpy(joined, th, (size_t)tn);
        memcpy(joined + tn, pkt, (size_t)(13 + n));
        queue(0x30, joined, tn + 13 + n, nullptr, 0);
        flush(lastSent);
        return true;
    }

    // A decrypted game packet and its sender, 0 when none is waiting.
    int recv(uint32_t* fromPeer, void* buf, int cap) {
        if (fd < 0 || (state != HANDSHAKE && state != READY)) return 0;
        for (;;) {
            int got = parse(fromPeer, buf, cap);
            if (got != 0) return got > 0 ? got : 0;
            if (inLen >= (int)sizeof in) { lost(stepStart); return 0; }
            ssize_t k = ::recv(fd, in + inLen, sizeof in - (size_t)inLen, 0);
            if (k == 0 || (k < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) { lost(lastSent > stepStart ? lastSent : stepStart); return 0; }
            if (k < 0) return 0;
            inLen += (int)k;
        }
    }

    // One complete MQTT packet off the buffer: >0 a game packet, -1 something
    // else consumed (keep reading), 0 need more bytes.
    int parse(uint32_t* fromPeer, void* buf, int cap) {
        for (;;) {
            if (inLen < 2) return 0;
            int len = 0, mult = 1, h = 1;
            for (;;) {
                if (h >= inLen) return 0;
                uint8_t d = in[h++];
                len += (d & 127) * mult;
                mult *= 128;
                if (!(d & 128)) break;
                if (h > 4) { lost(stepStart); return -1; }
            }
            if (h + len > inLen) {
                if (h + len > (int)sizeof in) { lost(stepStart); return -1; }
                return 0;
            }
            uint8_t type = in[0];
            const uint8_t* b = in + h;
            int result = -1;
            if (type == 0x20) {                               // CONNACK
                if (len < 2 || b[1] != 0) { fail("The online server refused the connection"); return -1; }
            } else if (type == 0x90) {                        // SUBACK
                if (len < 3 || b[2] == 0x80) { fail("The online server refused to carry the game"); return -1; }
                state = READY;
                everReady = true;
                lostAt = -1;
            } else if ((type & 0xF0) == 0x30 && len >= 2) {   // PUBLISH
                int tl = (b[0] << 8) | b[1];
                int at = 2 + tl + (((type >> 1) & 3) ? 2 : 0);
                int pl = len - at;
                if (at <= len && pl >= 13 && pl - 13 <= cap && b[at] == 1) {
                    uint32_t from;
                    uint64_t ctr;
                    memcpy(&from, b + at + 1, 4);
                    memcpy(&ctr, b + at + 5, 8);
                    if (from != myPeer && (hosting || from == 0)) {
                        memcpy(buf, b + at + 13, (size_t)(pl - 13));
                        uint32_t nonce[3] = {from, (uint32_t)ctr, (uint32_t)(ctr >> 32)};
                        chachaXor(key, nonce, (uint8_t*)buf, pl - 13);
                        *fromPeer = from & 0xFFFFFF;
                        result = pl - 13;
                    }
                }
            }
            memmove(in, in + h + len, (size_t)(inLen - h - len));
            inLen -= h + len;
            if (result > 0) return result;
            if (state == FAILED) return -1;
        }
    }

    void disconnect() {
        if (fd >= 0) ::close(fd);
        fd = -1;
        outLen = inLen = 0;
    }

    void close() {
        if (fd >= 0 && state == READY) {
            uint8_t z = 0;
            queue(0xE0, &z, 0, nullptr, 0);
            flush(lastSent);
            // Closing with unread input sends a reset, and the broker may then
            // drop our last packets (the host's goodbye): end gracefully.
            ::shutdown(fd, SHUT_WR);
            uint8_t sink[2048];
            for (int i = 0; i < 64 && ::recv(fd, sink, sizeof sink, 0) > 0; ++i) {}
        }
        release(lookup);
        lookup = nullptr;
        disconnect();
        state = IDLE;
        everReady = false;
        lostAt = -1;
        code[0] = 0;
    }
};

inline void* lookupMain(void* arg) {
    Lookup* l = (Lookup*)arg;
    addrinfo hints;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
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

}  // namespace broker
