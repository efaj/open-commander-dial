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

void SdlBoardHal::play_haptic(hal::HapticEffect effect) {
    (void)effect;
}

void SdlBoardHal::apply_bezel_mask_argb(uint32_t* argb, uint16_t w, uint16_t h) const {
    const float cx = (static_cast<float>(w) - 1.0f) * 0.5f;
    const float cy = (static_cast<float>(h) - 1.0f) * 0.5f;
    const float r_outer = static_cast<float>(std::min(w, h)) * 0.5f;
    const float r_bezel = r_outer - 2.0f;

    for (uint16_t y = 0; y < h; ++y) {
        const float dy = static_cast<float>(y) - cy;
        for (uint16_t x = 0; x < w; ++x) {
            const float dx = static_cast<float>(x) - cx;
            const float dist = std::sqrt(dx * dx + dy * dy);
            if (dist > r_outer) {
                argb[y * w + x] = 0xFF000000U;
            } else if (dist > r_bezel) {
                argb[y * w + x] = 0xFF334155U;
            }
        }
    }
}

void SdlBoardHal::present_rgb565(const uint16_t* fb, uint16_t w, uint16_t h) {
    if (headless_ || renderer_ == nullptr || texture_ == nullptr) {
        return;
    }
    void* pixels = nullptr;
    int pitch = 0;
    if (SDL_LockTexture(texture_, nullptr, &pixels, &pitch) == 0) {
        uint32_t* dst = static_cast<uint32_t*>(pixels);
        const int stride = pitch / 4;
        for (uint16_t y = 0; y < h; ++y) {
            for (uint16_t x = 0; x < w; ++x) {
                const uint16_t c = fb[y * w + x];
                const uint32_t r = ((c >> 11) & 0x1FU) * 255U / 31U;
                const uint32_t g = ((c >> 5) & 0x3FU) * 255U / 63U;
                const uint32_t b = (c & 0x1FU) * 255U / 31U;
                dst[y * stride + x] = 0xFF000000U | (r << 16) | (g << 8) | b;
            }
        }
        apply_bezel_mask_argb(dst, w, h);
        SDL_UnlockTexture(texture_);
    }
    SDL_RenderClear(renderer_);
    SDL_RenderCopy(renderer_, texture_, nullptr, nullptr);
    SDL_RenderPresent(renderer_);
}

} // namespace sim
