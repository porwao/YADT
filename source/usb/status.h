/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * What usb_transport.c needs of OunceMTP's status.h, here passed on to YADT's log (status.cpp). */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* The longest line that the driver writes. */
#define STATUS_LINE_LEN 200

#ifdef __cplusplus
extern "C" {
#endif

uint64_t status_now_ms(void);
void status_set_error(const char *format, ...) __attribute__((format(printf, 1, 2)));
void status_usb_state(uint8_t state, bool ready);
void status_log(const char *format, ...) __attribute__((format(printf, 1, 2)));

#ifdef __cplusplus
}
#endif
