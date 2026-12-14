#include "core/commander_engine.hpp"
#include "core/event_log.hpp"
#include "core/ota_manifest.hpp"
#include "open_dial_version.h"
#include "wire/match_recovery.hpp"
#include "wire/packets.hpp"
#include "ui/commander_ui.hpp"
#include "sdl_board_hal.hpp"
#include "sim_ota_client.hpp"
#include "udp_peer_transport.hpp"
#include "file_nvs_store.hpp"
#include "lan_ip_resolver.hpp"
#include "png_dump.hpp"
#include "posix_ws_server.hpp"

#include "lvgl.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

namespace {

struct SimFramebuffer {
    uint16_t w{360};
    uint16_t h{360};
    core::ScreenRotation rot{core::ScreenRotation::Rot0};
    std::vector<uint16_t> pixels;
};

SimFramebuffer g_fb;

void lvgl_flush_cb(lv_display_t* disp, const lv_area_t* area, uint8_t* px_map) {
    const uint16_t* src = reinterpret_cast<const uint16_t*>(px_map);
    const int32_t row_w = area->x2 - area->x1 + 1;
    if (g_fb.rot == core::ScreenRotation::Rot0) {
        for (int32_t y = area->y1; y <= area->y2; ++y) {
            std::memcpy(&g_fb.pixels[static_cast<size_t>(y) * g_fb.w + static_cast<size_t>(area->x1)],
                        src, static_cast<size_t>(row_w) * sizeof(uint16_t));
            src += row_w;
        }
    } else {
        for (int32_t y = area->y1; y <= area->y2; ++y) {
            for (int32_t x = area->x1; x <= area->x2; ++x) {
                int32_t px = 0, py = 0;
                ui::map_logical_to_physical(g_fb.rot, g_fb.w, g_fb.h, x, y, px, py);
                g_fb.pixels[static_cast<size_t>(py) * g_fb.w + static_cast<size_t>(px)] = *src++;
            }
        }
    }
    lv_display_flush_ready(disp);
}

uint64_t steady_now_ms() {
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}
} // namespace
