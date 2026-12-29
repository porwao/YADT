// SPDX-License-Identifier: GPL-3.0-or-later
#include "status.h"

#include "../core/log.hpp"

#include <cstdarg>
#include <cstdio>
#include <switch.h>

static void write(const char* format, va_list arguments)
{
    char text[300];
    std::vsnprintf(text, sizeof(text), format, arguments);
    yadt::logLine(text);
}

uint64_t status_now_ms(void) { return armTicksToNs(armGetSystemTick()) / 1000000; }

void status_usb_state(uint8_t, bool) {}

void status_log(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    write(format, arguments);
    va_end(arguments);
}

void status_set_error(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    write(format, arguments);
    va_end(arguments);
}
