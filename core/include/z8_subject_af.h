/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef Z8_SUBJECT_AF_H
#define Z8_SUBJECT_AF_H

#include <stdint.h>

/* Orthogonal photo AF-area unlock bitmask exported by modules/subject-af.
 * Consumers such as bird-af must AND these bits with their own subject check.
 * When subject-af is disabled (--disable subject-af), absent stubs return 0. */
#define Z8_SUBJECT_AF_AREA_SINGLE   (1u << 1)
#define Z8_SUBJECT_AF_AREA_DYNAMIC  (1u << 2)

uint32_t z8_subject_af_photo_areas(void);
uint32_t z8_subject_af_photo_mask(void);

#endif /* Z8_SUBJECT_AF_H */
