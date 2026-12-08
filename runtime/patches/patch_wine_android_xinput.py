#!/usr/bin/env python3
"""Add a Quest-backed XInput path to the pinned GameNative Wine source."""
from pathlib import Path
import sys

root = Path(sys.argv[1])

def replace_once(relative, old, new):
    file = root / relative
    source = file.read_text()
    if old not in source:
        raise SystemExit(f"Expected XInput patch anchor missing in {relative}: {old[:120]!r}")
    file.write_text(source.replace(old, new, 1))

replace_once(
    "dlls/xinput1_3/Makefile.in",
    "MODULE    = xinput1_3.dll\nIMPORTLIB = xinput\n",
    "MODULE    = xinput1_3.dll\nIMPORTLIB = xinput\nUNIXLIB   = xinput1_3.so\n"
)

replace_once(
    "dlls/xinput1_3/Makefile.in",
    "UNIXLIB   = xinput1_3.so\n",
    "UNIXLIB   = xinput1_3.so\nUNIX_LIBS = -ldl $(PTHREAD_LIBS)\n"
)
replace_once(
    "dlls/xinput1_3/Makefile.in",
    "SOURCES = \\\n\tmain.c\n",
    "SOURCES = \\\n\tmain.c \\\n\tunixlib.c\n"
)

replace_once(
    "dlls/xinput1_4/Makefile.in",
    "MODULE    = xinput1_4.dll\n",
    "MODULE    = xinput1_4.dll\nUNIXLIB   = xinput1_4.so\n"
)

replace_once(
    "dlls/xinput1_4/Makefile.in",
    "UNIXLIB   = xinput1_4.so\n",
    "UNIXLIB   = xinput1_4.so\nUNIX_LIBS = -ldl $(PTHREAD_LIBS)\n"
)
replace_once(
    "dlls/xinput1_4/Makefile.in",
    "SOURCES = \\\n\tmain.c\n",
    "SOURCES = \\\n\tmain.c \\\n\tunixlib.c\n"
)

unix_header = r'''#pragma once
#include "wine/unixlib.h"

enum xinput_unix_funcs
{
    unix_get_quest_state,
    unix_set_quest_haptic,
    unix_xinput_funcs_count
};

#define XINPUT_CALL(func, params) WINE_UNIX_CALL(unix_##func, params)

struct quest_state_params
{
    float values[29];
};

struct quest_haptic_params
{
    int controller;
    float amplitude;
    unsigned int duration_ms;
};
'''
(root / "dlls/xinput1_3/unixlib.h").write_text(unix_header)

unix_source = r'''/*
 * Quest tracking IPC for the Wine XInput Unix side.
 *
 * Wine is exec'd as a separate process, so it cannot call JNI symbols from
 * the Android app process. Tracking is read from a shared mmap file and
 * haptics are sent directly to the Quest control UDP port.
 */
#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "wine/unixlib.h"
#include "unixlib.h"

struct quest_shared_state
{
    uint32_t sequence;
    float values[29];
};

static pthread_once_t init_once = PTHREAD_ONCE_INIT;
static struct quest_shared_state *shared_state;
static int haptic_socket = -1;
static struct sockaddr_in haptic_target;
static int transport_ready;

static void load_transport(void)
{
    const char *state_path = getenv("APCVR_QUEST_STATE_FILE");
    const char *haptic_host = getenv("APCVR_QUEST_HAPTIC_HOST");
    const char *haptic_port = getenv("APCVR_QUEST_HAPTIC_PORT");
    struct stat st;
    long port;

    if (state_path && *state_path)
    {
        int fd = open(state_path, O_RDONLY | O_CLOEXEC);
        if (fd >= 0)
        {
            if (!fstat(fd, &st) && st.st_size >= (off_t)sizeof(*shared_state))
            {
                void *mapping = mmap(NULL, sizeof(*shared_state), PROT_READ,
                                     MAP_SHARED, fd, 0);
                if (mapping != MAP_FAILED) shared_state = mapping;
            }
            close(fd);
        }
    }

    if (!haptic_host || !*haptic_host || !haptic_port || !*haptic_port)
        return;
    port = strtol(haptic_port, NULL, 10);
    if (port < 1 || port > 65535) return;

    memset(&haptic_target, 0, sizeof(haptic_target));
    haptic_target.sin_family = AF_INET;
    haptic_target.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, haptic_host, &haptic_target.sin_addr) != 1)
        return;
    haptic_socket = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (haptic_socket < 0) return;
    transport_ready = 1;
}

static NTSTATUS WINAPI get_quest_state(void *args)
{
    struct quest_state_params *params = args;
    struct timespec now;
    double now_ms;
    unsigned int attempt;
    int copied = 0;

    pthread_once(&init_once, load_transport);
    if (!shared_state) return STATUS_DEVICE_NOT_CONNECTED;

    for (attempt = 0; attempt < 8; ++attempt)
    {
        uint32_t before = __atomic_load_n(&shared_state->sequence, __ATOMIC_ACQUIRE);
        uint32_t after;
        if (before & 1u) continue;
        memcpy(params->values, shared_state->values, sizeof(params->values));
        after = __atomic_load_n(&shared_state->sequence, __ATOMIC_ACQUIRE);
        if (before == after && !(after & 1u))
        {
            copied = 1;
            break;
        }
    }
    if (!copied) return STATUS_DEVICE_NOT_CONNECTED;

    if (clock_gettime(CLOCK_BOOTTIME, &now))
        return STATUS_DEVICE_NOT_CONNECTED;
    now_ms = (double)now.tv_sec * 1000.0 + (double)now.tv_nsec / 1000000.0;
    if (params->values[28] <= 0.0f || now_ms - params->values[28] > 500.0)
        return STATUS_DEVICE_NOT_CONNECTED;
    return STATUS_SUCCESS;
}

static NTSTATUS WINAPI set_quest_haptic(void *args)
{
    const struct quest_haptic_params *params = args;
    unsigned char packet[15];
    uint32_t magic = htonl(0x41504349);
    uint32_t amplitude_bits;
    uint32_t duration_network;
    ssize_t sent;

    pthread_once(&init_once, load_transport);
    if (!transport_ready || haptic_socket < 0)
        return STATUS_DEVICE_NOT_CONNECTED;

    memcpy(&amplitude_bits, &params->amplitude, sizeof(amplitude_bits));
    amplitude_bits = htonl(amplitude_bits);
    duration_network = htonl(params->duration_ms);
    memcpy(packet, &magic, sizeof(magic));
    packet[4] = 1;
    packet[5] = 4;
    packet[6] = (unsigned char)params->controller;
    memcpy(packet + 7, &amplitude_bits, sizeof(amplitude_bits));
    memcpy(packet + 11, &duration_network, sizeof(duration_network));

    sent = sendto(haptic_socket, packet, sizeof(packet), 0,
                  (const struct sockaddr *)&haptic_target, sizeof(haptic_target));
    return sent == sizeof(packet) ? STATUS_SUCCESS : STATUS_DEVICE_NOT_CONNECTED;
}

const unixlib_entry_t __wine_unix_call_funcs[] =
{
    get_quest_state,
    set_quest_haptic,
};

C_ASSERT(ARRAYSIZE(__wine_unix_call_funcs) == unix_xinput_funcs_count);
'''
(root / "dlls/xinput1_3/unixlib.c").write_text(unix_source)

replace_once(
    "dlls/xinput1_3/main.c",
    '#include "wine/debug.h"\n',
    '#include "wine/debug.h"\n#include "unixlib.h"\n'
)
replace_once(
    "dlls/xinput1_3/main.c",
    "        DisableThreadLibraryCalls(inst);\n",
    "        DisableThreadLibraryCalls(inst);\n"
    "        if (__wine_init_unix_call()) return FALSE;\n"
)

old_state = r'''static DWORD xinput_get_state(DWORD index, XINPUT_STATE *state)
{
    if (!state) return ERROR_BAD_ARGUMENTS;

    start_update_thread();

    if (index >= XUSER_MAX_COUNT) return ERROR_BAD_ARGUMENTS;
    if (!controller_lock(&controllers[index])) return ERROR_DEVICE_NOT_CONNECTED;

    *state = controllers[index].state;
    controller_unlock(&controllers[index]);

    return ERROR_SUCCESS;
}'''
new_state = r'''static SHORT quest_axis(float value)
{
    if (value < -1.0f) value = -1.0f;
    if (value > 1.0f) value = 1.0f;
    return value < 0.0f ? (SHORT)(value * 32768.0f) : (SHORT)(value * 32767.0f);
}

static BYTE quest_trigger(float value)
{
    if (value < 0.0f) value = 0.0f;
    if (value > 1.0f) value = 1.0f;
    return (BYTE)(value * 255.0f + 0.5f);
}

static DWORD xinput_get_state(DWORD index, XINPUT_STATE *state)
{
    static LONG packet_number;
    struct quest_state_params params;
    DWORD ret;

    if (!state) return ERROR_BAD_ARGUMENTS;
    if (index >= XUSER_MAX_COUNT) return ERROR_BAD_ARGUMENTS;

    if (index == 0 && XINPUT_CALL(get_quest_state, &params) == 0)
    {
        const DWORD buttons = (DWORD)params.values[0];
        memset(state, 0, sizeof(*state));
        state->dwPacketNumber = InterlockedIncrement(&packet_number);
        if (buttons & (1u << 0)) state->Gamepad.wButtons |= XINPUT_GAMEPAD_A;
        if (buttons & (1u << 1)) state->Gamepad.wButtons |= XINPUT_GAMEPAD_B;
        if (buttons & (1u << 2)) state->Gamepad.wButtons |= XINPUT_GAMEPAD_X;
        if (buttons & (1u << 3)) state->Gamepad.wButtons |= XINPUT_GAMEPAD_Y;
        if (buttons & (1u << 4)) state->Gamepad.wButtons |= XINPUT_GAMEPAD_LEFT_SHOULDER;
        if (buttons & (1u << 5)) state->Gamepad.wButtons |= XINPUT_GAMEPAD_RIGHT_SHOULDER;
        if (buttons & (1u << 6)) state->Gamepad.wButtons |= XINPUT_GAMEPAD_LEFT_THUMB;
        if (buttons & (1u << 7)) state->Gamepad.wButtons |= XINPUT_GAMEPAD_RIGHT_THUMB;
        if (buttons & (1u << 8)) state->Gamepad.wButtons |= XINPUT_GAMEPAD_START;
        if (buttons & (1u << 9)) state->Gamepad.wButtons |= XINPUT_GAMEPAD_BACK;
        if (buttons & (1u << 10)) state->Gamepad.wButtons |= XINPUT_GAMEPAD_DPAD_UP;
        if (buttons & (1u << 11)) state->Gamepad.wButtons |= XINPUT_GAMEPAD_DPAD_DOWN;
        if (buttons & (1u << 12)) state->Gamepad.wButtons |= XINPUT_GAMEPAD_DPAD_LEFT;
        if (buttons & (1u << 13)) state->Gamepad.wButtons |= XINPUT_GAMEPAD_DPAD_RIGHT;
        state->Gamepad.bLeftTrigger = quest_trigger(params.values[5]);
        state->Gamepad.bRightTrigger = quest_trigger(params.values[6]);
        state->Gamepad.sThumbLX = quest_axis(params.values[1]);
        state->Gamepad.sThumbLY = quest_axis(params.values[2]);
        state->Gamepad.sThumbRX = quest_axis(params.values[3]);
        state->Gamepad.sThumbRY = quest_axis(params.values[4]);
        return ERROR_SUCCESS;
    }

    start_update_thread();
    if (!controller_lock(&controllers[index])) return ERROR_DEVICE_NOT_CONNECTED;
    *state = controllers[index].state;
    controller_unlock(&controllers[index]);
    ret = ERROR_SUCCESS;
    return ret;
}'''
replace_once("dlls/xinput1_3/main.c", old_state, new_state)

replace_once(
    "dlls/xinput1_3/main.c",
    '    TRACE("index %lu, vibration %p.\\n", index, vibration);\n\n    start_update_thread();',
    '''    TRACE("index %lu, vibration %p.\\n", index, vibration);

    if (!vibration) return ERROR_BAD_ARGUMENTS;

    if (index == 0 && vibration)
    {
        struct quest_state_params current;
        if (XINPUT_CALL(get_quest_state, &current) != 0) goto fallback_hid;
        struct quest_haptic_params left = { 0, vibration->wLeftMotorSpeed / 65535.0f, 100 };
        struct quest_haptic_params right = { 1, vibration->wRightMotorSpeed / 65535.0f, 100 };
        if (XINPUT_CALL(set_quest_haptic, &left) == 0 &&
            XINPUT_CALL(set_quest_haptic, &right) == 0)
            return ERROR_SUCCESS;
    }

    fallback_hid:
    start_update_thread();'''
)

replace_once(
    "dlls/xinput1_3/main.c",
    '    TRACE("unk %lu, index %lu, flags %#lx, capabilities %p.\\n", unk, index, flags, caps);\n\n    start_update_thread();',
    '''    TRACE("unk %lu, index %lu, flags %#lx, capabilities %p.\\n", unk, index, flags, caps);

    if (!caps) return ERROR_BAD_ARGUMENTS;

    if (index == 0 && caps)
    {
        struct quest_state_params params;
        if (XINPUT_CALL(get_quest_state, &params) == 0)
        {
            memset(caps, 0, sizeof(*caps));
            caps->Capabilities.Type = XINPUT_DEVTYPE_GAMEPAD;
            caps->Capabilities.Flags = XINPUT_CAPS_FFB_SUPPORTED;
            caps->Capabilities.SubType = XINPUT_DEVSUBTYPE_GAMEPAD;
            caps->Capabilities.Gamepad.wButtons = 0xffff;
            caps->Capabilities.Gamepad.bLeftTrigger = 255;
            caps->Capabilities.Gamepad.bRightTrigger = 255;
            caps->Capabilities.Gamepad.sThumbLX = 32767;
            caps->Capabilities.Gamepad.sThumbLY = 32767;
            caps->Capabilities.Gamepad.sThumbRX = 32767;
            caps->Capabilities.Gamepad.sThumbRY = 32767;
            return ERROR_SUCCESS;
        }
    }

    start_update_thread();'''
)

print("Applied Quest-backed XInput and haptic bridge patches.")
