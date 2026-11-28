// Delivery check of the public MQTT brokers (broker.h), for choosing broker::gHosts:
// host -> player at game rates (a full 8-player room is ~140 messages/s from the host).
// Build: c++ -std=c++17 tools/check_brokers.cpp -lpthread; run: check_brokers [broker ...]
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "../native/mp.h"

static double now0() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

static const int kRates[] = {40, 160};
int main(int argc, char** argv) {
    static broker::Host list[8];
    int nl = 0;
    for (int i = 1; i < argc && nl < 3; ++i) list[nl++] = {argv[i], 1883};
    if (nl) { for (int i = 0; i < 4; ++i) broker::gHosts[i] = i < nl ? list[i] : broker::Host{nullptr, 0}; }
    for (int bi = 0; bi < 3 && broker::gHosts[bi].name; ++bi) {
        for (int rate : kRates) {
            broker::Link h, p;
            broker::gHosts[3] = {nullptr, 0};
            // Force the broker: only this one listed first.
            broker::Host saved[4];
            memcpy(saved, broker::gHosts, sizeof saved);
            broker::gHosts[0] = saved[bi];
            broker::gHosts[1] = {nullptr, 0};
            broker::gHosts[2] = {nullptr, 0};
            h.open(nullptr, now0());
            double t0 = now0();
            while (!h.ready() && now0() - t0 < 8) { h.pump(now0()); uint32_t f; char b[800]; h.recv(&f, b, sizeof b); usleep(5000); }
            p.open(h.code, now0());
            while (!p.ready() && now0() - t0 < 12) { p.pump(now0()); uint32_t f; char b[800]; p.recv(&f, b, sizeof b); usleep(5000); }
            memcpy(broker::gHosts, saved, sizeof saved);
            if (!h.ready() || !p.ready()) { printf("%-20s connect failed (%s %s)\n", saved[bi].name, h.error, p.error); continue; }
            int sent = 0, got = 0;
            double start = now0(), next = start;
            char payload[200];
            memset(payload, 'x', sizeof payload);
            while (now0() - start < 5.0) {
                double n = now0();
                if (n >= next) { h.send(p.myPeer, payload, sizeof payload); ++sent; next += 1.0 / rate; }
                h.pump(n); p.pump(n);
                uint32_t f; char b[800];
                while (p.recv(&f, b, sizeof b) > 0) ++got;
                while (h.recv(&f, b, sizeof b) > 0) {}
                usleep(2000);
            }
            double tail = now0();
            while (now0() - tail < 1.0) { uint32_t f; char b[800]; while (p.recv(&f, b, sizeof b) > 0) ++got; h.pump(now0()); p.pump(now0()); usleep(5000); }
            printf("%-20s %2d msg/s: sent %3d got %3d (%.0f%%) host state %d player state %d\n", saved[bi].name, rate, sent, got, 100.0 * got / sent, h.state, p.state);
            h.close(); p.close();
        }
    }
    return 0;
}
