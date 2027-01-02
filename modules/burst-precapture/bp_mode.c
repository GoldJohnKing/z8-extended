/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * When a half-press pre-captures: in CL and CH at the speeds enabled in the
 * module's menu, for the time of d3 (pre-release burst).  With d3 off, with
 * the module or current speed off, and in every case listed below, the release
 * modes are stock.
 */
#include "bp_fw.h"

#define SLOWEST_MS      125u            /* 1/8 s */

/* Packed bitmasks of the 13 menu switches; 0 after start, without a card or in safe mode. */
static uint32_t bp_cfg_mask;
static uint32_t bp_cfg_raw;
static uint32_t bp_toggle_pending;

/* Called by z8_features on any task when settings load, change or reset. */
void bp_config_apply(const uint8_t *values)
{
    uint32_t raw = bp_cfg_pack_raw(values);
    uint32_t mask = ((raw & (1u << BP_CFG_ENABLE)) && (raw >> 1u)) ? raw : 0u;

    __atomic_store_n(&bp_cfg_raw, raw, __ATOMIC_RELEASE);
    __atomic_store_n(&bp_cfg_mask, BP_CFG_APPLIED | mask, __ATOMIC_RELEASE);
    if (z8_system_state() != Z8_SYSTEM_READY)
        __atomic_store_n(&bp_toggle_pending, 0u, __ATOMIC_RELEASE);
}

uint32_t z8_burst_precapture_available(void)
{
    /* Touch own BSS so ld.lld ICF keeps this export inside module:burst-precapture. */
    (void)*(const volatile uint32_t *)&bp_cfg_mask;
    return 1u;
}

/* Lock-free button-press handshake for the f2 shortcut. Any task. */
uint32_t z8_burst_precapture_request_toggle(void)
{
    if (z8_system_state() != Z8_SYSTEM_READY)
        return 0u;
    __atomic_fetch_add(&bp_toggle_pending, 1u, __ATOMIC_ACQ_REL);
    return 1u;
}

/* Apply a pending f2 toggle once config is loaded and no pre-capture session is active.
 * Returns 1 when settings changed and were stored for Z8SET persistence, 0 otherwise. */
uint32_t z8_burst_precapture_apply_toggle(void)
{
    uint32_t n, raw, next;
    uint8_t vals[Z8_FEATURE_VALUES];

    if (!__atomic_load_n(&bp_toggle_pending, __ATOMIC_ACQUIRE))
        return 0u;
    if (z8_system_state() != Z8_SYSTEM_READY) {
        __atomic_store_n(&bp_toggle_pending, 0u, __ATOMIC_RELEASE);
        return 0u;
    }
    if (!(__atomic_load_n(&bp_cfg_mask, __ATOMIC_ACQUIRE) & BP_CFG_APPLIED) || bp_phase())
        return 0u;
    n = __atomic_exchange_n(&bp_toggle_pending, 0u, __ATOMIC_ACQ_REL);
    if (!(n & 1u))
        return 0u;
    raw = __atomic_load_n(&bp_cfg_raw, __ATOMIC_ACQUIRE);
    next = bp_cfg_toggle_raw(raw, fw_setting(SET_MODE) == 1u,
                             fw_setting(SET_KIND), fw_setting(SET_SPEED) + 1u);
    for (uint32_t i = 0; i < Z8_FEATURE_VALUES; i++)
        vals[i] = 0u;
    bp_cfg_unpack(next, vals);
    if (!z8_features_store(bp_config_apply, vals))
        return 0u;
    bp_config_apply(vals);
    return 1u;
}

/* True once config has been applied at least once and pre-capture is disabled.
 * Before the first bp_config_apply() (e.g. the boot window between READY and apply),
 * returns 0 so half-press waits for config instead of dropping pre-capture. */
int bp_cfg_known_off(void)
{
    return __atomic_load_n(&bp_cfg_mask, __ATOMIC_ACQUIRE) == BP_CFG_APPLIED;
}

/* Something else decides what the shutter does, or a half-press must not shoot. */
static uint32_t excluded(void)
{
    static const uint32_t off[] = { SET_FLASH, SET_BRACKETING, SET_MULTIPLE, SET_HDR, SET_PIXEL_SHIFT };

    for (uint32_t k = 0; k < sizeof(off) / sizeof(off[0]); k++)
        if (fw_setting(off[k])) return 1;
    return fw_setting(SET_TIME_KIND) > 1u
        || (fw_interval_on() & 1u) || (fw_focus_on() & 1u) || (fw_timelapse_on() & 1u);
}

/* Upper limit of the exposure time, at most twice the real one and 1 s; 0 = not metered yet. */
uint32_t bp_exposure_ms(void)
{
    int32_t time[2] = { 0, 0 }, ev;

    fw_setting_block(SET_TIME, time, sizeof time);
    if (time[0] < 1 || time[0] > 0x400) return 0;
    if (time[1] < 0) return 1000;
    ev = time[1] / time[0];
    return ev > 9 ? 1u : 1000u >> ev;
}

/* After power-on: the cards have not been searched for SAFE.FLAG yet, or the
 * exposure is not metered yet.  Until both are known nothing pre-captures. */
int bp_too_early(void)
{
    return z8_system_state() == Z8_SYSTEM_STARTING || !bp_exposure_ms();
}

/* Pre-capture time of a half-press now, 0 = none. */
uint32_t bp_pre_ms(uint32_t *exposure_ms)
{
    static const uint16_t d3[4] = { 0, 300, 500, 1000 };
    uint32_t mask, pre, kind, speed, ms;

    mask = __atomic_load_n(&bp_cfg_mask, __ATOMIC_ACQUIRE) & ~BP_CFG_APPLIED;
    if (!mask || z8_system_state() != Z8_SYSTEM_READY) return 0;  /* also before the cards have been searched */
    pre = fw_setting(SET_PRE);
    if (pre - 1u > 2u || fw_setting(SET_PHOTO) != 1u) return 0;
    if (fw_setting(SET_MODE) != 1u) return 0;
    kind = fw_setting(SET_KIND);
    if (kind > KIND_CH) return 0;
    speed = fw_setting(SET_SPEED) + 1u;
    if (speed - 1u >= SPEED_MAX || !bp_cfg_mask_allows(mask, kind, speed) || excluded()) return 0;
    ms = bp_exposure_ms();
    if (ms - 1u >= SLOWEST_MS) return 0;
    if (exposure_ms) *exposure_ms = ms;
    return bp_window_ms(d3[pre], speed, ms);
}

/* d2 does not end the burst of a half-press, which may last for minutes. */
uint32_t bp_max_shots(uint32_t stock)
{
    return bp_phase() ? 0x7FFFFFFFu : stock;
}
