// Online play end to end: mp::Session over relay::Transport (native/relay.h)
// through the real relay server (server/relay.py), started here on a free
// loopback port. Covers create/join, the game traffic of test_mp.cpp, packet
// loss, a phone whose public address changes, kick/ban, wrong codes, an
// unreachable server, name lookup, the host leaving and the relay forgetting a
// silent phone.
// Build: c++ -std=c++17 tools/test_relay.cpp -lpthread; run from first-person/.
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

static double gNow = 5000.0;

// Simulated time for the sessions; the relay runs on real time, so give it a
// moment every step.
static void run(mp::Session** s, int n, double secs, bool realTime = true) {
    for (double t = 0; t < secs; t += 0.01) {
        gNow += 0.01;
        for (int i = 0; i < n; ++i) s[i]->update(gNow);
        if (realTime) usleep(1500);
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

static pid_t startRelay(int port, const char* idle) {
    char ps[16];
    snprintf(ps, sizeof ps, "%d", port);
    pid_t pid = fork();
    if (pid == 0) {
        execlp("python3", "python3", "server/relay.py", "--bind", "127.0.0.1", "--port", ps, "--idle", idle, "--quiet", (char*)nullptr);
        _exit(127);
    }
    usleep(600000);
    return pid;
}

int main() {
    // Codes and addresses.
    char room[8];
    CHECK(relay::parseRoom("k7q-2m9", room) && !strcmp(room, "K7Q2M9"), "room code normalised: %s", room);
    CHECK(relay::parseRoom(" o1l2u3 ", room) && !strcmp(room, "0112V3"), "lookalike letters forgiven: %s", room);
    CHECK(!relay::parseRoom("K0M3-J117", room), "an 8-character LAN code is not a room");
    CHECK(!relay::parseRoom("K7Q2M", room) && !relay::parseRoom("K7Q2M9!", room), "bad room codes rejected");
    char host[96];
    uint16_t port;
    CHECK(relay::parseServer(" relay.example.com ", host, sizeof host, &port) && !strcmp(host, "relay.example.com") && port == relay::kDefaultPort, "plain host");
    CHECK(relay::parseServer("1.2.3.4:5000", host, sizeof host, &port) && !strcmp(host, "1.2.3.4") && port == 5000, "host:port");
    CHECK(!relay::parseServer("", host, sizeof host, &port) && !relay::parseServer("a/b", host, sizeof host, &port) &&
              !relay::parseServer("x:99999", host, sizeof host, &port), "bad addresses rejected");

    int rport = freePort();
    pid_t relayPid = startRelay(rport, "3");
    char addr[64], byName[64];
    snprintf(addr, sizeof addr, "127.0.0.1:%d", rport);
    snprintf(byName, sizeof byName, "localhost:%d", rport);

    static mp::Session host1, a, b, c;
    mp::Session* all[] = {&host1, &a, &b, &c};
    CHECK(host1.hostOnline("Zyl", "minecraft_village", true, addr, gNow), "online host starts: %s", host1.detail);
    run(all, 1, 0.5);
    CHECK(host1.sock.ready() && strlen(host1.sock.code) == 6, "room created, code '%s' (state %d, %s)", host1.sock.code, host1.sock.state, host1.sock.error);
    char code[8];
    strcpy(code, host1.sock.code);
    char typed[12];  // as a player might type it
    snprintf(typed, sizeof typed, "%c%c%c-%c%c%c", code[0] | 32, code[1] | 32, code[2] | 32, code[3], code[4], code[5]);

    CHECK(a.joinOnline(code, addr, "Alice", 111, gNow), "a joins");
    CHECK(b.joinOnline(typed, byName, "Bob", 222, gNow), "b joins by host name with a lower-case code");
    run(all, 3, 1.5);
    CHECK(a.status == mp::JOINED && b.status == mp::JOINED, "both joined (a %d '%s', b %d '%s')", a.status, a.detail, b.status, b.detail);
    CHECK(host1.count() == 3 && a.count() == 3 && b.count() == 3, "everyone sees 3 (%d %d %d)", host1.count(), a.count(), b.count());
    CHECK(!strcmp(a.map, "minecraft_village") && !strcmp(b.nameOf(a.myId), "Alice"), "map and names relayed");

    float pa[3] = {5, 2, -3};
    a.setLocal(pa, 1.0f, 0.2f, 3, 0);
    run(all, 3, 0.5);
    float pos[3], yaw, pitch;
    b.renderPose(*b.player(a.myId), gNow, pos, &yaw, &pitch);
    CHECK(fabsf(pos[0] - 5) < 0.01f && b.player(a.myId)->tool == 3, "positions flow through the relay (%.2f)", pos[0]);

    a.chat("over the internet", gNow);
    run(all, 3, 0.5);
    CHECK(hasMsg(b, "Alice: over the internet") && hasMsg(host1, "Alice: over the internet"), "chat");

    float eye[3] = {1, 2, 3}, fwd[3] = {0, 0, 1};
    for (mp::Session* s : all) s->nEvents = 0;
    b.fire(5, eye, fwd, 7, gNow);
    run(all, 3, 0.5);
    CHECK(host1.nEvents == 1 && a.nEvents == 1 && b.nEvents == 0, "fire relayed (%d %d %d)", host1.nEvents, a.nEvents, b.nEvents);

    // 15% loss everywhere: reliable messages still arrive.
    for (mp::Session* s : all) s->dropRate = 0.15f;
    for (int i = 0; i < 10; ++i) host1.chat("lossy", gNow);
    a.chat("lossy back", gNow);
    run(all, 3, 2.5);
    int got = 0;
    for (int i = 0; i < b.msgCount; ++i) got += strstr(b.msgs[i].text, "Zyl: lossy") != nullptr;
    CHECK(got >= 7 && hasMsg(b, "Alice: lossy back"), "chat survives loss (%d of the last 8 kept)", got);
    for (mp::Session* s : all) s->dropRate = 0;

    // Alice's carrier changes her public port mid-game: same seat, same id.
    int aid = a.myId;
    a.sock.s.close();
    a.sock.s.open(0);
    a.chat("new address", gNow);
    run(all, 3, 1.0);
    CHECK(a.status == mp::JOINED && a.myId == aid && hasMsg(b, "Alice: new address"), "address change survived (%d)", a.status);

    // Kick and ban Bob; the ban is by device and holds online.
    host1.kick(b.myId, true, gNow);
    run(all, 3, 1.5);
    CHECK(b.status == mp::BANNED && host1.count() == 2, "b banned (%d, count %d)", b.status, host1.count());
    CHECK(host1.banIp[0] == 0, "online bans don't record the relay's stand-in address");
    b.joinOnline(code, addr, "Bob", 222, gNow);
    run(all, 3, 1.5);
    CHECK(b.status == mp::BANNED, "banned device can't rejoin (%d)", b.status);
    c.joinOnline(code, addr, "Carol", 333, gNow);
    run(all, 4, 1.5);
    CHECK(c.status == mp::JOINED && host1.count() == 3, "another device still can (%d '%s')", c.status, c.detail);

    // Wrong code, no server, malformed input.
    static mp::Session x;
    mp::Session* lone[] = {&x};
    x.joinOnline("ZZZZZZ", addr, "X", 9, gNow);
    run(lone, 1, 1.0);
    CHECK(x.status == mp::FAILED && strstr(x.detail, "No online game with code ZZZZZZ"), "unknown code (%d '%s')", x.status, x.detail);
    char dead[64];
    snprintf(dead, sizeof dead, "127.0.0.1:%d", freePort());
    x.joinOnline(code, dead, "X", 9, gNow);
    run(lone, 1, relay::kGiveUp + 1, false);
    CHECK(x.status == mp::FAILED && strstr(x.detail, "No answer from the online server"), "no relay (%d '%s')", x.status, x.detail);
    CHECK(!x.joinOnline(code, "", "X", 9, gNow) && strstr(x.detail, "Set the online server"), "no address: '%s'", x.detail);
    CHECK(!x.joinOnline("K0M3-J117", addr, "X", 9, gNow) && strstr(x.detail, "room code"), "LAN code given to online join: '%s'", x.detail);
    x.joinOnline(code, "no-such-host.invalid", "X", 9, gNow);
    run(lone, 1, 3.0);
    CHECK(x.status == mp::FAILED && strstr(x.detail, "Could not find the online server"), "unknown host name (%d '%s')", x.status, x.detail);

    // The host leaves: players are told at once.
    host1.stop(gNow);
    run(all + 1, 3, 1.0);
    CHECK(a.status == mp::CLOSED && c.status == mp::CLOSED, "players learn the game ended (%d %d)", a.status, c.status);
    static mp::Session late;
    mp::Session* lateA[] = {&late};
    late.joinOnline(code, addr, "Late", 10, gNow);
    run(lateA, 1, 1.0);
    CHECK(late.status == mp::FAILED, "the room is gone (%d '%s')", late.status, late.detail);

    // The relay forgets a phone that goes quiet longer than --idle (3 s here):
    // the host is told, its player sees the game end.
    static mp::Session h2, d;
    mp::Session* pair[] = {&h2, &d};
    h2.hostOnline("H", "test", true, addr, gNow);
    run(pair, 1, 0.5);
    d.joinOnline(h2.sock.code, addr, "D", 11, gNow);
    run(pair, 2, 1.0);
    CHECK(d.status == mp::JOINED, "second game (%d '%s')", d.status, d.detail);
    sleep(5);
    run(pair, 2, relay::kPing + 1);
    CHECK(h2.status == mp::HOSTING && h2.relayNoted && hasMsg(h2, "dropped this game"), "host told ('%s')", h2.detail);
    CHECK(d.status == mp::CLOSED || d.status == mp::TIMEOUT, "player's game ended (%d '%s')", d.status, d.detail);

    // LAN play is untouched by the relay code.
    static mp::Session lh, lc;
    mp::Session* lan[] = {&lh, &lc};
    lh.host("L", "test", true, gNow);
    lc.join(net::parseIp("127.0.0.1"), "C", 12, gNow);
    run(lan, 2, 1.0);
    CHECK(lc.status == mp::JOINED && !lh.online() && !lc.online(), "LAN still joins (%d)", lc.status);
    lh.stop(gNow);

    kill(relayPid, SIGTERM);
    waitpid(relayPid, nullptr, 0);
    if (failures) { printf("%d relay check(s) failed\n", failures); return 1; }
    printf("relay room %s; online checks passed\n", code);
    return 0;
}
