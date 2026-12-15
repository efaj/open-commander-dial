#include "posix_ws_server.hpp"
#include "web/json_bridge.hpp"
#include "web/web_assets.hpp"

#include <arpa/inet.h>
#include <cerrno>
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

namespace sim {

namespace {

// Minimal RFC 3174 SHA-1 for RFC 6455 WebSocket handshake
struct Sha1 {
    uint32_t h[5]{0x67452301U, 0xEFCDAB89U, 0x98BADCFEU, 0x10325476U, 0xC3D2E1F0U};
    uint64_t len{0};
    uint8_t buf[64]{};
    size_t idx{0};

    static uint32_t rol(uint32_t v, int b) { return (v << b) | (v >> (32 - b)); }

    void transform(const uint8_t blk[64]) {
        uint32_t w[80]{};
        for (int i = 0; i < 16; ++i) {
            w[i] = (uint32_t(blk[i * 4]) << 24) | (uint32_t(blk[i * 4 + 1]) << 16) |
                   (uint32_t(blk[i * 4 + 2]) << 8) | uint32_t(blk[i * 4 + 3]);
        }
        for (int i = 16; i < 80; ++i) {
            w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; ++i) {
            uint32_t f = 0, k = 0;
            if (i < 20) { f = (b & c) | ((~b) & d); k = 0x5A827999U; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1U; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCU; }
            else { f = b ^ c ^ d; k = 0xCA62C1D6U; }
            const uint32_t tmp = rol(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rol(b, 30); b = a; a = tmp;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }

    void update(const uint8_t* data, size_t n) {
        for (size_t i = 0; i < n; ++i) {
            buf[idx++] = data[i];
            len += 8;
            if (idx == 64) { transform(buf); idx = 0; }
        }
    }

    void finish(uint8_t out[20]) {
        buf[idx++] = 0x80;
        if (idx > 56) {
            while (idx < 64) buf[idx++] = 0;
            transform(buf);
            idx = 0;
        }
        while (idx < 56) buf[idx++] = 0;
        for (int i = 7; i >= 0; --i) {
            buf[idx++] = static_cast<uint8_t>((len >> (i * 8)) & 0xFFU);
        }
        transform(buf);
        for (int i = 0; i < 5; ++i) {
            out[i * 4 + 0] = static_cast<uint8_t>((h[i] >> 24) & 0xFFU);
            out[i * 4 + 1] = static_cast<uint8_t>((h[i] >> 16) & 0xFFU);
            out[i * 4 + 2] = static_cast<uint8_t>((h[i] >> 8) & 0xFFU);
            out[i * 4 + 3] = static_cast<uint8_t>(h[i] & 0xFFU);
        }
    }
};

std::string base64_encode(const uint8_t* data, size_t len) {
    static constexpr char kTbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        const uint32_t b0 = data[i];
        const uint32_t b1 = (i + 1 < len) ? data[i + 1] : 0U;
        const uint32_t b2 = (i + 2 < len) ? data[i + 2] : 0U;
        const uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
        out.push_back(kTbl[(triple >> 18) & 0x3FU]);
        out.push_back(kTbl[(triple >> 12) & 0x3FU]);
        out.push_back((i + 1 < len) ? kTbl[(triple >> 6) & 0x3FU] : '=');
        out.push_back((i + 2 < len) ? kTbl[triple & 0x3FU] : '=');
    }
    return out;
}

std::string ws_accept_key(std::string_view client_key) {
    static constexpr char kGuid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    Sha1 sha;
    sha.update(reinterpret_cast<const uint8_t*>(client_key.data()), client_key.size());
    sha.update(reinterpret_cast<const uint8_t*>(kGuid), sizeof(kGuid) - 1);
    uint8_t digest[20]{};
    sha.finish(digest);
    return base64_encode(digest, 20);
}

bool send_all(int fd, const void* data, size_t len) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    size_t sent = 0;
    int stalls = 0;
    while (sent < len) {
        const ssize_t n = send(fd, p + sent, len - sent, MSG_NOSIGNAL);
        if (n > 0) {
            sent += static_cast<size_t>(n);
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) && stalls < 20) {
            pollfd pfd{fd, POLLOUT, 0};
            (void)poll(&pfd, 1, 5);
            ++stalls;
            continue;
        }
        return false;
    }
    return true;
}

bool parse_uint_query_param(std::string_view target, std::string_view key, uint32_t& out_val) {
    const size_t qm = target.find('?');
    if (qm == std::string_view::npos) {
        return false;
    }
    std::string_view query = target.substr(qm + 1);
    size_t pos = 0;
    while (pos < query.size()) {
        const size_t amp = query.find('&', pos);
        const std::string_view kv = (amp == std::string_view::npos)
                                        ? query.substr(pos)
                                        : query.substr(pos, amp - pos);
        if (kv.size() > key.size() + 1 && kv.rfind(key, 0) == 0 && kv[key.size()] == '=') {
            std::string_view v = kv.substr(key.size() + 1);
            if (v.empty() || v[0] < '0' || v[0] > '9') {
                return false;
            }
            uint32_t acc = 0;
            for (char ch : v) {
                if (ch < '0' || ch > '9') break;
                acc = acc * 10U + static_cast<uint32_t>(ch - '0');
            }
            out_val = acc;
            return true;
        }
        if (amp == std::string_view::npos) break;
        pos = amp + 1;
    }
    return false;
}

bool parse_pin_param(std::string_view target, uint16_t& out_pin) {
    uint32_t acc = 0;
    if (!parse_uint_query_param(target, "pin", acc)) {
        return false;
    }
    out_pin = static_cast<uint16_t>(acc % 10000U);
    return true;
}

char ascii_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

size_t find_ci(std::string_view hay, std::string_view needle) {
    if (needle.empty() || hay.size() < needle.size()) {
        return std::string_view::npos;
    }
    const size_t limit = hay.size() - needle.size();
    for (size_t i = 0; i <= limit; ++i) {
        size_t j = 0;
        while (j < needle.size() && ascii_lower(hay[i + j]) == ascii_lower(needle[j])) {
            ++j;
        }
        if (j == needle.size()) {
            return i;
        }
    }
    return std::string_view::npos;
}

void send_http_json(int fd, const char* body, size_t len) {
    char hdr[256];
    const int hlen = std::snprintf(
        hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nCache-Control: no-cache\r\n"
        "Content-Length: %zu\r\nConnection: close\r\n\r\n",
        len);
    send_all(fd, hdr, static_cast<size_t>(hlen));
    if (len > 0) send_all(fd, body, len);
}

bool check_pin_or_forbid(int& fd, std::string_view target, const core::CommanderEngine& engine) {
    uint16_t provided_pin = 0;
    const bool has_pin = parse_pin_param(target, provided_pin);
    if (engine.pod_id() != 0 && (!has_pin || provided_pin != engine.pod_id())) {
        static constexpr char kForbidden[] =
            "HTTP/1.1 403 Forbidden\r\nContent-Type: application/json\r\nContent-Length: 18\r\n"
            "Connection: close\r\n\r\n{\"error\":\"bad_pin\"}";
        send_all(fd, kForbidden, sizeof(kForbidden) - 1);
        close(fd);
        fd = -1;
        return false;
    }
    return true;
}

size_t parse_content_length(std::string_view headers) {
    size_t content_len = 0;
    const size_t cl_pos = find_ci(headers, "Content-Length:");
    if (cl_pos == std::string_view::npos) return 0;
    size_t vp = cl_pos + 15;
    while (vp < headers.size() && headers[vp] == ' ') ++vp;
    while (vp < headers.size() && headers[vp] >= '0' && headers[vp] <= '9') {
        content_len = content_len * 10U + static_cast<size_t>(headers[vp] - '0');
        ++vp;
    }
    return content_len;
}

} // namespace

PosixWsServer::~PosixWsServer() {
    stop();
}

bool PosixWsServer::start(uint16_t port) {
    stop();
    port_ = port;
    listen_fd_ = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd_ < 0) {
        return false;
    }
    int reuse = 1;
    setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    fcntl(listen_fd_, F_SETFL, fcntl(listen_fd_, F_GETFL, 0) | O_NONBLOCK);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port_);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0 ||
        listen(listen_fd_, 16) < 0) {
        close(listen_fd_);
        listen_fd_ = -1;
        return false;
    }
    sockaddr_in bound{};
    socklen_t blen = sizeof(bound);
    if (getsockname(listen_fd_, reinterpret_cast<sockaddr*>(&bound), &blen) == 0) {
        port_ = ntohs(bound.sin_port);
    }
    return true;
}

void PosixWsServer::stop() {
    for (auto& c : clients_) {
        if (c.fd >= 0) close(c.fd);
    }
    clients_.clear();
    if (listen_fd_ >= 0) {
        close(listen_fd_);
        listen_fd_ = -1;
    }
}

bool PosixWsServer::send_ws_text(int fd, const char* data, size_t len) {
    uint8_t hdr[4]{};
    size_t hlen = 0;
    hdr[0] = 0x81U; // FIN + text frame
    if (len < 126) {
        hdr[1] = static_cast<uint8_t>(len);
        hlen = 2;
    } else {
        hdr[1] = 126U;
        hdr[2] = static_cast<uint8_t>((len >> 8) & 0xFFU);
        hdr[3] = static_cast<uint8_t>(len & 0xFFU);
        hlen = 4;
    }
    return send_all(fd, hdr, hlen) && send_all(fd, data, len);
}

void PosixWsServer::send_ws_close(int fd, uint16_t code) {
    uint8_t frame[4]{
        0x88U, 0x02U,
        static_cast<uint8_t>((code >> 8) & 0xFFU),
        static_cast<uint8_t>(code & 0xFFU)
    };
    (void)send_all(fd, frame, sizeof(frame));
}

void PosixWsServer::broadcast_state(const core::CommanderEngine& engine, uint64_t now_ms) {
    if (listen_fd_ < 0 || clients_.empty()) {
        return;
    }
    char json_buf[3072];
    const size_t n = web::format_state_json(engine, now_ms, json_buf);
    if (n == 0) return;

    for (auto& c : clients_) {
        if (c.is_ws && c.authed && c.fd >= 0) {
            if (!send_ws_text(c.fd, json_buf, n)) {
                close(c.fd);
                c.fd = -1;
            }
        }
    }
}

void PosixWsServer::broadcast_logs(const core::CommanderEngine& engine) {
    const core::GameEventLog* log = engine.event_log();
    if (log == nullptr) {
        return;
    }
    if (engine.game_epoch() != last_log_epoch_) {
        last_log_epoch_ = engine.game_epoch();
        last_log_id_ = 0;
    }
    const uint32_t head = log->head_id();
    if (head == 0 || head <= last_log_id_) {
        return;
    }
    uint32_t cur = std::max<uint32_t>(log->tail_id(), last_log_id_ + 1U);
    char log_buf[web::kMaxWsLogJsonSize];
    while (cur <= head) {
        core::GameLogEntry entry{};
        if (log->get_entry(cur, entry)) {
            const size_t n = web::format_log_entry_ws_json(engine.game_epoch(), entry, log_buf);
            if (n > 0 && listen_fd_ >= 0 && !clients_.empty()) {
                for (auto& c : clients_) {
                    if (c.is_ws && c.authed && c.fd >= 0) {
                        if (!send_ws_text(c.fd, log_buf, n)) {
                            close(c.fd);
                            c.fd = -1;
                        }
                    }
                }
            }
        }
        last_log_id_ = cur;
        ++cur;
    }
}

bool PosixWsServer::handle_ws_upgrade(Client& c, std::string_view req, size_t hdr_end,
                                      std::string_view target, core::CommanderEngine& engine, uint64_t now_ms) {
    const size_t ws_pos = find_ci(req.substr(0, hdr_end), "Sec-WebSocket-Key:");
    size_t kstart = ws_pos + 18;
    while (kstart < hdr_end && req[kstart] == ' ') ++kstart;
    const size_t kend = req.find("\r\n", kstart);
    const std::string accept = ws_accept_key(req.substr(kstart, kend - kstart));

    char resp[256];
    const int rlen = std::snprintf(
        resp, sizeof(resp),
        "HTTP/1.1 101 Switching Protocols\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Accept: %s\r\n\r\n",
        accept.c_str());
    send_all(c.fd, resp, static_cast<size_t>(rlen));

    c.is_ws = true;
    c.rx_buf.erase(c.rx_buf.begin(), c.rx_buf.begin() + static_cast<ptrdiff_t>(hdr_end + 4));

    uint16_t provided_pin = 0;
    const bool has_pin = parse_pin_param(target, provided_pin);
    if (engine.pod_id() != 0 && (!has_pin || provided_pin != engine.pod_id())) {
        c.authed = false;
        send_ws_close(c.fd, 4003);
        close(c.fd);
        c.fd = -1;
        return false;
    }
    c.authed = true;

    char json_buf[3072];
    const size_t n = web::format_state_json(engine, now_ms, json_buf);
    if (n > 0) send_ws_text(c.fd, json_buf, n);
    return false;
}

bool PosixWsServer::handle_api_owner(Client& c, std::string_view req, size_t hdr_end, std::string_view method,
                                     std::string_view target, core::CommanderEngine& engine, uint64_t now_ms) {
    if (!check_pin_or_forbid(c.fd, target, engine)) return false;

    bool mutated = false;
    if (method == "POST") {
        const size_t content_len = parse_content_length(req.substr(0, hdr_end));
        if (content_len > 4096U) {
            static constexpr char kTooBig[] =
                "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
            send_all(c.fd, kTooBig, sizeof(kTooBig) - 1);
            close(c.fd);
            c.fd = -1;
            return false;
        }
        if (req.size() < hdr_end + 4 + content_len) return false;
        core::DeviceOwnerConfig cfg = engine.owner_config();
        if (!web::apply_owner_config_json(cfg, req.substr(hdr_end + 4, content_len))) {
            static constexpr char kBadReq[] =
                "HTTP/1.1 400 Bad Request\r\nContent-Type: application/json\r\nContent-Length: 18\r\n"
                "Connection: close\r\n\r\n{\"error\":\"bad_cfg\"}";
            send_all(c.fd, kBadReq, sizeof(kBadReq) - 1);
            close(c.fd);
            c.fd = -1;
            return false;
        }
        engine.set_owner_config(cfg, now_ms, true);
        if (hal_ != nullptr) hal_->set_battery_trim_mv(engine.owner_config().hw.adc_trim_mv);
        mutated = true;
    }

    char owner_buf[2048];
    const size_t n = web::format_owner_config_json(engine.owner_config(), owner_buf);
    send_http_json(c.fd, owner_buf, n);
    close(c.fd);
    c.fd = -1;
    return mutated;
}

void PosixWsServer::handle_api_diag(Client& c, std::string_view target,
                                    const core::CommanderEngine& engine, const hal::BoardCapabilities& caps) {
    if (!check_pin_or_forbid(c.fd, target, engine)) return;

    hal::BoardDiagSnapshot d = hal_ ? hal_->diag_snapshot() : hal::BoardDiagSnapshot{};
    d.adc_trim_mv = engine.owner_config().hw.adc_trim_mv;
    const auto rot = engine.owner_config().hw.rotation;
    const uint16_t w = caps.screen_width ? caps.screen_width : 360U;
    const uint16_t h = caps.screen_height ? caps.screen_height : 360U;
    if (rot == core::ScreenRotation::Rot90) {
        d.rot_touch_x = d.raw_touch_y;
        d.rot_touch_y = static_cast<uint16_t>((w > d.raw_touch_x) ? (w - 1U - d.raw_touch_x) : 0U);
    } else if (rot == core::ScreenRotation::Rot180) {
        d.rot_touch_x = static_cast<uint16_t>((w > d.raw_touch_x) ? (w - 1U - d.raw_touch_x) : 0U);
        d.rot_touch_y = static_cast<uint16_t>((h > d.raw_touch_y) ? (h - 1U - d.raw_touch_y) : 0U);
    } else if (rot == core::ScreenRotation::Rot270) {
        d.rot_touch_x = static_cast<uint16_t>((h > d.raw_touch_y) ? (h - 1U - d.raw_touch_y) : 0U);
        d.rot_touch_y = d.raw_touch_x;
    } else {
        d.rot_touch_x = d.raw_touch_x;
        d.rot_touch_y = d.raw_touch_y;
    }
    char dbuf[512];
    const size_t n = web::format_diag_json(d, wifi_ch_, wifi_mode_, dbuf);
    send_http_json(c.fd, dbuf, n);
    close(c.fd);
    c.fd = -1;
}

void PosixWsServer::handle_api_wifi(Client& c, std::string_view req, size_t hdr_end, std::string_view method,
                                    std::string_view target, const core::CommanderEngine& engine) {
    if (!check_pin_or_forbid(c.fd, target, engine)) return;

    if (wifi_cfg_ == nullptr) {
        static constexpr char kErr[] =
            "HTTP/1.1 500 Internal Server Error\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        send_all(c.fd, kErr, sizeof(kErr) - 1);
        close(c.fd);
        c.fd = -1;
        return;
    }
    if (method == "POST") {
        const size_t content_len = parse_content_length(req.substr(0, hdr_end));
        if (content_len > 1024U) {
            close(c.fd);
            c.fd = -1;
            return;
        }
        if (req.size() < hdr_end + 4 + content_len) return;
        if (!web::apply_wifi_ota_json(*wifi_cfg_, req.substr(hdr_end + 4, content_len))) {
            static constexpr char kBad[] =
                "HTTP/1.1 400 Bad Request\r\nContent-Type: application/json\r\nContent-Length: 19\r\n"
                "Connection: close\r\n\r\n{\"error\":\"bad_wifi\"}";
            send_all(c.fd, kBad, sizeof(kBad) - 1);
            close(c.fd);
            c.fd = -1;
            return;
        }
        if (nvs_ != nullptr) {
            uint8_t wblob[core::kWifiOtaBlobSize]{};
            const size_t wlen = core::encode_wifi_ota_blob(*wifi_cfg_, wblob);
            if (wlen > 0) (void)nvs_->save_wifi_blob({wblob, wlen});
        }
    }
    char buf[384];
    const size_t n = web::format_wifi_ota_json(*wifi_cfg_, buf);
    send_http_json(c.fd, buf, n);
    close(c.fd);
    c.fd = -1;
}

void PosixWsServer::handle_api_ota(Client& c, std::string_view method, std::string_view target,
                                   const core::CommanderEngine& engine) {
    if (!check_pin_or_forbid(c.fd, target, engine)) return;

    if (target.rfind("/api/ota/check", 0) == 0 && method == "POST") {
        req_ota_check_ = true;
        static constexpr char kOk[] = "{\"ok\":true,\"queued\":\"check\"}";
        send_http_json(c.fd, kOk, sizeof(kOk) - 1);
    } else if (target.rfind("/api/ota/install", 0) == 0 && method == "POST") {
        req_ota_install_ = true;
        static constexpr char kOk[] = "{\"ok\":true,\"queued\":\"install\"}";
        send_http_json(c.fd, kOk, sizeof(kOk) - 1);
    } else {
        core::OtaStatusSnapshot st{};
        if (ota_status_ != nullptr) st = *ota_status_;
        char buf[256];
        const size_t n = web::format_ota_status_json(st, buf);
        send_http_json(c.fd, buf, n);
    }
    close(c.fd);
    c.fd = -1;
}

void PosixWsServer::handle_api_log(Client& c, std::string_view target, const core::CommanderEngine& engine) {
    if (!check_pin_or_forbid(c.fd, target, engine)) return;

    uint32_t since = 0;
    uint32_t limit = 32;
    (void)parse_uint_query_param(target, "since", since);
    (void)parse_uint_query_param(target, "limit", limit);

    char page_buf[4096];
    const size_t n = web::format_log_page_json(engine.game_epoch(), engine.event_log(), since, limit, page_buf);
    send_http_json(c.fd, page_buf, n);
    close(c.fd);
    c.fd = -1;
}

bool PosixWsServer::handle_http_client(Client& c, core::CommanderEngine& engine,
                                       const hal::BoardCapabilities& caps, uint64_t now_ms) {
    std::string_view req(reinterpret_cast<const char*>(c.rx_buf.data()), c.rx_buf.size());
    const size_t hdr_end = req.find("\r\n\r\n");
    if (hdr_end == std::string_view::npos) return false;

    const size_t line_end = req.find("\r\n");
    std::string_view req_line = req.substr(0, line_end);
    const size_t sp1 = req_line.find(' ');
    const size_t sp2 = (sp1 != std::string_view::npos) ? req_line.find(' ', sp1 + 1) : std::string_view::npos;
    if (sp1 == std::string_view::npos || sp2 == std::string_view::npos) {
        close(c.fd);
        c.fd = -1;
        return false;
    }
    std::string_view method = req_line.substr(0, sp1);
    std::string_view target = req_line.substr(sp1 + 1, sp2 - sp1 - 1);

    if (find_ci(req.substr(0, hdr_end), "Sec-WebSocket-Key:") != std::string_view::npos &&
        target.rfind("/ws", 0) == 0) {
        return handle_ws_upgrade(c, req, hdr_end, target, engine, now_ms);
    }
    if (target.rfind("/api/owner", 0) == 0) {
        return handle_api_owner(c, req, hdr_end, method, target, engine, now_ms);
    }
    if (target.rfind("/api/device-info", 0) == 0) {
        char info_buf[512];
        const size_t n = web::format_device_info_json(caps, engine.pod_id(), info_buf, ota_state_);
        send_http_json(c.fd, info_buf, n);
        close(c.fd);
        c.fd = -1;
        return false;
    }
    if (target.rfind("/api/diag", 0) == 0) {
        handle_api_diag(c, target, engine, caps);
        return false;
    }
    if (target.rfind("/api/wifi", 0) == 0) {
        handle_api_wifi(c, req, hdr_end, method, target, engine);
        return false;
    }
    if (target.rfind("/api/ota/", 0) == 0) {
        handle_api_ota(c, method, target, engine);
        return false;
    }
    if (target.rfind("/api/log", 0) == 0) {
        handle_api_log(c, target, engine);
        return false;
    }

    char hdr[256];
    const int hlen = std::snprintf(
        hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: text/html; charset=utf-8\r\n"
        "Content-Encoding: gzip\r\n"
        "Cache-Control: no-cache\r\n"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n\r\n",
        web::kWebIndexHtmlGzLen);
    send_all(c.fd, hdr, static_cast<size_t>(hlen));
    send_all(c.fd, web::kWebIndexHtmlGz, web::kWebIndexHtmlGzLen);
    close(c.fd);
    c.fd = -1;
    return false;
}

bool PosixWsServer::handle_ws_frames(Client& c, core::CommanderEngine& engine, uint64_t now_ms) {
    bool mutated = false;
    while (c.rx_buf.size() >= 2) {
        const uint8_t b0 = c.rx_buf[0];
        const uint8_t b1 = c.rx_buf[1];
        const uint8_t opcode = b0 & 0x0FU;
        const bool masked = (b1 & 0x80U) != 0U;
        uint64_t plen = b1 & 0x7FU;
        size_t pos = 2;

        if (plen == 126) {
            if (c.rx_buf.size() < 4) break;
            plen = (static_cast<uint64_t>(c.rx_buf[2]) << 8) | c.rx_buf[3];
            pos = 4;
        } else if (plen == 127) {
            if (c.rx_buf.size() < 10) break;
            plen = 0;
            for (int i = 0; i < 8; ++i) {
                plen = (plen << 8) | c.rx_buf[2 + i];
            }
            pos = 10;
        }
        const size_t mask_bytes = masked ? 4 : 0;
        if (c.rx_buf.size() < pos + mask_bytes + plen) {
            break;
        }

        uint8_t mask[4]{};
        if (masked) {
            std::memcpy(mask, &c.rx_buf[pos], 4);
            pos += 4;
        }

        if (opcode == 0x8U) { // Close
            send_ws_close(c.fd, 1000);
            close(c.fd);
            c.fd = -1;
            return mutated;
        }
        if (opcode == 0x9U) { // Ping -> Pong
            uint8_t pong[2]{0x8AU, 0x00U};
            send_all(c.fd, pong, 2);
        } else if (opcode == 0x1U && plen > 0 && plen < 1024) {
            std::string payload(static_cast<size_t>(plen), '\0');
            for (size_t i = 0; i < static_cast<size_t>(plen); ++i) {
                payload[i] = static_cast<char>(c.rx_buf[pos + i] ^ (masked ? mask[i % 4] : 0));
            }
            if (c.authed && web::apply_phone_intent_json(engine, payload, now_ms)) {
                mutated = true;
            }
        }
        c.rx_buf.erase(c.rx_buf.begin(), c.rx_buf.begin() + static_cast<ptrdiff_t>(pos + plen));
    }
    return mutated;
}

bool PosixWsServer::poll_once(core::CommanderEngine& engine, const hal::BoardCapabilities& caps, uint64_t now_ms) {
    if (listen_fd_ < 0) {
        return false;
    }

    // Accept new connections
    for (int a = 0; a < 8; ++a) {
        const int cfd = accept(listen_fd_, nullptr, nullptr);
        if (cfd < 0) break;
        fcntl(cfd, F_SETFL, fcntl(cfd, F_GETFL, 0) | O_NONBLOCK);
        const int one = 1;
        setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        clients_.push_back(Client{cfd, false, false, {}});
    }

    if (clients_.empty()) {
        return false;
    }

    std::vector<pollfd> fds;
    fds.reserve(clients_.size());
    for (const auto& c : clients_) {
        fds.push_back(pollfd{c.fd, POLLIN, 0});
    }

    const int rc = poll(fds.data(), static_cast<nfds_t>(fds.size()), 0);
    bool mutated = false;
    if (rc > 0) {
        for (size_t i = 0; i < clients_.size(); ++i) {
            if ((fds[i].revents & (POLLIN | POLLERR | POLLHUP)) == 0) {
                continue;
            }
            Client& c = clients_[i];
            uint8_t tmp[1024];
            const ssize_t n = recv(c.fd, tmp, sizeof(tmp), 0);
            if (n <= 0) {
                close(c.fd);
                c.fd = -1;
                continue;
            }
            c.rx_buf.insert(c.rx_buf.end(), tmp, tmp + n);
            if (!c.is_ws) {
                mutated |= handle_http_client(c, engine, caps, now_ms);
            } else {
                mutated |= handle_ws_frames(c, engine, now_ms);
            }
        }
    }

    for (size_t i = 0; i < clients_.size();) {
        if (clients_[i].fd < 0) {
            clients_[i] = std::move(clients_.back());
            clients_.pop_back();
        } else {
            ++i;
        }
    }
    return mutated;
}

} // namespace sim
