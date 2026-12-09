@ Compact fallback for titles whose executable text page has too little
@ contiguous padding for the full SaveData lifecycle backend.  It preserves
@ the proven directory path redirection ABI and lets the caller replace the
@ SaveData archive ID directly with ARCHIVE_SDMC.

.section .data.savedirRedirCompactPatch, "aw", %progbits
.align 4

.global savedirRedirCompactPatch
savedirRedirCompactPatch:
    b       compactOpenFile
.global savedirRedirCompactPatchSubstitutedFile
savedirRedirCompactPatchSubstitutedFile:
    .word   0xdead2000
.global savedirRedirCompactPatchHookFile
savedirRedirCompactPatchHookFile:
    .word   0xdead2001

.global savedirRedirCompactPatchDirectory
savedirRedirCompactPatchDirectory:
    b       compactOpenDirectory
.global savedirRedirCompactPatchSubstitutedDirectory
savedirRedirCompactPatchSubstitutedDirectory:
    .word   0xdead2002
.global savedirRedirCompactPatchHookDirectory
savedirRedirCompactPatchHookDirectory:
    .word   0xdead2003

.global savedirRedirCompactPatchCreateFile
savedirRedirCompactPatchCreateFile:
    b       compactCreateFile
.global savedirRedirCompactPatchSubstitutedCreateFile
savedirRedirCompactPatchSubstitutedCreateFile:
    .word   0xdead2004
.global savedirRedirCompactPatchHookCreateFile
savedirRedirCompactPatchHookCreateFile:
    .word   0xdead2005

.global savedirRedirCompactPatchDeleteFile
savedirRedirCompactPatchDeleteFile:
    b       compactDeleteFile
.global savedirRedirCompactPatchSubstitutedDeleteFile
savedirRedirCompactPatchSubstitutedDeleteFile:
    .word   0xdead2006
.global savedirRedirCompactPatchHookDeleteFile
savedirRedirCompactPatchHookDeleteFile:
    .word   0xdead2007

.global savedirRedirCompactPatchCreateDirectory
savedirRedirCompactPatchCreateDirectory:
    b       compactCreateDirectory
.global savedirRedirCompactPatchSubstitutedCreateDirectory
savedirRedirCompactPatchSubstitutedCreateDirectory:
    .word   0xdead2008
.global savedirRedirCompactPatchHookCreateDirectory
savedirRedirCompactPatchHookCreateDirectory:
    .word   0xdead2009

.global savedirRedirCompactPatchDeleteDirectory
savedirRedirCompactPatchDeleteDirectory:
    b       compactDeleteDirectory
.global savedirRedirCompactPatchSubstitutedDeleteDirectory
savedirRedirCompactPatchSubstitutedDeleteDirectory:
    .word   0xdead200a
.global savedirRedirCompactPatchHookDeleteDirectory
savedirRedirCompactPatchHookDeleteDirectory:
    .word   0xdead200b

compactOpenFile:
    adr     r12, savedirRedirCompactPatchSubstitutedFile
    b       compactRedirectPathR1

compactOpenDirectory:
    adr     r12, savedirRedirCompactPatchSubstitutedDirectory

compactRedirectPathR1:
    stmfd   sp!, {r0-r12, lr}
    mov     r5, #4
    ldr     r0, [sp, #4]
    b       compactRedirectPath

compactCreateFile:
    adr     r12, savedirRedirCompactPatchSubstitutedCreateFile
    b       compactRedirectPathR0

compactDeleteFile:
    adr     r12, savedirRedirCompactPatchSubstitutedDeleteFile
    b       compactRedirectPathR0

compactCreateDirectory:
    adr     r12, savedirRedirCompactPatchSubstitutedCreateDirectory
    b       compactRedirectPathR0

compactDeleteDirectory:
    adr     r12, savedirRedirCompactPatchSubstitutedDeleteDirectory

compactRedirectPathR0:
    stmfd   sp!, {r0-r12, lr}
    mov     r5, #0
    ldr     r0, [sp, #0]

compactRedirectPath:
    adr     r1, compactDataMount
    mov     r2, #5
compactCompareMount:
    ldrh    r3, [r0], #2
    ldrb    r4, [r1], #1
    cmp     r3, r4
    bne     compactCallOriginal
    subs    r2, r2, #1
    bne     compactCompareMount

    @ r0 now points just past "data:".  Reserve only the stack the rewritten
    @ path needs: some titles call FS from threads with small heap-allocated
    @ stacks, and an overflow there corrupts the heap object right below.
    mov     r6, r0
    mov     r2, #0
compactMeasureSuffix:
    ldrh    r3, [r6], #2
    add     r2, r2, #1
    cmp     r3, #0
    beq     compactMeasured
    cmp     r2, #0x100
    blo     compactMeasureSuffix
    b       compactCallOriginal
compactMeasured:
    @ Bytes for prefix + separator + suffix with terminator, 8-byte aligned.
    add     r2, r2, #(compactPrefixEnd - savedirRedirCompactPatchCustomPath + 1 + 3)
    bic     r2, r2, #3
    mov     r7, r2, lsl #1
    sub     sp, sp, r7
    mov     r3, sp
    adr     r1, savedirRedirCompactPatchCustomPath

compactCopyPrefix:
    ldrb    r2, [r1], #1
    cmp     r2, #0
    beq     compactAppendSuffix
    strh    r2, [r3], #2
    b       compactCopyPrefix

compactAppendSuffix:
    ldrh    r2, [r0]
    cmp     r2, #0x2f
    cmpne   r2, #0
    movne   r2, #0x2f
    strneh  r2, [r3], #2

compactCopySuffix:
    ldrh    r2, [r0], #2
    strh    r2, [r3], #2
    cmp     r2, #0
    bne     compactCopySuffix

compactInvokeOriginal:
    @ r7 is callee-saved, so it still holds the scratch size afterwards.
    add     r4, sp, r7
    cmp     r5, #0
    moveq   r0, sp
    ldreq   r1, [r4, #4]
    ldrne   r0, [r4, #0]
    movne   r1, sp
    ldr     r2, [r4, #8]
    ldr     r3, [r4, #12]
    ldr     r12, [r4, #48]
    blx     r12

    add     sp, sp, r7
    str     r0, [sp]
    ldmfd   sp!, {r0-r12, lr}
    bx      lr

compactCallOriginal:
    ldmfd   sp!, {r0-r12, lr}
    bx      r12

.pool
.balign 4

compactDataMount:
    .ascii  "data:"

.global savedirRedirCompactPatchCustomPath
savedirRedirCompactPatchCustomPath:
    .ascii  "data:/luma/saves/"
.global savedirRedirCompactPatchTitleId
savedirRedirCompactPatchTitleId:
    .ascii  "0000000000000000/"
.global savedirRedirCompactPatchRomId
savedirRedirCompactPatchRomId:
    .ascii  "0000000000000000"
compactPrefixEnd:
    .byte   0

.balign 4
_savedirRedirCompactPatchEnd:

.global savedirRedirCompactPatchSize
savedirRedirCompactPatchSize:
    .word _savedirRedirCompactPatchEnd - savedirRedirCompactPatch
