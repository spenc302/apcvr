#include "xinput.h"
int win32_xinput_get_state(uint32_t user_index, win32_xinput_state *state) {
    (void)user_index;
    if (state) {
        state->packet_number = 0; state->buttons = 0;
        state->left_trigger = state->right_trigger = 0;
        state->thumb_lx = state->thumb_ly = state->thumb_rx = state->thumb_ry = 0;
    }
    return 1167; /* ERROR_DEVICE_NOT_CONNECTED */
}
