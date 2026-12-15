#include "headless_pod_harness.hpp"
#include "lan_ip_resolver.hpp"
#include "posix_ws_server.hpp"
#include "web/json_bridge.hpp"

#include <arpa/inet.h>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>
#include <zlib.h>

using namespace test_harness;

namespace {

std::string gzip_decompress(const uint8_t* data, size_t len) {
    z_stream zs{};
    assert(inflateInit2(&zs, 16 + MAX_WBITS) == Z_OK);
    zs.next_in = const_cast<Bytef*>(data);
    zs.avail_in = static_cast<uInt>(len);
    std::string out;
    char buf[4096];
    int rc = Z_OK;
    do {
        zs.next_out = reinterpret_cast<Bytef*>(buf);
        zs.avail_out = sizeof(buf);
        rc = inflate(&zs, 0);
        if (out.size() < zs.total_out) {
            out.append(buf, zs.total_out - out.size());
        }
    } while (rc == Z_OK);
    assert(rc == Z_STREAM_END);
    inflateEnd(&zs);
    return out;
}

int connect_nonblocking_with_pump(const char* ip, uint16_t port, HeadlessPod& pod) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    assert(fd >= 0);
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    const int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    assert(inet_pton(AF_INET, ip, &addr.sin_addr) == 1);

    const int rc = connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    if (rc < 0) {
        for (int i = 0; i < 20; ++i) {
            pod.advance_time_ms(20);
            pollfd pfd{fd, POLLOUT, 0};
            if (poll(&pfd, 1, 0) > 0) {
                int err = 0;
                socklen_t elen = sizeof(err);
                getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &elen);
                assert(err == 0);
                break;
            }
        }
    }
    return fd;
}

void send_raw_pump(int fd, const void* data, size_t len, HeadlessPod& pod) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    size_t sent = 0;
    while (sent < len) {
        const ssize_t n = send(fd, p + sent, len - sent, MSG_NOSIGNAL);
        if (n > 0) {
            sent += static_cast<size_t>(n);
        } else {
            pod.advance_time_ms(20);
        }
    }
}

std::string recv_until_eof_pump(int fd, HeadlessPod& pod) {
    std::string out;
    char tmp[2048];
    for (int i = 0; i < 40; ++i) {
        pod.advance_time_ms(20);
        const ssize_t n = recv(fd, tmp, sizeof(tmp), 0);
        if (n > 0) {
            out.append(tmp, static_cast<size_t>(n));
        } else if (n == 0) {
            break;
        }
    }
    return out;
}

struct WsClient {
    int fd{-1};
    std::vector<uint8_t> rx;
};

WsClient ws_connect_pump(const char* ip, uint16_t port, std::string_view path, HeadlessPod& pod) {
    WsClient c;
    c.fd = connect_nonblocking_with_pump(ip, port, pod);
    std::string req = "GET ";
    req += path;
    req += " HTTP/1.1\r\nHost: ";
    req += ip;
    req += ":";
    req += std::to_string(port);
    req += "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
           "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n";
    send_raw_pump(c.fd, req.data(), req.size(), pod);

    std::string hdr;
    uint8_t tmp[2048];
    for (int i = 0; i < 40; ++i) {
        pod.advance_time_ms(20);
        const ssize_t n = recv(c.fd, tmp, sizeof(tmp), 0);
        if (n > 0) {
            c.rx.insert(c.rx.end(), tmp, tmp + n);
            std::string_view view(reinterpret_cast<const char*>(c.rx.data()), c.rx.size());
            const size_t pos = view.find("\r\n\r\n");
            if (pos != std::string_view::npos) {
                hdr = std::string(view.substr(0, pos));
                c.rx.erase(c.rx.begin(), c.rx.begin() + static_cast<ptrdiff_t>(pos + 4));
                break;
            }
        }
    }
    assert(hdr.find("101 Switching Protocols") != std::string::npos);
    return c;
}

bool ws_recv_frame_pump(WsClient& c, HeadlessPod& pod, uint8_t& out_opcode, std::string& out_payload) {
    for (int i = 0; i < 50; ++i) {
        if (c.rx.size() >= 2) {
            const uint8_t opcode = c.rx[0] & 0x0FU;
            uint64_t plen = c.rx[1] & 0x7FU;
            size_t pos = 2;
            if (plen == 126) {
                if (c.rx.size() >= 4) {
                    plen = (static_cast<uint64_t>(c.rx[2]) << 8) | c.rx[3];
                    pos = 4;
                } else {
                    pos = 999999;
                }
            }
            if (c.rx.size() >= pos + plen) {
                out_opcode = opcode;
                out_payload.assign(reinterpret_cast<const char*>(c.rx.data() + pos), static_cast<size_t>(plen));
                c.rx.erase(c.rx.begin(), c.rx.begin() + static_cast<ptrdiff_t>(pos + plen));
                return true;
            }
        }
        pod.advance_time_ms(20);
        uint8_t tmp[2048];
        const ssize_t n = recv(c.fd, tmp, sizeof(tmp), 0);
        if (n > 0) {
            c.rx.insert(c.rx.end(), tmp, tmp + n);
        }
    }
    return false;
}

void advance_and_drain(WsClient& c, HeadlessPod& pod, uint32_t total_ms) {
    uint8_t tmp[4096];
    for (uint32_t t = 0; t < total_ms; t += 20) {
        pod.advance_time_ms(20);
        for (;;) {
            const ssize_t n = recv(c.fd, tmp, sizeof(tmp), 0);
            if (n <= 0) break;
            c.rx.insert(c.rx.end(), tmp, tmp + n);
        }
    }
}

void ws_send_masked_text(WsClient& c, std::string_view text, HeadlessPod& pod) {
    std::vector<uint8_t> frame;
    frame.push_back(0x81U);
    if (text.size() < 126) {
        frame.push_back(static_cast<uint8_t>(0x80U | text.size()));
    } else {
        frame.push_back(0x80U | 126U);
        frame.push_back(static_cast<uint8_t>((text.size() >> 8) & 0xFFU));
        frame.push_back(static_cast<uint8_t>(text.size() & 0xFFU));
    }
    const uint8_t mask[4]{0x37, 0xFA, 0x21, 0x3D};
    frame.insert(frame.end(), mask, mask + 4);
    for (size_t i = 0; i < text.size(); ++i) {
        frame.push_back(static_cast<uint8_t>(text[i]) ^ mask[i % 4]);
    }
    send_raw_pump(c.fd, frame.data(), frame.size(), pod);
}

void parse_qr_url(std::string_view qr, std::string& out_host, uint16_t& out_port, std::string& out_pin) {
    assert(qr.rfind("http://", 0) == 0);
    std::string_view rest = qr.substr(7);
    const size_t slash = rest.find('/');
    assert(slash != std::string_view::npos);
    std::string_view hostport = rest.substr(0, slash);
    const size_t colon = hostport.find(':');
    assert(colon != std::string_view::npos);
    out_host = std::string(hostport.substr(0, colon));
    out_port = static_cast<uint16_t>(std::atoi(std::string(hostport.substr(colon + 1)).c_str()));
    const size_t q = rest.find("?pin=", slash);
    assert(q != std::string_view::npos);
    out_pin = std::string(rest.substr(q + 5));
}

} // namespace

static void test_lan_interface_filtering() {
    assert(sim::is_virtual_ifname("lo"));
    assert(sim::is_virtual_ifname("docker0"));
    assert(sim::is_virtual_ifname("br-123456"));
    assert(sim::is_virtual_ifname("veth9a8b"));
    assert(sim::is_virtual_ifname("virbr0"));
    assert(sim::is_virtual_ifname("tun0"));
    assert(sim::is_virtual_ifname("tap1"));
    assert(!sim::is_virtual_ifname("wlan0"));
    assert(!sim::is_virtual_ifname("eth0"));

    assert(!sim::is_valid_non_loopback_ipv4("127.0.0.1"));
    assert(!sim::is_valid_non_loopback_ipv4("127.0.1.1"));
    assert(!sim::is_valid_non_loopback_ipv4("0.0.0.0"));
    assert(sim::is_valid_non_loopback_ipv4("192.168.1.42"));
    assert(sim::is_rfc1918_ipv4("192.168.1.42"));
    assert(sim::is_rfc1918_ipv4("10.0.0.5"));
    assert(sim::is_rfc1918_ipv4("172.16.0.10"));
    assert(sim::is_rfc1918_ipv4("172.31.255.1"));
    assert(!sim::is_rfc1918_ipv4("172.32.0.1"));

    const sim::InterfaceCandidate mixed[] = {
        {"lo", "127.0.0.1", true, true},
        {"docker0", "172.17.0.1", true, false},
        {"veth0", "169.254.1.2", true, false},
        {"eth1", "10.0.0.9", false, false}, // down
        {"wlan0", "192.168.1.77", true, false},
    };
    assert(sim::select_best_lan_ipv4(mixed) == "192.168.1.77");

    const sim::InterfaceCandidate only_loopback[] = {
        {"lo", "127.0.0.1", true, true},
        {"docker0", "172.17.0.1", true, false},
    };
    assert(sim::select_best_lan_ipv4(only_loopback) == "127.0.0.1");

    const std::string live_ip = sim::resolve_lan_ipv4();
    if (sim::has_non_loopback_ipv4_nic()) {
        assert(sim::is_valid_non_loopback_ipv4(live_ip));
        std::printf("Live resolve_lan_ipv4() -> %s (non-loopback LAN verified)\n", live_ip.c_str());
    } else {
        assert(live_ip == "127.0.0.1");
        std::printf("Live resolve_lan_ipv4() -> 127.0.0.1 (isolated lo-only netns fallback)\n");
    }
}

static void test_scenario_5_qr_and_ws_e2e() {
    HeadlessPod pod(60000ULL);
    auto& p1 = pod.add_node(0, 360, 4279, true, true, true);
    pod.add_node(1, 360, 4279, false, true, true);
    pod.add_node(2, 240, 4279, false, true, false);
    pod.add_node(3, 240, 4279, false, false, false);

    sim::PosixWsServer ws_srv;
    assert(ws_srv.start(0));
    const uint16_t port = ws_srv.bound_port();
    assert(port > 0);

    const bool has_lan_nic = sim::has_non_loopback_ipv4_nic();
    const std::string adv_ip = has_lan_nic ? sim::resolve_lan_ipv4() : std::string("192.168.88.42");
    char base_url[96];
    std::snprintf(base_url, sizeof(base_url), "http://%s:%u/", adv_ip.c_str(), port);
    p1.ui.set_join_url(base_url);

    // Pump WS server on every virtual tick inside HeadlessPod
    pod.on_tick = [&](uint64_t now_ms, bool mesh_changed) {
        const bool ws_mut = ws_srv.poll_once(p1.engine, p1.hal.capabilities(), now_ms);
        if (ws_mut || mesh_changed) {
            ws_srv.broadcast_state(p1.engine, now_ms);
        }
        ws_srv.broadcast_logs(p1.engine);
    };

    // Open POD/QR view via bottom-right dock pill (r=76%, clock=151 deg)
    pod.tap_polar(0, 76.0f, 151.0f);
    assert(p1.ui.screen_mode() == ui::ScreenMode::PodQr);

    const std::string_view qr = p1.ui.current_qr_url();
    assert(!qr.empty());
    assert(qr.find("127.0.0.1") == std::string_view::npos);
    assert(qr.find("localhost") == std::string_view::npos);

    std::string parsed_host;
    uint16_t parsed_port = 0;
    std::string parsed_pin;
    parse_qr_url(qr, parsed_host, parsed_port, parsed_pin);
    assert(parsed_host == adv_ip);
    assert(parsed_port == port);
    assert(parsed_pin == "4279");

    // Connect directly to parsed_host on real LAN, or 127.0.0.1 if inside isolated lo-only container
    const char* connect_ip = has_lan_nic ? parsed_host.c_str() : "127.0.0.1";

    // 1. Verify GET / returns valid gzipped HTML <= 16384 B
    {
        const int hfd = connect_nonblocking_with_pump(connect_ip, parsed_port, pod);
        const std::string req = "GET / HTTP/1.1\r\nHost: " + parsed_host + "\r\nConnection: close\r\n\r\n";
        send_raw_pump(hfd, req.data(), req.size(), pod);
        const std::string resp = recv_until_eof_pump(hfd, pod);
        close(hfd);

        const size_t body_pos = resp.find("\r\n\r\n");
        assert(body_pos != std::string::npos);
        assert(resp.substr(0, body_pos).find("Content-Encoding: gzip") != std::string::npos);
        const std::string body = resp.substr(body_pos + 4);
        assert(body.size() <= 16384);
        const std::string html = gzip_decompress(reinterpret_cast<const uint8_t*>(body.data()), body.size());
        assert(html.find("Commander Dial") != std::string::npos);
    }

    // 2. Verify wrong PIN is rejected with WS close code 4003
    {
        WsClient bad = ws_connect_pump(connect_ip, parsed_port, "/ws?pin=1111", pod);
        uint8_t op = 0;
        std::string payload;
        assert(ws_recv_frame_pump(bad, pod, op, payload));
        assert(op == 0x8 && payload.size() >= 2);
        const uint16_t code = static_cast<uint16_t>((static_cast<uint8_t>(payload[0]) << 8) |
                                                    static_cast<uint8_t>(payload[1]));
        assert(code == 4003);
        close(bad.fd);
    }

    // 3. Connect WS with parsed QR PIN, verify live turn clock + Host spin -> JSON push
    WsClient phone = ws_connect_pump(connect_ip, parsed_port, "/ws?pin=" + parsed_pin, pod);
    uint8_t op = 0;
    std::string msg;
    assert(ws_recv_frame_pump(phone, pod, op, msg));
    assert(op == 0x1 && msg.find("\"pod_id\":4279") != std::string::npos);

    // Return Host to MainLife and advance +3000ms + spin -3 (40 -> 37)
    p1.ui.set_screen_mode(ui::ScreenMode::MainLife, pod.now_ms());
    advance_and_drain(phone, pod, 3000);
    pod.inject_encoder(0, -3, 20);
    advance_and_drain(phone, pod, 40);

    bool saw_spin = false;
    for (int tries = 0; tries < 200; ++tries) {
        if (!ws_recv_frame_pump(phone, pod, op, msg)) break;
        if (op == 0x1 && msg.find("\"life\":37") != std::string::npos) {
            saw_spin = true;
            assert(msg.find("\"live_sec\":3") != std::string::npos);
            break;
        }
    }
    assert(saw_spin);

    // 4. Phone claims Seat 4 (seat=3): set life=26 and cmd=5 (auto-life -> 21) -> all 4 dials converge
    ws_send_masked_text(phone, R"({"op":"set","seat":3,"field":"life","sub":0,"val":26})", pod);
    ws_send_masked_text(phone, R"({"op":"set","seat":3,"field":"cmd","sub":0,"val":5})", pod);
    advance_and_drain(phone, pod, 80);

    for (size_t i = 0; i < 4; ++i) {
        assert(pod.node(i).engine.seat_life(0) == 37);
        assert(pod.node(i).engine.seat_life(3) == 21);
        assert(pod.node(i).engine.cmd_damage(3, 0).primary == 5);
    }

    // 5. Peer P2 rolls D20 -> Host records in GameEventLog and pushes structured incremental WS {"op":"log",...} <= 128 B
    const uint8_t p2_roll = pod.node(1).engine.trigger_rng(1, core::RngKind::D20, 0x7777U, pod.now_ms());
    advance_and_drain(phone, pod, 60);
    bool saw_roll_log = false;
    const std::string new_pat = "\"new\":" + std::to_string(p2_roll);
    for (int tries = 0; tries < 400; ++tries) {
        if (!ws_recv_frame_pump(phone, pod, op, msg)) break;
        if (op == 0x1 && msg.find("\"op\":\"log\"") != std::string::npos) {
            assert(msg.size() <= web::kMaxWsLogJsonSize);
            if (msg.find("\"kind\":10") != std::string::npos &&
                msg.find("\"actor\":1") != std::string::npos &&
                msg.find("\"sub\":20") != std::string::npos &&
                msg.find(new_pat) != std::string::npos) {
                saw_roll_log = true;
                break;
            }
        }
    }
    assert(saw_roll_log);

    // 6. Generate > 40 events and verify GET /api/log PIN guard & pagination across 2 pages
    for (int k = 0; k < 42; ++k) {
        p1.engine.trigger_rng(0, core::RngKind::D6, static_cast<uint32_t>(k + 1), pod.now_ms() + 10);
        advance_and_drain(phone, pod, 20);
    }
    {
        const int hfd = connect_nonblocking_with_pump(connect_ip, parsed_port, pod);
        const std::string req = "GET /api/log?since=0&limit=32 HTTP/1.1\r\nHost: " + parsed_host +
                                "\r\nConnection: close\r\n\r\n";
        send_raw_pump(hfd, req.data(), req.size(), pod);
        const std::string resp = recv_until_eof_pump(hfd, pod);
        close(hfd);
        assert(resp.find("403 Forbidden") != std::string::npos);
    }
    {
        const int hfd = connect_nonblocking_with_pump(connect_ip, parsed_port, pod);
        const std::string req = "GET /api/log?since=0&limit=32&pin=4279 HTTP/1.1\r\nHost: " + parsed_host +
                                "\r\nConnection: close\r\n\r\n";
        send_raw_pump(hfd, req.data(), req.size(), pod);
        const std::string resp = recv_until_eof_pump(hfd, pod);
        close(hfd);
        const size_t bp = resp.find("\r\n\r\n");
        assert(bp != std::string::npos);
        const std::string p1_body = resp.substr(bp + 4);
        assert(p1_body.size() < 4096);
        assert(p1_body.find("\"has_more\":true") != std::string::npos);
        const size_t nsp = p1_body.find("\"next_since\":");
        assert(nsp != std::string::npos);
        const uint32_t next_since = static_cast<uint32_t>(std::atoi(p1_body.c_str() + nsp + 13));
        assert(next_since > 0);

        const int hfd2 = connect_nonblocking_with_pump(connect_ip, parsed_port, pod);
        const std::string req2 = "GET /api/log?since=" + std::to_string(next_since) +
                                 "&limit=32&pin=4279 HTTP/1.1\r\nHost: " + parsed_host +
                                 "\r\nConnection: close\r\n\r\n";
        send_raw_pump(hfd2, req2.data(), req2.size(), pod);
        const std::string resp2 = recv_until_eof_pump(hfd2, pod);
        close(hfd2);
        const size_t bp2 = resp2.find("\r\n\r\n");
        assert(bp2 != std::string::npos);
        const std::string p2_body = resp2.substr(bp2 + 4);
        assert(p2_body.find("\"has_more\":false") != std::string::npos);
        assert(p2_body.find("\"id\":") != std::string::npos);
    }

    close(phone.fd);
    ws_srv.stop();
    std::printf("Scenario 5 (Non-Loopback QR + HTTP/WS PIN Auth + 4-Dial Convergence): PASSED\n");
}

int main() {
    test_lan_interface_filtering();
    test_scenario_5_qr_and_ws_e2e();
    std::printf("test_qr_ws_e2e: ALL PASSED\n");
    return 0;
}
