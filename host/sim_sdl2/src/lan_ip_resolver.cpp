#include "lan_ip_resolver.hpp"

#include <arpa/inet.h>
#include <cstdint>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

namespace sim {

namespace {

bool parse_ipv4_host_order(std::string_view ip, uint32_t& out_host) {
    if (ip.empty() || ip.size() >= INET_ADDRSTRLEN) {
        return false;
    }
    char buf[INET_ADDRSTRLEN]{};
    ip.copy(buf, ip.size());
    in_addr addr{};
    if (inet_pton(AF_INET, buf, &addr) != 1) {
        return false;
    }
    out_host = ntohl(addr.s_addr);
    return true;
}

bool is_link_local_ipv4(uint32_t host_ip) {
    return ((host_ip >> 16) & 0xFFFFU) == 0xA9FEU; // 169.254.0.0/16
}

int score_candidate(const InterfaceCandidate& c) {
    if (!c.is_up || c.is_loopback || is_virtual_ifname(c.name) || !is_valid_non_loopback_ipv4(c.ipv4)) {
        return -1;
    }
    uint32_t h = 0;
    if (!parse_ipv4_host_order(c.ipv4, h)) {
        return -1;
    }
    if (is_rfc1918_ipv4(c.ipv4)) {
        const uint8_t b0 = static_cast<uint8_t>((h >> 24) & 0xFFU);
        if (b0 == 192) return 40;
        if (b0 == 10) return 35;
        return 30; // 172.16-31
    }
    if (!is_link_local_ipv4(h)) {
        return 20; // Other routable / non-link-local IPv4
    }
    return 10; // Link-local fallback before 127.0.0.1
}

} // namespace

bool is_virtual_ifname(std::string_view name) {
    if (name == "lo") {
        return true;
    }
    static constexpr std::string_view kVirtualPrefixes[] = {
        "docker", "br-", "veth", "virbr", "tun", "tap"
    };
    for (std::string_view p : kVirtualPrefixes) {
        if (name.rfind(p, 0) == 0) {
            return true;
        }
    }
    return false;
}

bool is_valid_non_loopback_ipv4(std::string_view ip) {
    uint32_t h = 0;
    if (!parse_ipv4_host_order(ip, h)) {
        return false;
    }
    if (h == 0U || h == 0xFFFFFFFFU) {
        return false;
    }
    const uint8_t first_octet = static_cast<uint8_t>((h >> 24) & 0xFFU);
    return first_octet != 127U;
}

bool is_rfc1918_ipv4(std::string_view ip) {
    uint32_t h = 0;
    if (!parse_ipv4_host_order(ip, h)) {
        return false;
    }
    const uint8_t b0 = static_cast<uint8_t>((h >> 24) & 0xFFU);
    const uint8_t b1 = static_cast<uint8_t>((h >> 16) & 0xFFU);
    if (b0 == 10U) return true;
    if (b0 == 172U && b1 >= 16U && b1 <= 31U) return true;
    if (b0 == 192U && b1 == 168U) return true;
    return false;
}

std::string select_best_lan_ipv4(std::span<const InterfaceCandidate> candidates) {
    int best_score = -1;
    std::string best_ip;
    for (const auto& c : candidates) {
        const int s = score_candidate(c);
        if (s > best_score) {
            best_score = s;
            best_ip = c.ipv4;
        }
    }
    return best_score >= 0 ? best_ip : std::string("127.0.0.1");
}
} // namespace sim
