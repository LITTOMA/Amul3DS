@ Redirect the standard SDK data: mount to an ordinary per-title SD directory.

.section .data.savedirRedirPatch, "aw", %progbits
.align 4

.global savedirRedirPatch
savedirRedirPatch:
    @ Entry trampoline for fsTryOpenFile.
    b       savedirOpenFile
.global savedirRedirPatchSubstitutedFile
savedirRedirPatchSubstitutedFile:
    .word   0xdead1000
.global savedirRedirPatchHookFile
savedirRedirPatchHookFile:
    .word   0xdead1001

.global savedirRedirPatchDirectory
savedirRedirPatchDirectory:
    @ Entry trampoline for fsTryOpenDirectory.
    b       savedirOpenDirectory
.global savedirRedirPatchSubstitutedDirectory
savedirRedirPatchSubstitutedDirectory:
    .word   0xdead1002
.global savedirRedirPatchHookDirectory
savedirRedirPatchHookDirectory:
    .word   0xdead1003

.global savedirRedirPatchCreateFile
savedirRedirPatchCreateFile:
    b       savedirCreateFile
.global savedirRedirPatchSubstitutedCreateFile
savedirRedirPatchSubstitutedCreateFile:
    .word   0xdead1004
.global savedirRedirPatchHookCreateFile
savedirRedirPatchHookCreateFile:
    .word   0xdead1005

.global savedirRedirPatchDeleteFile
savedirRedirPatchDeleteFile:
    b       savedirDeleteFile
.global savedirRedirPatchSubstitutedDeleteFile
savedirRedirPatchSubstitutedDeleteFile:
    .word   0xdead1006
.global savedirRedirPatchHookDeleteFile
savedirRedirPatchHookDeleteFile:
    .word   0xdead1007

.global savedirRedirPatchCreateDirectory
savedirRedirPatchCreateDirectory:
    b       savedirCreateDirectory
.global savedirRedirPatchSubstitutedCreateDirectory
savedirRedirPatchSubstitutedCreateDirectory:
    .word   0xdead1008
.global savedirRedirPatchHookCreateDirectory
savedirRedirPatchHookCreateDirectory:
    .word   0xdead1009

.global savedirRedirPatchDeleteDirectory
savedirRedirPatchDeleteDirectory:
    b       savedirDeleteDirectory
.global savedirRedirPatchSubstitutedDeleteDirectory
savedirRedirPatchSubstitutedDeleteDirectory:
    .word   0xdead100a
.global savedirRedirPatchHookDeleteDirectory
savedirRedirPatchHookDeleteDirectory:
    .word   0xdead100b

.global savedirRedirPatchMount
savedirRedirPatchMount:
    @ Preserve the SDK's SaveData lifecycle.  An empty per-ROM directory is
    @ an unformatted save container, not a successfully mounted empty save.
    adr     r12, savedirRedirPatchInitializedAddress
    ldr     r12, [r12]
    ldr     r2, [r12]
    cmp     r2, #0
    bne     savedirMountStateReady
    adr     r2, savedirRedirPatchInitialState
    ldr     r2, [r2]
    str     r2, [r12]

savedirMountStateReady:
    cmp     r2, #1
    beq     savedirMountInitialized
    adr     r0, savedirNotFormatted
    ldr     r0, [r0]
    bx      lr

savedirMountInitialized:
    mov     r1, #9
.global savedirRedirPatchMountOriginal
savedirRedirPatchMountOriginal:
    .word   0xdead100c

.global savedirRedirPatchFormatSaveData
savedirRedirPatchFormatSaveData:
    @ FSUSER_FormatSaveData is the transition from an unformatted SaveData
    @ container to a mountable one.  Rosalina has already created the backing
    @ directory, so make that transition explicit and let the SDK retry its
    @ normal mount path.
    adr     r12, savedirRedirPatchInitializedAddress
    ldr     r12, [r12]
    mov     r0, #1
    str     r0, [r12]
    mov     r0, #0
    bx      lr

.global savedirRedirPatchDeleteSaveData
savedirRedirPatchDeleteSaveData:
    @ The title's original FSUSER_DeleteSaveData targets an installed SaveData
    @ archive.  This title instead owns an ordinary per-ROM directory on SD,
    @ so reproduce the same container lifecycle on that directory: open SDMC,
    @ recursively remove the container, recreate it empty, then let the SDK's
    @ normal FormatSaveData -> mount retry continue.
    stmfd   sp!, {r4-r10, lr}
    ldr     r4, [r0]                    @ fs:USER session handle
    mrc     p15, 0, r5, c13, c0, 3
    add     r5, r5, #0x80               @ thread command buffer

    @ FSUSER_OpenArchive(ARCHIVE_SDMC, PATH_EMPTY).
    ldr     r0, savedirOpenArchiveCommand
    str     r0, [r5, #0]
    mov     r0, #9
    str     r0, [r5, #4]
    mov     r0, #1
    str     r0, [r5, #8]
    str     r0, [r5, #12]
    mov     r0, #1
    mov     r0, r0, lsl #14
    add     r0, r0, #2
    str     r0, [r5, #16]
    adr     r0, savedirEmptyArchivePath
    str     r0, [r5, #20]
    mov     r0, r4
    svc     0x32
    cmp     r0, #0
    bne     savedirDeleteSaveReturn
    ldr     r0, [r5, #4]
    cmp     r0, #0
    bne     savedirDeleteSaveReturn
    ldr     r6, [r5, #8]                @ SDMC archive low word
    ldr     r7, [r5, #12]               @ SDMC archive high word

    @ FSUSER_DeleteDirectoryRecursively on this ROM's save root.
    ldr     r0, savedirDeleteTreeCommand
    str     r0, [r5, #0]
    mov     r0, #0
    str     r0, [r5, #4]
    str     r6, [r5, #8]
    str     r7, [r5, #12]
    mov     r0, #3                      @ PATH_ASCII
    str     r0, [r5, #16]
    mov     r0, #46                     @ path bytes including NUL
    str     r0, [r5, #20]
    ldr     r0, savedirArchivePathDescriptor
    str     r0, [r5, #24]
    adr     r0, savedirRedirPatchArchivePath
    str     r0, [r5, #28]
    mov     r0, r4
    svc     0x32
    cmp     r0, #0
    movne   r9, r0
    bne     savedirDeleteSaveClose
    ldr     r9, [r5, #4]
    cmp     r9, #0
    beq     savedirDeleteSaveCreate
    ldr     r0, savedirFileNotFound
    cmp     r9, r0
    beq     savedirDeleteSaveCreate
    ldr     r0, savedirPathNotFound
    cmp     r9, r0
    beq     savedirDeleteSaveCreate
    ldr     r0, savedirNotFound
    cmp     r9, r0
    bne     savedirDeleteSaveClose
    b       savedirDeleteSaveCreate

.balign 4
.global savedirRedirPatchArchivePath
savedirRedirPatchArchivePath:
    .ascii  "/luma/saves/"
.global savedirRedirPatchArchiveTitleId
savedirRedirPatchArchiveTitleId:
    .ascii  "0000000000000000/"
.global savedirRedirPatchArchiveRomId
savedirRedirPatchArchiveRomId:
    .ascii  "0000000000000000\0"

.balign 4

savedirDeleteSaveCreate:
    @ Recreate the empty container; FormatSaveData will mark it mountable.
    ldr     r0, savedirCreateDirectoryCommand
    str     r0, [r5, #0]
    mov     r0, #0
    str     r0, [r5, #4]
    str     r6, [r5, #8]
    str     r7, [r5, #12]
    mov     r0, #3
    str     r0, [r5, #16]
    mov     r0, #46
    str     r0, [r5, #20]
    mov     r0, #0                      @ attributes
    str     r0, [r5, #24]
    ldr     r0, savedirArchivePathDescriptor
    str     r0, [r5, #28]
    adr     r0, savedirRedirPatchArchivePath
    str     r0, [r5, #32]
    mov     r0, r4
    svc     0x32
    cmp     r0, #0
    movne   r9, r0
    ldreq   r9, [r5, #4]

savedirDeleteSaveClose:
    @ Always release the temporary SDMC archive.  Preserve an earlier error.
    ldr     r0, savedirCloseArchiveCommand
    str     r0, [r5, #0]
    str     r6, [r5, #4]
    str     r7, [r5, #8]
    mov     r0, r4
    svc     0x32
    cmp     r9, #0
    movne   r0, r9
    bne     savedirDeleteSaveReturn
    cmp     r0, #0
    bne     savedirDeleteSaveReturn
    ldr     r0, [r5, #4]
    cmp     r0, #0
    bne     savedirDeleteSaveReturn

    @ The empty directory is now an unformatted replacement container.
    adr     r0, savedirRedirPatchInitializedAddress
    ldr     r0, [r0]
    mov     r1, #2
    str     r1, [r0]
    mov     r0, #0

savedirDeleteSaveReturn:
    ldmfd   sp!, {r4-r10, pc}

savedirNotFormatted:
    .word   0xc8a04554

savedirOpenArchiveCommand:
    .word   0x080c00c2
savedirDeleteTreeCommand:
    .word   0x08070142
savedirCreateDirectoryCommand:
    .word   0x08090182
savedirCloseArchiveCommand:
    .word   0x080e0080
savedirArchivePathDescriptor:
    .word   0x000b8002
savedirFileNotFound:
    .word   0xc8804470
savedirPathNotFound:
    .word   0xc8804471
savedirNotFound:
    .word   0xc8804478
savedirEmptyArchivePath:
    .byte   0

.balign 4

.global savedirRedirPatchInitializedAddress
savedirRedirPatchInitializedAddress:
    .word   0xdead100d

.global savedirRedirPatchInitialState
savedirRedirPatchInitialState:
    .word   0xdead100e

savedirOpenFile:
    adr     r12, savedirRedirPatchSubstitutedFile
    b       savedirRedirectPathR1

savedirOpenDirectory:
    adr     r12, savedirRedirPatchSubstitutedDirectory

savedirRedirectPathR1:
    stmfd   sp!, {r0-r12, lr}
    mov     r5, #4
    ldr     r0, [sp, #4]
    b       savedirRedirectPath

savedirCreateFile:
    adr     r12, savedirRedirPatchSubstitutedCreateFile
    b       savedirRedirectPathR0

savedirDeleteFile:
    adr     r12, savedirRedirPatchSubstitutedDeleteFile
    b       savedirRedirectPathR0

savedirCreateDirectory:
    adr     r12, savedirRedirPatchSubstitutedCreateDirectory
    b       savedirRedirectPathR0

savedirDeleteDirectory:
    adr     r12, savedirRedirPatchSubstitutedDeleteDirectory

savedirRedirectPathR0:
    stmfd   sp!, {r0-r12, lr}
    mov     r5, #0
    ldr     r0, [sp, #0]

savedirRedirectPath:
    @ r12 is deliberately saved in place of the caller's scratch r12.  It is
    @ the trampoline that executes the substituted instruction and branches
    @ back to the original function at +4.
    @ Only rewrite UTF-16 paths beginning with "data:".
    adr     r1, savedirDataMount
    mov     r2, #5
savedirCompareMount:
    ldrh    r3, [r0], #2
    ldrb    r4, [r1], #1
    cmp     r3, r4
    bne     savedirCallOriginal
    subs    r2, r2, #1
    bne     savedirCompareMount

    @ r0 now points just past "data:".  Reserve only the stack the rewritten
    @ path needs: some titles call FS from threads with small heap-allocated
    @ stacks, and an overflow there corrupts the heap object right below.
    mov     r6, r0
    mov     r2, #0
savedirMeasureSuffix:
    ldrh    r3, [r6], #2
    add     r2, r2, #1
    cmp     r3, #0
    beq     savedirMeasured
    cmp     r2, #0x100
    blo     savedirMeasureSuffix
    b       savedirCallOriginal
savedirMeasured:
    @ Bytes for prefix + separator + suffix with terminator, 8-byte aligned.
    add     r2, r2, #(savedirRedirPatchPrefixEnd - savedirRedirPatchCustomPath + 1 + 3)
    bic     r2, r2, #3
    mov     r7, r2, lsl #1
    sub     sp, sp, r7
    mov     r3, sp
    adr     r1, savedirRedirPatchCustomPath

    @ Convert the fixed ASCII prefix to UTF-16, excluding its terminator.
savedirCopyPrefix:
    ldrb    r2, [r1], #1
    cmp     r2, #0
    beq     savedirAppendSuffix
    strh    r2, [r3], #2
    b       savedirCopyPrefix

savedirAppendSuffix:
    @ Keep a single separator between the title directory and a non-empty
    @ relative suffix; an existing leading slash is copied by the loop.
    ldrh    r2, [r0]
    cmp     r2, #0x2f
    cmpne   r2, #0
    movne   r2, #0x2f
    strneh  r2, [r3], #2

savedirCopySuffix:
    ldrh    r2, [r0], #2
    strh    r2, [r3], #2
    cmp     r2, #0
    bne     savedirCopySuffix

savedirInvokeOriginal:
    @ Invoke the complete original SDK function with only the path replaced.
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

    @ Preserve the original function's result while restoring caller state.
    add     sp, sp, r7
    str     r0, [sp]
    ldmfd   sp!, {r0-r12, lr}
    bx      lr

savedirCallOriginal:
    @ No matching path (or no safe scratch capacity): execute the untouched
    @ function through its substituted-instruction trampoline.
    ldmfd   sp!, {r0-r12, lr}
    bx      r12

.pool
.balign 4

savedirDataMount:
    .ascii  "data:"


.global savedirRedirPatchCustomPath
savedirRedirPatchCustomPath:
    .ascii  "data:/luma/saves/"
.global savedirRedirPatchTitleId
savedirRedirPatchTitleId:
    .ascii  "0000000000000000/"
.global savedirRedirPatchRomId
savedirRedirPatchRomId:
    .ascii  "0000000000000000"
savedirRedirPatchPrefixEnd:
    .byte   0

.balign 4
_savedirRedirPatchEnd:

.global savedirRedirPatchSize
savedirRedirPatchSize:
    .word _savedirRedirPatchEnd - savedirRedirPatch
