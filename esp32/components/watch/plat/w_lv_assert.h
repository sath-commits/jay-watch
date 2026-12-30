/* Force-included for every watch source (see ../CMakeLists.txt).
 *
 * The SDK gives LVGL an assert handler, "abort();", as a compile definition
 * (components/muse/CMakeLists.txt). Components that receive it through a
 * second hop of requirements get it with the semicolon lost ("abort()\"),
 * which breaks every LV_ASSERT_* the screens use. Put it back, so a failed
 * LVGL assert aborts (backtrace, reboot) and does not spin forever. */
#pragma once
#include <stdlib.h>
#undef LV_ASSERT_HANDLER
#define LV_ASSERT_HANDLER abort();
