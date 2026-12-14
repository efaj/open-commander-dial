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

std::vector<InterfaceCandidate> collect_system_ipv4_interfaces() {
    std::vector<InterfaceCandidate> out;
    ifaddrs* ifa_list = nullptr;
    if (getifaddrs(&ifa_list) != 0 || ifa_list == nullptr) {
        return out;
    }
    for (ifaddrs* ifa = ifa_list; ifa != nullptr; ifa = ifa->ifa_next) {
        if (ifa->ifa_addr == nullptr || ifa->ifa_addr->sa_family != AF_INET || ifa->ifa_name == nullptr) {
            continue;
        }
        char ip_buf[INET_ADDRSTRLEN]{};
        const auto* sin = reinterpret_cast<const sockaddr_in*>(ifa->ifa_addr);
        if (inet_ntop(AF_INET, &sin->sin_addr, ip_buf, sizeof(ip_buf)) == nullptr) {
            continue;
        }
        InterfaceCandidate c{};
        c.name = ifa->ifa_name;
        c.ipv4 = ip_buf;
        c.is_up = (ifa->ifa_flags & IFF_UP) != 0U;
        c.is_loopback = (ifa->ifa_flags & IFF_LOOPBACK) != 0U;
        out.push_back(std::move(c));
    }
    freeifaddrs(ifa_list);
    return out;
}

bool has_non_loopback_ipv4_nic() {
    const auto ifaces = collect_system_ipv4_interfaces();
    for (const auto& c : ifaces) {
        if (c.is_up && !c.is_loopback && !is_virtual_ifname(c.name) && is_valid_non_loopback_ipv4(c.ipv4)) {
            return true;
        }
    }
    return !probe_outbound_route_ipv4().empty();
}

std::string probe_outbound_route_ipv4() {
    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        return {};
    }
    sockaddr_in remote{};
    remote.sin_family = AF_INET;
    remote.sin_port = htons(53);
    inet_pton(AF_INET, "1.1.1.1", &remote.sin_addr);

    std::string result;
    if (connect(fd, reinterpret_cast<const sockaddr*>(&remote), sizeof(remote)) == 0) {
        sockaddr_in local{};
        socklen_t len = sizeof(local);
        if (getsockname(fd, reinterpret_cast<sockaddr*>(&local), &len) == 0) {
            char ip_buf[INET_ADDRSTRLEN]{};
            if (inet_ntop(AF_INET, &local.sin_addr, ip_buf, sizeof(ip_buf)) != nullptr) {
                if (is_valid_non_loopback_ipv4(ip_buf)) {
                    result = ip_buf;
                }
            }
        }
    }
    close(fd);
    return result;
}

std::string resolve_lan_ipv4() {
    const std::string probed = probe_outbound_route_ipv4();
    const auto ifaces = collect_system_ipv4_interfaces();
    if (!probed.empty()) {
        // Avoid advertising a VPN/docker virtual adapter IP if a real LAN interface exists
        bool probed_is_virtual_only = false;
        bool probed_has_real_iface = false;
        for (const auto& c : ifaces) {
            if (c.ipv4 == probed) {
                if (is_virtual_ifname(c.name)) {
                    probed_is_virtual_only = true;
                } else {
                    probed_has_real_iface = true;
                }
            }
        }
        if (!probed_is_virtual_only || probed_has_real_iface) {
            return probed;
        }
    }
    return select_best_lan_ipv4(ifaces);
}

} // namespace sim
