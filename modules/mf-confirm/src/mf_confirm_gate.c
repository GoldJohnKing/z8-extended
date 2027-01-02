/* SPDX-License-Identifier: GPL-3.0-only
 * Clean-room non-CPU MF confirmation admission gate, hysteresis latch,
 * and Trap Focus state exporter for Nikon Z8 C 3.11.
 */
#include "mf_confirm_abi.h"

#ifndef V71R7_HOST_TEST
#include "z8_features.h"
#endif

uint32_t mf_confirm_enabled_flag;
uint64_t mf_confirm_thresh_accept_cnt;
mf_confirm_gate_t mf_confirm_gate_state;

static uint8_t mf_cfg_values[MF_CFG_COUNT];

uint32_t mf_confirm_now_ms(void)
{
#if defined(__aarch64__) && !defined(V71R7_HOST_TEST)
    uint64_t t = 0u, f = 0u;
    __asm__ volatile("isb; mrs %0, cntpct_el0; mrs %1, cntfrq_el0"
                     : "=r"(t), "=r"(f) :: "memory");
    if (f == 0u) return 0u;
    return (uint32_t)((t / f) * 1000u + ((t % f) * 1000u) / f);
#else
    return __atomic_load_n(&mf_confirm_gate_state.trap_change_ms, __ATOMIC_RELAXED);
#endif
}

void mf_confirm_apply(const uint8_t *values)
{
    uint32_t en = 0u;
    if (values) {
        for (uint32_t i = 0u; i < MF_CFG_COUNT; ++i) {
            __atomic_store_n(&mf_cfg_values[i], values[i], __ATOMIC_RELEASE);
        }
        en = values[MF_CFG_MASTER] ? 1u : 0u;
    } else {
        for (uint32_t i = 0u; i < MF_CFG_COUNT; ++i) {
            __atomic_store_n(&mf_cfg_values[i], 0u, __ATOMIC_RELEASE);
        }
    }
#ifndef V71R7_HOST_TEST
    if ((z8_system_state() != Z8_SYSTEM_READY)) {
        en = 0u;
    }
#endif
    __atomic_store_n(&mf_confirm_enabled_flag, en, __ATOMIC_RELEASE);
    __atomic_store_n(&mf_confirm_gate_state.enabled, en, __ATOMIC_RELEASE);
    if (!en) {
        __atomic_store_n(&mf_confirm_gate_state.qualify_state, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&mf_confirm_gate_state.trap_state, MF_TRAP_UNKNOWN, __ATOMIC_RELEASE);
    }
}

uint8_t mf_confirm_get_cfg(uint32_t idx)
{
    if (idx >= MF_CFG_COUNT) return 0u;
    return __atomic_load_n(&mf_cfg_values[idx], __ATOMIC_ACQUIRE);
}

uint32_t mf_confirm_thresh_should_allow(mf_confirm_gate_t *g, uint32_t w10_lens,
                                        uint32_t x8_mode)
{
    if (!g || !__atomic_load_n(&g->enabled, __ATOMIC_ACQUIRE)) {
        return 0u;
    }
    if (w10_lens == 0u && x8_mode == 0u) {
        __atomic_fetch_add(&g->threshold_accept, 1u, __ATOMIC_RELAXED);
        return 1u;
    }
    return 0u;
}

uint32_t mf_confirm_admit_step(mf_confirm_gate_t *g, uint32_t orig_ret,
                               uint32_t mf_mode, uint32_t lens_type,
                               uint32_t dir_raw, uint32_t now_ms)
{
    (void)now_ms;
    if (!g) return orig_ret;

    __atomic_store_n(&g->last_mode, mf_mode, __ATOMIC_RELAXED);
    __atomic_store_n(&g->last_lens, lens_type, __ATOMIC_RELAXED);
    __atomic_store_n(&g->last_dir_raw, dir_raw, __ATOMIC_RELAXED);
    __atomic_fetch_add(&g->gate_calls, 1u, __ATOMIC_RELAXED);

    uint32_t en = __atomic_load_n(&g->enabled, __ATOMIC_ACQUIRE);
    uint32_t candidate = (en != 0u && (mf_mode | lens_type | orig_ret) == 0u) ? 1u : 0u;

    uint32_t q = __atomic_load_n(&g->qualify_state, __ATOMIC_RELAXED);
    uint32_t latched = q & 0x20u;

    if (candidate) {
        /* 1st candidate observation arms bit 5 (0x20); 2nd+ returns admitted (1). */
        __atomic_store_n(&g->qualify_state, 0x20u, __ATOMIC_RELEASE);
        if (en != 0u && latched != 0u) {
            __atomic_fetch_add(&g->gate_accept, 1u, __ATOMIC_RELAXED);
            return 1u;
        }
        return orig_ret;
    }

    uint32_t q_cleared = q & ~3u;
    __atomic_store_n(&g->qualify_state, q_cleared, __ATOMIC_RELEASE);
    if (latched == 0u) {
        return orig_ret;
    }

    /* Bridge up to 3 short AF-producer publication gaps via bits 2..4 (0x04..0x1C). */
    uint32_t gap = (q >> 2) & 7u;
    if ((q & 0x18u) != 0u) {
        /* Third gap: clear latch bit 5 (0x20) so the next non-candidate drops out. */
        q_cleared = (q & ~0x23u) | (gap << 2);
        __atomic_store_n(&g->qualify_state, q_cleared, __ATOMIC_RELEASE);
    } else {
        gap += 1u;
        q_cleared = (q_cleared & ~0x1Cu) | (gap << 2);
        __atomic_store_n(&g->qualify_state, q_cleared, __ATOMIC_RELEASE);
    }

    if (en != 0u) {
        __atomic_fetch_add(&g->gate_accept, 1u, __ATOMIC_RELAXED);
        return 1u;
    }
    return orig_ret;
}

void mf_confirm_update_trap_state(mf_confirm_gate_t *g, uint8_t in_focus,
                                  uint32_t dir_raw, uint32_t now_ms)
{
    if (!g) return;
    if (!__atomic_load_n(&g->enabled, __ATOMIC_ACQUIRE) ||
        dir_raw == Z8_MF_RAW_NONE || dir_raw >= Z8_MF_RAW_BLINK) {
        if (__atomic_load_n(&g->trap_state, __ATOMIC_RELAXED) != MF_TRAP_UNKNOWN) {
            __atomic_store_n(&g->trap_state, MF_TRAP_UNKNOWN, __ATOMIC_RELEASE);
            __atomic_store_n(&g->trap_change_ms, now_ms, __ATOMIC_RELEASE);
        }
        __atomic_store_n(&g->defocus_since_ms, 0u, __ATOMIC_RELAXED);
        return;
    }

    if (in_focus || dir_raw == Z8_MF_RAW_IN_FOCUS) {
        __atomic_store_n(&g->defocus_since_ms, 0u, __ATOMIC_RELAXED);
        if (__atomic_load_n(&g->trap_state, __ATOMIC_RELAXED) != MF_TRAP_CONFIRMED) {
            __atomic_store_n(&g->trap_state, MF_TRAP_CONFIRMED, __ATOMIC_RELEASE);
            __atomic_store_n(&g->trap_change_ms, now_ms, __ATOMIC_RELEASE);
        }
        return;
    }

    /* Defocused (dir_raw == POS or NEG): debounce 150 ms before leaving CONFIRMED. */
    uint8_t cur = __atomic_load_n(&g->trap_state, __ATOMIC_RELAXED);
    if (cur == MF_TRAP_CONFIRMED) {
        uint32_t since = __atomic_load_n(&g->defocus_since_ms, __ATOMIC_RELAXED);
        if (since == 0u) {
            __atomic_store_n(&g->defocus_since_ms, now_ms ? now_ms : 1u, __ATOMIC_RELAXED);
            return;
        }
        if ((uint32_t)(now_ms - since) < MF_TRAP_DEFOCUS_DEBOUNCE_MS) {
            return;
        }
    }
    __atomic_store_n(&g->defocus_since_ms, 0u, __ATOMIC_RELAXED);
    if (cur != MF_TRAP_DEFOCUSED) {
        __atomic_store_n(&g->trap_state, MF_TRAP_DEFOCUSED, __ATOMIC_RELEASE);
        __atomic_store_n(&g->trap_change_ms, now_ms, __ATOMIC_RELEASE);
    }
}

uint8_t z8_mf_confirm_get_state(uint32_t *out_age_ms)
{
    uint8_t st = __atomic_load_n(&mf_confirm_gate_state.trap_state, __ATOMIC_ACQUIRE);
    if (out_age_ms) {
        uint32_t chg = __atomic_load_n(&mf_confirm_gate_state.trap_change_ms, __ATOMIC_ACQUIRE);
        uint32_t now = mf_confirm_now_ms();
        *out_age_ms = (now >= chg) ? (uint32_t)(now - chg) : 0u;
    }
    return st;
}

uint32_t mf_confirm_admit_el1_hook(uint32_t orig_ret)
{
#ifndef V71R7_HOST_TEST
    if ((z8_system_state() != Z8_SYSTEM_READY) || !__atomic_load_n(&mf_confirm_enabled_flag, __ATOMIC_ACQUIRE)) {
        return orig_ret;
    }
    uint32_t mf_mode = *(const volatile uint32_t *)(uintptr_t)Z8_DRAM_MF_MODE_VA;
    uint32_t lens_type = *(const volatile uint32_t *)(uintptr_t)Z8_DRAM_NONCPU_LENS_VA;
    uint32_t dir_raw = *(const volatile uint32_t *)(uintptr_t)Z8_DRAM_MF_DIR_RAW_VA;
    return mf_confirm_admit_step(&mf_confirm_gate_state, orig_ret,
                                 mf_mode, lens_type, dir_raw, 0u);
#else
    return orig_ret;
#endif
}
