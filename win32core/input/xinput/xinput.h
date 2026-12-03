#pragma once
#include <stdint.h>
typedef struct win32_xinput_state {
    uint32_t packet_number;
    uint16_t buttons;
    uint8_t left_trigger, right_trigger;
    int16_t thumb_lx, thumb_ly, thumb_rx, thumb_ry;
} win32_xinput_state;
int win32_xinput_get_state(uint32_t user_index, win32_xinput_state *state);
