#include "core/ota_manifest.hpp"
#include "file_nvs_store.hpp"
#include "headless_pod_harness.hpp"
#include "open_dial_version.h"
#include "posix_ws_server.hpp"
#include "sim_ota_client.hpp"
#include "web/json_bridge.hpp"

#include <arpa/inet.h>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

using namespace test_harness;

namespace {

int connect_http(uint16_t port, sim::PosixWsServer& srv, core::CommanderEngine& eng,
                 const hal::BoardCapabilities& caps, uint64_t& now_ms) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    assert(fd >= 0);
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    assert(inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr) == 1);

    if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        for (int i = 0; i < 20; ++i) {
            now_ms += 10;
            srv.poll_once(eng, caps, now_ms);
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

std::string http_exchange(uint16_t port, const std::string& req, sim::PosixWsServer& srv,
                          core::CommanderEngine& eng, const hal::BoardCapabilities& caps, uint64_t& now_ms) {
    const int fd = connect_http(port, srv, eng, caps, now_ms);
    size_t sent = 0;
    while (sent < req.size()) {
        const ssize_t n = send(fd, req.data() + sent, req.size() - sent, MSG_NOSIGNAL);
        if (n > 0) {
            sent += static_cast<size_t>(n);
        } else {
            now_ms += 10;
            srv.poll_once(eng, caps, now_ms);
        }
    }
    std::string resp;
    char tmp[2048];
    for (int i = 0; i < 40; ++i) {
        now_ms += 10;
        srv.poll_once(eng, caps, now_ms);
        const ssize_t n = recv(fd, tmp, sizeof(tmp), 0);
        if (n > 0) resp.append(tmp, static_cast<size_t>(n));
        else if (n == 0) break;
    }
    close(fd);
    return resp;
}

} // namespace

static void test_semver_comparator_compile_and_runtime() {
    static_assert(core::is_newer_semver("0.1.9", "0.1.10"));
    static_assert(!core::is_newer_semver("0.1.10", "0.1.9"));
    static_assert(!core::is_newer_semver("0.1.0", "0.1.0"));
    static_assert(!core::is_newer_semver("0.2.0", "0.1.9"));
    static_assert(core::is_newer_semver("0.2.0-alpha.2", "0.2.0-alpha.10"));
    static_assert(core::is_newer_semver("0.2.0-rc.1", "0.2.0"));
    static_assert(!core::is_newer_semver("0.2.0", "0.2.0-rc.1"));
    static_assert(core::is_newer_semver("0.1.0", "v0.1.1+build.7"));
    static_assert(!core::is_newer_semver("0.1.0", "invalid"));
    static_assert(!core::is_newer_semver("01.0.0", "0.2.0"));

    core::SemVer cur{};
    assert(core::parse_semver(OPEN_DIAL_VERSION_STRING, cur));
    assert(core::is_newer_semver("0.1.0", "0.1.1"));
    assert(core::is_newer_semver("0.1.99", "0.2.0"));
    assert(!core::is_newer_semver("0.2.0", "0.1.99"));
    std::printf("OTA Scenario 1 (SemVer Edge Cases): PASSED\n");
}

static void test_manifest_parser_and_board_guard() {
    static constexpr const char kManifest[] = R"({
      "version": "0.2.0",
      "published_at": "2026-12-13T00:00:00Z",
      "targets": {
        "jc3636f118_s31": {
          "chip": "esp32s31",
          "isa": "riscv32",
          "url": "https://efaj.github.io/open-commander-dial/ota/open-dial-jc3636f118_s31-ota.bin",
          "size": 1024,
          "sha256": "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
        },
        "m5dial_s3": {
          "chip": "esp32s3",
          "isa": "xtensa",
          "url": "https://efaj.github.io/open-commander-dial/ota/open-dial-m5dial_s3-ota.bin",
          "size": 2048,
          "sha256": "abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789"
        }
      }
    })";

    hal::BoardCapabilities s31{};
    s31.board_id = "jc3636f118_s31";
    s31.chip_name = "esp32s31";
    s31.isa_name = "riscv32";

    core::OtaManifestResult man{};
    assert(core::parse_ota_manifest_for_board(kManifest, "jc3636f118_s31", man));
    assert(man.target_found);
    core::OtaStatusSnapshot st{};
    assert(core::evaluate_ota_manifest(man, s31, "0.1.0", st));
    assert(st.status == core::OtaCheckStatus::UpdateAvailable);
    assert(std::string_view(st.remote_version) == "0.2.0");

    // Equal / downgrade -> UpToDate
    assert(core::evaluate_ota_manifest(man, s31, "0.2.0", st));
    assert(st.status == core::OtaCheckStatus::UpToDate);
    assert(core::evaluate_ota_manifest(man, s31, "0.3.0", st));
    assert(st.status == core::OtaCheckStatus::UpToDate);

    // Wrong ISA / chip guard
    hal::BoardCapabilities wrong_isa = s31;
    wrong_isa.isa_name = "xtensa";
    assert(!core::evaluate_ota_manifest(man, wrong_isa, "0.1.0", st));
    assert(st.status == core::OtaCheckStatus::BoardMismatch);

    // Missing board
    assert(core::parse_ota_manifest_for_board(kManifest, "unknown_board", man));
    assert(!man.target_found);
    assert(!core::evaluate_ota_manifest(man, s31, "0.1.0", st));
    assert(st.status == core::OtaCheckStatus::BoardMismatch);
    std::printf("OTA Scenario 2 (Zero-Malloc Manifest Parser & ISA Guard): PASSED\n");
}

static void test_wifi_nvs_isolation_from_owner() {
    const char* path = "/tmp/ocd_test_wifi_nvs.bin";
    std::remove(path);

    core::WifiOtaConfig wsrc{};
    std::snprintf(wsrc.ssid, sizeof(wsrc.ssid), "commander-lgs");
    std::snprintf(wsrc.password, sizeof(wsrc.password), "TopSecret99!");
    std::snprintf(wsrc.manifest_url, sizeof(wsrc.manifest_url), "https://example.invalid/ota/manifest.json");

    uint8_t wblob[core::kWifiOtaBlobSize]{};
    const size_t wlen = core::encode_wifi_ota_blob(wsrc, wblob);
    assert(wlen == core::kWifiOtaBlobSize);

    // 1-bit corruption rejection
    wblob[40] ^= 0x01U;
    core::WifiOtaConfig wbad{};
    assert(!core::decode_wifi_ota_blob(wblob, wbad));
    wblob[40] ^= 0x01U;

    {
        sim::FileNvsStore nvs1(path);
        assert(nvs1.save_pod_pin(4279));
        assert(nvs1.save_wifi_blob({wblob, wlen}));

        core::DeviceOwnerConfig o1{};
        core::sanitize_ascii_field("Emmanuel", o1.nickname, 12, false);
        uint8_t ob1[core::kOwnerConfigBlobSize]{};
        const size_t on1 = core::encode_owner_config_blob(o1, ob1);
        assert(nvs1.save_owner_blob({ob1, on1}));

        // Overwrite owner profile again -> wifi_cfg MUST remain intact!
        core::DeviceOwnerConfig o2{};
        core::sanitize_ascii_field("Saorla", o2.nickname, 12, false);
        uint8_t ob2[core::kOwnerConfigBlobSize]{};
        const size_t on2 = core::encode_owner_config_blob(o2, ob2);
        assert(nvs1.save_owner_blob({ob2, on2}));
    }

    {
        sim::FileNvsStore nvs2(path);
        uint8_t rbuf[core::kWifiOtaBlobSize]{};
        size_t rlen = 0;
        assert(nvs2.load_wifi_blob(rbuf, rlen));
        core::WifiOtaConfig wdec{};
        assert(core::decode_wifi_ota_blob({rbuf, rlen}, wdec));
        assert(std::string_view(wdec.ssid) == "commander-lgs");
        assert(std::string_view(wdec.password) == "TopSecret99!");
        assert(std::string_view(wdec.manifest_url) == "https://example.invalid/ota/manifest.json");
    }

    std::remove(path);
    std::printf("OTA Scenario 3 (NVS wifi_cfg Isolation & CRC): PASSED\n");
}

static void test_sim_ota_ui_progress_sha_abort_and_http_wifi() {
    const char* bin_path = "/tmp/ocd_test_ota_fw.bin";
    const char* man_path = "/tmp/ocd_test_ota_manifest.json";
    std::remove(bin_path);
    std::remove(man_path);

    // Build synthetic 16 KB binary & compute exact SHA-256
    std::vector<uint8_t> payload(16384U);
    for (size_t i = 0; i < payload.size(); ++i) {
        payload[i] = static_cast<uint8_t>((i * 31U + 7U) & 0xFFU);
    }
    FILE* bf = std::fopen(bin_path, "wb");
    assert(bf != nullptr);
    assert(std::fwrite(payload.data(), 1, payload.size(), bf) == payload.size());
    std::fclose(bf);

    core::Sha256 sha;
    sha.update(payload.data(), payload.size());
    char sha_hex[65]{};
    sha.finalize_hex(sha_hex);

    FILE* mf = std::fopen(man_path, "w");
    assert(mf != nullptr);
    std::fprintf(
        mf,
        "{\"version\":\"9.9.9\",\"published_at\":\"2026-12-13T00:00:00Z\",\"targets\":{"
        "\"headless_test\":{\"chip\":\"host_test\",\"isa\":\"host\","
        "\"url\":\"%s\",\"size\":%zu,\"sha256\":\"%s\"}}}",
        bin_path, payload.size(), sha_hex);
    std::fclose(mf);

    HeadlessPod pod(10000ULL);
    auto& node0 = pod.add_node(0, 360, 4279, true, true, true);
    pod.advance_time_ms(40);

    core::WifiOtaConfig wifi_cfg{};
    core::OtaManifestResult man{};
    core::OtaStatusSnapshot ota_st{};
    assert(sim::SimOtaClient::check_manifest(wifi_cfg, node0.hal.capabilities(), man_path, man, ota_st));
    assert(ota_st.status == core::OtaCheckStatus::UpdateAvailable);

    node0.ui.set_screen_mode(ui::ScreenMode::OtaUpdate, pod.now_ms());
    node0.ui.set_ota_status(ota_st);
    pod.advance_time_ms(20);
    assert(node0.ui.sub_value_text() == "NEW");

    std::vector<uint8_t> pcts;
    assert(sim::SimOtaClient::perform_ota(
        ota_st.pending_target, node0.hal.capabilities(),
        +[](uint8_t pct, void* ctx) {
            static_cast<std::vector<uint8_t>*>(ctx)->push_back(pct);
        },
        &pcts, ota_st));
    assert(ota_st.status == core::OtaCheckStatus::InstalledPendingReboot);
    assert(ota_st.progress_pct == 100);
    assert(!pcts.empty() && pcts.back() == 100);
    node0.ui.set_ota_status(ota_st);
    pod.advance_time_ms(20);
    assert(node0.ui.sub_title_text() == "OTA READY");
    assert(node0.ui.sub_value_text() == "100%");

    // Corrupt SHA-256 must abort!
    core::OtaTargetEntry bad_tgt = man.target;
    bad_tgt.sha256[0] = (bad_tgt.sha256[0] == 'a') ? 'b' : 'a';
    assert(!sim::SimOtaClient::perform_ota(bad_tgt, node0.hal.capabilities(), nullptr, nullptr, ota_st));
    assert(ota_st.status == core::OtaCheckStatus::ShaMismatch);

    // Verify HTTP /api/device-info + /api/wifi + /api/ota/{status,check,install}
    sim::PosixWsServer srv;
    srv.configure_ota(&node0.nvs, &wifi_cfg, &ota_st, "valid");
    assert(srv.start(0));
    uint64_t now_ms = pod.now_ms();

    const std::string info = http_exchange(
        srv.bound_port(),
        "GET /api/device-info HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n",
        srv, node0.engine, node0.hal.capabilities(), now_ms);
    assert(info.find(std::string("\"fw_version\":\"") + OPEN_DIAL_VERSION_STRING + "\"") != std::string::npos);
    assert(info.find("\"ota_state\":\"valid\"") != std::string::npos);

    const std::string wbody = "{\"ssid\":\"PodWifi\",\"password\":\"Secret123\",\"manifest_url\":\"https://efaj.github.io/open-commander-dial/ota/manifest.json\"}";
    const std::string wpost =
        "POST /api/wifi?pin=4279 HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: application/json\r\nContent-Length: " +
        std::to_string(wbody.size()) + "\r\nConnection: close\r\n\r\n" + wbody;
    const std::string wresp = http_exchange(srv.bound_port(), wpost, srv, node0.engine, node0.hal.capabilities(), now_ms);
    assert(wresp.find("200 OK") != std::string::npos);
    assert(wresp.find("\"ssid\":\"PodWifi\"") != std::string::npos);
    assert(wresp.find("\"has_password\":true") != std::string::npos);
    assert(wresp.find("Secret123") == std::string::npos); // Never leak password in HTTP response!

    const std::string ck_resp = http_exchange(
        srv.bound_port(),
        "POST /api/ota/check?pin=4279 HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
        srv, node0.engine, node0.hal.capabilities(), now_ms);
    assert(ck_resp.find("200 OK") != std::string::npos);
    assert(srv.consume_ota_check_request());

    srv.stop();
    std::remove(bin_path);
    std::remove(man_path);
    std::printf("OTA Scenario 4 (SimOtaClient Progress/SHA Abort, LVGL Ring & HTTP Bridge): PASSED\n");
}

int main() {
    test_semver_comparator_compile_and_runtime();
    test_manifest_parser_and_board_guard();
    test_wifi_nvs_isolation_from_owner();
    test_sim_ota_ui_progress_sha_abort_and_http_wifi();
    std::printf("test_ota_and_semver: ALL PASSED\n");
    return 0;
}
