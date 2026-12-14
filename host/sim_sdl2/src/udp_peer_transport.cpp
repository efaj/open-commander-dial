#include "udp_peer_transport.hpp"

#include <arpa/inet.h>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

namespace sim {

namespace {
constexpr const char* kMulticastAddr = "239.255.44.44";
} // namespace

UdpPeerTransport::UdpPeerTransport(uint16_t udp_port) : port_(udp_port) {}

UdpPeerTransport::~UdpPeerTransport() {
    if (fd_ >= 0) {
        close(fd_);
        fd_ = -1;
    }
}

bool UdpPeerTransport::init() {
    fd_ = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd_ < 0) {
        return false;
    }

    int reuse = 1;
    setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
#ifdef SO_REUSEPORT
    setsockopt(fd_, SOL_SOCKET, SO_REUSEPORT, &reuse, sizeof(reuse));
#endif

    const int flags = fcntl(fd_, F_GETFL, 0);
    fcntl(fd_, F_SETFL, flags | O_NONBLOCK);

    sockaddr_in bind_addr{};
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_port = htons(port_);
    bind_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd_, reinterpret_cast<sockaddr*>(&bind_addr), sizeof(bind_addr)) < 0) {
        close(fd_);
        fd_ = -1;
        return false;
    }

    ip_mreq mreq{};
    mreq.imr_multiaddr.s_addr = inet_addr(kMulticastAddr);
    mreq.imr_interface.s_addr = inet_addr("127.0.0.1");
    setsockopt(fd_, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq));

    in_addr loop_if{};
    loop_if.s_addr = inet_addr("127.0.0.1");
    setsockopt(fd_, IPPROTO_IP, IP_MULTICAST_IF, &loop_if, sizeof(loop_if));

    unsigned char loop = 1;
    setsockopt(fd_, IPPROTO_IP, IP_MULTICAST_LOOP, &loop, sizeof(loop));

    return true;
}

bool UdpPeerTransport::broadcast(std::span<const uint8_t> packet) {
    if (fd_ < 0 || packet.empty() || packet.size() > 250) {
        return false;
    }
    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_port = htons(port_);
    dst.sin_addr.s_addr = inet_addr(kMulticastAddr);
    const ssize_t sent = sendto(fd_, packet.data(), packet.size(), 0,
                                reinterpret_cast<const sockaddr*>(&dst), sizeof(dst));
    return sent == static_cast<ssize_t>(packet.size());
}

size_t UdpPeerTransport::poll_receive(std::span<uint8_t> out_buf, uint8_t out_mac[6]) {
    if (fd_ < 0 || out_buf.empty()) {
        return 0;
    }
    sockaddr_in src{};
    socklen_t slen = sizeof(src);
    const ssize_t n = recvfrom(fd_, out_buf.data(), out_buf.size(), 0,
                               reinterpret_cast<sockaddr*>(&src), &slen);
    if (n <= 0) {
        return 0;
    }
    std::memset(out_mac, 0, 6);
    out_mac[0] = 0x02;
    std::memcpy(out_mac + 2, &src.sin_port, 2);
    return static_cast<size_t>(n);
}

} // namespace sim
