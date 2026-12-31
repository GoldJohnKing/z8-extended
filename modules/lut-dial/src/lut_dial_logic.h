/* SPDX-License-Identifier: GPL-3.0-only */
/* Arithmetic of lut-dial without any address, so the host test uses the same code. */
#ifndef LUT_DIAL_LOGIC_H
#define LUT_DIAL_LOGIC_H

#include <stdint.h>

#define DIAL_VIEW   11u          /* the stock dial shows at most so many names, from a list of 11 pointers */
#define DIAL_LABEL  12u
#define DIAL_BANKS  4u           /* custom settings banks A to D each have their own f1 tiles */
#define DIAL_TILES  12u
#define DIAL_VALUES 8u           /* settings in the file: two per bank, six tiles in each */

/* The names that the dial shows of `count`. When more than DIAL_VIEW entries exist, the window wraps
 * circularly around `selected` (always at slot DIAL_VIEW / 2). Entry 0 is OFF. */
typedef struct DialView {
    uint32_t start, length;
} DialView;

static inline DialView dial_view(uint32_t count, uint32_t selected)
{
    DialView v = {0, count < DIAL_VIEW ? count : DIAL_VIEW};

    if (count > DIAL_VIEW)
        v.start = (selected + count - DIAL_VIEW / 2u) % count;
    return v;
}

static inline uint32_t dial_slot_item(DialView v, uint32_t count, uint32_t slot)
{
    return (v.start + slot) % count;
}

static inline uint32_t dial_pos(DialView v, uint32_t count, uint32_t entry)
{
    return (entry + count - v.start) % count;
}

/* Where the stock animation starts when the dial goes from `shown` to `next` (placed at `to` inside `v`):
 * uses shortest circular direction, clamped to at most four steps away inside `v`. */
static inline uint32_t dial_from(DialView v, uint32_t count, uint32_t shown, uint32_t next, uint32_t to)
{
    int64_t diff = (int64_t)next - (int64_t)shown;
    int64_t half = (int64_t)count / 2;

    if (diff > half)
        diff -= (int64_t)count;
    else if (diff < -half)
        diff += (int64_t)count;
    if (diff > 4)
        diff = 4;
    else if (diff < -4)
        diff = -4;

    if (count <= DIAL_VIEW)
        return shown < v.length ? shown : to;

    int64_t from = (int64_t)to - diff;
    if (from < 0)
        from = 0;
    else if (from >= (int64_t)v.length)
        from = (int64_t)v.length - 1;
    return (uint32_t)from;
}

/* "OFF", "L01", "L02" ... */
static inline void dial_label(char out[DIAL_LABEL], uint32_t n)
{
    uint32_t digits = 2;

    if (!n) {
        out[0] = 'O';
        out[1] = out[2] = 'F';
        out[3] = 0;
        return;
    }
    for (uint32_t q = n / 100u; q; q /= 10u)
        digits++;
    out[0] = 'L';
    out[digits + 1u] = 0;
    for (; digits; digits--, n /= 10u)
        out[digits] = (char)('0' + n % 10u);
}

/* The dial wraps round through OFF. The stock code counts the other way round. */
static inline uint32_t dial_turn(uint32_t index, uint32_t count, int32_t delta)
{
    int64_t next = ((int64_t)index - delta) % (int64_t)count;

    return (uint32_t)(next < 0 ? next + (int64_t)count : next);
}

/* OK, a tap and the dials in the i-menu go round, through OFF. */
static inline uint32_t dial_cycle(uint32_t index, uint32_t count, int32_t delta)
{
    int64_t next = ((int64_t)index + delta) % (int64_t)count;

    return (uint32_t)(next < 0 ? next + (int64_t)count : next);
}

static inline void dial_unpack(const uint8_t values[DIAL_VALUES], uint32_t tiles[DIAL_BANKS])
{
    for (uint32_t b = 0; b < DIAL_BANKS; b++)
        tiles[b] = (values[2u * b] & 63u) | (values[2u * b + 1u] & 63u) << 6;
}

static inline void dial_pack(const uint32_t tiles[DIAL_BANKS], uint8_t values[DIAL_VALUES])
{
    for (uint32_t b = 0; b < DIAL_BANKS; b++) {
        values[2u * b] = tiles[b] & 63u;
        values[2u * b + 1u] = tiles[b] >> 6 & 63u;
    }
}

/* The file name in a path */
static inline const char *dial_name(const char *path)
{
    const char *name = path;

    for (; *path; path++)
        if (*path == '\\')
            name = path + 1;
    return name;
}

#endif /* LUT_DIAL_LOGIC_H */
