// Public online play (native/broker.h): mp::Session through an MQTT broker.
// Default: a local mosquitto on a free port (installed by the build's test
// deps). With --live, the real public brokers from broker::gHosts.
// Build: c++ -std=c++17 tools/test_broker.cpp -lpthread; run from first-person/.
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../native/mp.h"

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: %s: ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); ++failures; } } while (0)

static double gNow = 9000.0;
static int gStepUs = 1500;  // real time per 10 ms step; --live runs in real time

static void run(mp::Session** s, int n, double secs, bool realTime = true) {
    for (double t = 0; t < secs; t += 0.01) {
        gNow += 0.01;
        for (int i = 0; i < n; ++i) s[i]->update(gNow);
        if (realTime) usleep(gStepUs);
    }
}
// Until `done` or `secs` of simulated time.
template <class F> static void runUntil(mp::Session** s, int n, double secs, F done) {
    for (double t = 0; t < secs && !done(); t += 0.01) {
        gNow += 0.01;
        for (int i = 0; i < n; ++i) s[i]->update(gNow);
        usleep(gStepUs);
    }
}

static bool hasMsg(mp::Session& s, const char* text) {
    for (int i = 0; i < s.msgCount; ++i)
        if (strstr(s.msgs[(s.msgHead - s.msgCount + i + mp::kMsgs) % mp::kMsgs].text, text)) return true;
    return false;
}

static int freePort() {
    net::Socket s;
    s.open(0);
    sockaddr_in sa;
    socklen_t sl = sizeof sa;
    getsockname(s.fd, (sockaddr*)&sa, &sl);
    int p = ntohs(sa.sin_port);
    s.close();
    return p;
}

static pid_t startBroker(int port) {
    char ps[16];
    snprintf(ps, sizeof ps, "%d", port);
    pid_t pid = fork();
    if (pid == 0) {
        int nul = open("/dev/null", O_WRONLY);
        dup2(nul, 1);
        dup2(nul, 2);
        execlp("mosquitto", "mosquitto", "-p", ps, (char*)nullptr);
        _exit(127);
    }
    usleep(500000);
    return pid;
}
static void stopBroker(pid_t pid) { kill(pid, SIGTERM); waitpid(pid, nullptr, 0); }

// A bystander on the same broker subscribed to everything; collects raw bytes.
struct Spy {
    int fd = -1;
    char seen[200000];
    int n = 0;
    void open(const char* host, uint16_t port) {
        fd = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in sa = {};
        sa.sin_family = AF_INET;
        sa.sin_port = htons(port);
        sa.sin_addr.s_addr = net::parseIp(host);
        if (::connect(fd, (sockaddr*)&sa, sizeof sa) != 0) { ::close(fd); fd = -1; return; }
        static const uint8_t conn[] = {0x10, 18, 0, 4, 'M', 'Q', 'T', 'T', 4, 2, 0, 60, 0, 6, 's', 'p', 'y', 'x', 'y', 'z'};
        static const uint8_t sub[] = {0x82, 14, 0, 1, 0, 9, 't', 'r', 'd', 'n', '/', 'v', '1', '/', '#', 0};
        ::send(fd, conn, sizeof conn, 0);
        ::send(fd, sub, sizeof sub, 0);
        fcntl(fd, F_SETFL, O_NONBLOCK);
    }
    void drain() {
        while (fd >= 0 && n < (int)sizeof seen) {
            ssize_t k = ::recv(fd, seen + n, sizeof seen - (size_t)n, 0);
            if (k <= 0) break;
            n += (int)k;
        }
    }
    bool contains(const char* s) const { return memmem(seen, (size_t)n, s, strlen(s)) != nullptr; }
};

static void unitChecks() {
    // RFC 8439 2.3.2 block function test vector.
    uint32_t key[8], nonce[3] = {0x09000000, 0x4a000000, 0};
    uint8_t kb[32];
    for (int i = 0; i < 32; ++i) kb[i] = (uint8_t)i;
    memcpy(key, kb, 32);
    uint8_t out[64];
    broker::chachaBlock(key, 1, nonce, out);
    static const uint8_t want[16] = {0x10, 0xf1, 0xe7, 0xe4, 0xd1, 0x3b, 0x59, 0x15, 0x50, 0x0f, 0xdd, 0x1f, 0xa3, 0x20, 0x71, 0xc4};
    CHECK(!memcmp(out, want, 16), "ChaCha20 matches RFC 8439");

    char code[12];
    int bi;
    uint64_t sec;
    broker::makeCode(2, 0x5A5A5A5A5Aull, code);
    CHECK(strlen(code) == 11 && code[5] == '-', "code shape %s", code);
    char lower[12];
    for (int i = 0; i < 12; ++i) lower[i] = (char)((code[i] >= 'A' && code[i] <= 'Z') ? code[i] + 32 : code[i]);
    CHECK(broker::parseCode(lower, &bi, &sec) && bi == 2 && sec == 0x5A5A5A5A5Aull, "round trip (%d %llx)", bi, (unsigned long long)sec);
    // Single-character typos.
    int caught = 0, total = 0;
    for (int pos = 0; pos < 11; ++pos) {
        if (pos == 5) continue;
        for (const char* c = broker::kAlphabet; *c; ++c) {
            if (*c == code[pos]) continue;
            char t[12];
            memcpy(t, code, 12);
            t[pos] = *c;
            ++total;
            caught += !broker::parseCode(t, &bi, &sec);
        }
    }
    CHECK(caught * 100 >= total * 90, "typos caught %d/%d", caught, total);
    printf("public code %s; %d of %d single-character typos rejected\n", code, caught, total);
    CHECK(!broker::parseCode("K0M3-J117", &bi, &sec) && !broker::parseCode("K7Q2M9", &bi, &sec), "LAN and relay codes are not public codes");
}

int main(int argc, char** argv) {
    // --live [n]: the real public brokers, starting with gHosts[n].
    bool live = argc > 1 && !strcmp(argv[1], "--live");
    if (live && argc > 2) {
        int first = atoi(argv[2]);
        broker::Host h[4];
        memcpy(h, broker::gHosts, sizeof h);
        for (int i = 0; i < 3; ++i) broker::gHosts[i] = h[(first + i) % 3];
    }
    if (live) gStepUs = 10000;
    unitChecks();

    int port = freePort();
    pid_t brokerPid = 0;
    if (!live) {
        brokerPid = startBroker(port);
        broker::gHosts[0] = {"127.0.0.1", (uint16_t)port};
        broker::gHosts[1] = {nullptr, 0};
        broker::gHosts[2] = {nullptr, 0};
    }
    double wait = live ? 8.0 : 2.0;

    Spy spy;
    if (!live) spy.open("127.0.0.1", (uint16_t)port);

    static mp::Session host, a, b, c;
    mp::Session* all[] = {&host, &a, &b, &c};
    CHECK(host.hostOnline("Zyl", "minecraft_village", true, "", gNow), "public host starts: %s", host.detail);
    runUntil(all, 1, wait, [&] { return host.sock.ready(); });
    CHECK(host.sock.ready() && strlen(host.sock.code) == 11, "room ready, code '%s' (%s)", host.sock.code, host.sock.error);
    char code[12];
    strcpy(code, host.sock.code);
    printf("%s: host code %s via %s\n", live ? "live" : "local", code, broker::gHosts[host.sock.link.brokerIdx].name);
    char typed[12];
    for (int i = 0; i < 12; ++i) typed[i] = (char)((code[i] >= 'A' && code[i] <= 'Z') ? code[i] + 32 : code[i]);

    CHECK(a.joinOnline(code, "", "Alice", 111, gNow) && b.joinOnline(typed, "", "Bob", 222, gNow), "joins start");
    runUntil(all, 3, wait + 3, [&] { return a.status == mp::JOINED && b.status == mp::JOINED; });
    CHECK(a.status == mp::JOINED && b.status == mp::JOINED, "both joined (a %d '%s', b %d '%s')", a.status, a.detail, b.status, b.detail);
    run(all, 3, live ? 1.0 : 0.3);
    CHECK(host.count() == 3 && a.count() == 3 && b.count() == 3, "everyone sees 3 (%d %d %d)", host.count(), a.count(), b.count());

    float pa[3] = {5, 2, -3};
    a.setLocal(pa, 1.0f, 0.2f, 3, 0);
    run(all, 3, live ? 1.5 : 0.5);
    float pos[3], yaw, pitch;
    b.renderPose(*b.player(a.myId), gNow, pos, &yaw, &pitch);
    CHECK(fabsf(pos[0] - 5) < 0.01f && b.player(a.myId)->tool == 3, "positions flow (%.2f)", pos[0]);

    a.chat("secret plans over the broker", gNow);
    float eye[3] = {1, 2, 3}, fwd[3] = {0, 0, 1};
    for (mp::Session* s : all) s->nEvents = 0;
    b.fire(5, eye, fwd, 7, gNow);
    run(all, 3, live ? 2.0 : 0.6);
    CHECK(hasMsg(b, "Alice: secret plans") && hasMsg(host, "Alice: secret plans"), "chat");
    CHECK(host.nEvents == 1 && a.nEvents == 1 && b.nEvents == 0, "fire relayed (%d %d %d)", host.nEvents, a.nEvents, b.nEvents);

    if (!live) {
        spy.drain();
        CHECK(spy.n > 2000, "the bystander saw the traffic (%d bytes)", spy.n);
        CHECK(!spy.contains("secret plans") && !spy.contains("Alice") && !spy.contains("minecraft_village") && !spy.contains(code) && !spy.contains("TMP1"),
              "but none of it is readable");

        // Lossy delivery.
        for (mp::Session* s : all) s->dropRate = 0.15f;
        for (int i = 0; i < 6; ++i) host.chat("lossy", gNow);
        run(all, 3, 2.5);
        int got = 0;
        for (int i = 0; i < b.msgCount; ++i) got += strstr(b.msgs[i].text, "Zyl: lossy") != nullptr;
        CHECK(got >= 6, "chat survives loss (%d)", got);
        for (mp::Session* s : all) s->dropRate = 0;

        // The broker restarts mid-game: everyone reconnects and carries on.
        stopBroker(brokerPid);
        run(all, 3, 0.5);
        brokerPid = startBroker(port);
        a.chat("after the restart", gNow);
        runUntil(all, 3, 15, [&] { return hasMsg(b, "Alice: after the restart"); });
        CHECK(a.status == mp::JOINED && b.status == mp::JOINED && hasMsg(b, "Alice: after the restart"),
              "survived a broker restart (a %d, b %d '%s')", a.status, b.status, b.detail);

        // Kick and ban by device.
        host.kick(b.myId, true, gNow);
        run(all, 3, 1.0);
        CHECK(b.status == mp::BANNED && host.count() == 2, "b banned (%d, %d)", b.status, host.count());
        b.joinOnline(code, "", "Bob", 222, gNow);
        run(all, 3, 1.5);
        CHECK(b.status == mp::BANNED, "banned device can't rejoin (%d)", b.status);
        c.joinOnline(code, "", "Carol", 333, gNow);
        runUntil(all, 4, 3, [&] { return c.status == mp::JOINED; });
        CHECK(c.status == mp::JOINED, "another device can (%d '%s')", c.status, c.detail);

        // A code nobody is hosting, and typos.
        static mp::Session x;
        mp::Session* lone[] = {&x};
        char other[12];
        broker::makeCode(0, 12345, other);
        x.joinOnline(other, "", "X", 9, gNow);
        run(lone, 1, 1.0);
        run(lone, 1, mp::kJoinGiveUp, false);
        CHECK(x.status == mp::TIMEOUT && strstr(x.detail, "No game with that code"), "nobody hosting (%d '%s')", x.status, x.detail);
        char typo[12];
        memcpy(typo, code, 12);
        typo[0] = typo[0] == 'A' ? 'B' : 'A';
        if (!x.joinOnline(typo, "", "X", 9, gNow)) CHECK(strstr(x.detail, "typos"), "typo explained: '%s'", x.detail);

        // The host leaves.
        host.stop(gNow);
        run(all + 1, 3, 1.0);
        CHECK(a.status == mp::CLOSED && c.status == mp::CLOSED, "players learn the game ended (%d %d)", a.status, c.status);

        // The first broker is down: the host moves to the next one, and the
        // code carries it to the players.
        int dead = freePort();
        broker::gHosts[0] = {"127.0.0.1", (uint16_t)dead};
        broker::gHosts[1] = {"127.0.0.1", (uint16_t)port};
        static mp::Session h2, d;
        mp::Session* pair[] = {&h2, &d};
        h2.hostOnline("H", "test", true, "", gNow);
        runUntil(pair, 1, 14, [&] { return h2.sock.ready(); });
        CHECK(h2.sock.ready() && h2.sock.link.brokerIdx == 1, "fell back to broker 1 (%d '%s')", h2.sock.link.brokerIdx, h2.sock.error);
        d.joinOnline(h2.sock.code, "", "D", 11, gNow);
        runUntil(pair, 2, 3, [&] { return d.status == mp::JOINED; });
        CHECK(d.status == mp::JOINED, "joined through the fallback (%d '%s')", d.status, d.detail);
        h2.stop(gNow);
        run(pair + 1, 1, 0.5);

        // No broker at all.
        broker::gHosts[1] = {nullptr, 0};
        static mp::Session h3;
        mp::Session* l3[] = {&h3};
        h3.hostOnline("H", "test", true, "", gNow);
        run(l3, 1, 8, false);
        CHECK(h3.status == mp::FAILED && strstr(h3.detail, "Could not reach any free online server"), "no broker (%d '%s')", h3.status, h3.detail);
        stopBroker(brokerPid);
    } else {
        host.stop(gNow);
        run(all + 1, 2, 2.0);
        CHECK(a.status == mp::CLOSED && b.status == mp::CLOSED, "players learn the game ended (%d %d)", a.status, b.status);
    }

    if (failures) { printf("%d public-broker check(s) failed\n", failures); return 1; }
    printf("public online checks passed%s\n", live ? " (live brokers)" : "");
    return 0;
}
