#pragma once

#include "hal/board_hal.hpp"
#include "hal/nvs_store.hpp"

namespace hal {

IBoardHal& board_hal();
INvsStore& board_nvs();
bool board_init_lvgl_display();

} // namespace hal
