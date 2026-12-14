#include "sdl_board_hal.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace sim {

SdlBoardHal::SdlBoardHal(uint16_t res, bool has_encoder, bool has_psram, bool has_button, bool headless)
    : headless_(headless) {
    caps_.board_id = "host_sim";
    caps_.isa_name = "host";
    caps_.chip_name = "host_x86_64";
    caps_.screen_width = res;
    caps_.screen_height = res;
    caps_.is_round = true;
    caps_.has_psram = has_psram;
    caps_.has_rotary_encoder = has_encoder;
    caps_.has_physical_button = has_button;
    caps_.has_haptics = true;
    caps_.has_battery_monitor = true;
    bat_mon_.update_vbat_mv(4080);

    if (!headless_) {
        if (SDL_Init(SDL_INIT_VIDEO) == 0) {
            window_ = SDL_CreateWindow("Open Commander Dial Sim",
                                       SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                       res, res, SDL_WINDOW_SHOWN);
            if (window_ != nullptr) {
                renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
                if (renderer_ == nullptr) {
                    renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
                }
                if (renderer_ != nullptr) {
                    texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ARGB8888,
                                                 SDL_TEXTUREACCESS_STREAMING, res, res);
                }
            }
        }
    }
}

SdlBoardHal::~SdlBoardHal() {
    if (texture_ != nullptr) SDL_DestroyTexture(texture_);
    if (renderer_ != nullptr) SDL_DestroyRenderer(renderer_);
    if (window_ != nullptr) SDL_DestroyWindow(window_);
    if (!headless_) SDL_Quit();
}

bool SdlBoardHal::process_events() {
    if (headless_) {
        return true;
    }
    SDL_Event ev{};
    while (SDL_PollEvent(&ev)) {
        switch (ev.type) {
            case SDL_QUIT:
                return false;
            case SDL_MOUSEWHEEL:
                if (caps_.has_rotary_encoder) {
                    pending_.encoder_delta = static_cast<int16_t>(pending_.encoder_delta + ev.wheel.y);
                }
                break;
            case SDL_KEYDOWN:
                if (ev.key.keysym.sym == SDLK_ESCAPE) {
                    return false;
                }
                if (caps_.has_rotary_encoder) {
                    if (ev.key.keysym.sym == SDLK_RIGHT || ev.key.keysym.sym == SDLK_UP) {
                        pending_.encoder_delta += 1;
                    } else if (ev.key.keysym.sym == SDLK_LEFT || ev.key.keysym.sym == SDLK_DOWN) {
                        pending_.encoder_delta -= 1;
                    }
                }
                if (ev.key.keysym.sym == SDLK_SPACE || ev.key.keysym.sym == SDLK_RETURN) {
                    pending_.button_pressed = true;
                }
                break;
            case SDL_KEYUP:
                if (ev.key.keysym.sym == SDLK_SPACE || ev.key.keysym.sym == SDLK_RETURN) {
                    pending_.button_pressed = false;
                }
                break;
            case SDL_MOUSEBUTTONDOWN:
                if (ev.button.button == SDL_BUTTON_LEFT) {
                    pending_.touch_pressed = true;
                    pending_.touch_x = static_cast<uint16_t>(std::clamp(ev.button.x, 0, caps_.screen_width - 1));
                    pending_.touch_y = static_cast<uint16_t>(std::clamp(ev.button.y, 0, caps_.screen_height - 1));
                }
                break;
            case SDL_MOUSEMOTION:
                if (pending_.touch_pressed) {
                    pending_.touch_x = static_cast<uint16_t>(std::clamp(ev.motion.x, 0, caps_.screen_width - 1));
                    pending_.touch_y = static_cast<uint16_t>(std::clamp(ev.motion.y, 0, caps_.screen_height - 1));
                }
                break;
            case SDL_MOUSEBUTTONUP:
                if (ev.button.button == SDL_BUTTON_LEFT) {
                    pending_.touch_pressed = false;
                    pending_.touch_x = static_cast<uint16_t>(std::clamp(ev.button.x, 0, caps_.screen_width - 1));
                    pending_.touch_y = static_cast<uint16_t>(std::clamp(ev.button.y, 0, caps_.screen_height - 1));
                }
                break;
            default:
                break;
        }
    }
    return true;
}

hal::InputSnapshot SdlBoardHal::poll_input() {
    hal::InputSnapshot snap = pending_;
    if (snap.encoder_delta > 0) cw_steps_ += static_cast<uint32_t>(snap.encoder_delta);
    else if (snap.encoder_delta < 0) ccw_steps_ += static_cast<uint32_t>(-snap.encoder_delta);
    pending_.encoder_delta = 0;
    return snap;
}

hal::BoardDiagSnapshot SdlBoardHal::diag_snapshot() const {
    hal::BoardDiagSnapshot d{};
    d.raw_vbat_mv = bat_mon_.raw_mv();
    d.filtered_vbat_mv = bat_mon_.filtered_mv();
    d.soc_pct = bat_mon_.soc_percent();
    d.adc_trim_mv = bat_mon_.trim_mv();
    d.cw_steps = cw_steps_;
    d.ccw_steps = ccw_steps_;
    d.rejected_glitches = 0;
    d.raw_touch_x = pending_.touch_x;
    d.raw_touch_y = pending_.touch_y;
    d.rot_touch_x = pending_.touch_x;
    d.rot_touch_y = pending_.touch_y;
    d.touch_pressed = pending_.touch_pressed;
    d.wifi_channel = 6;
    d.wifi_mode = 0;
    d.min_free_internal_ram = 262144U;
    return d;
}
} // namespace sim
