#pragma once

#include "sdl_board_hal.hpp"
#include <cstdint>

namespace sim {

bool write_rgb565_bezel_png(const char* path, const uint16_t* fb, uint16_t w, uint16_t h,
                            const SdlBoardHal& hal);

} // namespace sim
