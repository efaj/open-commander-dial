#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace sim {

struct InterfaceCandidate {
    std::string name;
    std::string ipv4;
    bool is_up{false};
    bool is_loopback{false};
};

bool is_virtual_ifname(std::string_view name);
bool is_valid_non_loopback_ipv4(std::string_view ip);
bool is_rfc1918_ipv4(std::string_view ip);
std::string select_best_lan_ipv4(std::span<const InterfaceCandidate> candidates);
std::vector<InterfaceCandidate> collect_system_ipv4_interfaces();
bool has_non_loopback_ipv4_nic();
std::string probe_outbound_route_ipv4();
std::string resolve_lan_ipv4();

} // namespace sim
