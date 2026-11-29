// Desktop test of the multiplayer session (native/mp.h) and the damage rules
// (native/damage.h): a host and clients talk over real UDP on loopback, with
// and without packet loss.
// Build: c++ -std=c++17 tools/test_mp.cpp
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../native/mp.h"

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: %s: ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); ++failures; } } while (0)

static double gNow = 1000.0;
static const uint32_t kLoop = 0x0100007f;  // 127.0.0.1, network order

static void run(mp::Session** s, int n, double secs) {
    for (double t = 0; t < secs; t += 0.01) {
        gNow += 0.01;
        for (int i = 0; i < n; ++i) s[i]->update(gNow);
    }
}

static bool hasMsg(mp::Session& s, const char* text) {
    for (int i = 0; i < s.msgCount; ++i)
        if (strstr(s.msgs[(s.msgHead - 1 - i + mp::kMsgs) % mp::kMsgs].text, text)) return true;
    return false;
}

static int eventsOf(mp::Session& s, int type, int tool) {
    int n = 0;
    for (int i = 0; i < s.nEvents; ++i) n += s.events[i].type == type && s.events[i].tool == tool;
    return n;
}

static void damageRules() {
    CHECK(dmg::fall(sqrtf(2 * 22 * 3.0f)) == 0, "a 3 m drop should not hurt");
    CHECK(dmg::fall(sqrtf(2 * 22 * 8.0f)) > 25 && dmg::fall(sqrtf(2 * 22 * 8.0f)) < 50, "8 m drop: %.1f", dmg::fall(sqrtf(2 * 22 * 8.0f)));
    CHECK(dmg::fall(sqrtf(2 * 22 * 18.0f)) >= 100, "18 m drop should kill: %.1f", dmg::fall(sqrtf(2 * 22 * 18.0f)));
    CHECK(dmg::bullet(dmg::RIFLE, 5) == 45 && dmg::bullet(dmg::RIFLE, 100) == 15, "rifle falloff");
    CHECK(dmg::bullet(dmg::RIFLE, 45) < 45 && dmg::bullet(dmg::RIFLE, 45) > 15, "rifle mid-range");
    CHECK(dmg::bullet(dmg::SHOTGUN, 2) * 9 > 100 && dmg::bullet(dmg::SHOTGUN, 40) * 9 < 25, "shotgun: deadly close, weak far");
    CHECK(dmg::bullet(dmg::SLEDGE, 2) == 60 && dmg::bullet(dmg::SLEDGE, 3) == 0, "sledge reach");
    CHECK(dmg::explosion(1.5f, 1, false) > 100 && dmg::explosion(1.5f, 8, false) == 0, "bomb: deadly close, harmless far");
    CHECK(dmg::explosion(1.0f, 2, true) == dmg::explosion(1.0f, 2, false) * 0.5f, "cover halves explosion damage");
    CHECK(dmg::hurtAlpha(10) > 0.1f && dmg::hurtAlpha(10) < 0.2f && dmg::hurtAlpha(500) == 0.7f, "red overlay strength, max 70%%");
    float feet[3] = {0, 0, 10};
    float o[3] = {0, 1.5f, 0}, fwd[3] = {0, 0, 1}, up[3] = {0, 0.995f, 0.0998f}, side[3] = {1, 0, 0};
    float t = dmg::rayPlayer(o, fwd, feet, 100);
    CHECK(fabsf(t - (10 - dmg::kPlayerRadius)) < 0.01f, "straight shot should hit the body front (%.2f)", t);
    CHECK(dmg::rayPlayer(o, up, feet, 100) < 0, "a shot over the head misses");
    CHECK(dmg::rayPlayer(o, side, feet, 100) < 0, "a shot to the side misses");
    CHECK(dmg::rayPlayer(o, fwd, feet, 5) < 0, "out of range misses");
    float low[3] = {0, 0.1f, 0};
    CHECK(dmg::rayPlayer(low, fwd, feet, 100) > 0, "a shot at the feet hits");
}

// Playback of another player under online-style delivery: states sent every
// 50 ms while walking at 4 m/s, arriving 30-330 ms late, in order (TCP) and in
// bursts, with an occasional 400 ms stall. Drawn at 60 fps, the walk must stay
// even: no stops, no jumps, never backwards.
static void smoothPlayback() {
    static mp::Session s;
    mp::Player p;
    uint32_t rng = 12345;
    auto rnd = [&]() { rng = rng * 1664525u + 1013904223u; return (rng >> 8) / 16777216.0; };
    struct Pkt { double send, arrive; float x; };
    static Pkt pk[2000];
    int n = 0;
    double last = 0, senderClock = 777.0;  // the sender's clock differs from ours
    for (double t = 0; t < 60.0; t += 0.05) {
        double lat = 0.03 + 0.3 * rnd();
        if (rnd() < 0.01) lat += 0.4;
        double arrive = t + lat;
        if (arrive < last) arrive = last;  // TCP: in order, so late ones bunch the rest
        last = arrive;
        pk[n++] = {t, arrive, (float)(4.0 * t)};
    }
    int next = 0, frames = 0, backwards = 0, bad = 0;
    double worst = 0, prevX = -1;
    for (double now = 0; now < 60.0; now += 1.0 / 60) {
        while (next < n && pk[next].arrive <= now) {
            float pos[3] = {pk[next].x, 0, 0};
            s.sample(p, (uint32_t)((pk[next].send + senderClock) * 1000.0), pos, 0, 0, now + 5000.0);
            ++next;
        }
        if (now < 3.0) continue;  // settling
        float out[3], yaw, pitch;
        s.renderPose(p, now + 5000.0, out, &yaw, &pitch);
        if (prevX >= 0) {
            double v = (out[0] - prevX) * 60;
            if (v < -0.01) ++backwards;
            double err = fabs(v - 4.0);
            if (err > worst) worst = err;
            if (err > 1.0) ++bad;
            ++frames;
        }
        prevX = out[0];
    }
    printf("online-style playback: %d frames, speed off by >1 m/s in %d, worst %.2f m/s, %d backwards, delay %.0f ms\n", frames, bad, worst,
           backwards, mp::Session::renderDelay(p) * 1000);
    CHECK(backwards == 0, "never moves backwards (%d)", backwards);
    CHECK(bad * 100 < frames, "speed steady in 99%% of frames (%d of %d off)", bad, frames);
    CHECK(mp::Session::renderDelay(p) < 0.45, "delay stays reasonable");

    // Repeats from the host (the same state relayed twice) and a stale state are ignored.
    mp::Player q;
    float a[3] = {1, 0, 0}, b[3] = {2, 0, 0}, old[3] = {-50, 0, 0};
    s.sample(q, 1000, a, 0, 0, 10.0);
    s.sample(q, 1050, b, 0, 0, 10.05);
    s.sample(q, 1050, b, 0, 0, 10.1);
    s.sample(q, 990, old, 0, 0, 10.1);
    CHECK(q.nHist == 2, "repeats and stale states dropped (%d)", q.nHist);

    // A respawn far away is not extrapolated as a 1000 m/s dash.
    mp::Player r;
    float here[3] = {0, 0, 0}, there[3] = {100, 0, 0};
    s.sample(r, 1000, here, 0, 0, 20.0);
    s.sample(r, 1050, there, 0, 0, 20.05);
    float out[3], yaw, pitch;
    s.renderPose(r, 21.0, out, &yaw, &pitch);
    CHECK(fabsf(out[0] - 100) < 0.01f, "teleport held, not extrapolated (%.1f)", out[0]);
}

int main() {
    damageRules();
    smoothPlayback();

    static mp::Session host, a, b, c;
    mp::Session* all[] = {&host, &a, &b, &c};
    CHECK(host.host("  Zyl  ", "minecraft_village", true, gNow), "host should start");
    CHECK(!strcmp(host.myName, "Zyl"), "host name trimmed: '%s'", host.myName);
    CHECK(a.join(kLoop, "Alice", 111, gNow) && b.join(kLoop, "Bob", 222, gNow), "clients should start joining");
    run(all, 3, 1.0);
    CHECK(a.status == mp::JOINED && b.status == mp::JOINED, "both joined (a %d, b %d)", a.status, b.status);
    CHECK(!strcmp(a.map, "minecraft_village"), "client learns the map: '%s'", a.map);
    CHECK(host.count() == 3 && a.count() == 3 && b.count() == 3, "everyone sees 3 players (%d %d %d)", host.count(), a.count(), b.count());
    CHECK(!strcmp(b.nameOf(1), "Zyl") && !strcmp(b.nameOf(a.myId), "Alice"), "names relayed");
    CHECK(host.player(1)->isHost && a.player(1)->isHost, "the host is marked");

    // Same name gets a suffix.
    CHECK(c.join(kLoop, "Bob", 333, gNow), "third client");
    run(all, 4, 1.0);
    CHECK(c.status == mp::JOINED && !strcmp(c.myName, "Bob#2"), "duplicate name renamed: '%s'", c.myName);
    CHECK(hasMsg(a, "Bob#2 joined"), "existing players hear about the join");

    // Positions flow client -> host -> other clients, interpolated.
    float pa[3] = {5, 2, -3};
    a.setLocal(pa, 1.0f, 0.2f, 3, 0);
    run(all, 4, 0.5);
    mp::Player* seen = b.player(a.myId);
    float pos[3], yaw, pitch;
    b.renderPose(*seen, gNow, pos, &yaw, &pitch);
    CHECK(fabsf(pos[0] - 5) < 0.01f && fabsf(yaw - 1.0f) < 0.01f && seen->tool == 3, "b sees a at (%.2f %.2f %.2f) yaw %.2f tool %d", pos[0], pos[1], pos[2], yaw, seen->tool);
    float ph[3] = {-1, 0, 7};
    host.setLocal(ph, -0.5f, 0, 6, 0);
    run(all, 4, 0.5);
    a.renderPose(*a.player(1), gNow, pos, &yaw, &pitch);
    CHECK(fabsf(pos[2] - 7) < 0.01f && a.player(1)->tool == 6, "clients see the host move");

    // Chat.
    a.chat("  hello   world ", gNow);
    run(all, 4, 0.5);
    CHECK(hasMsg(host, "Alice: hello   world") && hasMsg(b, "Alice: hello   world") && hasMsg(a, "Alice: hello"), "chat delivered");
    host.chat("hi from host", gNow);
    run(all, 4, 0.5);
    CHECK(hasMsg(c, "Zyl: hi from host"), "host chat delivered");

    // Fire events reach everyone but the shooter.
    float eye[3] = {1, 2, 3}, fwd[3] = {0, 0, 1};
    for (mp::Session* s : all) s->nEvents = 0;
    a.fire(4, eye, fwd, 42, gNow);
    run(all, 4, 0.5);
    CHECK(eventsOf(host, mp::EV_FIRE, 4) == 1 && eventsOf(b, mp::EV_FIRE, 4) == 1 && eventsOf(a, mp::EV_FIRE, 4) == 0, "fire relayed once");
    CHECK(b.events[0].eye[2] == 3 && b.events[0].seed == 42 && b.events[0].id == a.myId, "fire details");

    // PVP: Alice shoots Bob dead.
    for (int i = 0; i < 3; ++i) a.hit(b.myId, 40, dmg::RIFLE, gNow);
    run(all, 4, 0.5);
    CHECK(b.localHealth() == 0 && !b.localAlive(), "bob should be dead (health %.0f)", b.localHealth());
    CHECK(!strcmp(b.deathText, "Killed by Alice (Rifle)"), "death text: '%s'", b.deathText);
    CHECK(hasMsg(c, "Alice killed Bob (Rifle)") && hasMsg(host, "Alice killed Bob"), "kill feed everywhere");
    a.hit(b.myId, 40, dmg::RIFLE, gNow);  // dead players take no more damage
    b.respawn(gNow);
    run(all, 4, 0.5);
    CHECK(b.localAlive() && b.localHealth() == 100, "respawned at full health (%.0f)", b.localHealth());

    // PVP off: no damage at all - players, falls, own bombs - and everyone
    // alive is back to full health.
    b.selfDamage(30, dmg::FALL, gNow);
    run(all, 4, 0.5);
    CHECK(fabsf(b.localHealth() - 70) < 0.6f, "a fall hurts with PVP on (%.0f)", b.localHealth());
    host.setPvp(false, gNow);
    run(all, 4, 0.3);
    CHECK(!a.pvp, "clients learn PVP is off");
    CHECK(b.localHealth() == dmg::kMaxHealth, "PVP off restores full health (%.0f)", b.localHealth());
    a.hit(b.myId, 50, dmg::RIFLE, gNow);
    host.hit(b.myId, 50, dmg::ROCKET, gNow);
    b.selfDamage(80, dmg::FALL, gNow);
    b.selfDamage(80, dmg::PIPEBOMB, gNow);
    host.selfDamage(200, dmg::BOMB, gNow);
    run(all, 4, 0.5);
    CHECK(b.localHealth() == dmg::kMaxHealth && b.localAlive(), "no damage with PVP off (%.0f)", b.localHealth());
    CHECK(host.localHealth() == dmg::kMaxHealth && host.localAlive(), "host takes none either (%.0f)", host.localHealth());
    // A client still on an old build reporting self damage: the host ignores it.
    {
        mp::Writer w;
        w.u8(mp::R_SELFDMG); w.f32(90); w.u8(dmg::FALL);
        b.queueRel(b.hostCh, w, gNow);
        run(all, 4, 0.5);
        CHECK(b.localHealth() == dmg::kMaxHealth, "host refuses self damage with PVP off (%.0f)", b.localHealth());
    }
    host.setPvp(true, gNow);
    run(all, 4, 0.3);
    b.selfDamage(120, dmg::FALL, gNow);
    run(all, 4, 0.5);
    CHECK(!b.localAlive() && !strcmp(b.deathText, "You fell to your death"), "PVP back on: falls kill again ('%s')", b.deathText);
    b.respawn(gNow);
    run(all, 4, 0.3);

    // Host takes damage and dies like anyone else.
    a.hit(1, 120, dmg::SHOTGUN, gNow);
    run(all, 4, 0.5);
    CHECK(!host.localAlive() && !strcmp(host.deathText, "Killed by Alice (Shotgun)"), "host death: '%s'", host.deathText);
    host.respawn(gNow);

    // Packet loss: reliable messages still arrive once.
    for (mp::Session* s : all) s->dropRate = 0.3f;
    for (mp::Session* s : all) s->nEvents = 0;
    b.chat("through the noise", gNow);
    c.fire(2, eye, fwd, 7, gNow);
    run(all, 4, 3.0);
    CHECK(hasMsg(a, "Bob: through the noise") && hasMsg(host, "Bob: through the noise"), "chat survives 30%% loss");
    CHECK(eventsOf(a, mp::EV_FIRE, 2) == 1 && eventsOf(host, mp::EV_FIRE, 2) == 1, "fire survives loss exactly once (%d %d)", eventsOf(a, mp::EV_FIRE, 2), eventsOf(host, mp::EV_FIRE, 2));
    for (mp::Session* s : all) s->dropRate = 0;

    // Kick and ban.
    int aId = a.myId;
    host.kick(aId, false, gNow);
    run(all, 4, 1.0);
    CHECK(a.status == mp::KICKED, "alice kicked (status %d)", a.status);
    CHECK(hasMsg(b, "Alice was kicked") && !b.player(aId), "others see the kick");
    CHECK(host.count() == 3, "host drops the kicked player (%d)", host.count());
    CHECK(a.join(kLoop, "Alice", 111, gNow), "a kicked player may rejoin");
    run(all, 4, 1.0);
    CHECK(a.status == mp::JOINED, "rejoined after kick (%d)", a.status);
    host.kick(b.myId, true, gNow);
    run(all, 4, 1.0);
    CHECK(b.status == mp::BANNED, "bob banned (%d)", b.status);
    b.join(kLoop, "Bob", 222, gNow);
    run(all, 4, 1.0);
    CHECK(b.status == mp::BANNED, "a banned player cannot rejoin (%d)", b.status);

    // Discovery finds the host and its map.
    static mp::Session finder;
    mp::Session* withFinder[] = {&host, &a, &c, &finder};
    finder.startDiscovery(gNow);
    run(withFinder, 4, 1.5);
    bool found = false;
    for (const mp::Server& s : finder.servers)
        if (s.used && !strcmp(s.name, "Zyl") && !strcmp(s.map, "minecraft_village") && s.players == 3) found = true;
    CHECK(found, "discovery should list the host");
    finder.stopDiscovery();

    // Full server. (Every test client is 127.0.0.1, so lift the address ban first.)
    host.nBans = 0;
    static mp::Session extra[6];
    mp::Session* crowd[10] = {&host, &a, &c};
    int nc = 3;
    for (int i = 0; i < 6; ++i) {
        char nm[16];
        snprintf(nm, sizeof nm, "P%d", i);
        extra[i].join(kLoop, nm, 1000 + i, gNow);
        crowd[nc++] = &extra[i];
    }
    run(crowd, nc, 1.5);
    int joined = 0, full = 0;
    for (int i = 0; i < 6; ++i) { joined += extra[i].status == mp::JOINED; full += extra[i].status == mp::REJ_FULL_S; }
    CHECK(host.count() == 8 && joined == 5 && full == 1, "8 players max (count %d, joined %d, full %d)", host.count(), joined, full);

    // Closing the server tells everyone.
    host.stop(gNow);
    run(crowd + 1, nc - 1, 0.5);
    CHECK(a.status == mp::CLOSED && c.status == mp::CLOSED, "clients learn the server closed (%d %d)", a.status, c.status);

    // A host that vanishes without a word times out.
    static mp::Session h2, d;
    mp::Session* pair[] = {&h2, &d};
    h2.host("H", "test", true, gNow);
    d.join(kLoop, "D", 9, gNow);
    run(pair, 2, 0.5);
    CHECK(d.status == mp::JOINED, "joined second host");
    h2.sock.close();
    h2.status = mp::OFF;
    run(pair + 1, 1, mp::kTimeout + 1);
    CHECK(d.status == mp::TIMEOUT, "lost host times out (%d)", d.status);

    // Bad input.
    CHECK(!h2.host("H", "../evil", true, gNow) && h2.status == mp::FAILED, "map ids are checked");
    char out[32];
    mp::cleanText("\x01\x7fok\xff go", out, 20, "x");
    CHECK(!strcmp(out, "ok go"), "non-printable characters stripped: '%s'", out);

    // Join codes: round trip, no visible address, typos caught, forgiving input.
    {
        char code[10];
        uint32_t ips[] = {net::parseIp("192.168.43.1"), net::parseIp("192.168.1.23"), net::parseIp("10.0.0.5"),
                          net::parseIp("172.20.10.1"), net::parseIp("127.0.0.1"), net::parseIp("255.255.255.254")};
        for (uint32_t ip : ips) {
            mp::makeCode(ip, code);
            CHECK(strlen(code) == 9 && code[4] == '-', "code shape: %s", code);
            CHECK(mp::parseJoin(code) == ip, "code %s round trip", code);
            CHECK(!strstr(code, "192") && !strstr(code, "168"), "code should not show the address: %s", code);
            char lower[10];
            for (int i = 0; i < 10; ++i) lower[i] = (char)((code[i] >= 'A' && code[i] <= 'Z') ? code[i] + 32 : code[i]);
            CHECK(mp::parseJoin(lower) == ip, "lower case accepted");
            char spaced[16];
            snprintf(spaced, sizeof spaced, " %.4s %.4s ", code, code + 5);
            CHECK(mp::parseJoin(spaced) == ip, "spaces instead of the dash accepted");
        }
        mp::makeCode(ips[0], code);
        char a[10], b[10];
        mp::makeCode(ips[1], b);
        CHECK(strcmp(code, b) != 0, "neighbouring addresses give different codes");
        int caught = 0, tries = 0;
        for (int pos = 0; pos < 9; ++pos) {
            if (pos == 4) continue;
            for (const char* c = mp::kCodeAlphabet; *c; ++c) {
                memcpy(a, code, 10);
                if (a[pos] == *c) continue;
                a[pos] = *c;
                ++tries;
                caught += mp::parseJoin(a) == 0;
            }
        }
        printf("join code %s; %d of %d single-character typos rejected\n", code, caught, tries);
        CHECK(caught * 100 >= tries * 98, "typos should almost always be caught (%d/%d)", caught, tries);
        CHECK(mp::parseJoin("192.168.43.1") == ips[0], "a typed address still works");
        CHECK(!mp::parseJoin("ABC") && !mp::parseJoin("") && !mp::parseJoin("ABCD-EFGH-J"), "malformed codes rejected");
        char amb[10];
        memcpy(amb, code, 10);
        for (char& ch : amb) { if (ch == '0') ch = 'O'; if (ch == '1') ch = 'I'; }
        CHECK(mp::parseJoin(amb) == ips[0], "O for 0 and I for 1 forgiven");
    }

    // Interfaces: mobile data never offered, Wi-Fi and hotspot first.
    CHECK(net::ifaceRank("rmnet_data0") < 0 && net::ifaceRank("ccmni1") < 0 && net::ifaceRank("v4-rmnet0") < 0, "cellular excluded");
    CHECK(net::ifaceRank("tun0") == net::kVpnRank && net::ifaceRank("wlan0") < net::kVpnRank, "VPN (ZeroTier, Tailscale) usable, listed last");
    CHECK(net::ifaceRank("wlan0") == 0 && net::ifaceRank("ap0") == 0 && net::ifaceRank("swlan0") == 0 && net::ifaceRank("softap0") == 0, "Wi-Fi/hotspot preferred");

    // Discovery entries carry a join code for the server's address.
    {
        static mp::Session h3, f3;
        mp::Session* p3[] = {&h3, &f3};
        h3.host("Code", "test", true, gNow);
        f3.startDiscovery(gNow);
        run(p3, 2, 1.5);
        bool coded = false;
        for (const mp::Server& s : f3.servers)
            if (s.used && !strcmp(s.name, "Code") && mp::parseJoin(s.code) == s.addr.ip) coded = true;
        CHECK(coded, "server list gives a join code that decodes to the server");
        f3.stopDiscovery();

        // A long stall on the joining phone (level loading, app in the background)
        // must not drop the connection, on either side.
        static mp::Session j3;
        mp::Session* q3[] = {&h3, &j3};
        char c3[10];
        mp::makeCode(kLoop, c3);
        CHECK(j3.join(mp::parseJoin(c3), "Late", 77, gNow), "join by code");
        run(q3, 2, 0.5);
        CHECK(j3.status == mp::JOINED, "joined by code (%d)", j3.status);
        gNow += 45.0;           // the joiner is blocked for 45 s: nobody runs...
        run(q3, 2, 0.5);        // ...then both carry on
        CHECK(j3.status == mp::JOINED && h3.count() == 2, "a 45 s stall is forgiven (status %d, players %d)", j3.status, h3.count());
        j3.chat("still here", gNow);
        run(q3, 2, 0.5);
        CHECK(hasMsg(h3, "Late: still here"), "and the connection still works");
        h3.stop(gNow);
        run(q3 + 1, 1, 0.3);
    }

    // A code for an address nobody answers on: a clear reason, not just "failed".
    {
        static mp::Session lone;
        mp::Session* l1[] = {&lone};
        lone.join(net::parseIp("127.0.0.2"), "Nobody", 5, gNow);
        run(l1, 1, mp::kJoinGiveUp + 1);
        printf("unanswered join: status %s, \"%s\"\n", mp::statusName(lone.status), lone.detail);
        CHECK(lone.status == mp::TIMEOUT && strstr(lone.detail, "No answer") && lone.hellos >= 30, "timeout explains itself");
        CHECK(!lone.join(mp::parseJoin("NOT-A-CODE"), "x", 1, gNow) && strstr(lone.detail, "not valid"), "invalid code explained");
    }

    // No accounts: anyone gets in under the name they typed, and every player sees it.
    {
        static mp::Session gh, g1, g2;
        mp::Session* all[] = {&gh, &g1, &g2};
        CHECK(gh.host("Owner", "test", true, gNow), "host started");
        g1.join(kLoop, "Ann_99", 52, gNow);
        run(all, 2, 0.8);
        g2.join(kLoop, "Bob", 53, gNow);
        run(all, 3, 0.8);
        CHECK(g1.status == mp::JOINED && g2.status == mp::JOINED && !strcmp(g1.myName, "Ann_99"),
              "no pass needed: both in (%s, %s)", mp::statusName(g1.status), mp::statusName(g2.status));
        mp::Player* annAtBob = g2.player(g1.myId);
        mp::Player* ownerAtBob = g2.player(1);
        CHECK(annAtBob && !strcmp(annAtBob->name, "Ann_99") && ownerAtBob && !strcmp(ownerAtBob->name, "Owner"), "names reach every player");
        CHECK(!strcmp(mp::statusName(mp::FAILED), "failed") && !strcmp(mp::statusName(mp::FAILED + 1), "off"), "no account states left");
        for (mp::Session* s : all) s->stop(gNow);
    }

    // Cars: a client's car pose reaches the host and the other client; crash
    // damage reaches everyone but the driver (who carved it already).
    {
        static mp::Session ch, ca, cb;
        mp::Session* trio[] = {&ch, &ca, &cb};
        ch.host("H", "test", true, gNow);
        ca.join(kLoop, "Driver", 41, gNow);
        run(trio, 2, 0.6);
        cb.join(kLoop, "Watcher", 42, gNow);
        run(trio, 3, 0.8);
        CHECK(ca.status == mp::JOINED && cb.status == mp::JOINED, "car test joined");
        float pos[3] = {10, 2, -30}, q[4] = {0, 0.7071f, 0, 0.7071f}, vel[3] = {0, 0, -8};
        ca.setLocalCar(2, 0, pos, q, vel, -0.3f);
        run(trio, 3, 0.5);
        mp::Player* atHost = ch.player(ca.myId);
        mp::Player* atWatcher = cb.player(ca.myId);
        CHECK(atHost && atHost->car == 2 && fabsf(atHost->carPos[2] + 30) < 1e-4f && fabsf(atHost->carVel[2] + 8) < 1e-4f, "host sees the car");
        CHECK(atWatcher && atWatcher->car == 2 && fabsf(atWatcher->carQ[1] - 0.7071f) < 1e-4f && fabsf(atWatcher->carSteer + 0.3f) < 1e-4f,
              "other players see the car (relayed)");
        float hostPos[3] = {1, 2, 3};
        ch.setLocalCar(1, 0, hostPos, q, vel, 0);
        run(trio, 3, 0.4);
        CHECK(ca.player(1) && ca.player(1)->car == 1, "clients see the host's car");
        for (mp::Session* s : trio) s->nEvents = 0;
        float hit[3] = {-44.5f, 2.2f, -109.2f};
        ca.carve(hit, 0.8f, gNow);
        run(trio, 3, 0.5);
        auto carves = [](mp::Session& s) { int n = 0; for (int i = 0; i < s.nEvents; ++i) n += s.events[i].type == mp::EV_CARVE; return n; };
        CHECK(carves(ch) == 1 && carves(cb) == 1 && carves(ca) == 0, "crash damage replayed elsewhere (%d %d %d)", carves(ch), carves(cb), carves(ca));
        CHECK(cb.events[0].type == mp::EV_CARVE && fabsf(cb.events[0].eye[2] + 109.2f) < 1e-3f && fabsf(cb.events[0].fwd[0] - 0.8f) < 1e-4f, "carve details");
        // A passenger: seat 1 is seen, and its (unused) pose does not move the car.
        cb.setLocalCar(2, 1, hostPos, q, vel, 0);
        run(trio, 3, 0.4);
        CHECK(ch.player(cb.myId) && ch.player(cb.myId)->car == 2 && ch.player(cb.myId)->seat == 1, "host sees the passenger");
        CHECK(ca.player(cb.myId) && ca.player(cb.myId)->car == 2 && ca.player(cb.myId)->seat == 1, "driver sees the passenger (relayed)");
        CHECK(ca.player(cb.myId)->carPos[0] == 0, "a passenger sends no car pose");
        CHECK(cb.player(ca.myId)->seat == 0, "passenger sees the driver");
        // Car damage and the explosion reach everyone else.
        for (mp::Session* s : trio) s->nEvents = 0;
        float hitInfo[4] = {16.5f, 34.0f, 1.0f, 0}, boom[4] = {12.0f, 2.5f, -31.0f, 0}, spawn[4] = {-32.0f, 2.25f, -64.0f, 0.26f};
        ca.carEvent(mp::EV_CARHIT, 2, hitInfo, gNow);
        ca.carEvent(mp::EV_CARBOOM, 2, boom, gNow);
        ca.carEvent(mp::EV_CARSPAWN, 1, spawn, gNow);
        run(trio, 3, 0.5);
        auto count = [](mp::Session& s, int type) { int n = 0; for (int i = 0; i < s.nEvents; ++i) n += s.events[i].type == type; return n; };
        CHECK(count(ch, mp::EV_CARHIT) == 1 && count(cb, mp::EV_CARHIT) == 1 && count(ca, mp::EV_CARHIT) == 0, "car hit reaches the others");
        CHECK(count(ch, mp::EV_CARBOOM) == 1 && count(cb, mp::EV_CARBOOM) == 1 && count(ca, mp::EV_CARBOOM) == 0, "car explosion reaches the others");
        CHECK(count(ch, mp::EV_CARSPAWN) == 1 && count(cb, mp::EV_CARSPAWN) == 1 && count(ca, mp::EV_CARSPAWN) == 0, "a spawned car reaches the others (relayed by the host)");
        for (int i = 0; i < cb.nEvents; ++i) {
            const mp::Event& e = cb.events[i];
            if (e.type == mp::EV_CARHIT) CHECK(e.tool == 2 && fabsf(e.fwd[0] - 16.5f) < 1e-4f && fabsf(e.fwd[1] - 34) < 1e-4f && e.fwd[2] == 1, "car hit details");
            if (e.type == mp::EV_CARBOOM) CHECK(e.tool == 2 && fabsf(e.eye[2] + 31) < 1e-4f && e.id == ca.myId, "explosion details");
            if (e.type == mp::EV_CARSPAWN) CHECK(e.tool == 1 && fabsf(e.eye[0] + 32) < 1e-4f && fabsf(e.eye[1] - 2.25f) < 1e-4f && fabsf(e.eye[2] + 64) < 1e-4f && fabsf(e.fwd[0] - 0.26f) < 1e-4f, "spawn details (template, position, yaw)");
        }
        cb.setLocalCar(-1, 0, pos, q, vel, 0);
        ca.setLocalCar(-1, 0, pos, q, vel, 0);
        run(trio, 3, 0.4);
        CHECK(cb.player(ca.myId)->car == -1, "leaving the car is seen");
        for (mp::Session* s : trio) s->stop(gNow);
    }

    if (failures) { printf("%d multiplayer check(s) failed\n", failures); return 1; }
    printf("multiplayer checks passed\n");
    return 0;
}
