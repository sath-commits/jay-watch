/* SPDX-License-Identifier: Apache-2.0 */
/* The battery, as the SDK already reads it from the AXP2101 (muse_pmu.c
 * polls the fuel gauge and publishes it through muse_state_power()), and the
 * "bat" event every ten minutes that the server draws the drain curve from.
 *
 * Unverified: what the gauge reports on this board (the SDK's own screen uses
 * the same numbers), and "full", which is a guess from "on USB, not charging,
 * 95 % or more". */
#include "muse_state.h"
#include "w_plat.h"

#define BAT_EVERY_S 600

void w_battery(int *pct, int *mv, int *state)
{
    muse_power_t p = muse_state_power();
    int percent = p.battery_pct < 0 ? 0 : p.battery_pct > 100 ? 100 : p.battery_pct;
    if (pct) {
        *pct = percent;
    }
    if (mv) {
        *mv = p.battery_mv;
    }
    if (state) {
        *state = p.charging ? W_BAT_CHARGING : (p.usb && percent >= 95) ? W_BAT_FULL : W_BAT_USING;
    }
}

bool w_battery_on_usb(void)
{
    muse_power_t p = muse_state_power();
    return p.usb || p.charging;
}

void w_battery_service(void)
{
    static uint32_t last;
    static bool logged;
    uint32_t now = w_plat_uptime_s();
    if (logged && now - last < BAT_EVERY_S) {
        return;
    }
    int pct, mv, state;
    w_battery(&pct, &mv, &state);
    if (mv <= 0) {
        return;   /* the PMU has not been read yet: try again next minute */
    }
    last = now;
    logged = true;
    w_plat_lock();
    w_log("bat", mv, pct, state);
    w_plat_unlock();
}
