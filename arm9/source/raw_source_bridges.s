@ SPDX-License-Identifier: GPL-3.0-or-later
.syntax unified
.arm
.section .text.raw_source_bridges, "ax", %progbits
.balign 4
.global rawSourceCommandBridge
rawSourceCommandBridge:
    mov r0, r4
    bl rawSourceCommand
    add sp, sp, #0x17c
    pop {r4-r11, pc}

.global rawSourceCaptureBridge
rawSourceCaptureBridge:
    push {r0-r3, r12, lr}
    mov r1, r7
    add r2, sp, #24
    bl rawSourceCapture
    pop {r0-r3, r12, lr}
    @ Replay both displaced instructions, with the original stack/condition.
    cmp r0, #0
    str r0, [sp, #12]
    bx lr

.global rawSourceNcchReturnBridge
rawSourceNcchReturnBridge:
    @ Replaces `mov r0, sp; str r5, [r4, #12]` (r4=factory, r5=NCCH) while
    @ the caller holds the factory lock.
    push {r0-r3, r12, lr}
    mov r0, r4
    mov r1, r5
    bl rawSourceReturnNcch
    pop {r0-r3, r12, lr}
    mov r0, sp
    bx lr
