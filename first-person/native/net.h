// Minimal non-blocking UDP for multiplayer (POSIX; the same code runs on
// Android and in the desktop tests). IPv4 only: phones on one Wi-Fi network,
// on one phone's hotspot, or in one ZeroTier/Tailscale virtual network. Online
// play through a relay server is relay.h on top of this.
#pragma once
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

namespace net {

struct Addr {
    uint32_t ip = 0;    // network byte order
    uint16_t port = 0;  // host byte order
    bool operator==(const Addr& o) const { return ip == o.ip && port == o.port; }
    bool valid() const { return ip != 0 && port != 0; }
};

inline void format(const Addr& a, char* out, int n) {
    const uint8_t* b = (const uint8_t*)&a.ip;
    snprintf(out, n, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
}

// "192.168.1.5" -> ip (network order), 0 if malformed.
inline uint32_t parseIp(const char* s) {
    in_addr a;
    return inet_pton(AF_INET, s, &a) == 1 ? a.s_addr : 0;
}

struct Socket {
    int fd = -1;
    int lastError = 0;

    bool open(uint16_t port) {
        close();
        fd = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0) { lastError = errno; return false; }
        int one = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
        int flags = fcntl(fd, F_GETFL, 0);
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        sockaddr_in sa;
        memset(&sa, 0, sizeof sa);
        sa.sin_family = AF_INET;
        sa.sin_port = htons(port);
        sa.sin_addr.s_addr = htonl(INADDR_ANY);
        if (::bind(fd, (sockaddr*)&sa, sizeof sa) != 0) { lastError = errno; close(); return false; }
        return true;
    }
    void close() { if (fd >= 0) ::close(fd); fd = -1; }
    bool isOpen() const { return fd >= 0; }

    bool send(const Addr& to, const void* data, int n) {
        // (lastError keeps the reason of the last failed send for the status line.)
        if (fd < 0) return false;
        sockaddr_in sa;
        memset(&sa, 0, sizeof sa);
        sa.sin_family = AF_INET;
        sa.sin_port = htons(to.port);
        sa.sin_addr.s_addr = to.ip;
        if (::sendto(fd, data, (size_t)n, 0, (sockaddr*)&sa, sizeof sa) == n) return true;
        lastError = errno;
        return false;
    }
    // Bytes received, 0 when nothing is waiting.
    int recv(Addr& from, void* buf, int cap) {
        if (fd < 0) return 0;
        sockaddr_in sa;
        socklen_t sl = sizeof sa;
        ssize_t n = ::recvfrom(fd, buf, (size_t)cap, 0, (sockaddr*)&sa, &sl);
        if (n <= 0) return 0;
        from.ip = sa.sin_addr.s_addr;
        from.port = ntohs(sa.sin_port);
        return (int)n;
    }
};

// IPv4 addresses and broadcast addresses of the up, non-loopback interfaces
// that can reach other phones, best first: Wi-Fi and hotspot (wlan0, ap0,
// swlan0, softap0), then other, then VPN tunnels last (tun0 is how ZeroTier and
// Tailscale appear on Android; phones in the same virtual network reach each
// other through it from anywhere). Mobile data (rmnet, ccmni, ...) is left out:
// another phone can never reach it, and showing such an address made joins
// fail. SIOCGIFCONF works on every Android version, unlike getifaddrs (API 24+).
struct Iface { uint32_t ip, broadcast; char name[IFNAMSIZ]; int rank; };

inline bool startsWith(const char* s, const char* p) { return strncmp(s, p, strlen(p)) == 0; }

const int kVpnRank = 2;

// 0 Wi-Fi / hotspot / Ethernet, 1 other, kVpnRank virtual network, -1 unusable.
inline int ifaceRank(const char* name) {
    static const char* const local[] = {"wlan", "ap", "swlan", "softap", "eth", "wigig", "p2p", "rndis", "usb", "bt-pan"};
    static const char* const vpn[] = {"tun", "zt", "tailscale", "wg"};
    static const char* const never[] = {"rmnet", "ccmni", "pdp", "clat", "v4-", "ppp", "dummy", "radio",
                                        "rev_rmnet", "ipsec", "ims", "seth", "veth", "ccemni", "rmnet_data"};
    for (const char* p : never) if (startsWith(name, p)) return -1;
    for (const char* p : local) if (startsWith(name, p)) return 0;
    for (const char* p : vpn) if (startsWith(name, p)) return kVpnRank;
    return 1;
}

inline int interfaces(Iface* out, int cap) {
    int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return 0;
    char buf[2048];
    ifconf ifc;
    ifc.ifc_len = sizeof buf;
    ifc.ifc_buf = buf;
    int n = 0;
    if (ioctl(fd, SIOCGIFCONF, &ifc) == 0) {
        for (char* p = buf; p < buf + ifc.ifc_len && n < cap; p += sizeof(ifreq)) {
            ifreq* r = (ifreq*)p;
            if (r->ifr_addr.sa_family != AF_INET) continue;
            int rank = ifaceRank(r->ifr_name);
            if (rank < 0) continue;
            uint32_t ip = ((sockaddr_in*)&r->ifr_addr)->sin_addr.s_addr;
            ifreq q;
            memcpy(&q, r, sizeof q);
            if (ioctl(fd, SIOCGIFFLAGS, &q) != 0) continue;
            if (!(q.ifr_flags & IFF_UP) || (q.ifr_flags & IFF_LOOPBACK)) continue;
            uint32_t bc = 0;
            memcpy(&q, r, sizeof q);
            if (ioctl(fd, SIOCGIFBRDADDR, &q) == 0) bc = ((sockaddr_in*)&q.ifr_broadaddr)->sin_addr.s_addr;
            if (!bc) bc = ip | htonl(0xff);  // assume a /24
            Iface f;
            f.ip = ip;
            f.broadcast = bc;
            strncpy(f.name, r->ifr_name, IFNAMSIZ - 1);
            f.name[IFNAMSIZ - 1] = 0;
            f.rank = rank;
            // Insert sorted by rank (stable).
            int at = n;
            while (at > 0 && out[at - 1].rank > rank) { out[at] = out[at - 1]; --at; }
            out[at] = f;
            ++n;
        }
    }
    ::close(fd);
    return n;
}

}  // namespace net
