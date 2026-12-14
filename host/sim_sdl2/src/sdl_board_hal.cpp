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
} // namespace sim
