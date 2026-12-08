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
 * Quest-backed XInput Unix bridge.
 */
#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "wine/unixlib.h"
#include "unixlib.h"

#ifndef RTLD_NOLOAD
#define RTLD_NOLOAD 0
#endif

typedef int (*read_quest_state_fn)(float *, size_t);
typedef int (*send_quest_haptic_fn)(int, float, uint32_t);

static pthread_once_t init_once = PTHREAD_ONCE_INIT;
static void *host_bridge;
static read_quest_state_fn read_quest_state;
static send_quest_haptic_fn send_quest_haptic;

static void load_host_bridge(void)
{
    read_quest_state = (read_quest_state_fn)dlsym(
        RTLD_DEFAULT, "apcvr_read_quest_controller_state");
    send_quest_haptic = (send_quest_haptic_fn)dlsym(
        RTLD_DEFAULT, "apcvr_send_quest_haptic");

    if (read_quest_state && send_quest_haptic) return;
    host_bridge = dlopen("libapcvr_runtime.so", RTLD_NOW | RTLD_NOLOAD);
    if (!host_bridge) return;
    if (!read_quest_state)
        read_quest_state = (read_quest_state_fn)dlsym(
            host_bridge, "apcvr_read_quest_controller_state");
    if (!send_quest_haptic)
        send_quest_haptic = (send_quest_haptic_fn)dlsym(
            host_bridge, "apcvr_send_quest_haptic");
}

static NTSTATUS WINAPI get_quest_state(void *args)
{
    struct quest_state_params *params = args;
    struct timespec now;
    double now_ms;
    int ret;

    pthread_once(&init_once, load_host_bridge);
    if (!read_quest_state) return STATUS_DEVICE_NOT_CONNECTED;
    ret = read_quest_state(params->values, 29);
    if (ret != 29) return STATUS_DEVICE_NOT_CONNECTED;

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
    int ret;

    pthread_once(&init_once, load_host_bridge);
    if (!send_quest_haptic) return STATUS_DEVICE_NOT_CONNECTED;
    ret = send_quest_haptic(params->controller, params->amplitude,
                            params->duration_ms);
    return ret == 0 ? STATUS_SUCCESS : STATUS_DEVICE_NOT_CONNECTED;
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
        if (buttons & (1u << 6)) state->Gamepad.wButtons |= XINPUT_GAMEPAD_START;
        if (buttons & (1u << 7)) state->Gamepad.wButtons |= XINPUT_GAMEPAD_LEFT_THUMB;
        if (buttons & (1u << 8)) state->Gamepad.wButtons |= XINPUT_GAMEPAD_RIGHT_THUMB;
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
