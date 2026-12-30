/* SPDX-License-Identifier: Apache-2.0 */
/* Developer tools on the serial console (w_dev.c): fake buttons and touches,
 * and screenshots. Nothing when CONFIG_WATCH_DEV_TOOLS is off. */
#pragma once

#include <stdbool.h>

#include "sdkconfig.h"

#if CONFIG_WATCH_DEV_TOOLS
void w_dev_init(void);                  /* LVGL locked: adds the fake touch device */
void w_dev_service(void);               /* LVGL task: sends a screenshot that was asked for */
void w_dev_request_shot(void);          /* any task */
bool w_dev_console(const char *line);   /* serial task: true when the line was one of ours */
void w_dev_tap(int x, int y);           /* any task but LVGL's: a fake tap, about 150 ms */
void w_dev_swipe(int x1, int y1, int x2, int y2, int ms);
bool w_replay_console(const char *line);   /* w_replay.c: ">watch_replay..." */
#else
static inline void w_dev_init(void) {}
static inline void w_dev_service(void) {}
static inline void w_dev_request_shot(void) {}
static inline bool w_dev_console(const char *line) { (void)line; return false; }
#endif
