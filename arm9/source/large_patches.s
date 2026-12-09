@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@

@ Code originally from delebile and mid-kid

.section .large_patch.reboot, "aw", %progbits
.arm
.align 4

#define copy_launch_stub_stack_top      0x01FFB800
#define copy_launch_stub_stack_bottom   0x01FFA800
#define copy_launch_stub_addr           0x01FF9000

#define argv_addr       (copy_launch_stub_stack_bottom - 0x100)
#define fname_addr      (copy_launch_stub_stack_bottom - 0x200)
#define low_tid_addr    (copy_launch_stub_stack_bottom - 0x300)

#define firm_addr       0x20001000
#define firm_maxsize    0x07FFF000

.global rebootPatch
rebootPatch:
    @ Interesting registers and locations to keep in mind, set just before this code is ran:
    @ - r1: FIRM path in exefs.
    @ - r7 (or r8): pointer to file object
    @   - *r7: vtable
    @       - *(vtable + 0x28): fread function
    @   - *(r7 + 8): file handle

    sub r7, r0, #8
    mov r8, r1

    pxi_wait_recv:
        ldr r2, =0x44846
        ldr r0, =0x10008000
        readPxiLoop1:
            ldrh r1, [r0, #4]
            lsls r1, #0x17
            bmi readPxiLoop1
            ldr r0, [r0, #0xC]
        cmp r0, r2
        bne pxi_wait_recv

    @ Open file
    add r0, r7, #8
    adr r1, rebootPatchFileName
    mov r2, #1
    adr r6, rebootPatchFopenPtr
    ldr r6, [r6]
    orr r6, #1
    blx r6
    cmp r0, #0
    bne panic

    @ Read file
    mov r0, r7
    adr r1, bytes_read
    ldr r2, =firm_addr
    ldr r3, =firm_maxsize
    ldr r6, [r7]
    ldr r6, [r6, #0x28]
    blx r6

    @ Copy the low TID (in UTF-16) of the wanted firm
    ldr r0, =low_tid_addr
    add r1, r8, #0x1A
    mov r2, #0x10
    bl memcpy16

    @ Copy argv[0]
    ldr r0, =fname_addr
    adr r1, rebootPatchFileName
    mov r2, #82
    bl memcpy16

    ldr r0, =argv_addr
    ldr r1, =fname_addr
    ldr r2, =low_tid_addr
    stmia r0, {r1, r2}

    @ Set kernel state
    mov r0, #0
    mov r1, #0
    mov r2, #0
    mov r3, #0
    svc 0x7C

    goto_reboot:
        @ Jump to reboot code
        ldr r0, kernel_func_displ
        add r0, pc @ pc is two instructions ahead of the instruction being executed (12 = 2*4 + 4)
        svc 0x7B

    die:
        b die

    memcpy16:
        cmp r2, #0
        bxeq lr
        add r2, r0, r2
        copy_loop16:
            ldrh r3, [r1], #2
            strh r3, [r0], #2
            cmp r0, r2
            blo copy_loop16
        bx lr

    panic:
        mov r1, r0 @ unused register
        mov r0, #0
        svc 0x3C @ svcBreak(USERBREAK_PANIC)
        b die

kernel_func_displ:
    .word kernelcode_start - goto_reboot - 12

bytes_read:
    .word 0

.global rebootPatchFopenPtr
rebootPatchFopenPtr:
    .word 0

.pool

.global rebootPatchFileName
rebootPatchFileName:
    .skip 2*(80+1)

.balign 4
    kernelcode_start:

    msr cpsr_cxsf, #0xD3  @ disable interrupts and clear flags

    ldr sp, =copy_launch_stub_stack_top

    ldr r0, =copy_launch_stub_addr
    adr r1, copy_launch_stub
    mov r2, #(copy_launch_stub_end - copy_launch_stub)
    bl memcpy32

    @ Disable MPU
    ldr r0, =0x42078 @ alt vector select, enable itcm
    mcr p15, 0, r0, c1, c0, 0

    bl flushCaches

    ldr r0, =copy_launch_stub_addr
    bx r0

    copy_launch_stub:

    ldr r4, =firm_addr

    mov r5, #0
    load_section_loop:
        @ Such checks. Very ghetto. Wow.
        add r3, r4, #0x40
        add r3, r5,lsl #5
        add r3, r5,lsl #4
        ldmia r3, {r6-r8}
        cmp r8, #0
        movne r0, r7
        addne r1, r4, r6
        movne r2, r8
        blne memcpy32
        add r5, #1
        cmp r5, #4
        blo load_section_loop

    mov r0, #2 @ argc
    ldr r1, =argv_addr @ argv
    ldr r2, =0xBABE    @ magic word

    mov r5, #0x20000000
    ldr r6, [r4, #0x08]
    str r6, [r5, #-4]   @ store arm11 entrypoint

    ldr lr, [r4, #0x0c]
    bx lr

    memcpy32:
    add r2, r0, r2
    copy_loop32:
        ldr r3, [r1], #4
        str r3, [r0], #4
        cmp r0, r2
        blo copy_loop32
    bx lr

    .pool

    copy_launch_stub_end:

    flushCaches:

    @ Clean and flush data cache
    mov r1, #0 @ segment counter
    outer_loop:
        mov r0, #0 @ line counter

        inner_loop:
            orr r2, r1, r0 @ generate segment and line address
            mcr p15, 0, r2, c7, c14, 2 @ clean and flush the line
            add r0, #0x20 @ increment to next line
            cmp r0, #0x400
            bne inner_loop

        add r1, #0x40000000
        cmp r1, #0
        bne outer_loop

    @ Drain write buffer
    mcr p15, 0, r1, c7, c10, 4

    @ Flush instruction cache
    mcr p15, 0, r1, c7, c5, 0

    bx lr

.pool
.balign 4

_rebootPatchEnd:

.global rebootPatchSize
rebootPatchSize:
    .word _rebootPatchEnd - rebootPatch

@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@

.section .large_patch.readFileSHA256Vtab11, "aw", %progbits
.arm
.balign 4

.global readFileSHA256Vtab11Patch
readFileSHA256Vtab11Patch: @ Result Write(this, u32 off, u8 *data, u32 size)
    push {r0-r4, lr}

    @ Build a temporary DataChainProcessor on the stack.
    sub sp, #0x14
    push {sp}

    ldr r0, [sp]
    ldr r4, readFileSHA256Vtab11PatchCtorPtr
    blx r4

    ldr r0, [sp]
    ldr r1, [sp, #0x20]
    ldr r2, [sp, #0x24]
    ldr r4, readFileSHA256Vtab11PatchInitPtr
    blx r4

    @ DataChainProcessor::Process(&proc, this, off, 0, size).
    ldr r0, [sp]
    ldr r1, [sp, #0x24]
    str r1, [sp]
    ldr r1, [sp, #0x18]
    ldr r2, [sp, #0x1c]
    mov r3, #0
    ldr r4, readFileSHA256Vtab11PatchProcessPtr
    blx r4

    @ Preserve ProcessBytes' Result in r0 while restoring the caller state.
    add sp, #0x1c
    pop {r1-r4, pc}

.global readFileSHA256Vtab11PatchCtorPtr
.global readFileSHA256Vtab11PatchInitPtr
.global readFileSHA256Vtab11PatchProcessPtr
readFileSHA256Vtab11PatchCtorPtr: .word 0
readFileSHA256Vtab11PatchInitPtr: .word 0
readFileSHA256Vtab11PatchProcessPtr: .word 0

.pool
.balign 4

@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@


@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@

@ Donorless installed-title source substitution.  The official media=1
@ InstalledTitleState and 0x3c content-archive backend remain intact.  For the
@ exact virtual title, the state uses a private RawFactory that returns an
@ immutable NCSD-offset IFile.  FAT32 keeps the selected ROM and
@ NCCH view within 32-bit offsets.

.syntax unified
.section .large_patch.rawimg_diag, "aw", %progbits
.arm
.balign 4

.global rawImgDiagPatch
rawImgDiagPatch:
    adr r12, rawImgCommandThumb + 1
    bx r12

.thumb
.thumb_func
rawImgCommandThumb:
    ldr r5, rawImgBackendAddress
    movs r6, #0
    ldr r0, [r4, #4]
    cmp r0, #1
    beq rawImgCommandArm
    cmp r0, #2
    beq rawImgCommandConfigure
    cmp r0, #4
    beq rawImgCommandCancel
    b rawImgCommandReply

rawImgCommandArm:
    ldr r0, [r5]
    cmp r0, #0
    bne rawImgCommandFailed
    movs r0, #1
    str r0, [r5]
    b rawImgCommandReply

rawImgCommandConfigure:
    ldr r2, [r5]
    cmp r2, #1
    bls rawImgCommandFailed
    adds r7, r2, #0              @ captured official SD outer

    @ The compact RawFile currently uses 32-bit logical bounds.  Reject any
    @ image that cannot be represented instead of silently truncating it.
    ldr r0, [r4, #0x14]          @ NCCH size high
    cmp r0, #0
    bne rawImgCommandFailed
    ldr r0, [r4, #0x10]          @ NCCH size low
    cmp r0, #0
    beq rawImgCommandFailed

    @ One permanent entry owns a private 0x1c RawFactory followed by its
    @ immutable 0x24 RawFile.  The ARM11 IFile handle pins the real SD object
    @ until reboot, so entries need no runtime delete path.
    movs r0, #0x4c
    ldr r3, rawImgAllocatorVeneerPtr
    blx r3
    cmp r0, #0
    beq rawImgCommandFailed
    adds r6, r0, #0
    movs r1, #0
    movs r3, #0x4c
1:
    subs r3, #4
    str r1, [r0, r3]
    bne 1b

    ldr r0, [r4, #0x18]          @ title ID low
    str r0, [r6, #4]
    ldr r0, [r4, #0x1c]          @ title ID high
    str r0, [r6, #8]

    adr r0, rawImgRawFactoryVtable
    str r0, [r6, #0x0c]
    movs r0, #1
    str r0, [r6, #0x1c]          @ recursive lock word
    subs r0, #2
    str r0, [r6, #0x20]          @ recursive lock owner = -1

    ldr r0, [r5, #4]
    str r0, [r6, #0x28]          @ RawFile shared vtable
    ldr r0, [r4, #8]
    str r0, [r6, #0x34]          @ RawFile NCCH base
    ldr r0, [r4, #0x10]
    str r0, [r6, #0x38]          @ RawFile logical size
    ldr r0, [r5, #0x44]
    str r0, [r6, #0x44]          @ Read continuation
    str r7, [r6, #0x48]          @ pinned official outer

    ldr r1, [r5, #0x2c]
    str r1, [r6]
    str r6, [r5, #0x2c]
    movs r0, #0
    str r0, [r5]                 @ arm the next capture slot
    movs r6, #0
    b rawImgCommandReply

rawImgCommandFailed:
    @ r6 is initialized to zero at command entry and is otherwise untouched
    @ on every configure failure edge.
    subs r6, #1
    b rawImgCommandReply

rawImgCommandCancel:
    @ Cancel is used only before publication or on prepare failure.
    str r6, [r5]

rawImgCommandReply:
    str r6, [r4, #4]
    ldr r0, rawImgCommandReplyHeader
    str r0, [r4]
    adr r3, rawImgCommandReturnArm
    bx r3

.arm
rawImgCommandReturnArm:
    add sp, sp, #0x17c
    pop {r4-r11, pc}

.balign 4
.global rawImgOpenCaptureHook
rawImgOpenCaptureHook:
    cmp r0, #0
    str r0, [sp, #12]
    beq 5f
    ldr r1, rawImgBackendAddress
    ldr r2, [r1]
    cmp r2, #1
    streq r0, [r1]
5:
    cmp r0, #0
    bx lr

.thumb
.balign 2
.global rawImgInstalledStatePostInitHook
.thumb_func
rawImgInstalledStatePostInitHook:
    @ This replaces the original `subs r5,r0,#0; bge success` immediately
    @ after InstalledTitleStateInitialize.  Installed titles keep the exact
    @ original result.  A failed raw title is accepted only after an exact
    @ catalog TID match and with a fully ready backend.  Preserve the original
    @ failure in r5 so every non-catalog title remains completely official.
    cmp r0, #0
    bge rawImgInstalledStateInitSuccess
    movs r5, r0
    ldr r2, [sp, #0x20]
    ldr r3, rawImgBackendAddress
    ldr r3, [r3, #0x2c]
rawImgInstalledStateFindEntry:
    cmp r3, #0
    beq rawImgInstalledStateInitFailure
    ldr r1, [r2, #0x0c]
    ldr r0, [r3, #4]
    cmp r1, r0
    bne rawImgInstalledStateNextEntry
    ldr r1, [r2, #0x10]
    ldr r0, [r3, #8]
    cmp r1, r0
    beq rawImgInstalledStateEntryFound
rawImgInstalledStateNextEntry:
    ldr r3, [r3]
    b rawImgInstalledStateFindEntry

rawImgInstalledStateEntryFound:
    @ state+4 is passed to NcchFactoryOpenOrGet, which requires the complete
    @ 0x1c factory/cache/recursive-lock layout.  Install a private RawFactory
    @ with its own vtable; Process9's global factory vtable remains untouched.
    movs r1, r3
    adds r1, #0x0c
    str r1, [r2, #4]
    @ state+0x20 stores the selected entry with bit 0 as the raw sentinel;
    @ state+0x14 enables the remaining official backend setup.
    movs r1, #1
    str r1, [r2, #0x14]
    orrs r3, r1
    str r3, [r2, #0x20]
    movs r0, #0

rawImgInstalledStateInitSuccess:
    movs r5, r0
    ldr r3, rawImgStateContinuationPtr
    bx r3

rawImgInstalledStateInitFailure:
    bx lr

.balign 2
.global rawImgRawFactoryOpen
.thumb_func
rawImgRawFactoryOpen:
    @ Every catalog entry places its immutable RawFile immediately after the
    @ private 0x1c RawFactory, so Open needs no global active-ROM state.
    adds r0, #0x1c
    str r0, [r1]
    movs r0, #0
    bx lr

.global rawImgRawFactoryOpenFailed
rawImgRawFactoryOpenFailed:
    ldr r0, rawImgFactoryOpenFailureResult
    bx lr

.global rawImgRawFactoryRelease
.thumb_func
rawImgRawFactoryRelease:
    @ RawFile is catalog-owned static metadata.  The lazy backend keeps its
    @ real SD files in a small bounded cache; legacy profiles still pin their
    @ real object until reboot.  Neither case owns RawFile here.
    movs r0, #0
    bx lr

.thumb
.balign 4
.global rawImgRawFileReadContinue
.thumb_func
rawImgRawFileReadContinue:
    @ Both extended byte-Read variants reach this continuation with r6 holding
    @ their official outer-vtable slot (+0x38 or +0x3c).  Validate the logical
    @ NCCH range before translating it to the selected ROM offset.
    movs r4, r0
    cmp r3, #0
    bne rawImgRawFileReadBounds
    ldr r5, [sp, #24]
    adds r5, r2, r5
    bcs rawImgRawFileReadBounds
    ldr r0, [r4, #0x10]
    cmp r5, r0
    bhi rawImgRawFileReadBounds
    ldr r5, [r4, #0x0c]
    adds r2, r2, r5
    bcs rawImgRawFileReadBounds
    ldr r0, [r4, #0x20]
    ldr r5, [r0]
    ldr r5, [r5, r6]
    mov r12, r5
    pop {r4, r5, r6}
    add sp, #4
    bx r12

rawImgRawFileReadBounds:
    ldr r0, rawImgReadBoundsResult
    pop {r4, r5, r6, pc}

.balign 2
.global rawImgRawFileGetSize
.thumb_func
rawImgRawFileGetSize:
    @ IFile vtable+0x10 is GetSize.  Report the logical NCCH view, never the
    @ size of the containing .3ds file.
    ldr r0, [r0, #0x10]
    movs r2, #0
    stmia r1!, {r0, r2}
    movs r0, #0
    bx lr

.balign 2
.global rawImgContentSizeCompareHook
.thumb_func
rawImgContentSizeCompareHook:
    @ Replaces `eors r1,r6; orrs r0,r1` in the installed-content size check.
    @ Preserve the official comparison for every normal title.  A raw state
    @ has no installed .app whose size can be compared with exheader
    @ saveDataSize, so force equality only for the exact sentinel-backed
    @ archive.  The following official `beq` consumes our final Z flag.
    .global rawImgContentSizeCompareOp1
rawImgContentSizeCompareOp1:
    eors r1, r6
    .global rawImgContentSizeCompareOp2
rawImgContentSizeCompareOp2:
    orrs r0, r1
    .global rawImgContentSizeOwnerLoad
rawImgContentSizeOwnerLoad:
    ldr r2, [r4, #0x24]
    ldr r2, [r2, #0x20]
    lsls r2, r2, #31
    beq 6f
    movs r0, #0                  @ tagged raw entry forces equality
6:
    cmp r0, #0
    bx lr

.balign 2
.global rawImgInstalledDigestHook
.thumb_func
rawImgInstalledDigestHook:
    @ NcchArchiveBackend vtable+0x68/+0x6c call the same helper with mode 1/0.
    @ That helper opens installed-content source type 5, writes a 0x20-byte
    @ all-01/all-00 marker through IFile+0x0c, and commits it.  A raw NCCH is
    @ immutable and has no installed .cmd-side marker file, so this operation
    @ is a successful no-op only for our exact partially initialized state.
    @ All real installed titles call the untouched official helper.
    ldr r2, [r0, #0x24]
    ldr r2, [r2, #0x20]
    lsls r2, r2, #31
    bne 7f
    ldr r3, rawImgDigestHelperPtr
    bx r3                       @ tail-call official helper with original LR
7:
    movs r0, #0
    bx lr

.balign 4
.global rawImgRawFactoryVtable
.global rawImgRawFactoryOpenPtr
.global rawImgRawFactoryReleasePtr
.global rawImgRawFactoryNoopPtr1
.global rawImgRawFactoryNoopPtr2
rawImgRawFactoryVtable:
    @ Static lifetime: never delete the object itself.  NcchFactoryOpenOrGet
    @ consumes only Open/Release plus the cache and lock fields above.
rawImgRawFactoryNoopPtr1:
    .word 0x08028939
rawImgRawFactoryNoopPtr2:
    .word 0x08028939
rawImgRawFactoryOpenPtr:
    .word 0
rawImgRawFactoryReleasePtr:
    .word 0

.balign 4
.global rawImgBackendAddress
.global rawImgAllocatorVeneerPtr
.global rawImgStateContinuationPtr
.global rawImgDigestHelperPtr
rawImgBackendAddress:
    .word 0
rawImgAllocatorVeneerPtr:
    .word 0x0802B0CC
rawImgCommandReplyHeader:
    .word 0x00450040
rawImgStateContinuationPtr:
    .word 0x0805ECB7
rawImgFactoryOpenFailureResult:
    .word 0xC8804464
rawImgReadBoundsResult:
    .word 0xD9004586
rawImgDigestHelperPtr:
    .word 0x0806E84D
.balign 4
    @ Replace the complete command-45 cave so no stale instructions or literal
    @ words from the original handler remain reachable after this simplification.
    .space 0x1A0 - (. - rawImgDiagPatch), 0
_rawImgDiagPatchEnd:

.global rawImgDiagPatchSize
rawImgDiagPatchSize:
    .word _rawImgDiagPatchEnd - rawImgDiagPatch

@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@

.section .large_patch.rawimg_backend, "aw", %progbits
.balign 4
.global rawImgBackendPatch
.global rawImgBackendTitleIdLow
.global rawImgBackendTitleIdHigh
.global rawImgBackendGetSizePtr
.global rawImgBackendRawFileVtablePtr
.global rawImgBackendRawFileObjectVtablePtr
.global rawImgBackendRawFileNoopPtr
.global rawImgBackendInnerReadPtr
.global rawImgBackendNcchOffset
.global rawImgBackendNcchSize
.global rawImgBackendExtendedReadPtr
.global rawImgBackendSpecialReadPtr
.global rawImgBackendReadContinuePtr
rawImgBackendPatch:
    .word 0                     @ +0x00 capture staging / ready RawFile
rawImgBackendRawFileVtablePtr:
    .word 0                     @ +0x04 RawFile vtable pointer
rawImgBackendRawFileNoopPtr:
    .word 0x08028939            @ +0x08 RawFile vtable+4 no-op destructor
rawImgBackendInnerReadPtr:
    .word 0                     @ +0x0c RawFile vtable+8 compact Read

    @ RawFile vtable+0x10 is GetSize.  The installer fills this slot with the
    @ logical-NCCH implementation.  Branch over the pointer because this same
    @ compact region also hosts the raw-only installed-content hook.
    .thumb
    .balign 2
    .global rawImgInstalledContentCheckHook
.thumb_func
rawImgInstalledContentCheckHook:
    b rawImgInstalledContentCheckBody
    .space 2, 0
rawImgBackendGetSizePtr:
    .word 0                     @ +0x14 RawFile vtable+0x10 GetSize

rawImgInstalledContentCheckBody:
    @ NcchArchiveBackend's vtable+0xa0 validates a content selector against
    @ the installed-content database.  Raw has no installed content record.
    ldr r2, [r0, #0x24]         @ NcchArchiveBackend.state
    ldr r2, [r2, #0x20]         @ InstalledTitleState.provider/raw sentinel
    lsls r2, r2, #31
    beq rawImgInstalledContentCheckFallback
    movs r0, #0
    pop {r2-r6, pc}             @ exact original epilogue on raw success
    .space 0x28 - (. - rawImgBackendPatch), 0

rawImgBackendRawFileObjectVtablePtr:
    .word 0                     @ +0x28 compact RawFile vtable pointer
rawImgBackendTitleIdLow:
    .word 0                     @ +0x2c dynamic raw-entry list head
rawImgBackendTitleIdHigh:
    .word 0                     @ +0x30 reserved
rawImgBackendNcchOffset:
    .word 0                     @ +0x34 NCCH base offset
rawImgBackendNcchSize:
    .word 0                     @ +0x38 NCCH size
rawImgBackendExtendedReadPtr:
    .word 0                     @ +0x3c RawFile vtable+0x38 extended Read

rawImgBackendSpecialReadPtr:
    .word 0                     @ +0x40 RawFile vtable+0x3c special Read
rawImgBackendReadContinuePtr:
    .word 0                     @ +0x44 Read continuation
rawImgBackendSelfPtr:
    .word 0                     @ +0x48 reboot-pinned captured ROM outer IFile

.thumb
.global rawImgBackendRead
.global rawImgBackendInnerRead
.thumb_func
rawImgBackendInnerRead:
    @ The compact +8 method does not read NCCH bytes.  BuildNcchOpenDescriptor
    @ expects the installed-content source descriptor here.  A raw CXI has one
    @ content: identity 1, count 1, selector 0 -> discriminator/offset 0.
    @ stack[0]=destination and stack[4]=requested size.  The current descriptor
    @ builder only consumes the Result and table, but preserve the complete ABI
    @ by reporting the requested byte count as the official source does.
    ldr r0, [sp]
    ldr r3, [sp, #4]
    movs r2, #1
    str r2, [r0]
    str r2, [r0, #4]
    movs r2, #0
    str r2, [r0, #0x20]
    str r3, [r1]
    movs r0, #0
    bx lr

.thumb_func
rawImgBackendRead:
    @ Extended Read ABI: stack[0]=buffer, stack[4]=buffer offset,
    @ stack[8]=size.  The primary continuation performs bounds translation and
    @ dispatches the matching official SD outer +0x38 method.
    movs r6, #0x38
    push {r4, r5, r6, lr}
    ldr r5, [r0, #0x1c]
    bx r5

rawImgInstalledContentCheckFallback:
    lsrs r1, r5, #16            @ flags equivalent to r5 <= 0x0000ffff
    cmp r1, #0
    bx lr                       @ resume at original Thumb `bls`

    @ The installer validates and replaces the entire 0x80-byte zero cave.
    @ Keep the payload exactly cave-sized so a shorter implementation cannot
    @ silently disable all raw-image hooks at boot.
    .space 0x80 - (. - rawImgBackendPatch), 0
_rawImgBackendPatchEnd:

.global rawImgBackendPatchSize
rawImgBackendPatchSize:
    .word _rawImgBackendPatchEnd - rawImgBackendPatch

@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@

@ Process9 2.0/2.1 uses the older eight-byte IFile interface.  Its command-45
@ handler also shares the final 0xe8 bytes with the dispatcher literal pool,
@ so this payload is deliberately separate from the 4.x+ implementation.
.section .large_patch.rawimg_legacy2_diag, "aw", %progbits
.arm
.balign 4

.global rawImgLegacy2DiagPatch
rawImgLegacy2DiagPatch:
    adr r12, rawImgLegacy2CommandThumb + 1
    bx r12

.thumb
.thumb_func
rawImgLegacy2CommandThumb:
    ldr r5, rawImgLegacy2BackendAddress
    movs r6, #0
    ldr r0, [r4, #4]
    cmp r0, #1
    beq rawImgLegacy2CommandArm
    cmp r0, #2
    beq rawImgLegacy2CommandConfigure
    cmp r0, #4
    beq rawImgLegacy2CommandCancel
    b rawImgLegacy2CommandReply

rawImgLegacy2CommandArm:
    ldr r0, [r5]
    cmp r0, #0
    bne rawImgLegacy2CommandFailed
    movs r0, #1
    str r0, [r5]
    b rawImgLegacy2CommandReply

rawImgLegacy2CommandConfigure:
    ldr r2, [r5]
    cmp r2, #1
    bls rawImgLegacy2CommandFailed
    adds r7, r2, #0              @ fully initialized official SD IFile

    @ The legacy adapter has 32-bit base/size fields.  Fail closed if the
    @ ARM11 descriptor cannot be represented without truncation.
    ldr r0, [r4, #0x0c]
    cmp r0, #0
    bne rawImgLegacy2CommandFailed
    ldr r0, [r4, #0x14]
    cmp r0, #0
    bne rawImgLegacy2CommandFailed
    ldr r0, [r4, #0x10]
    cmp r0, #0
    beq rawImgLegacy2CommandFailed

    @ entry = {next, tid[2], RawFactory[0x1c], RawFile[0x10]}.
    movs r0, #0x38
    ldr r3, rawImgLegacy2AllocatorPtr
    blx r3
    cmp r0, #0
    beq rawImgLegacy2CommandFailed
    adds r6, r0, #0
    movs r1, #0
    movs r3, #0x38
1:
    subs r3, #4
    str r1, [r0, r3]
    bne 1b

    ldr r0, [r4, #0x18]
    str r0, [r6, #4]
    ldr r0, [r4, #0x1c]
    str r0, [r6, #8]
    adr r0, rawImgLegacy2RawFactoryVtable
    str r0, [r6, #0x0c]
    movs r0, #1
    str r0, [r6, #0x1c]
    subs r0, #2
    str r0, [r6, #0x20]

    ldr r0, [r5, #4]
    str r0, [r6, #0x28]
    ldr r0, [r4, #8]
    str r0, [r6, #0x2c]
    ldr r0, [r4, #0x10]
    str r0, [r6, #0x30]
    str r7, [r6, #0x34]

    ldr r1, [r5, #8]
    str r1, [r6]
    str r6, [r5, #8]
    movs r0, #0
    str r0, [r5]
    movs r6, #0
    b rawImgLegacy2CommandReply

rawImgLegacy2CommandFailed:
    subs r6, #1
    b rawImgLegacy2CommandReply

rawImgLegacy2CommandCancel:
    str r6, [r5]

rawImgLegacy2CommandReply:
    str r6, [r4, #4]
    ldr r0, rawImgLegacy2ReplyHeader
    str r0, [r4]
    adr r3, rawImgLegacy2CommandReturnArm
    bx r3

.arm
rawImgLegacy2CommandReturnArm:
    add sp, sp, #0x184
    pop {r4-r11, pc}

.thumb
.balign 2
.global rawImgLegacy2OpenCaptureHook
.thumb_func
rawImgLegacy2OpenCaptureHook:
    cmp r0, #0
    str r0, [sp, #0x20]
    beq 2f
    ldr r1, rawImgLegacy2BackendAddress
    ldr r2, [r1]
    cmp r2, #1
    bne 2f
    str r0, [r1]
2:
    cmp r0, #0
    bx lr

.balign 2
.global rawImgLegacy2InstalledStatePostInitHook
.thumb_func
rawImgLegacy2InstalledStatePostInitHook:
    cmp r0, #0
    bge rawImgLegacy2StateSuccess
    ldr r1, rawImgLegacy2NotFoundResult
    cmp r0, r1
    bne rawImgLegacy2StateFailure
    ldr r2, [sp, #0x3c]
    ldr r3, rawImgLegacy2BackendAddress
    ldr r3, [r3, #8]
rawImgLegacy2StateFindEntry:
    cmp r3, #0
    beq rawImgLegacy2StateFailure
    ldr r1, [r2, #0x0c]
    ldr r0, [r3, #4]
    cmp r1, r0
    bne rawImgLegacy2StateNextEntry
    ldr r1, [r2, #0x10]
    ldr r0, [r3, #8]
    cmp r1, r0
    beq rawImgLegacy2StateEntryFound
rawImgLegacy2StateNextEntry:
    ldr r3, [r3]
    b rawImgLegacy2StateFindEntry
rawImgLegacy2StateEntryFound:
    movs r1, r3
    adds r1, #0x0c
    str r1, [r2, #4]
    movs r1, #1
    str r1, [r2, #0x14]
    orrs r3, r1
    str r3, [r2, #0x20]
    movs r0, #0
rawImgLegacy2StateSuccess:
    movs r7, r0
    ldr r3, rawImgLegacy2StateContinuationPtr
    bx r3
rawImgLegacy2StateFailure:
    movs r7, r0
    bx lr

.balign 2
.global rawImgLegacy2RawFactoryOpen
.thumb_func
rawImgLegacy2RawFactoryOpen:
    adds r0, #0x1c
    str r0, [r1]
    movs r0, #0
    bx lr

.balign 2
.global rawImgLegacy2ContentSizeCompareHook
.thumb_func
rawImgLegacy2ContentSizeCompareHook:
    eors r0, r2
    orrs r0, r1
    ldr r2, [r6, #0x24]
    ldr r2, [r2, #0x20]
    lsls r2, r2, #31
    beq 3f
    movs r0, #0
3:
    cmp r0, #0
    bx lr

.balign 2
.global rawImgLegacy2InstalledDigestHook
.thumb_func
rawImgLegacy2InstalledDigestHook:
    ldr r2, [r0, #0x24]
    ldr r2, [r2, #0x20]
    lsls r2, r2, #31
    bne 4f
    ldr r3, rawImgLegacy2DigestHelperPtr
    bx r3
4:
    movs r0, #0
    bx lr

.balign 4
.global rawImgLegacy2RawFactoryNoopPtr1
.global rawImgLegacy2RawFactoryNoopPtr2
.global rawImgLegacy2RawFactoryOpenPtr
.global rawImgLegacy2RawFactoryReleasePtr
rawImgLegacy2RawFactoryVtable:
rawImgLegacy2RawFactoryNoopPtr1:
    .word 0
rawImgLegacy2RawFactoryNoopPtr2:
    .word 0
rawImgLegacy2RawFactoryOpenPtr:
    .word 0
rawImgLegacy2RawFactoryReleasePtr:
    .word 0

.balign 4
.global rawImgLegacy2BackendAddress
.global rawImgLegacy2AllocatorPtr
.global rawImgLegacy2StateContinuationPtr
.global rawImgLegacy2DigestHelperPtr
rawImgLegacy2BackendAddress:
    .word 0
rawImgLegacy2AllocatorPtr:
    .word 0
rawImgLegacy2ReplyHeader:
    .word 0x00450040
rawImgLegacy2NotFoundResult:
    .word 0xC8804478
rawImgLegacy2StateContinuationPtr:
    .word 0
rawImgLegacy2DigestHelperPtr:
    .word 0

.balign 4
    .space 0x15c - (. - rawImgLegacy2DiagPatch), 0
_rawImgLegacy2DiagPatchEnd:

.global rawImgLegacy2DiagPatchSize
rawImgLegacy2DiagPatchSize:
    .word _rawImgLegacy2DiagPatchEnd - rawImgLegacy2DiagPatch

@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@

.section .large_patch.rawimg_legacy2_backend, "aw", %progbits
.balign 4
.global rawImgLegacy2BackendPatch
.global rawImgLegacy2BackendRawFileVtablePtr
.global rawImgLegacy2BackendRawFileDtorPtr
.global rawImgLegacy2BackendRawFileReleasePtr
.global rawImgLegacy2BackendRawFileNoopPtr
.global rawImgLegacy2BackendRawFileReadPtr
.global rawImgLegacy2BackendRawFileGetSizePtr
rawImgLegacy2BackendPatch:
    .word 0                     @ +0x00 capture state / captured official IFile
rawImgLegacy2BackendRawFileVtablePtr:
    .word 0                     @ +0x04 runtime address of vtable at +0x10
    .word 0                     @ +0x08 dynamic entry list
    .word 0                     @ +0x0c reserved
    .word 0                     @ +0x10 vtable+0 (unused)
rawImgLegacy2BackendRawFileDtorPtr:
    .word 0                     @ +0x14 vtable+4
rawImgLegacy2BackendRawFileReleasePtr:
    .word 0                     @ +0x18 vtable+8
rawImgLegacy2BackendRawFileNoopPtr:
    .word 0                     @ +0x1c vtable+0x0c
rawImgLegacy2BackendRawFileReadPtr:
    .word 0                     @ +0x20 vtable+0x10 Read
rawImgLegacy2BackendRawFileGetSizePtr:
    .word 0                     @ +0x24 vtable+0x14 GetSize

.thumb
.balign 2
.global rawImgLegacy2InstalledContentCheckHook
.thumb_func
rawImgLegacy2InstalledContentCheckHook:
    ldr r2, [r4, #0x20]
    lsls r2, r2, #31
    beq 5f
    movs r0, #0
    pop {r1-r7, pc}
5:
    movs r5, r1
    cmp r1, r0
    bx lr

.balign 2
.global rawImgLegacy2RawFileRead
.thumb_func
rawImgLegacy2RawFileRead:
    mov r12, r0
    cmp r3, #0
    bne rawImgLegacy2RawFileBounds
    ldr r0, [sp, #4]
    adds r0, r2, r0
    bcs rawImgLegacy2RawFileBounds
    mov r3, r12
    ldr r3, [r3, #8]
    cmp r0, r3
    bhi rawImgLegacy2RawFileBounds
    mov r0, r12
    ldr r3, [r0, #4]
    adds r2, r2, r3
    bcs rawImgLegacy2RawFileBounds
    ldr r0, [r0, #0x0c]
    ldr r3, [r0]
    ldr r3, [r3, #0x10]
    mov r12, r3
    movs r3, #0                  @ translated physical offset is still 32-bit
    bx r12
rawImgLegacy2RawFileBounds:
    movs r2, #0
    str r2, [r1]
    ldr r0, rawImgLegacy2ReadBoundsResult
    bx lr

.balign 2
.global rawImgLegacy2RawFileGetSize
.thumb_func
rawImgLegacy2RawFileGetSize:
    ldr r0, [r0, #8]
    movs r2, #0
    stmia r1!, {r0, r2}
    movs r0, #0
    bx lr

.balign 4
rawImgLegacy2ReadBoundsResult:
    .word 0xD9004586
    .space 0x80 - (. - rawImgLegacy2BackendPatch), 0
_rawImgLegacy2BackendPatchEnd:

.global rawImgLegacy2BackendPatchSize
rawImgLegacy2BackendPatchSize:
    .word _rawImgLegacy2BackendPatchEnd - rawImgLegacy2BackendPatch

@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@

@ Process9 1.0/1.1 predates both command 45 and the later installed-content
@ factory.  The payload is split across individually audited zero ranges.  It
@ installs a private command-45 dispatcher, captures the official SD IFile,
@ and replaces only matching raw-title states with a read-only RawArchive.
.section .large_patch.rawimg_legacy1_primary, "aw", %progbits
.arm
.balign 4

.global rawImgLegacy1PrimaryPatch
rawImgLegacy1PrimaryPatch:
    mov r4, r0
    sub sp, sp, #0x7c
    adr r12, rawImgLegacy1CommandThumb + 1
    bx r12

.thumb
.thumb_func
rawImgLegacy1CommandThumb:
    ldr r5, rawImgLegacy1BackendRootPtr
    movs r6, #0
    ldr r0, [r4, #4]
    cmp r0, #1
    beq rawImgLegacy1CommandArm
    cmp r0, #2
    beq rawImgLegacy1CommandConfigure
    cmp r0, #4
    beq rawImgLegacy1CommandCancel
    b rawImgLegacy1CommandReply

rawImgLegacy1CommandArm:
    ldr r0, [r5]
    cmp r0, #0
    bne rawImgLegacy1CommandFailed
    movs r0, #1
    str r0, [r5]
    b rawImgLegacy1CommandReply

rawImgLegacy1CommandConfigure:
    ldr r3, rawImgLegacy1ConfigurePtr
    bx r3

rawImgLegacy1CommandFailed:
    subs r6, #1
    b rawImgLegacy1CommandReply

rawImgLegacy1CommandCancel:
    str r6, [r5]

.global rawImgLegacy1CommandReply
rawImgLegacy1CommandReply:
    str r6, [r4, #4]
    ldr r0, rawImgLegacy1ReplyHeader
    str r0, [r4]
    adr r3, rawImgLegacy1CommandReturnArm
    bx r3

.arm
rawImgLegacy1CommandReturnArm:
    add sp, sp, #0x7c
    pop {r4-r11, pc}

.balign 4
.global rawImgLegacy1BackendRootPtr
.global rawImgLegacy1ConfigurePtr
rawImgLegacy1BackendRootPtr:
    .word 0
rawImgLegacy1ConfigurePtr:
    .word 0
rawImgLegacy1ReplyHeader:
    .word 0x00450040

    .space 0x80 - (. - rawImgLegacy1PrimaryPatch), 0
_rawImgLegacy1PrimaryPatchEnd:

.global rawImgLegacy1PrimaryPatchSize
rawImgLegacy1PrimaryPatchSize:
    .word _rawImgLegacy1PrimaryPatchEnd - rawImgLegacy1PrimaryPatch

@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@

.section .large_patch.rawimg_legacy1_config_validate, "aw", %progbits
.thumb
.balign 4
.global rawImgLegacy1ConfigValidatePatch
rawImgLegacy1ConfigValidatePatch:
    ldr r7, [r5]
    cmp r7, #1
    bls rawImgLegacy1ConfigValidateFailed
    ldr r0, [r4, #0x0c]
    cmp r0, #0
    bne rawImgLegacy1ConfigValidateFailed
    ldr r0, [r4, #0x14]
    cmp r0, #0
    bne rawImgLegacy1ConfigValidateFailed
    ldr r0, [r4, #0x10]
    cmp r0, #0
    beq rawImgLegacy1ConfigValidateFailed
    ldr r3, rawImgLegacy1ConfigAllocPtr
    bx r3
rawImgLegacy1ConfigValidateFailed:
    subs r6, #1
    ldr r3, rawImgLegacy1ConfigValidateReplyPtr
    bx r3
.balign 4
.global rawImgLegacy1ConfigAllocPtr
.global rawImgLegacy1ConfigValidateReplyPtr
rawImgLegacy1ConfigAllocPtr:
    .word 0
rawImgLegacy1ConfigValidateReplyPtr:
    .word 0
    .space 0x30 - (. - rawImgLegacy1ConfigValidatePatch), 0
_rawImgLegacy1ConfigValidatePatchEnd:

.global rawImgLegacy1ConfigValidatePatchSize
rawImgLegacy1ConfigValidatePatchSize:
    .word _rawImgLegacy1ConfigValidatePatchEnd - rawImgLegacy1ConfigValidatePatch

@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@

.section .large_patch.rawimg_legacy1_config_alloc, "aw", %progbits
.thumb
.balign 4
.global rawImgLegacy1ConfigAllocPatch
rawImgLegacy1ConfigAllocPatch:
    movs r0, #0xe0
    ldr r3, rawImgLegacy1ConfigAllocatorPtr
    blx r3
    cmp r0, #0
    beq rawImgLegacy1ConfigAllocFailed
    movs r6, r0
    movs r1, #0
    movs r2, #0xe0
1:
    subs r2, #4
    str r1, [r0, r2]
    bne 1b
    ldr r3, rawImgLegacy1ConfigInitPtr
    bx r3
rawImgLegacy1ConfigAllocFailed:
    subs r6, #1
    ldr r3, rawImgLegacy1ConfigAllocReplyPtr
    bx r3
.balign 4
.global rawImgLegacy1ConfigAllocatorPtr
.global rawImgLegacy1ConfigInitPtr
.global rawImgLegacy1ConfigAllocReplyPtr
rawImgLegacy1ConfigAllocatorPtr:
    .word 0
rawImgLegacy1ConfigInitPtr:
    .word 0
rawImgLegacy1ConfigAllocReplyPtr:
    .word 0
    .space 0x30 - (. - rawImgLegacy1ConfigAllocPatch), 0
_rawImgLegacy1ConfigAllocPatchEnd:

.global rawImgLegacy1ConfigAllocPatchSize
rawImgLegacy1ConfigAllocPatchSize:
    .word _rawImgLegacy1ConfigAllocPatchEnd - rawImgLegacy1ConfigAllocPatch

@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@

.section .large_patch.rawimg_legacy1_config_init, "aw", %progbits
.thumb
.balign 4
.global rawImgLegacy1ConfigInitPatch
rawImgLegacy1ConfigInitPatch:
    ldr r1, [r4, #0x18]
    str r1, [r6, #4]
    ldr r1, [r4, #0x1c]
    str r1, [r6, #8]
    ldr r0, [r4, #8]
    str r0, [r6, #0x14]
    ldr r0, [r4, #0x10]
    str r0, [r6, #0x18]
    str r7, [r6, #0x1c]
    movs r0, r6
    movs r3, r5
    ldr r2, rawImgLegacy1ConfigBuildArchivePtr
    blx r2
    ldr r3, rawImgLegacy1ConfigPublishPtr
    bx r3
.balign 4
.global rawImgLegacy1ConfigBuildArchivePtr
.global rawImgLegacy1ConfigPublishPtr
rawImgLegacy1ConfigBuildArchivePtr:
    .word 0
rawImgLegacy1ConfigPublishPtr:
    .word 0
    .space 0x30 - (. - rawImgLegacy1ConfigInitPatch), 0
_rawImgLegacy1ConfigInitPatchEnd:

.global rawImgLegacy1ConfigInitPatchSize
rawImgLegacy1ConfigInitPatchSize:
    .word _rawImgLegacy1ConfigInitPatchEnd - rawImgLegacy1ConfigInitPatch

@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@

.section .large_patch.rawimg_legacy1_config_publish, "aw", %progbits
.thumb
.balign 4
.global rawImgLegacy1ConfigPublishPatch
rawImgLegacy1ConfigPublishPatch:
    ldr r1, [r5, #8]
    str r1, [r6]
    str r6, [r5, #8]
    movs r0, #0
    str r0, [r5]
    movs r6, #0
    ldr r3, rawImgLegacy1ConfigPublishReplyPtr
    bx r3
.balign 4
.global rawImgLegacy1ConfigPublishReplyPtr
rawImgLegacy1ConfigPublishReplyPtr:
    .word 0
    .space 0x20 - (. - rawImgLegacy1ConfigPublishPatch), 0
_rawImgLegacy1ConfigPublishPatchEnd:

.global rawImgLegacy1ConfigPublishPatchSize
rawImgLegacy1ConfigPublishPatchSize:
    .word _rawImgLegacy1ConfigPublishPatchEnd - rawImgLegacy1ConfigPublishPatch

@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@

.section .large_patch.rawimg_legacy1_state, "aw", %progbits
.thumb
.balign 4
.global rawImgLegacy1StatePatch
.global rawImgLegacy1StateHook
rawImgLegacy1StatePatch:
.thumb_func
rawImgLegacy1StateHook:
    ldr r1, [sp, #0x2c]
    str r1, [r0, #0x14]
    push {r0}
    ldr r1, [r0, #0x0c]
    ldr r3, [r0, #0x10]
    ldr r2, rawImgLegacy1StateBackendRootPtr
    ldr r2, [r2, #8]
2:
    cmp r2, #0
    beq 4f
    ldr r0, [r2, #4]
    cmp r0, r1
    bne 3f
    ldr r0, [r2, #8]
    cmp r0, r3
    beq 5f
3:
    ldr r2, [r2]
    b 2b
5:
    ldr r0, [sp]
    adds r1, r2, #0
    adds r1, #0x0c
    str r1, [r0, #4]
    adds r1, #0x60
    str r1, [r0]
4:
    pop {r0}
    bx lr

.balign 4
.global rawImgLegacy1StateBackendRootPtr
rawImgLegacy1StateBackendRootPtr:
    .word 0
    .space 0x40 - (. - rawImgLegacy1StatePatch), 0
_rawImgLegacy1StatePatchEnd:

.global rawImgLegacy1StatePatchSize
rawImgLegacy1StatePatchSize:
    .word _rawImgLegacy1StatePatchEnd - rawImgLegacy1StatePatch

@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@

.section .large_patch.rawimg_legacy1_read, "aw", %progbits
.thumb
.balign 4
.global rawImgLegacy1ReadPatch
.global rawImgLegacy1RawFileRead
rawImgLegacy1ReadPatch:
.thumb_func
rawImgLegacy1RawFileRead:
    mov r12, r0
    cmp r3, #0
    bne rawImgLegacy1RawFileBounds
    ldr r0, [sp, #4]
    adds r0, r2, r0
    bcs rawImgLegacy1RawFileBounds
    mov r3, r12
    ldr r3, [r3, #8]
    cmp r0, r3
    bhi rawImgLegacy1RawFileBounds
    mov r0, r12
    ldr r3, [r0, #4]
    adds r2, r2, r3
    bcs rawImgLegacy1RawFileBounds
    ldr r0, [r0, #0x0c]
    ldr r3, [r0]
    ldr r3, [r3, #0x10]
    mov r12, r3
    movs r3, #0
    bx r12
rawImgLegacy1RawFileBounds:
    ldr r0, rawImgLegacy1BoundsHandlerPtr
    bx r0
.balign 4
.global rawImgLegacy1BoundsHandlerPtr
rawImgLegacy1BoundsHandlerPtr:
    .word 0
    .space 0x30 - (. - rawImgLegacy1ReadPatch), 0
_rawImgLegacy1ReadPatchEnd:

.global rawImgLegacy1ReadPatchSize
rawImgLegacy1ReadPatchSize:
    .word _rawImgLegacy1ReadPatchEnd - rawImgLegacy1ReadPatch

@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@

.section .large_patch.rawimg_legacy1_bounds, "aw", %progbits
.thumb
.balign 4
.global rawImgLegacy1BoundsPatch
rawImgLegacy1BoundsPatch:
    movs r2, #0
    str r2, [r1]
    ldr r0, rawImgLegacy1ReadBoundsResult
    bx lr
.balign 4
rawImgLegacy1ReadBoundsResult:
    .word 0xD9004586
    .space 0x10 - (. - rawImgLegacy1BoundsPatch), 0
_rawImgLegacy1BoundsPatchEnd:

.global rawImgLegacy1BoundsPatchSize
rawImgLegacy1BoundsPatchSize:
    .word _rawImgLegacy1BoundsPatchEnd - rawImgLegacy1BoundsPatch

@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@

.section .large_patch.rawimg_legacy1_dispatch, "aw", %progbits
.arm
.balign 4
.global rawImgLegacy1DispatchPatch
rawImgLegacy1DispatchPatch:
    push {r4-r11, lr}
    ldr r2, [r0]
    mov r2, r2, lsr #16
    cmp r2, #0x45
    ldreq pc, [pc]
    ldr pc, [pc]
.global rawImgLegacy1CommandEntryPtr
.global rawImgLegacy1DispatcherContinuePtr
rawImgLegacy1CommandEntryPtr:
    .word 0
rawImgLegacy1DispatcherContinuePtr:
    .word 0
_rawImgLegacy1DispatchPatchEnd:

.global rawImgLegacy1DispatchPatchSize
rawImgLegacy1DispatchPatchSize:
    .word _rawImgLegacy1DispatchPatchEnd - rawImgLegacy1DispatchPatch

@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@

.section .large_patch.rawimg_legacy1_capture, "aw", %progbits
.thumb
.balign 4
.global rawImgLegacy1CapturePatch
.global rawImgLegacy1OpenCaptureHook
rawImgLegacy1CapturePatch:
.thumb_func
rawImgLegacy1OpenCaptureHook:
    ldr r1, [sp, #0x10]
    str r1, [r5]
    adr r2, rawImgLegacy1BackendRoot
    ldr r3, [r2]
    cmp r3, #1
    bne 6f
    str r1, [r2]
6:
    bx lr
.balign 4
.global rawImgLegacy1BackendRoot
.global rawImgLegacy1BackendNoopPtr
rawImgLegacy1BackendRoot:
    .word 0                     @ +0 capture state / captured official IFile
    .word 0                     @ +4 reserved
    .word 0                     @ +8 raw entry list
rawImgLegacy1BackendNoopPtr:
    .word 0                     @ +0x0c runtime pointer to common no-op
    .space 0x20 - (. - rawImgLegacy1CapturePatch), 0
_rawImgLegacy1CapturePatchEnd:

.global rawImgLegacy1CapturePatchSize
rawImgLegacy1CapturePatchSize:
    .word _rawImgLegacy1CapturePatchEnd - rawImgLegacy1CapturePatch

@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@

.section .large_patch.rawimg_legacy1_build_archive, "aw", %progbits
.thumb
.balign 4
.global rawImgLegacy1BuildArchivePatch
rawImgLegacy1BuildArchivePatch:
    adds r1, r0, #0
    adds r1, #0x20
    str r1, [r0, #0x0c]
    adds r1, #0x34
    str r1, [r0, #0x10]
    ldr r2, [r3, #0x0c]
    adds r0, #0x20
    movs r1, #0x34
7:
    subs r1, #4
    str r2, [r0, r1]
    bne 7b
    subs r2, #0x18
    str r2, [r0, #8]
    subs r0, #0x20
    ldr r2, rawImgLegacy1BuildFilePtr
    bx r2
.balign 4
.global rawImgLegacy1BuildFilePtr
rawImgLegacy1BuildFilePtr:
    .word 0
    .space 0x30 - (. - rawImgLegacy1BuildArchivePatch), 0
_rawImgLegacy1BuildArchivePatchEnd:

.global rawImgLegacy1BuildArchivePatchSize
rawImgLegacy1BuildArchivePatchSize:
    .word _rawImgLegacy1BuildArchivePatchEnd - rawImgLegacy1BuildArchivePatch

@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@

.section .large_patch.rawimg_legacy1_build_file, "aw", %progbits
.thumb
.balign 4
.global rawImgLegacy1BuildFilePatch
rawImgLegacy1BuildFilePatch:
    adds r0, #0x54
    ldr r2, [r3, #0x0c]
    movs r1, #0x18
9:
    subs r1, #4
    str r2, [r0, r1]
    bne 9b
    ldr r2, rawImgLegacy1ReadPtr
    str r2, [r0, #0x10]
    ldr r2, rawImgLegacy1GetSizePtr
    str r2, [r0, #0x14]
    subs r0, #0x54
    ldr r2, rawImgLegacy1BuildClonePtr
    bx r2
.balign 4
.global rawImgLegacy1ReadPtr
.global rawImgLegacy1GetSizePtr
.global rawImgLegacy1BuildClonePtr
rawImgLegacy1ReadPtr:
    .word 0
rawImgLegacy1GetSizePtr:
    .word 0
rawImgLegacy1BuildClonePtr:
    .word 0
    .space 0x30 - (. - rawImgLegacy1BuildFilePatch), 0
_rawImgLegacy1BuildFilePatchEnd:

.global rawImgLegacy1BuildFilePatchSize
rawImgLegacy1BuildFilePatchSize:
    .word _rawImgLegacy1BuildFilePatchEnd - rawImgLegacy1BuildFilePatch

@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@

.section .large_patch.rawimg_legacy1_build_clone, "aw", %progbits
.thumb
.balign 4
.global rawImgLegacy1BuildClonePatch
rawImgLegacy1BuildClonePatch:
    ldr r1, rawImgLegacy1OfficialStateVtablePtr
    adds r0, #0x6c
    movs r2, #0x74
8:
    subs r2, #4
    ldr r3, [r1, r2]
    str r3, [r0, r2]
    bne 8b
    ldr r3, rawImgLegacy1CloneBackendRootPtr
    ldr r1, [r3, #0x0c]
    str r1, [r0, #0x70]
    subs r1, #8
    str r1, [r0, #0x6c]
    subs r1, #8
    str r1, [r0, #0x68]
    bx lr
.balign 4
.global rawImgLegacy1OfficialStateVtablePtr
.global rawImgLegacy1CloneBackendRootPtr
rawImgLegacy1OfficialStateVtablePtr:
    .word 0
rawImgLegacy1CloneBackendRootPtr:
    .word 0
    .space 0x30 - (. - rawImgLegacy1BuildClonePatch), 0
_rawImgLegacy1BuildClonePatchEnd:

.global rawImgLegacy1BuildClonePatchSize
rawImgLegacy1BuildClonePatchSize:
    .word _rawImgLegacy1BuildClonePatchEnd - rawImgLegacy1BuildClonePatch

@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@

.section .large_patch.rawimg_legacy1_methods, "aw", %progbits
.thumb
.balign 4
.global rawImgLegacy1MethodsPatch
.global rawImgLegacy1ArchiveOpen
.global rawImgLegacy1StateCount
.global rawImgLegacy1StateSelect
.global rawImgLegacy1Noop
rawImgLegacy1MethodsPatch:
.thumb_func
rawImgLegacy1ArchiveOpen:
    adds r0, #4
    str r0, [r1]
    movs r0, #0
    bx lr
.thumb_func
rawImgLegacy1StateCount:
    movs r2, #1
    str r2, [r1]
    movs r0, #0
    bx lr
.thumb_func
rawImgLegacy1StateSelect:
    movs r2, #0
    str r2, [r1]
    movs r0, #0
    bx lr
.thumb_func
rawImgLegacy1Noop:
    movs r0, #0
    bx lr
    .space 0x20 - (. - rawImgLegacy1MethodsPatch), 0
_rawImgLegacy1MethodsPatchEnd:

.global rawImgLegacy1MethodsPatchSize
rawImgLegacy1MethodsPatchSize:
    .word _rawImgLegacy1MethodsPatchEnd - rawImgLegacy1MethodsPatch

@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@

.section .large_patch.rawimg_legacy1_getsize, "aw", %progbits
.thumb
.balign 4
.global rawImgLegacy1GetSizePatch
.global rawImgLegacy1RawFileGetSize
rawImgLegacy1GetSizePatch:
.thumb_func
rawImgLegacy1RawFileGetSize:
    ldr r0, [r0, #8]
    movs r2, #0
    stmia r1!, {r0, r2}
    movs r0, #0
    bx lr
    .space 0x10 - (. - rawImgLegacy1GetSizePatch), 0
_rawImgLegacy1GetSizePatchEnd:

.global rawImgLegacy1GetSizePatchSize
rawImgLegacy1GetSizePatchSize:
    .word _rawImgLegacy1GetSizePatchEnd - rawImgLegacy1GetSizePatch
