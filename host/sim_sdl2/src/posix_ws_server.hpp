#pragma once

#include "core/commander_engine.hpp"
#include "core/ota_manifest.hpp"
#include "hal/board_hal.hpp"
#include "hal/nvs_store.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

namespace sim {

class PosixWsServer {
public:
    PosixWsServer() = default;
    ~PosixWsServer();

    void configure_ota(hal::INvsStore* nvs, core::WifiOtaConfig* wifi_cfg,
                       const core::OtaStatusSnapshot* ota_status, const char* ota_state = "valid") {
        nvs_ = nvs;
        wifi_cfg_ = wifi_cfg;
        ota_status_ = ota_status;
        ota_state_ = (ota_state && ota_state[0]) ? ota_state : "valid";
    }
    void configure_hal(hal::IBoardHal* hal, uint8_t wifi_ch = 6, uint8_t wifi_mode = 0) {
        hal_ = hal;
        wifi_ch_ = wifi_ch;
        wifi_mode_ = wifi_mode;
    }

    bool start(uint16_t port);
    void stop();
    bool is_running() const { return listen_fd_ >= 0; }
    uint16_t bound_port() const { return port_; }

    // Polls HTTP/WS sockets; returns true if a phone intent mutated engine state.
    bool poll_once(core::CommanderEngine& engine, const hal::BoardCapabilities& caps, uint64_t now_ms);
    void broadcast_state(const core::CommanderEngine& engine, uint64_t now_ms);
    void broadcast_logs(const core::CommanderEngine& engine);

    bool consume_ota_check_request() {
        const bool v = req_ota_check_;
        req_ota_check_ = false;
        return v;
    }
    bool consume_ota_install_request() {
        const bool v = req_ota_install_;
        req_ota_install_ = false;
        return v;
    }

private:
    struct Client {
        int fd{-1};
        bool is_ws{false};
        bool authed{false};
        std::vector<uint8_t> rx_buf;
    };

    bool handle_http_client(Client& c, core::CommanderEngine& engine,
                            const hal::BoardCapabilities& caps, uint64_t now_ms);
    bool handle_ws_upgrade(Client& c, std::string_view req, size_t hdr_end,
                           std::string_view target, core::CommanderEngine& engine, uint64_t now_ms);
    bool handle_api_owner(Client& c, std::string_view req, size_t hdr_end, std::string_view method,
                          std::string_view target, core::CommanderEngine& engine, uint64_t now_ms);
    void handle_api_diag(Client& c, std::string_view target,
                         const core::CommanderEngine& engine, const hal::BoardCapabilities& caps);
    void handle_api_wifi(Client& c, std::string_view req, size_t hdr_end, std::string_view method,
                         std::string_view target, const core::CommanderEngine& engine);
    void handle_api_ota(Client& c, std::string_view method, std::string_view target,
                        const core::CommanderEngine& engine);
    void handle_api_log(Client& c, std::string_view target, const core::CommanderEngine& engine);
    bool handle_ws_frames(Client& c, core::CommanderEngine& engine, uint64_t now_ms);
    bool send_ws_text(int fd, const char* data, size_t len);
    void send_ws_close(int fd, uint16_t code);

    int listen_fd_{-1};
    uint16_t port_{8080};
    uint16_t last_log_epoch_{0};
    uint32_t last_log_id_{0};
    hal::INvsStore* nvs_{nullptr};
    hal::IBoardHal* hal_{nullptr};
    uint8_t wifi_ch_{6};
    uint8_t wifi_mode_{0};
    core::WifiOtaConfig* wifi_cfg_{nullptr};
    const core::OtaStatusSnapshot* ota_status_{nullptr};
    const char* ota_state_{"valid"};
    bool req_ota_check_{false};
    bool req_ota_install_{false};
    std::vector<Client> clients_;
};

} // namespace sim
