/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 s3lemming and contributors (z9-firmware-patch)
 * Z8 C 3.11 adaptation: PIPA12344/z8-card-wav
 * Feature-zone integration, PR #1 seq_end and Live Photo DONE hook: z8-extended
 *
 * Hook trampolines for modules/card-wav.  module.json lists the stock sites.
 * All sites except notice_sync_end and notice_async_end are function entries
 * where x16 is IP0 scratch; notice_sync_end (0x40E35420) and notice_async_end
 * (0x40E35590) are function epilogues returning immediately, so x16 is free.
 */
    .macro GOTO address
    movz x16, #(\address & 0xFFFF)
    movk x16, #(\address >> 16), lsl #16
    br   x16
    .endm

    .macro ENTRY name
    .section .text.\name, "ax", %progbits
    .balign 4
    .global \name
    .type \name, %function
\name:
    .endm

/* 0x40E3133C: str x24, [sp, #-64]! — sound play worker entry */
    ENTRY card_wav_hook_api
    sub  sp, sp, #96
    stp  x0, x1, [sp]
    stp  x2, x3, [sp, #16]
    stp  x4, x5, [sp, #32]
    stp  x6, x7, [sp, #48]
    str  x30, [sp, #64]
    mov  x0, sp
    bl   m2_api
    cbnz w0, .Lcard_wav_api_rejected
    ldp  x0, x1, [sp]
    ldp  x2, x3, [sp, #16]
    ldp  x4, x5, [sp, #32]
    ldp  x6, x7, [sp, #48]
    bl   card_wav_original_api
    str  x0, [sp, #72]
    mov  x0, sp
    bl   m2_api_result
    ldr  x0, [sp, #72]
    ldr  x30, [sp, #64]
    add  sp, sp, #96
    ret
.Lcard_wav_api_rejected:
    ldr  x30, [sp, #64]
    add  sp, sp, #96
    mov  w0, wzr
    ret
    .size card_wav_hook_api, . - card_wav_hook_api

    ENTRY card_wav_original_api
    str  x24, [sp, #-64]!
    GOTO 0x40e31340
    .size card_wav_original_api, . - card_wav_original_api

/* 0x40D23C4C: sub sp, sp, #144 — PCM descriptor builder */
    ENTRY card_wav_hook_pcm
    sub  sp, sp, #96
    stp  x0, x1, [sp]
    stp  x2, x3, [sp, #16]
    stp  x4, x5, [sp, #32]
    stp  x6, x7, [sp, #48]
    str  x30, [sp, #64]
    mov  x0, sp
    bl   m2_pcm
    ldp  x0, x1, [sp]
    ldp  x2, x3, [sp, #16]
    ldp  x4, x5, [sp, #32]
    ldp  x6, x7, [sp, #48]
    ldr  x30, [sp, #64]
    add  sp, sp, #96
    sub  sp, sp, #144
    GOTO 0x40d23c50
    .size card_wav_hook_pcm, . - card_wav_hook_pcm

/* 0x40F9C5CC: sub sp, sp, #64 — shutter audio flags */
    ENTRY card_wav_hook_flags
    sub  sp, sp, #80
    stp  x0, x1, [sp]
    stp  x2, x3, [sp, #16]
    stp  x4, x5, [sp, #32]
    stp  x6, x7, [sp, #48]
    str  x30, [sp, #64]
    bl   m2_flags
    mov  w9, w0
    ldp  x0, x1, [sp]
    ldp  x2, x3, [sp, #16]
    ldp  x4, x5, [sp, #32]
    ldp  x6, x7, [sp, #48]
    ldr  x30, [sp, #64]
    add  sp, sp, #80
    cbnz w9, 1f
    sub  sp, sp, #64
    GOTO 0x40f9c5d0
1:  ret
    .size card_wav_hook_flags, . - card_wav_hook_flags

/* 0x40F9CDA0: str x20, [sp, #-32]! — terminal sound producer */
    ENTRY card_wav_hook_terminal
    sub  sp, sp, #80
    stp  x0, x1, [sp]
    stp  x2, x3, [sp, #16]
    stp  x4, x5, [sp, #32]
    stp  x6, x7, [sp, #48]
    str  x30, [sp, #64]
    mov  x0, x30
    bl   m2_terminal
    mov  w9, w0
    ldp  x0, x1, [sp]
    ldp  x2, x3, [sp, #16]
    ldp  x4, x5, [sp, #32]
    ldp  x6, x7, [sp, #48]
    ldr  x30, [sp, #64]
    add  sp, sp, #80
    cbnz w9, 1f
    str  x20, [sp, #-32]!
    GOTO 0x40f9cda4
1:  ret
    .size card_wav_hook_terminal, . - card_wav_hook_terminal

/* 0x40F9CC64: movz x8, #0x6fc0 — fast repeat timer */
    ENTRY card_wav_hook_fast_timer
    sub  sp, sp, #80
    stp  x0, x1, [sp]
    stp  x2, x3, [sp, #16]
    stp  x4, x5, [sp, #32]
    stp  x6, x7, [sp, #48]
    str  x30, [sp, #64]
    bl   m2_fast_timer
    mov  w9, w0
    ldp  x0, x1, [sp]
    ldp  x2, x3, [sp, #16]
    ldp  x4, x5, [sp, #32]
    ldp  x6, x7, [sp, #48]
    ldr  x30, [sp, #64]
    add  sp, sp, #80
    cbnz w9, 1f
    movz x8, #0x6fc0
    GOTO 0x40f9cc68
1:  ret
    .size card_wav_hook_fast_timer, . - card_wav_hook_fast_timer

/* 0x40F9CFA4: str x30, [sp, #-16]! — composite route entry */
    ENTRY card_wav_hook_composite
    sub  sp, sp, #80
    stp  x0, x1, [sp]
    stp  x2, x3, [sp, #16]
    stp  x4, x5, [sp, #32]
    stp  x6, x7, [sp, #48]
    str  x30, [sp, #64]
    bl   m2_composite
    ldp  x0, x1, [sp]
    ldp  x2, x3, [sp, #16]
    ldp  x4, x5, [sp, #32]
    ldp  x6, x7, [sp, #48]
    ldr  x30, [sp, #64]
    add  sp, sp, #80
    str  x30, [sp, #-16]!
    GOTO 0x40f9cfa8
    .size card_wav_hook_composite, . - card_wav_hook_composite

/* 0x40F9D06C: movz x8, #0x7014 — deterministic burst sequence teardown */
    ENTRY card_wav_hook_seq_end
    sub  sp, sp, #80
    stp  x0, x1, [sp]
    stp  x2, x3, [sp, #16]
    stp  x4, x5, [sp, #32]
    stp  x6, x7, [sp, #48]
    str  x30, [sp, #64]
    bl   m2_seq_end
    ldp  x0, x1, [sp]
    ldp  x2, x3, [sp, #16]
    ldp  x4, x5, [sp, #32]
    ldp  x6, x7, [sp, #48]
    ldr  x30, [sp, #64]
    add  sp, sp, #80
    movz x8, #0x7014
    GOTO 0x40f9d070
    .size card_wav_hook_seq_end, . - card_wav_hook_seq_end

/* 0x40E35420: ldp x19, x30, [sp, #32] — retire callback after sync final notice */
    ENTRY card_wav_hook_notice_sync_end
    stp  x0, x30, [sp, #-16]!
    bl   m2_notice_retired
    ldp  x0, x30, [sp], #16
    ldp  x19, x30, [sp, #32]
    GOTO 0x40e35424
    .size card_wav_hook_notice_sync_end, . - card_wav_hook_notice_sync_end

/* 0x40E35590: orr w0, wzr, #1 — retire callback after async final notice */
    ENTRY card_wav_hook_notice_async_end
    stp  x0, x30, [sp, #-16]!
    bl   m2_notice_retired
    ldp  x0, x30, [sp], #16
    orr  w0, wzr, #1
    GOTO 0x40e35594
    .size card_wav_hook_notice_async_end, . - card_wav_hook_notice_async_end

/* 0x40F9D194: stp x19, x30, [sp, #-16]! — stock DONE callback (Live Photo retirement) */
    ENTRY card_wav_done_hook
    sub  sp, sp, #32
    stp  x0, x1, [sp]
    str  x30, [sp, #16]
    bl   m2_live_done_check
    ldp  x0, x1, [sp]
    ldr  x30, [sp, #16]
    add  sp, sp, #32
    stp  x19, x30, [sp, #-16]!
    GOTO 0x40f9d198
    .size card_wav_done_hook, . - card_wav_done_hook

    ENTRY notice_slot_0
    mov  x2, x1
    mov  w1, w0
    mov  w0, #0
    b    m2_notice_slot
    .size notice_slot_0, . - notice_slot_0

    ENTRY notice_slot_1
    mov  x2, x1
    mov  w1, w0
    mov  w0, #1
    b    m2_notice_slot
    .size notice_slot_1, . - notice_slot_1

    ENTRY notice_slot_2
    mov  x2, x1
    mov  w1, w0
    mov  w0, #2
    b    m2_notice_slot
    .size notice_slot_2, . - notice_slot_2

    ENTRY notice_slot_3
    mov  x2, x1
    mov  w1, w0
    mov  w0, #3
    b    m2_notice_slot
    .size notice_slot_3, . - notice_slot_3

    ENTRY notice_slot_4
    mov  x2, x1
    mov  w1, w0
    mov  w0, #4
    b    m2_notice_slot
    .size notice_slot_4, . - notice_slot_4

    ENTRY notice_slot_5
    mov  x2, x1
    mov  w1, w0
    mov  w0, #5
    b    m2_notice_slot
    .size notice_slot_5, . - notice_slot_5

    ENTRY notice_slot_6
    mov  x2, x1
    mov  w1, w0
    mov  w0, #6
    b    m2_notice_slot
    .size notice_slot_6, . - notice_slot_6

    ENTRY notice_slot_7
    mov  x2, x1
    mov  w1, w0
    mov  w0, #7
    b    m2_notice_slot
    .size notice_slot_7, . - notice_slot_7

    ENTRY notice_slot_8
    mov  x2, x1
    mov  w1, w0
    mov  w0, #8
    b    m2_notice_slot
    .size notice_slot_8, . - notice_slot_8

    ENTRY notice_slot_9
    mov  x2, x1
    mov  w1, w0
    mov  w0, #9
    b    m2_notice_slot
    .size notice_slot_9, . - notice_slot_9

    ENTRY notice_slot_10
    mov  x2, x1
    mov  w1, w0
    mov  w0, #10
    b    m2_notice_slot
    .size notice_slot_10, . - notice_slot_10

    ENTRY notice_slot_11
    mov  x2, x1
    mov  w1, w0
    mov  w0, #11
    b    m2_notice_slot
    .size notice_slot_11, . - notice_slot_11

    ENTRY notice_slot_12
    mov  x2, x1
    mov  w1, w0
    mov  w0, #12
    b    m2_notice_slot
    .size notice_slot_12, . - notice_slot_12

    ENTRY notice_slot_13
    mov  x2, x1
    mov  w1, w0
    mov  w0, #13
    b    m2_notice_slot
    .size notice_slot_13, . - notice_slot_13

    ENTRY notice_slot_14
    mov  x2, x1
    mov  w1, w0
    mov  w0, #14
    b    m2_notice_slot
    .size notice_slot_14, . - notice_slot_14

    ENTRY notice_slot_15
    mov  x2, x1
    mov  w1, w0
    mov  w0, #15
    b    m2_notice_slot
    .size notice_slot_15, . - notice_slot_15

    ENTRY notice_slot_16
    mov  x2, x1
    mov  w1, w0
    mov  w0, #16
    b    m2_notice_slot
    .size notice_slot_16, . - notice_slot_16

    ENTRY notice_slot_17
    mov  x2, x1
    mov  w1, w0
    mov  w0, #17
    b    m2_notice_slot
    .size notice_slot_17, . - notice_slot_17

    ENTRY notice_slot_18
    mov  x2, x1
    mov  w1, w0
    mov  w0, #18
    b    m2_notice_slot
    .size notice_slot_18, . - notice_slot_18

    ENTRY notice_slot_19
    mov  x2, x1
    mov  w1, w0
    mov  w0, #19
    b    m2_notice_slot
    .size notice_slot_19, . - notice_slot_19

    ENTRY notice_slot_20
    mov  x2, x1
    mov  w1, w0
    mov  w0, #20
    b    m2_notice_slot
    .size notice_slot_20, . - notice_slot_20

    ENTRY notice_slot_21
    mov  x2, x1
    mov  w1, w0
    mov  w0, #21
    b    m2_notice_slot
    .size notice_slot_21, . - notice_slot_21

    ENTRY notice_slot_22
    mov  x2, x1
    mov  w1, w0
    mov  w0, #22
    b    m2_notice_slot
    .size notice_slot_22, . - notice_slot_22

    ENTRY notice_slot_23
    mov  x2, x1
    mov  w1, w0
    mov  w0, #23
    b    m2_notice_slot
    .size notice_slot_23, . - notice_slot_23

    ENTRY notice_slot_24
    mov  x2, x1
    mov  w1, w0
    mov  w0, #24
    b    m2_notice_slot
    .size notice_slot_24, . - notice_slot_24

    ENTRY notice_slot_25
    mov  x2, x1
    mov  w1, w0
    mov  w0, #25
    b    m2_notice_slot
    .size notice_slot_25, . - notice_slot_25

    ENTRY notice_slot_26
    mov  x2, x1
    mov  w1, w0
    mov  w0, #26
    b    m2_notice_slot
    .size notice_slot_26, . - notice_slot_26

    ENTRY notice_slot_27
    mov  x2, x1
    mov  w1, w0
    mov  w0, #27
    b    m2_notice_slot
    .size notice_slot_27, . - notice_slot_27

    ENTRY notice_slot_28
    mov  x2, x1
    mov  w1, w0
    mov  w0, #28
    b    m2_notice_slot
    .size notice_slot_28, . - notice_slot_28

    ENTRY notice_slot_29
    mov  x2, x1
    mov  w1, w0
    mov  w0, #29
    b    m2_notice_slot
    .size notice_slot_29, . - notice_slot_29

    ENTRY notice_slot_30
    mov  x2, x1
    mov  w1, w0
    mov  w0, #30
    b    m2_notice_slot
    .size notice_slot_30, . - notice_slot_30

    ENTRY notice_slot_31
    mov  x2, x1
    mov  w1, w0
    mov  w0, #31
    b    m2_notice_slot
    .size notice_slot_31, . - notice_slot_31

    ENTRY notice_slot_32
    mov  x2, x1
    mov  w1, w0
    mov  w0, #32
    b    m2_notice_slot
    .size notice_slot_32, . - notice_slot_32

    ENTRY notice_slot_33
    mov  x2, x1
    mov  w1, w0
    mov  w0, #33
    b    m2_notice_slot
    .size notice_slot_33, . - notice_slot_33

    ENTRY notice_slot_34
    mov  x2, x1
    mov  w1, w0
    mov  w0, #34
    b    m2_notice_slot
    .size notice_slot_34, . - notice_slot_34

    ENTRY notice_slot_35
    mov  x2, x1
    mov  w1, w0
    mov  w0, #35
    b    m2_notice_slot
    .size notice_slot_35, . - notice_slot_35

    ENTRY notice_slot_36
    mov  x2, x1
    mov  w1, w0
    mov  w0, #36
    b    m2_notice_slot
    .size notice_slot_36, . - notice_slot_36

    ENTRY notice_slot_37
    mov  x2, x1
    mov  w1, w0
    mov  w0, #37
    b    m2_notice_slot
    .size notice_slot_37, . - notice_slot_37

    ENTRY notice_slot_38
    mov  x2, x1
    mov  w1, w0
    mov  w0, #38
    b    m2_notice_slot
    .size notice_slot_38, . - notice_slot_38

    ENTRY notice_slot_39
    mov  x2, x1
    mov  w1, w0
    mov  w0, #39
    b    m2_notice_slot
    .size notice_slot_39, . - notice_slot_39

    ENTRY notice_slot_40
    mov  x2, x1
    mov  w1, w0
    mov  w0, #40
    b    m2_notice_slot
    .size notice_slot_40, . - notice_slot_40

    ENTRY notice_slot_41
    mov  x2, x1
    mov  w1, w0
    mov  w0, #41
    b    m2_notice_slot
    .size notice_slot_41, . - notice_slot_41

    ENTRY notice_slot_42
    mov  x2, x1
    mov  w1, w0
    mov  w0, #42
    b    m2_notice_slot
    .size notice_slot_42, . - notice_slot_42

    ENTRY notice_slot_43
    mov  x2, x1
    mov  w1, w0
    mov  w0, #43
    b    m2_notice_slot
    .size notice_slot_43, . - notice_slot_43

    ENTRY notice_slot_44
    mov  x2, x1
    mov  w1, w0
    mov  w0, #44
    b    m2_notice_slot
    .size notice_slot_44, . - notice_slot_44

    ENTRY notice_slot_45
    mov  x2, x1
    mov  w1, w0
    mov  w0, #45
    b    m2_notice_slot
    .size notice_slot_45, . - notice_slot_45

    ENTRY notice_slot_46
    mov  x2, x1
    mov  w1, w0
    mov  w0, #46
    b    m2_notice_slot
    .size notice_slot_46, . - notice_slot_46

    ENTRY notice_slot_47
    mov  x2, x1
    mov  w1, w0
    mov  w0, #47
    b    m2_notice_slot
    .size notice_slot_47, . - notice_slot_47

    ENTRY notice_slot_48
    mov  x2, x1
    mov  w1, w0
    mov  w0, #48
    b    m2_notice_slot
    .size notice_slot_48, . - notice_slot_48

    ENTRY notice_slot_49
    mov  x2, x1
    mov  w1, w0
    mov  w0, #49
    b    m2_notice_slot
    .size notice_slot_49, . - notice_slot_49

    ENTRY notice_slot_50
    mov  x2, x1
    mov  w1, w0
    mov  w0, #50
    b    m2_notice_slot
    .size notice_slot_50, . - notice_slot_50

    ENTRY notice_slot_51
    mov  x2, x1
    mov  w1, w0
    mov  w0, #51
    b    m2_notice_slot
    .size notice_slot_51, . - notice_slot_51

    ENTRY notice_slot_52
    mov  x2, x1
    mov  w1, w0
    mov  w0, #52
    b    m2_notice_slot
    .size notice_slot_52, . - notice_slot_52

    ENTRY notice_slot_53
    mov  x2, x1
    mov  w1, w0
    mov  w0, #53
    b    m2_notice_slot
    .size notice_slot_53, . - notice_slot_53

    ENTRY notice_slot_54
    mov  x2, x1
    mov  w1, w0
    mov  w0, #54
    b    m2_notice_slot
    .size notice_slot_54, . - notice_slot_54

    ENTRY notice_slot_55
    mov  x2, x1
    mov  w1, w0
    mov  w0, #55
    b    m2_notice_slot
    .size notice_slot_55, . - notice_slot_55

    ENTRY notice_slot_56
    mov  x2, x1
    mov  w1, w0
    mov  w0, #56
    b    m2_notice_slot
    .size notice_slot_56, . - notice_slot_56

    ENTRY notice_slot_57
    mov  x2, x1
    mov  w1, w0
    mov  w0, #57
    b    m2_notice_slot
    .size notice_slot_57, . - notice_slot_57

    ENTRY notice_slot_58
    mov  x2, x1
    mov  w1, w0
    mov  w0, #58
    b    m2_notice_slot
    .size notice_slot_58, . - notice_slot_58

    ENTRY notice_slot_59
    mov  x2, x1
    mov  w1, w0
    mov  w0, #59
    b    m2_notice_slot
    .size notice_slot_59, . - notice_slot_59

    ENTRY notice_slot_60
    mov  x2, x1
    mov  w1, w0
    mov  w0, #60
    b    m2_notice_slot
    .size notice_slot_60, . - notice_slot_60

    ENTRY notice_slot_61
    mov  x2, x1
    mov  w1, w0
    mov  w0, #61
    b    m2_notice_slot
    .size notice_slot_61, . - notice_slot_61

    ENTRY notice_slot_62
    mov  x2, x1
    mov  w1, w0
    mov  w0, #62
    b    m2_notice_slot
    .size notice_slot_62, . - notice_slot_62

    ENTRY notice_slot_63
    mov  x2, x1
    mov  w1, w0
    mov  w0, #63
    b    m2_notice_slot
    .size notice_slot_63, . - notice_slot_63

    .section .rodata.callback_slots, "a", %progbits
    .balign 8
    .global callback_slots
callback_slots:
    .quad notice_slot_0
    .quad notice_slot_1
    .quad notice_slot_2
    .quad notice_slot_3
    .quad notice_slot_4
    .quad notice_slot_5
    .quad notice_slot_6
    .quad notice_slot_7
    .quad notice_slot_8
    .quad notice_slot_9
    .quad notice_slot_10
    .quad notice_slot_11
    .quad notice_slot_12
    .quad notice_slot_13
    .quad notice_slot_14
    .quad notice_slot_15
    .quad notice_slot_16
    .quad notice_slot_17
    .quad notice_slot_18
    .quad notice_slot_19
    .quad notice_slot_20
    .quad notice_slot_21
    .quad notice_slot_22
    .quad notice_slot_23
    .quad notice_slot_24
    .quad notice_slot_25
    .quad notice_slot_26
    .quad notice_slot_27
    .quad notice_slot_28
    .quad notice_slot_29
    .quad notice_slot_30
    .quad notice_slot_31
    .quad notice_slot_32
    .quad notice_slot_33
    .quad notice_slot_34
    .quad notice_slot_35
    .quad notice_slot_36
    .quad notice_slot_37
    .quad notice_slot_38
    .quad notice_slot_39
    .quad notice_slot_40
    .quad notice_slot_41
    .quad notice_slot_42
    .quad notice_slot_43
    .quad notice_slot_44
    .quad notice_slot_45
    .quad notice_slot_46
    .quad notice_slot_47
    .quad notice_slot_48
    .quad notice_slot_49
    .quad notice_slot_50
    .quad notice_slot_51
    .quad notice_slot_52
    .quad notice_slot_53
    .quad notice_slot_54
    .quad notice_slot_55
    .quad notice_slot_56
    .quad notice_slot_57
    .quad notice_slot_58
    .quad notice_slot_59
    .quad notice_slot_60
    .quad notice_slot_61
    .quad notice_slot_62
    .quad notice_slot_63
    .size callback_slots, . - callback_slots
