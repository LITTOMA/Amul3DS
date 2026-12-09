/*
*   This file is part of Luma3DS
*   Copyright (C) 2016-2020 Aurora Wright, TuxSH
*
*   This program is free software: you can redistribute it and/or modify
*   it under the terms of the GNU General Public License as published by
*   the Free Software Foundation, either version 3 of the License, or
*   (at your option) any later version.
*
*   This program is distributed in the hope that it will be useful,
*   but WITHOUT ANY WARRANTY; without even the implied warranty of
*   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
*   GNU General Public License for more details.
*
*   You should have received a copy of the GNU General Public License
*   along with this program.  If not, see <http://www.gnu.org/licenses/>.
*
*   Additional Terms 7.b and 7.c of GPLv3 apply to this file:
*       * Requiring preservation of specified reasonable legal notices or
*         author attributions in that material or in the Appropriate Legal
*         Notices displayed by works containing it.
*       * Prohibiting misrepresentation of the origin of that material,
*         or requiring that modified versions of such material be marked in
*         reasonable ways as different from the original version.
*/

/*
*   Signature patches by an unknown author
*   Signature patches for old FIRMs by SciresM
*   firmlaunches patching code originally by delebile
*   FIRM partition writes patches by delebile
*   Idea for svcBreak patches from yellows8 and others on #3dsdev
*   TWL_FIRM patches by Steveice10 and others
*/

#include "patches.h"
#include "fs.h"
#include "exceptions.h"
#include "memory.h"
#include "config.h"
#include "utils.h"
#include "fmt.h"
#include "arm9_exception_handlers.h"
#include "large_patches.h"
#include "raw_source.h"

#define K11EXT_VA         0x70000000

extern u16 launchedPath[];
extern u32 firmProtoVersion;

static bool rawImgMakeThumbBlx(u16 *call, u32 callAddress, u32 destination)
{
    // ARMv5 Thumb BLX immediate encoding, using the same layout as
    // patchP9AMTicketWrapperZeroKeyIV below.  destination is ARM-state.
    s32 opjumpdistance = (s32)(destination - (callAddress + 2)) / 2;
    if(opjumpdistance < -0x1fffff || opjumpdistance > 0x1fffff)
        return false;

    u32 op = (0xE800F000U | (((u32)opjumpdistance & 0x7FF) << 16) |
              (((u32)opjumpdistance >> 11) & 0x3FF) |
              (((u32)opjumpdistance >> 21) & 0x400)) & ~(1U << 16);
    call[0] = (u16)op;
    call[1] = (u16)(op >> 16);
    return true;
}

static bool rawImgMakeThumbBl(u16 *call, u32 callAddress, u32 destination)
{
    // ARMv5 Thumb BL immediate.  Both caller and destination remain Thumb.
    s32 byteOffset = (s32)(destination - (callAddress + 4));
    if((byteOffset & 1) != 0 || byteOffset < -0x400000 || byteOffset > 0x3FFFFE)
        return false;

    call[0] = 0xF000 | (((u32)byteOffset >> 12) & 0x7FF);
    call[1] = 0xF800 | (((u32)byteOffset >> 1) & 0x7FF);
    return true;
}

static bool rawImgMakeArmB(u32 *branch, u32 branchAddress, u32 destination)
{
    s32 byteOffset = (s32)(destination - (branchAddress + 8));
    if((byteOffset & 3) != 0 || byteOffset < -0x02000000 ||
       byteOffset > 0x01FFFFFC)
        return false;

    *branch = 0xEA000000 | (((u32)byteOffset >> 2) & 0x00FFFFFF);
    return true;
}


static bool rawImgRangeIsZero(const u8 *range, u32 size)
{
    for(u32 i = 0; i < size; i++)
        if(range[i] != 0)
            return false;
    return true;
}

typedef struct
{
    u32 command45HandlerAddress;
    u32 backendAddress;
    u32 allocatorVeneerAddress;
    u32 factoryNoopReleaseAddress;
    u32 openAllocationCaptureCallAddress;
    u32 installedStatePostInitAddress;
    u32 installedStateContinuationAddress;
    u32 contentSizeCompareAddress;
    u32 installedContentCheckAddress;
    u32 installedDigestHelperAddress;
    u32 installedDigestMode1CallAddress;
    u32 installedDigestMode0CallAddress;
    u32 flags;
} RawImgProcess9Profile;

static bool rawImgResolveRangeOffset(u32 address, u32 process9MemAddr,
                                     u32 process9Size, u32 rangeSize,
                                     u32 *offset)
{
    if(address < process9MemAddr)
        return false;

    u32 candidate = address - process9MemAddr;
    if(candidate > process9Size || rangeSize > process9Size - candidate)
        return false;

    *offset = candidate;
    return true;
}

typedef struct
{
    u32 command45HandlerAddress;
    u32 backendAddress;
    u32 allocatorAddress;
    u32 noopAddress;
    u32 openCaptureAddress;
    u32 installedStatePostInitAddress;
    u32 installedStateContinuationAddress;
    u32 installedContentCheckAddress;
    u32 contentSizeCompareAddress;
    u32 installedDigestHelperAddress;
    u32 installedDigestVtableAddress;
} RawImgLegacy2Profile;

enum
{
    RAWIMG_LEGACY1_PRIMARY,
    RAWIMG_LEGACY1_CONFIG_VALIDATE,
    RAWIMG_LEGACY1_CONFIG_ALLOC,
    RAWIMG_LEGACY1_CONFIG_INIT,
    RAWIMG_LEGACY1_CONFIG_PUBLISH,
    RAWIMG_LEGACY1_STATE,
    RAWIMG_LEGACY1_READ,
    RAWIMG_LEGACY1_BOUNDS,
    RAWIMG_LEGACY1_DISPATCH,
    RAWIMG_LEGACY1_CAPTURE,
    RAWIMG_LEGACY1_BUILD_ARCHIVE,
    RAWIMG_LEGACY1_BUILD_FILE,
    RAWIMG_LEGACY1_BUILD_CLONE,
    RAWIMG_LEGACY1_METHODS,
    RAWIMG_LEGACY1_GET_SIZE,
    RAWIMG_LEGACY1_SEGMENT_COUNT,
};

typedef struct
{
    u32 process9Size;
    u32 segmentAddress[RAWIMG_LEGACY1_SEGMENT_COUNT];
    u32 allocatorAddress;
    u32 dispatcherAddress;
    u32 dispatcherArgumentMove;
    u32 openCaptureAddress;
    u32 installedStateAddress;
    u32 installedStateVtableAddress;
    u32 installedStateVtableThird;
} RawImgLegacy1Profile;

static bool rawImgInstallNcchFileDiagnosticLegacy1x(u8 *pos, u32 size,
                                                     u32 process9MemAddr)
{
    // Process9 1.x/3.0 has no FSPXI command 45 and no later RawFactory ABI.
    // Use only Ghidra-audited zero ranges, add a private dispatcher command,
    // and give matching raw titles a cloned state vtable plus RawArchive.
    static const RawImgLegacy1Profile profiles[] = {
        // 1.0.0-0
        {
            370408,
            {0x08088D40, 0x08084F8C, 0x08084FEC, 0x08086550,
             0x08086584, 0x0808A320, 0x08085138, 0x080862B8,
             0x0808A3B4, 0x08085260, 0x08085394, 0x08085198,
             0x08085518, 0x0808545C, 0x08085640},
            0x080639E8, 0x0807E318, 0xE1A06001,
            0x08043D2C, 0x08060268, 0x08087A00, 0x08068221,
        },
        // 1.1.0-1
        {
            370504,
            {0x08088D3C, 0x08084F88, 0x08084FE8, 0x0808654C,
             0x08086580, 0x0808A380, 0x08085134, 0x080862B4,
             0x0808A414, 0x0808525C, 0x08085390, 0x08085194,
             0x08085514, 0x08085458, 0x0808563C},
            0x08063F98, 0x0807E31C, 0xE1A05001,
            0x08043D2C, 0x08060ABC, 0x080879FC, 0x08068221,
        },
        // 3.x NATIVE_FIRM v5647 (initial SAFE_MODE_FIRM-equivalent Process9)
        {
            370344,
            {0x08088CA0, 0x08084EEC, 0x08084F4C, 0x080864B0,
             0x080864E4, 0x0808A2E0, 0x08085098, 0x08086218,
             0x0808A3E4, 0x080851C0, 0x080852F4, 0x080850F8,
             0x08085478, 0x080853BC, 0x080855A0},
            0x08063F0C, 0x0807E308, 0xE1A05001,
            0x08043D2C, 0x08060A30, 0x08087960, 0x080681D9,
        },
    };
    static const u32 capacity[RAWIMG_LEGACY1_SEGMENT_COUNT] = {
        0x80, 0x30, 0x30, 0x30, 0x20, 0x40, 0x30, 0x10,
        0x20, 0x20, 0x30, 0x30, 0x30, 0x20, 0x10,
    };
    static const u8 *const payload[RAWIMG_LEGACY1_SEGMENT_COUNT] = {
        rawImgLegacy1PrimaryPatch,
        rawImgLegacy1ConfigValidatePatch,
        rawImgLegacy1ConfigAllocPatch,
        rawImgLegacy1ConfigInitPatch,
        rawImgLegacy1ConfigPublishPatch,
        rawImgLegacy1StatePatch,
        rawImgLegacy1ReadPatch,
        rawImgLegacy1BoundsPatch,
        rawImgLegacy1DispatchPatch,
        rawImgLegacy1CapturePatch,
        rawImgLegacy1BuildArchivePatch,
        rawImgLegacy1BuildFilePatch,
        rawImgLegacy1BuildClonePatch,
        rawImgLegacy1MethodsPatch,
        rawImgLegacy1GetSizePatch,
    };
    const u32 payloadSize[RAWIMG_LEGACY1_SEGMENT_COUNT] = {
        rawImgLegacy1PrimaryPatchSize,
        rawImgLegacy1ConfigValidatePatchSize,
        rawImgLegacy1ConfigAllocPatchSize,
        rawImgLegacy1ConfigInitPatchSize,
        rawImgLegacy1ConfigPublishPatchSize,
        rawImgLegacy1StatePatchSize,
        rawImgLegacy1ReadPatchSize,
        rawImgLegacy1BoundsPatchSize,
        rawImgLegacy1DispatchPatchSize,
        rawImgLegacy1CapturePatchSize,
        rawImgLegacy1BuildArchivePatchSize,
        rawImgLegacy1BuildFilePatchSize,
        rawImgLegacy1BuildClonePatchSize,
        rawImgLegacy1MethodsPatchSize,
        rawImgLegacy1GetSizePatchSize,
    };
    static const u8 expectedAllocator[] = {
        0x30, 0x40, 0x2D, 0xE9, 0x00, 0x50, 0xA0, 0xE1,
        0x44, 0x00, 0x9F, 0xE5, 0x0C, 0xD0, 0x4D, 0xE2,
    };
    static const u32 expectedDispatcherPrefix[] = {
        0xE92D4FF0, 0xE1A04000, 0xE5900000,
        0xE24DD07C, 0xE1A00820, 0xE3500043,
    };
    static const u32 expectedDispatcherJump = 0x379FF100;
    static const u8 expectedOpenCapture[] = {
        0x04, 0x99, 0x29, 0x60, 0xFA, 0xE7, 0x70, 0xB5,
    };
    static const u8 expectedStateHook[] = {
        0x0B, 0x99, 0x41, 0x61, 0x38, 0x30, 0x01, 0xF0,
    };
    static const u32 expectedStateVtableTail[] = {
        0x08044865, 0x08044701, 0x08045229,
    };

    for(u32 i = 0; i < RAWIMG_LEGACY1_SEGMENT_COUNT; i++)
        if(payloadSize[i] != capacity[i])
            return false;

    const RawImgLegacy1Profile *profile = NULL;
    u32 selectedOffset[RAWIMG_LEGACY1_SEGMENT_COUNT];
    for(u32 candidate = 0;
        candidate < sizeof(profiles) / sizeof(profiles[0]); candidate++)
    {
        const RawImgLegacy1Profile *item = &profiles[candidate];
        const u32 expectedStateVtablePrefix[] = {
            0x080455C1, 0x080455B1,
            item->installedStateVtableThird, 0x080455A9,
        };
        u32 allocatorOffset, dispatcherOffset, openOffset, stateOffset;
        u32 vtablePrefixOffset, vtableTailOffset;
        u32 candidateOffset[RAWIMG_LEGACY1_SEGMENT_COUNT];
        bool valid = process9MemAddr == 0x08030000 && size == item->process9Size;
        for(u32 i = 0; valid && i < RAWIMG_LEGACY1_SEGMENT_COUNT; i++)
            valid = rawImgResolveRangeOffset(item->segmentAddress[i],
                                             process9MemAddr, size,
                                             capacity[i], &candidateOffset[i]) &&
                    rawImgRangeIsZero(pos + candidateOffset[i], capacity[i]);

        valid = valid &&
            rawImgResolveRangeOffset(item->allocatorAddress, process9MemAddr,
                                     size, sizeof(expectedAllocator),
                                     &allocatorOffset) &&
            rawImgResolveRangeOffset(item->dispatcherAddress, process9MemAddr,
                                     size, 0x20, &dispatcherOffset) &&
            rawImgResolveRangeOffset(item->openCaptureAddress, process9MemAddr,
                                     size, sizeof(expectedOpenCapture),
                                     &openOffset) &&
            rawImgResolveRangeOffset(item->installedStateAddress,
                                     process9MemAddr, size,
                                     sizeof(expectedStateHook), &stateOffset) &&
            rawImgResolveRangeOffset(item->installedStateVtableAddress,
                                     process9MemAddr, size,
                                     sizeof(expectedStateVtablePrefix),
                                     &vtablePrefixOffset) &&
            rawImgResolveRangeOffset(item->installedStateVtableAddress + 0x68,
                                     process9MemAddr, size,
                                     sizeof(expectedStateVtableTail),
                                     &vtableTailOffset);
        if(!valid ||
           memcmp(pos + allocatorOffset, expectedAllocator,
                  sizeof(expectedAllocator)) != 0 ||
           memcmp(pos + dispatcherOffset, expectedDispatcherPrefix,
                  sizeof(expectedDispatcherPrefix)) != 0 ||
           memcmp(pos + dispatcherOffset + 0x18,
                  &item->dispatcherArgumentMove, sizeof(u32)) != 0 ||
           memcmp(pos + dispatcherOffset + 0x1C,
                  &expectedDispatcherJump, sizeof(u32)) != 0 ||
           memcmp(pos + openOffset, expectedOpenCapture,
                  sizeof(expectedOpenCapture)) != 0 ||
           memcmp(pos + stateOffset, expectedStateHook,
                  sizeof(expectedStateHook)) != 0 ||
           memcmp(pos + vtablePrefixOffset, expectedStateVtablePrefix,
                  sizeof(expectedStateVtablePrefix)) != 0 ||
           memcmp(pos + vtableTailOffset, expectedStateVtableTail,
                  sizeof(expectedStateVtableTail)) != 0)
            continue;

        if(profile != NULL)
            return false;
        profile = item;
        memcpy(selectedOffset, candidateOffset, sizeof(selectedOffset));
    }
    if(profile == NULL)
        return false;

    const u32 primary = profile->segmentAddress[RAWIMG_LEGACY1_PRIMARY];
    const u32 configValidate =
        profile->segmentAddress[RAWIMG_LEGACY1_CONFIG_VALIDATE];
    const u32 configAlloc = profile->segmentAddress[RAWIMG_LEGACY1_CONFIG_ALLOC];
    const u32 configInit = profile->segmentAddress[RAWIMG_LEGACY1_CONFIG_INIT];
    const u32 configPublish =
        profile->segmentAddress[RAWIMG_LEGACY1_CONFIG_PUBLISH];
    const u32 readAddress = profile->segmentAddress[RAWIMG_LEGACY1_READ];
    const u32 boundsAddress = profile->segmentAddress[RAWIMG_LEGACY1_BOUNDS];
    const u32 dispatchAddress = profile->segmentAddress[RAWIMG_LEGACY1_DISPATCH];
    const u32 captureAddress = profile->segmentAddress[RAWIMG_LEGACY1_CAPTURE];
    const u32 buildArchive =
        profile->segmentAddress[RAWIMG_LEGACY1_BUILD_ARCHIVE];
    const u32 buildFile = profile->segmentAddress[RAWIMG_LEGACY1_BUILD_FILE];
    const u32 buildClone = profile->segmentAddress[RAWIMG_LEGACY1_BUILD_CLONE];
    const u32 methodsAddress = profile->segmentAddress[RAWIMG_LEGACY1_METHODS];
    const u32 getSizeAddress = profile->segmentAddress[RAWIMG_LEGACY1_GET_SIZE];
    const u32 backendRoot = captureAddress +
        (u32)(rawImgLegacy1BackendRoot - rawImgLegacy1CapturePatch);
    const u32 commandReply = primary +
        (u32)(rawImgLegacy1CommandReply - rawImgLegacy1PrimaryPatch) + 1;
    const u32 noopPointer = methodsAddress +
        (u32)(rawImgLegacy1Noop - rawImgLegacy1MethodsPatch) + 1;

    rawImgLegacy1BackendRootPtr = backendRoot;
    rawImgLegacy1ConfigurePtr = configValidate + 1;
    rawImgLegacy1ConfigAllocPtr = configAlloc + 1;
    rawImgLegacy1ConfigValidateReplyPtr = commandReply;
    rawImgLegacy1ConfigAllocatorPtr = profile->allocatorAddress;
    rawImgLegacy1ConfigInitPtr = configInit + 1;
    rawImgLegacy1ConfigAllocReplyPtr = commandReply;
    rawImgLegacy1ConfigBuildArchivePtr = buildArchive + 1;
    rawImgLegacy1ConfigPublishPtr = configPublish + 1;
    rawImgLegacy1ConfigPublishReplyPtr = commandReply;
    rawImgLegacy1StateBackendRootPtr = backendRoot;
    rawImgLegacy1BoundsHandlerPtr = boundsAddress + 1;
    rawImgLegacy1CommandEntryPtr = primary;
    rawImgLegacy1DispatcherContinuePtr = profile->dispatcherAddress + 4;
    rawImgLegacy1BackendNoopPtr = noopPointer;
    rawImgLegacy1BuildFilePtr = buildFile + 1;
    rawImgLegacy1ReadPtr = readAddress +
        (u32)(rawImgLegacy1RawFileRead - rawImgLegacy1ReadPatch) + 1;
    rawImgLegacy1GetSizePtr = getSizeAddress +
        (u32)(rawImgLegacy1RawFileGetSize - rawImgLegacy1GetSizePatch) + 1;
    rawImgLegacy1BuildClonePtr = buildClone + 1;
    rawImgLegacy1OfficialStateVtablePtr = profile->installedStateVtableAddress;
    rawImgLegacy1CloneBackendRootPtr = backendRoot;

    u32 dispatcherBranch;
    u16 openCaptureCall[2];
    u16 stateHookCall[2];
    if(!rawImgMakeArmB(&dispatcherBranch, profile->dispatcherAddress,
                       dispatchAddress) ||
       !rawImgMakeThumbBl(openCaptureCall, profile->openCaptureAddress,
                          captureAddress +
                          (u32)(rawImgLegacy1OpenCaptureHook -
                                rawImgLegacy1CapturePatch)) ||
       !rawImgMakeThumbBl(stateHookCall, profile->installedStateAddress,
                          profile->segmentAddress[RAWIMG_LEGACY1_STATE] +
                          (u32)(rawImgLegacy1StateHook -
                                rawImgLegacy1StatePatch)))
        return false;

    for(u32 i = 0; i < RAWIMG_LEGACY1_SEGMENT_COUNT; i++)
        memcpy(pos + selectedOffset[i], payload[i], payloadSize[i]);

    u32 hookOffset;
    if(!rawImgResolveRangeOffset(profile->openCaptureAddress, process9MemAddr,
                                 size, sizeof(openCaptureCall), &hookOffset))
        return false;
    memcpy(pos + hookOffset, openCaptureCall, sizeof(openCaptureCall));
    if(!rawImgResolveRangeOffset(profile->installedStateAddress,
                                 process9MemAddr, size,
                                 sizeof(stateHookCall), &hookOffset))
        return false;
    memcpy(pos + hookOffset, stateHookCall, sizeof(stateHookCall));
    if(!rawImgResolveRangeOffset(profile->dispatcherAddress, process9MemAddr,
                                 size, sizeof(dispatcherBranch), &hookOffset))
        return false;
    memcpy(pos + hookOffset, &dispatcherBranch, sizeof(dispatcherBranch));
    return true;
}

static bool rawImgInstallNcchFileDiagnosticLegacy2x(u8 *pos, u32 size,
                                                     u32 process9MemAddr)
{
    // Retail Old 3DS 2.x Process9.  These releases predate the later
    // twelve-byte/extended-Read IFile ABI and expose only the first 0x15c
    // bytes of command 45 as exclusive code.  Everything after that point is
    // a shared dispatcher literal pool, so use the dedicated compact payload.
    static const RawImgLegacy2Profile profiles[] = {
        // 2.0.0-2
        {0x08089650, 0x08092958, 0x08068C00, 0x08055460,
         0x080752C8, 0x08064F6E, 0x08064F88, 0x0804930A,
         0x08049434, 0x080494CA, 0x08091540},
        // 2.1.0-3/4
        {0x0808973C, 0x08092A44, 0x08068BF8, 0x080554F8,
         0x08075374, 0x08064EE6, 0x08064F00, 0x0804931E,
         0x08049448, 0x080494DE, 0x0809162C},
        // 2.2.0-4J game-card update family
        {0x08089814, 0x08092B1C, 0x08068DAC, 0x080555A8,
         0x0807541C, 0x08065012, 0x0806502C, 0x08049412,
         0x0804953C, 0x080495D2, 0x08091704},
    };
    static const u32 primaryCapacity = 0x15C;
    static const u32 backendCapacity = 0x80;
    static const u32 command46Delta = 0x244;
    static const u8 expectedAllocator[] = {
        0x30, 0x40, 0x2D, 0xE9, 0x00, 0x50, 0xA0, 0xE1,
        0x44, 0x00, 0x9F, 0xE5, 0x0C, 0xD0, 0x4D, 0xE2,
    };
    static const u8 expectedNoop[] = {0x70, 0x47, 0x00, 0x20};
    static const u16 expectedOpenCapture[2] = {0x2800, 0x9008};
    static const u16 expectedStatePostInit[2] = {0x1E07, 0xDA0A};
    static const u8 expectedStateContinuation[] = {
        0x20, 0x68, 0x0F, 0x9A, 0x3B, 0x99, 0x00, 0x92,
        0x02, 0x00, 0x38, 0xAB, 0x0D, 0xA8, 0x01, 0x96,
    };
    static const u16 expectedInstalledContentCheck[2] = {0x000D, 0x4281};
    static const u16 expectedContentSizeCompare[2] = {0x4050, 0x4308};
    static const u8 expectedDigestHelper[] = {
        0xF0, 0xB5, 0x00, 0x27, 0x8F, 0xB0, 0x0D, 0x97,
        0x45, 0x6A, 0x41, 0x6B, 0x04, 0x00, 0x02, 0xA8,
    };
    static const u32 expectedCommandReturn[2] = {0xE28DDF61, 0xE8BD8FF0};
    static const u32 expectedCommand45Start[2] = {0xE59F0234, 0xE5941000};
    static const u8 expectedSharedLiteralPool[] = {
        0x80, 0x00, 0x18, 0x00, 0x40, 0x01, 0x19, 0x00,
        0x40, 0x01, 0x1A, 0x00, 0x80, 0x00, 0x1B, 0x00,
    };
    static const u32 expectedCommand46Start[2] = {0xE59F0474, 0xE5941000};
    static const u32 expectedBackendPrefix[2] = {0x02020202, 0x00000040};
    static const u32 expectedBackendSuffix[2] = {0x0000001C, 0x00000043};

    if(rawImgLegacy2DiagPatchSize != primaryCapacity ||
       rawImgLegacy2BackendPatchSize != backendCapacity)
        return false;

    const RawImgLegacy2Profile *profile = NULL;
    u32 primaryOffset = 0;
    u32 backendOffset = 0;
    u32 openCaptureOffset = 0;
    u32 statePostInitOffset = 0;
    u32 installedContentCheckOffset = 0;
    u32 contentSizeCompareOffset = 0;
    u32 digestVtableOffset = 0;
    for(u32 i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++)
    {
        u32 candidateAllocatorOffset;
        u32 candidateNoopOffset;
        u32 candidateOpenCaptureOffset;
        u32 candidateStatePostInitOffset;
        u32 candidateStateContinuationOffset;
        u32 candidateInstalledContentCheckOffset;
        u32 candidateContentSizeCompareOffset;
        u32 candidateDigestHelperOffset;
        u32 candidateDigestVtableOffset;
        u32 candidateCommandReturnOffset;
        u32 candidatePrimaryOffset;
        u32 candidateSharedPoolOffset;
        u32 candidateCommand46Offset;
        u32 candidateBackendPrefixOffset;
        u32 candidateBackendOffset;
        u32 candidateBackendSuffixOffset;

        if((profiles[i].allocatorAddress & 3) != 0 ||
           (profiles[i].noopAddress & 1) != 0 ||
           (profiles[i].installedStateContinuationAddress & 1) != 0 ||
           (profiles[i].installedDigestHelperAddress & 1) != 0 ||
           profiles[i].command45HandlerAddress < sizeof(expectedCommandReturn) ||
           profiles[i].backendAddress < sizeof(expectedBackendPrefix) ||
           !rawImgResolveRangeOffset(profiles[i].allocatorAddress,
                                     process9MemAddr, size,
                                     sizeof(expectedAllocator),
                                     &candidateAllocatorOffset) ||
           !rawImgResolveRangeOffset(profiles[i].noopAddress,
                                     process9MemAddr, size,
                                     sizeof(expectedNoop),
                                     &candidateNoopOffset) ||
           !rawImgResolveRangeOffset(profiles[i].openCaptureAddress,
                                     process9MemAddr, size,
                                     sizeof(expectedOpenCapture),
                                     &candidateOpenCaptureOffset) ||
           !rawImgResolveRangeOffset(profiles[i].installedStatePostInitAddress,
                                     process9MemAddr, size,
                                     sizeof(expectedStatePostInit),
                                     &candidateStatePostInitOffset) ||
           !rawImgResolveRangeOffset(profiles[i].installedStateContinuationAddress,
                                     process9MemAddr, size,
                                     sizeof(expectedStateContinuation),
                                     &candidateStateContinuationOffset) ||
           !rawImgResolveRangeOffset(profiles[i].installedContentCheckAddress,
                                     process9MemAddr, size,
                                     sizeof(expectedInstalledContentCheck),
                                     &candidateInstalledContentCheckOffset) ||
           !rawImgResolveRangeOffset(profiles[i].contentSizeCompareAddress,
                                     process9MemAddr, size,
                                     sizeof(expectedContentSizeCompare),
                                     &candidateContentSizeCompareOffset) ||
           !rawImgResolveRangeOffset(profiles[i].installedDigestHelperAddress,
                                     process9MemAddr, size,
                                     sizeof(expectedDigestHelper),
                                     &candidateDigestHelperOffset) ||
           !rawImgResolveRangeOffset(profiles[i].installedDigestVtableAddress,
                                     process9MemAddr, size, sizeof(u32),
                                     &candidateDigestVtableOffset) ||
           !rawImgResolveRangeOffset(profiles[i].command45HandlerAddress -
                                     sizeof(expectedCommandReturn),
                                     process9MemAddr, size,
                                     sizeof(expectedCommandReturn),
                                     &candidateCommandReturnOffset) ||
           !rawImgResolveRangeOffset(profiles[i].command45HandlerAddress,
                                     process9MemAddr, size, primaryCapacity,
                                     &candidatePrimaryOffset) ||
           !rawImgResolveRangeOffset(profiles[i].command45HandlerAddress +
                                     primaryCapacity,
                                     process9MemAddr, size,
                                     sizeof(expectedSharedLiteralPool),
                                     &candidateSharedPoolOffset) ||
           !rawImgResolveRangeOffset(profiles[i].command45HandlerAddress +
                                     command46Delta,
                                     process9MemAddr, size,
                                     sizeof(expectedCommand46Start),
                                     &candidateCommand46Offset) ||
           !rawImgResolveRangeOffset(profiles[i].backendAddress -
                                     sizeof(expectedBackendPrefix),
                                     process9MemAddr, size,
                                     sizeof(expectedBackendPrefix),
                                     &candidateBackendPrefixOffset) ||
           !rawImgResolveRangeOffset(profiles[i].backendAddress,
                                     process9MemAddr, size, backendCapacity,
                                     &candidateBackendOffset) ||
           !rawImgResolveRangeOffset(profiles[i].backendAddress +
                                     backendCapacity,
                                     process9MemAddr, size,
                                     sizeof(expectedBackendSuffix),
                                     &candidateBackendSuffixOffset))
            continue;

        const u32 expectedDigestVtablePointer =
            profiles[i].installedDigestHelperAddress | 1;
        if(memcmp(pos + candidateAllocatorOffset, expectedAllocator,
                  sizeof(expectedAllocator)) != 0 ||
           memcmp(pos + candidateNoopOffset, expectedNoop,
                  sizeof(expectedNoop)) != 0 ||
           memcmp(pos + candidateOpenCaptureOffset, expectedOpenCapture,
                  sizeof(expectedOpenCapture)) != 0 ||
           memcmp(pos + candidateStatePostInitOffset, expectedStatePostInit,
                  sizeof(expectedStatePostInit)) != 0 ||
           memcmp(pos + candidateStateContinuationOffset,
                  expectedStateContinuation,
                  sizeof(expectedStateContinuation)) != 0 ||
           memcmp(pos + candidateInstalledContentCheckOffset,
                  expectedInstalledContentCheck,
                  sizeof(expectedInstalledContentCheck)) != 0 ||
           memcmp(pos + candidateContentSizeCompareOffset,
                  expectedContentSizeCompare,
                  sizeof(expectedContentSizeCompare)) != 0 ||
           memcmp(pos + candidateDigestHelperOffset, expectedDigestHelper,
                  sizeof(expectedDigestHelper)) != 0 ||
           memcmp(pos + candidateDigestVtableOffset,
                  &expectedDigestVtablePointer, sizeof(u32)) != 0 ||
           memcmp(pos + candidateCommandReturnOffset, expectedCommandReturn,
                  sizeof(expectedCommandReturn)) != 0 ||
           memcmp(pos + candidatePrimaryOffset, expectedCommand45Start,
                  sizeof(expectedCommand45Start)) != 0 ||
           memcmp(pos + candidateSharedPoolOffset, expectedSharedLiteralPool,
                  sizeof(expectedSharedLiteralPool)) != 0 ||
           memcmp(pos + candidateCommand46Offset, expectedCommand46Start,
                  sizeof(expectedCommand46Start)) != 0 ||
           memcmp(pos + candidateBackendPrefixOffset, expectedBackendPrefix,
                  sizeof(expectedBackendPrefix)) != 0 ||
           !rawImgRangeIsZero(pos + candidateBackendOffset, backendCapacity) ||
           memcmp(pos + candidateBackendSuffixOffset, expectedBackendSuffix,
                  sizeof(expectedBackendSuffix)) != 0)
            continue;

        if(profile != NULL)
            return false;

        profile = &profiles[i];
        primaryOffset = candidatePrimaryOffset;
        backendOffset = candidateBackendOffset;
        openCaptureOffset = candidateOpenCaptureOffset;
        statePostInitOffset = candidateStatePostInitOffset;
        installedContentCheckOffset = candidateInstalledContentCheckOffset;
        contentSizeCompareOffset = candidateContentSizeCompareOffset;
        digestVtableOffset = candidateDigestVtableOffset;
    }
    if(profile == NULL)
        return false;

    const u32 commandAddress = profile->command45HandlerAddress;
    const u32 backendAddress = profile->backendAddress;
    const u32 openCaptureHookAddress = commandAddress +
        (u32)(rawImgLegacy2OpenCaptureHook - rawImgLegacy2DiagPatch);
    const u32 stateHookAddress = commandAddress +
        (u32)(rawImgLegacy2InstalledStatePostInitHook -
              rawImgLegacy2DiagPatch);
    const u32 contentSizeHookAddress = commandAddress +
        (u32)(rawImgLegacy2ContentSizeCompareHook - rawImgLegacy2DiagPatch);
    const u32 installedContentHookAddress = backendAddress +
        (u32)(rawImgLegacy2InstalledContentCheckHook -
              rawImgLegacy2BackendPatch);
    const u32 digestHookAddress = commandAddress +
        (u32)(rawImgLegacy2InstalledDigestHook - rawImgLegacy2DiagPatch);
    u16 openCaptureHookCall[2];
    u16 stateHookCall[2];
    u16 contentSizeHookCall[2];
    u16 installedContentHookCall[2];
    if(!rawImgMakeThumbBl(openCaptureHookCall,
                          profile->openCaptureAddress,
                          openCaptureHookAddress) ||
       !rawImgMakeThumbBl(stateHookCall,
                          profile->installedStatePostInitAddress,
                          stateHookAddress) ||
       !rawImgMakeThumbBl(contentSizeHookCall,
                          profile->contentSizeCompareAddress,
                          contentSizeHookAddress) ||
       !rawImgMakeThumbBl(installedContentHookCall,
                          profile->installedContentCheckAddress,
                          installedContentHookAddress))
        return false;

    const u32 noopPointer = profile->noopAddress | 1;
    rawImgLegacy2BackendAddress = backendAddress;
    rawImgLegacy2AllocatorPtr = profile->allocatorAddress;
    rawImgLegacy2StateContinuationPtr =
        profile->installedStateContinuationAddress | 1;
    rawImgLegacy2DigestHelperPtr =
        profile->installedDigestHelperAddress | 1;
    rawImgLegacy2RawFactoryNoopPtr1 = noopPointer;
    rawImgLegacy2RawFactoryNoopPtr2 = noopPointer;
    rawImgLegacy2RawFactoryOpenPtr = commandAddress +
        (u32)(rawImgLegacy2RawFactoryOpen - rawImgLegacy2DiagPatch) + 1;
    rawImgLegacy2RawFactoryReleasePtr = noopPointer;
    rawImgLegacy2BackendRawFileVtablePtr = backendAddress + 0x10;
    rawImgLegacy2BackendRawFileDtorPtr = noopPointer;
    rawImgLegacy2BackendRawFileReleasePtr = noopPointer;
    rawImgLegacy2BackendRawFileNoopPtr = noopPointer;
    rawImgLegacy2BackendRawFileReadPtr = backendAddress +
        (u32)(rawImgLegacy2RawFileRead - rawImgLegacy2BackendPatch) + 1;
    rawImgLegacy2BackendRawFileGetSizePtr = backendAddress +
        (u32)(rawImgLegacy2RawFileGetSize - rawImgLegacy2BackendPatch) + 1;

    memcpy(pos + backendOffset, rawImgLegacy2BackendPatch,
           rawImgLegacy2BackendPatchSize);
    memcpy(pos + primaryOffset, rawImgLegacy2DiagPatch,
           rawImgLegacy2DiagPatchSize);
    memcpy(pos + openCaptureOffset, openCaptureHookCall,
           sizeof(openCaptureHookCall));
    memcpy(pos + statePostInitOffset, stateHookCall, sizeof(stateHookCall));
    memcpy(pos + contentSizeCompareOffset, contentSizeHookCall,
           sizeof(contentSizeHookCall));
    memcpy(pos + installedContentCheckOffset, installedContentHookCall,
           sizeof(installedContentHookCall));
    const u32 digestHookPointer = digestHookAddress | 1;
    memcpy(pos + digestVtableOffset, &digestHookPointer,
           sizeof(digestHookPointer));
    return true;
}

static bool rawImgInstallNcchFileDiagnostic(u8 *pos, u32 size,
                                              u32 process9MemAddr)
{
    if(rawImgInstallNcchFileDiagnosticLegacy1x(pos, size, process9MemAddr))
        return true;

    if(rawImgInstallNcchFileDiagnosticLegacy2x(pos, size, process9MemAddr))
        return true;

    // Retail 9.6+ OLD/NEW Process9 late-r4 layouts.  Keep the complete official
    // media=1 InstalledTitleState and 0x3c archive-backend chain.  If state
    // creation fails with NotFound for a catalogued raw title, find its
    // dynamic entry and install that entry's private RawFactory at state+4.
    // No ROM path, TitleID, or NCCH bound is embedded at FIRM patch time.
    enum
    {
        RAWIMG_PROFILE_EARLY_R5 = 1U << 0,
        RAWIMG_PROFILE_EARLY_DIGEST = 1U << 1,
        RAWIMG_PROFILE_EARLY_COMMAND = 1U << 2,
        RAWIMG_PROFILE_PRE6_DIGEST = 1U << 3,
        RAWIMG_PROFILE_PRE9_COMMAND = 1U << 4,
        RAWIMG_PROFILE_SINGLE_VTABLE_DIGEST = 1U << 5,
        RAWIMG_PROFILE_4X_DIGEST = 1U << 6,
        RAWIMG_PROFILE_4X_COMMAND = 1U << 7,
        RAWIMG_PROFILE_4X_CONTENT = 1U << 8,
        RAWIMG_PROFILE_EARLY_9X = RAWIMG_PROFILE_EARLY_R5 |
                                  RAWIMG_PROFILE_EARLY_DIGEST |
                                  RAWIMG_PROFILE_EARLY_COMMAND,
        RAWIMG_PROFILE_EARLY_PRE9 = RAWIMG_PROFILE_EARLY_R5 |
                                    RAWIMG_PROFILE_EARLY_DIGEST |
                                    RAWIMG_PROFILE_PRE9_COMMAND,
        RAWIMG_PROFILE_PRE6 = RAWIMG_PROFILE_EARLY_R5 |
                              RAWIMG_PROFILE_PRE6_DIGEST |
                              RAWIMG_PROFILE_PRE9_COMMAND,
        RAWIMG_PROFILE_4X = RAWIMG_PROFILE_EARLY_R5 |
                            RAWIMG_PROFILE_SINGLE_VTABLE_DIGEST |
                            RAWIMG_PROFILE_4X_DIGEST |
                            RAWIMG_PROFILE_4X_COMMAND |
                            RAWIMG_PROFILE_4X_CONTENT,
        RAWIMG_PROFILE_KNOWN_FLAGS = RAWIMG_PROFILE_EARLY_R5 |
                                     RAWIMG_PROFILE_EARLY_DIGEST |
                                     RAWIMG_PROFILE_EARLY_COMMAND |
                                     RAWIMG_PROFILE_PRE6_DIGEST |
                                     RAWIMG_PROFILE_PRE9_COMMAND |
                                     RAWIMG_PROFILE_SINGLE_VTABLE_DIGEST |
                                     RAWIMG_PROFILE_4X_DIGEST |
                                     RAWIMG_PROFILE_4X_COMMAND |
                                     RAWIMG_PROFILE_4X_CONTENT,
    };
    static const RawImgProcess9Profile profiles[] = {
        // Old 3DS 4.0-4.5.  Digest is one direct vtable method, not wrappers.
        {0x0808CCC4, 0x08096DB0, 0x0802AD34, 0x080286F8,
         0x08079B5A, 0x08061906, 0x08061932, 0x0806F43E,
         0x0806F300, 0x0806F4CA, 0x08095694, 0,
         RAWIMG_PROFILE_4X},
        // Old 3DS 5.0.
        {0x08089F78, 0x08093AF4, 0x0802B18C, 0x08028780,
         0x0807929A, 0x0805FB22, 0x0805FB4E, 0x0806ED9E,
         0x0806EC98, 0x0806EE1A, 0x0806EEB4, 0x0806EFB4,
         RAWIMG_PROFILE_PRE6},
        // Old 3DS 5.1.
        {0x0808A008, 0x08093B88, 0x0802B18C, 0x08028780,
         0x08079302, 0x0805FB1E, 0x0805FB4A, 0x0806ED9A,
         0x0806EC94, 0x0806EE16, 0x0806EEB0, 0x0806EFB0,
         RAWIMG_PROFILE_PRE6},
        // Old 3DS 6.0-6.3.
        {0x08089DD8, 0x08093888, 0x0802B1D0, 0x08028A10,
         0x08079366, 0x0805F8C6, 0x0805F8F2, 0x0806EDC2,
         0x0806ECBC, 0x0806EE40, 0x0806EEF8, 0x0806F070,
         RAWIMG_PROFILE_EARLY_PRE9},
        // Old 3DS 7.0-7.1.
        {0x08089F58, 0x08093A08, 0x0802B0F0, 0x08028978,
         0x080793AE, 0x0805F756, 0x0805F782, 0x0806EB22,
         0x0806EA1C, 0x0806EBA0, 0x0806EC58, 0x0806EDD0,
         RAWIMG_PROFILE_EARLY_PRE9},
        // Old 3DS 7.2.
        {0x08089F5C, 0x08093A0C, 0x0802B0F0, 0x08028978,
         0x080793B2, 0x0805F75A, 0x0805F786, 0x0806EB26,
         0x0806EA20, 0x0806EBA4, 0x0806EC5C, 0x0806EDD4,
         RAWIMG_PROFILE_EARLY_PRE9},
        // Old 3DS 8.0-8.1.
        {0x0808A23C, 0x08093D04, 0x0802B0F0, 0x08028978,
         0x08079632, 0x0805F162, 0x0805F18E, 0x0806ED22,
         0x0806EC1C, 0x0806EDA0, 0x0806EE58, 0x0806EFD0,
         RAWIMG_PROFILE_EARLY_PRE9},
        // Old 3DS 9.0-9.2 (9.1 inherits 9.0 NATIVE_FIRM).
        {0x0808A328, 0x08093B60, 0x0802B140, 0x08028978,
         0x080796C6, 0x0805F8EE, 0x0805F91A, 0x0806EDAA,
         0x0806ECA4, 0x0806EE28, 0x0806EEE0, 0x0806F058,
         RAWIMG_PROFILE_EARLY_9X},
        // Old 3DS 9.3-9.5 (9.4 inherits 9.3 NATIVE_FIRM).
        {0x0808A400, 0x08093C58, 0x0802B140, 0x08028978,
         0x0807971E, 0x0805F93E, 0x0805F96A, 0x0806EE02,
         0x0806ECFC, 0x0806EE80, 0x0806EF38, 0x0806F0B0,
         RAWIMG_PROFILE_EARLY_9X},
        // Old 3DS 9.6-9.9.
        {0x0808A478, 0x08093DB4, 0x0802B12C, 0x08028978,
         0x080797CE, 0x0805F2AA, 0x0805F2D6, 0x0806EDEA,
         0x0806ECF8, 0x0806EE6C, 0x0806EF1C, 0x0806F080, 0},
        // Old 3DS 10.0-10.3.
        {0x08089400, 0x08092D10, 0x0802B134, 0x080289A0,
         0x08078B52, 0x0805E97A, 0x0805E9A6, 0x0806E3E2,
         0x0806E2F0, 0x0806E464, 0x0806E514, 0x0806E678, 0},
        // Old 3DS 10.4-10.7.
        {0x0808941C, 0x08092D2C, 0x0802B134, 0x080289A0,
         0x08078B6E, 0x0805E97E, 0x0805E9AA, 0x0806E3E6,
         0x0806E2F4, 0x0806E468, 0x0806E518, 0x0806E67C, 0},
        // Old 3DS 11.0-11.1.
        {0x080894D8, 0x08093A28, 0x0802B134, 0x080289A0,
         0x08078C02, 0x0805E992, 0x0805E9BE, 0x0806E47A,
         0x0806E388, 0x0806E4FC, 0x0806E5AC, 0x0806E710, 0},
        // Old 3DS 11.2.
        {0x08089524, 0x08093A74, 0x0802B134, 0x080289A0,
         0x08078C42, 0x0805E97A, 0x0805E9A6, 0x0806E4BA,
         0x0806E3C8, 0x0806E53C, 0x0806E5EC, 0x0806E750, 0},
        // Old 3DS 11.3.
        {0x08089560, 0x08093B50, 0x0802B134, 0x080289A0,
         0x08078C46, 0x0805EA56, 0x0805EA82, 0x0806E4BE,
         0x0806E3CC, 0x0806E540, 0x0806E5F0, 0x0806E754, 0},
        // Old 3DS 11.4-11.7.
        {0x08089590, 0x08093B80, 0x0802B134, 0x080289A0,
         0x08078C5A, 0x0805EA6A, 0x0805EA96, 0x0806E4D2,
         0x0806E3E0, 0x0806E554, 0x0806E604, 0x0806E768, 0},
        // New 3DS 10.0-10.3.
        {0x08089470, 0x08092D80, 0x0802B134, 0x080289A0,
         0x08078B52, 0x0805E97A, 0x0805E9A6, 0x0806E3E2,
         0x0806E2F0, 0x0806E464, 0x0806E514, 0x0806E678, 0},
        // New 3DS 10.4-10.7.
        {0x0808948C, 0x08092D9C, 0x0802B134, 0x080289A0,
         0x08078B6E, 0x0805E97E, 0x0805E9AA, 0x0806E3E6,
         0x0806E2F4, 0x0806E468, 0x0806E518, 0x0806E67C, 0},
        // New 3DS 11.0-11.1.
        {0x08089544, 0x08093A94, 0x0802B134, 0x080289A0,
         0x08078BFE, 0x0805E98E, 0x0805E9BA, 0x0806E476,
         0x0806E384, 0x0806E4F8, 0x0806E5A8, 0x0806E70C, 0},
        // New 3DS 11.2.
        {0x08089594, 0x08093AE4, 0x0802B134, 0x080289A0,
         0x08078C42, 0x0805E9D2, 0x0805E9FE, 0x0806E4BA,
         0x0806E3C8, 0x0806E53C, 0x0806E5EC, 0x0806E750, 0},
        // New 3DS 11.3.
        {0x080895D0, 0x08093BC0, 0x0802B134, 0x080289A0,
         0x08078C42, 0x0805EA52, 0x0805EA7E, 0x0806E4BA,
         0x0806E3C8, 0x0806E53C, 0x0806E5EC, 0x0806E750, 0},
        // New 3DS 11.4-11.7.
        {0x08089608, 0x08093BF8, 0x0802B134, 0x080289A0,
         0x08078C56, 0x0805EA66, 0x0805EA92, 0x0806E4CE,
         0x0806E3DC, 0x0806E550, 0x0806E600, 0x0806E764, 0},
        // New 3DS 9.0-9.2.
        {0x0808B280, 0x08094D5C, 0x0802B140, 0x08028978,
         0x08079F7A, 0x080607AE, 0x080607DA, 0x0806F6AE,
         0x0806F5A8, 0x0806F72C, 0x0806F7E4, 0x0806F95C,
         RAWIMG_PROFILE_EARLY_9X},
        // New 3DS 9.3-9.5.
        {0x0808A464, 0x08093CBC, 0x0802B140, 0x08028978,
         0x0807971E, 0x0805F93E, 0x0805F96A, 0x0806EE02,
         0x0806ECFC, 0x0806EE80, 0x0806EF38, 0x0806F0B0,
         RAWIMG_PROFILE_EARLY_9X},
        // Old 3DS 11.8-11.17.
        {0x08089880, 0x080940D8, 0x0802B0CC, 0x08028938,
         0x08078F52, 0x0805EC8A, 0x0805ECB6, 0x0806E7CA,
         0x0806E6D8, 0x0806E84C, 0x0806E8FC, 0x0806EA60, 0},
        // New 3DS 9.6-9.9.
        {0x0808A4E8, 0x08093E24, 0x0802B12C, 0x08028978,
         0x080797CE, 0x0805F2AA, 0x0805F2D6, 0x0806EDEA,
         0x0806ECF8, 0x0806EE6C, 0x0806EF1C, 0x0806F080, 0},
        // New 3DS 11.8-11.17.
        {0x080898FC, 0x08094154, 0x0802B0CC, 0x08028938,
         0x08078F52, 0x0805EC8A, 0x0805ECB6, 0x0806E7CA,
         0x0806E6D8, 0x0806E84C, 0x0806E8FC, 0x0806EA60, 0},
    };
    static const u32 command45Capacity = 0x1A0;
    static const u32 backendCapacity = 0x80;
    static const u8 expectedAllocatorVeneer[] = {
        0x00, 0x00, 0xA0, 0xE1, 0x01, 0xC0, 0x8F, 0xE2,
        0x1C, 0xFF, 0x2F, 0xE1,
    };
    static const u8 expectedFactoryNoopRelease[] = {0x70, 0x47, 0xFF, 0xFF};
    static const u16 expectedOpenAllocationInstructions[2] = {0x2800, 0x9003};
    static const u16 expectedInstalledStatePostInit[2] = {0x1E05, 0xDA13};
    // The following relative BL moves between layout families.  Validate the
    // complete invariant prefix through `add r3, sp, #0x14`, but not the BL.
    static const u8 expectedInstalledStateContinuation[] = {
        0x22, 0x68, 0x08, 0x9C, 0x0A, 0x99, 0x6D, 0x46,
        0xD0, 0xC5, 0x16, 0xA8, 0x05, 0xAB,
    };
    static const u16 expectedContentSizeCompareLate[2] = {0x4071, 0x4308};
    static const u16 expectedContentSizeCompareEarly[2] = {0x404A, 0x4310};
    static const u16 expectedInstalledContentCheck[2] = {0x4919, 0x428D};
    static const u16 expectedInstalledContentCheck4X[2] = {0x491C, 0x428D};
    static const u8 expectedInstalledDigestHelperLate[] = {
        0xF0, 0xB5, 0x04, 0x00, 0x00, 0x68, 0x0D, 0x00,
        0x02, 0x6F, 0x93, 0xB0, 0x20, 0x00, 0x04, 0xA9,
    };
    static const u8 expectedInstalledDigestHelperEarly[] = {
        0xF3, 0xB5, 0x06, 0x00, 0x00, 0x68, 0x97, 0xB0,
        0x02, 0x6F, 0x30, 0x00, 0x04, 0xA9, 0x90, 0x47,
    };
    static const u8 expectedInstalledDigestHelperPre6[] = {
        0xF3, 0xB5, 0x00, 0x25, 0x95, 0xB0, 0x03, 0x95,
        0x44, 0x6A, 0x41, 0x6B, 0x06, 0x00, 0x0F, 0xA8,
    };
    static const u8 expectedInstalledDigestHelper4X[] = {
        0xF0, 0xB5, 0x00, 0x25, 0x95, 0xB0, 0x03, 0x95,
        0x44, 0x6A, 0x41, 0x6B, 0x06, 0x00, 0x0F, 0xA8,
    };
    static const u16 expectedInstalledDigestMode1CallLate[2] = {0xF7FF, 0xFFA6};
    static const u16 expectedInstalledDigestMode0CallLate[2] = {0xF7FF, 0xFEF4};
    static const u16 expectedInstalledDigestMode1CallEarly[2] = {0xF7FF, 0xFFA2};
    static const u16 expectedInstalledDigestMode0CallEarly[2] = {0xF7FF, 0xFEE6};
    static const u16 expectedInstalledDigestMode1CallPre6[2] = {0xF7FF, 0xFFB1};
    static const u16 expectedInstalledDigestMode0CallPre6[2] = {0xF7FF, 0xFF31};
    static const u32 expectedCommand45StartLate[2] = {0xE59F08F0, 0xE5941000};
    static const u32 expectedCommand45StartEarly[2] = {0xE59F1830, 0xE5942000};
    static const u32 expectedCommand46StartLate[2] = {0xE59F075C, 0xE5941000};
    static const u32 expectedCommand45TailEarly[2] = {0xE28DDF5F, 0xE8BD8FF0};
    static const u32 expectedCommand46StartEarly[2] = {0xE59F0694, 0xE5941000};
    static const u32 expectedCommand45StartPre9[2] = {0xE59F0838, 0xE5941000};
    static const u32 expectedCommand46StartPre9[2] = {0xE59F06A4, 0xE5941000};
    static const u32 expectedCommand45Start4X[2] = {0xE59F0830, 0xE5941000};
    static const u32 expectedCommand46Start4X[2] = {0xE59F069C, 0xE5941000};
    static const u32 expectedBackendPrefix[2] = {0x02020202, 0x00000040};
    static const u32 expectedBackendSuffix[2] = {0x0000001C, 0x00000043};

    if(rawImgDiagPatchSize > command45Capacity ||
       rawImgBackendPatchSize != backendCapacity)
        return false;

    const RawImgProcess9Profile *profile = NULL;
    u32 primaryOffset = 0;
    u32 backendOffset = 0;
    u32 openCaptureOffset = 0;
    u32 installedStatePostInitOffset = 0;
    u32 contentSizeCompareOffset = 0;
    u32 installedContentCheckOffset = 0;
    u32 installedDigestMode1CallOffset = 0;
    u32 installedDigestMode0CallOffset = 0;
    for(u32 i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++)
    {
        u32 candidateAllocatorVeneerOffset;
        u32 candidateFactoryNoopReleaseOffset;
        u32 candidateOpenCaptureOffset;
        u32 candidateInstalledStatePostInitOffset;
        u32 candidateInstalledStateContinuationOffset;
        u32 candidateContentSizeCompareOffset;
        u32 candidateInstalledContentCheckOffset;
        u32 candidateInstalledDigestHelperOffset;
        u32 candidateInstalledDigestMode1CallOffset;
        u32 candidateInstalledDigestMode0CallOffset = 0;
        u32 candidatePrimaryOffset;
        u32 candidateCommandTailOffset = 0;
        u32 candidateCommand46Offset;
        u32 candidateBackendPrefixOffset;
        u32 candidateBackendOffset;
        u32 candidateBackendSuffixOffset;
        const bool earlyR5 =
            (profiles[i].flags & RAWIMG_PROFILE_EARLY_R5) != 0;
        const bool earlyDigest =
            (profiles[i].flags & RAWIMG_PROFILE_EARLY_DIGEST) != 0;
        const bool pre6Digest =
            (profiles[i].flags & RAWIMG_PROFILE_PRE6_DIGEST) != 0;
        const bool earlyCommand =
            (profiles[i].flags & RAWIMG_PROFILE_EARLY_COMMAND) != 0;
        const bool pre9Command =
            (profiles[i].flags & RAWIMG_PROFILE_PRE9_COMMAND) != 0;
        const bool singleVtableDigest =
            (profiles[i].flags & RAWIMG_PROFILE_SINGLE_VTABLE_DIGEST) != 0;
        const bool digest4X =
            (profiles[i].flags & RAWIMG_PROFILE_4X_DIGEST) != 0;
        const bool command4X =
            (profiles[i].flags & RAWIMG_PROFILE_4X_COMMAND) != 0;
        const bool content4X =
            (profiles[i].flags & RAWIMG_PROFILE_4X_CONTENT) != 0;
        const u16 *expectedContentSizeCompare = earlyR5 ?
            expectedContentSizeCompareEarly : expectedContentSizeCompareLate;
        const u16 *expectedInstalledContentCheckForProfile = content4X ?
            expectedInstalledContentCheck4X : expectedInstalledContentCheck;
        const u8 *expectedInstalledDigestHelper = digest4X ?
            expectedInstalledDigestHelper4X :
            (pre6Digest ? expectedInstalledDigestHelperPre6 :
            (earlyDigest ? expectedInstalledDigestHelperEarly :
                           expectedInstalledDigestHelperLate));
        const u16 *expectedInstalledDigestMode1Call = pre6Digest ?
            expectedInstalledDigestMode1CallPre6 :
            (earlyDigest ? expectedInstalledDigestMode1CallEarly :
                           expectedInstalledDigestMode1CallLate);
        const u16 *expectedInstalledDigestMode0Call = pre6Digest ?
            expectedInstalledDigestMode0CallPre6 :
            (earlyDigest ? expectedInstalledDigestMode0CallEarly :
                           expectedInstalledDigestMode0CallLate);
        const u32 *expectedCommand45Start = command4X ?
            expectedCommand45Start4X :
            (earlyCommand ? expectedCommand45StartEarly :
            (pre9Command ? expectedCommand45StartPre9 :
                           expectedCommand45StartLate));
        const u32 *expectedCommand46Start = command4X ?
            expectedCommand46Start4X :
            (earlyCommand ? expectedCommand46StartEarly :
            (pre9Command ? expectedCommand46StartPre9 :
                           expectedCommand46StartLate));
        const u32 command46Delta = earlyCommand ? 0x1A8 : command45Capacity;

        if((profiles[i].flags & ~RAWIMG_PROFILE_KNOWN_FLAGS) != 0 ||
           (earlyDigest && pre6Digest) ||
           (digest4X && (earlyDigest || pre6Digest)) ||
           (earlyCommand && pre9Command) ||
           (command4X && (earlyCommand || pre9Command)) ||
           (singleVtableDigest != digest4X) ||
           (profiles[i].allocatorVeneerAddress & 3) != 0 ||
           (profiles[i].factoryNoopReleaseAddress & 1) != 0 ||
           (profiles[i].installedStateContinuationAddress & 1) != 0 ||
           (profiles[i].installedDigestHelperAddress & 1) != 0 ||
           profiles[i].backendAddress < sizeof(expectedBackendPrefix) ||
           !rawImgResolveRangeOffset(profiles[i].allocatorVeneerAddress,
                                     process9MemAddr, size,
                                     sizeof(expectedAllocatorVeneer),
                                     &candidateAllocatorVeneerOffset) ||
           !rawImgResolveRangeOffset(profiles[i].factoryNoopReleaseAddress,
                                     process9MemAddr, size,
                                     sizeof(expectedFactoryNoopRelease),
                                     &candidateFactoryNoopReleaseOffset) ||
           !rawImgResolveRangeOffset(profiles[i].openAllocationCaptureCallAddress,
                                     process9MemAddr, size,
                                     sizeof(expectedOpenAllocationInstructions),
                                     &candidateOpenCaptureOffset) ||
           !rawImgResolveRangeOffset(profiles[i].installedStatePostInitAddress,
                                     process9MemAddr, size,
                                     sizeof(expectedInstalledStatePostInit),
                                     &candidateInstalledStatePostInitOffset) ||
           !rawImgResolveRangeOffset(profiles[i].installedStateContinuationAddress,
                                     process9MemAddr, size,
                                     sizeof(expectedInstalledStateContinuation),
                                     &candidateInstalledStateContinuationOffset) ||
           !rawImgResolveRangeOffset(profiles[i].contentSizeCompareAddress,
                                     process9MemAddr, size,
                                     sizeof(expectedContentSizeCompareLate),
                                     &candidateContentSizeCompareOffset) ||
           !rawImgResolveRangeOffset(profiles[i].installedContentCheckAddress,
                                     process9MemAddr, size,
                                     sizeof(expectedInstalledContentCheck),
                                     &candidateInstalledContentCheckOffset) ||
           !rawImgResolveRangeOffset(profiles[i].installedDigestHelperAddress,
                                     process9MemAddr, size,
                                     sizeof(expectedInstalledDigestHelperLate),
                                     &candidateInstalledDigestHelperOffset) ||
           !rawImgResolveRangeOffset(profiles[i].installedDigestMode1CallAddress,
                                     process9MemAddr, size,
                                     singleVtableDigest ? sizeof(u32) :
                                         sizeof(expectedInstalledDigestMode1CallLate),
                                     &candidateInstalledDigestMode1CallOffset) ||
           (!singleVtableDigest &&
            !rawImgResolveRangeOffset(profiles[i].installedDigestMode0CallAddress,
                                     process9MemAddr, size,
                                     sizeof(expectedInstalledDigestMode0CallLate),
                                     &candidateInstalledDigestMode0CallOffset)) ||
           !rawImgResolveRangeOffset(profiles[i].command45HandlerAddress,
                                     process9MemAddr, size, command45Capacity,
                                     &candidatePrimaryOffset) ||
           (earlyCommand &&
            !rawImgResolveRangeOffset(profiles[i].command45HandlerAddress +
                                     command45Capacity,
                                     process9MemAddr, size,
                                     sizeof(expectedCommand45TailEarly),
                                     &candidateCommandTailOffset)) ||
           !rawImgResolveRangeOffset(profiles[i].command45HandlerAddress + command46Delta,
                                     process9MemAddr, size,
                                     sizeof(expectedCommand46StartLate),
                                     &candidateCommand46Offset) ||
           !rawImgResolveRangeOffset(profiles[i].backendAddress - sizeof(expectedBackendPrefix),
                                     process9MemAddr, size, sizeof(expectedBackendPrefix),
                                     &candidateBackendPrefixOffset) ||
           !rawImgResolveRangeOffset(profiles[i].backendAddress, process9MemAddr,
                                     size, backendCapacity, &candidateBackendOffset) ||
           !rawImgResolveRangeOffset(profiles[i].backendAddress + backendCapacity,
                                     process9MemAddr, size, sizeof(expectedBackendSuffix),
                                     &candidateBackendSuffixOffset))
            continue;

        if(memcmp(pos + candidateAllocatorVeneerOffset, expectedAllocatorVeneer,
                  sizeof(expectedAllocatorVeneer)) != 0 ||
           memcmp(pos + candidateFactoryNoopReleaseOffset,
                  expectedFactoryNoopRelease,
                  sizeof(expectedFactoryNoopRelease)) != 0 ||
           memcmp(pos + candidateOpenCaptureOffset,
                  expectedOpenAllocationInstructions,
                  sizeof(expectedOpenAllocationInstructions)) != 0 ||
           memcmp(pos + candidateInstalledStatePostInitOffset,
                  expectedInstalledStatePostInit,
                  sizeof(expectedInstalledStatePostInit)) != 0 ||
           memcmp(pos + candidateInstalledStateContinuationOffset,
                  expectedInstalledStateContinuation,
                  sizeof(expectedInstalledStateContinuation)) != 0 ||
           memcmp(pos + candidateContentSizeCompareOffset,
                  expectedContentSizeCompare,
                  sizeof(expectedContentSizeCompareLate)) != 0 ||
           memcmp(pos + candidateInstalledContentCheckOffset,
                  expectedInstalledContentCheckForProfile,
                  sizeof(expectedInstalledContentCheck)) != 0 ||
           memcmp(pos + candidateInstalledDigestHelperOffset,
                  expectedInstalledDigestHelper,
                  sizeof(expectedInstalledDigestHelperLate)) != 0 ||
           (singleVtableDigest ?
            memcmp(pos + candidateInstalledDigestMode1CallOffset,
                   &(u32){profiles[i].installedDigestHelperAddress | 1},
                   sizeof(u32)) != 0 :
            (memcmp(pos + candidateInstalledDigestMode1CallOffset,
                    expectedInstalledDigestMode1Call,
                    sizeof(expectedInstalledDigestMode1CallLate)) != 0 ||
             memcmp(pos + candidateInstalledDigestMode0CallOffset,
                    expectedInstalledDigestMode0Call,
                    sizeof(expectedInstalledDigestMode0CallLate)) != 0)) ||
           memcmp(pos + candidatePrimaryOffset, expectedCommand45Start,
                  sizeof(expectedCommand45StartLate)) != 0 ||
           (earlyCommand &&
            memcmp(pos + candidateCommandTailOffset,
                   expectedCommand45TailEarly,
                   sizeof(expectedCommand45TailEarly)) != 0) ||
           memcmp(pos + candidateCommand46Offset, expectedCommand46Start,
                  sizeof(expectedCommand46StartLate)) != 0 ||
           memcmp(pos + candidateBackendPrefixOffset, expectedBackendPrefix,
                  sizeof(expectedBackendPrefix)) != 0 ||
           !rawImgRangeIsZero(pos + candidateBackendOffset, backendCapacity) ||
           memcmp(pos + candidateBackendSuffixOffset, expectedBackendSuffix,
                  sizeof(expectedBackendSuffix)) != 0)
            continue;

        // More than one exact match means the descriptor table is ambiguous.
        // Refuse to patch rather than selecting whichever entry appears first.
        if(profile != NULL)
            return false;

        profile = &profiles[i];
        primaryOffset = candidatePrimaryOffset;
        backendOffset = candidateBackendOffset;
        openCaptureOffset = candidateOpenCaptureOffset;
        installedStatePostInitOffset = candidateInstalledStatePostInitOffset;
        contentSizeCompareOffset = candidateContentSizeCompareOffset;
        installedContentCheckOffset = candidateInstalledContentCheckOffset;
        installedDigestMode1CallOffset = candidateInstalledDigestMode1CallOffset;
        installedDigestMode0CallOffset = candidateInstalledDigestMode0CallOffset;
    }
    if(profile == NULL)
        return false;

    const u32 command45HandlerAddress = profile->command45HandlerAddress;
    const u32 backendAddress = profile->backendAddress;
    const bool singleVtableDigest =
        (profile->flags & RAWIMG_PROFILE_SINGLE_VTABLE_DIGEST) != 0;

    // The complete SD path/open/close ABI has been recovered for the common
    // 11.8-11.17 Process9 implementation used by both Old and New 3DS.  Older
    // profiles retain the reboot-pinned backend until their exact lifecycle
    // entry points have been independently verified.
    const bool lazyRawSource =
        profile->allocatorVeneerAddress == 0x0802B0CC &&
        profile->openAllocationCaptureCallAddress == 0x08078F52 &&
        profile->factoryNoopReleaseAddress == 0x08028938;

    u32 openHookAddress = command45HandlerAddress +
        (u32)(rawImgOpenCaptureHook - rawImgDiagPatch);
    u32 installedStateHookAddress = command45HandlerAddress +
        (u32)(rawImgInstalledStatePostInitHook - rawImgDiagPatch);
    u32 contentSizeCompareHookAddress = command45HandlerAddress +
        (u32)(rawImgContentSizeCompareHook - rawImgDiagPatch);
    u32 installedContentHookAddress = backendAddress +
        (u32)(rawImgInstalledContentCheckHook - rawImgBackendPatch);
    u32 installedDigestHookAddress = command45HandlerAddress +
        (u32)(rawImgInstalledDigestHook - rawImgDiagPatch);
    u16 openHookCall[2];
    u16 installedStateHookCall[2];
    u16 contentSizeCompareHookCall[2];
    u16 installedContentHookCall[2];
    u16 installedDigestMode1HookCall[2];
    u16 installedDigestMode0HookCall[2];
    const u32 lazyCommandStub[2] = {
        0xE51FF004, (u32)rawSourceCommandBridge, // ldr pc, [pc, #-4]
    };
    const u32 lazyCaptureStub[2] = {
        0xE51FF004, (u32)rawSourceCaptureBridge, // ldr pc, [pc, #-4]
    };
    const u32 lazyNcchReturnStub[2] = {
        0xE51FF004, (u32)rawSourceNcchReturnBridge, // ldr pc, [pc, #-4]
    };
    // InstalledTitleState's NCCH return path (identical in 11.8-11.17):
    // `mov r0, sp; str r5, [r4, #12]` stores the NCCH into factory+0x0C.
    static const u16 expectedNcchReturnStore[2] = { 0x4668, 0x60E5 };
    const u32 ncchReturnStoreAddress = 0x0806C59E;
    // The lazy command stub makes the old Thumb command body dead code.
    const u32 lazyNcchReturnStubDelta = sizeof(lazyCommandStub);
    u32 ncchReturnStoreOffset = 0;
    u16 ncchReturnHookCall[2];
    const bool hookNcchReturn = lazyRawSource &&
        rawImgResolveRangeOffset(ncchReturnStoreAddress, process9MemAddr,
                                 size, sizeof(expectedNcchReturnStore),
                                 &ncchReturnStoreOffset) &&
        memcmp(pos + ncchReturnStoreOffset, expectedNcchReturnStore,
               sizeof(expectedNcchReturnStore)) == 0 &&
        rawImgMakeThumbBlx(ncchReturnHookCall, ncchReturnStoreAddress,
                           command45HandlerAddress + lazyNcchReturnStubDelta);
    if(!rawImgMakeThumbBlx(openHookCall,
                           profile->openAllocationCaptureCallAddress,
                           openHookAddress) ||
       !rawImgMakeThumbBl(installedStateHookCall,
                          profile->installedStatePostInitAddress,
                          installedStateHookAddress) ||
       !rawImgMakeThumbBl(contentSizeCompareHookCall,
                          profile->contentSizeCompareAddress,
                          contentSizeCompareHookAddress) ||
       !rawImgMakeThumbBl(installedContentHookCall,
                          profile->installedContentCheckAddress,
                          installedContentHookAddress) ||
       (!singleVtableDigest &&
        (!rawImgMakeThumbBl(installedDigestMode1HookCall,
                            profile->installedDigestMode1CallAddress,
                            installedDigestHookAddress) ||
         !rawImgMakeThumbBl(installedDigestMode0HookCall,
                            profile->installedDigestMode0CallAddress,
                            installedDigestHookAddress))))
        return false;

    const u32 factoryNoopReleasePointer =
        profile->factoryNoopReleaseAddress | 1;
    rawImgRawFactoryNoopPtr1 = factoryNoopReleasePointer;
    rawImgRawFactoryNoopPtr2 = factoryNoopReleasePointer;
    rawImgBackendRawFileNoopPtr = factoryNoopReleasePointer;
    rawImgAllocatorVeneerPtr = profile->allocatorVeneerAddress;
    rawImgStateContinuationPtr =
        profile->installedStateContinuationAddress | 1;
    rawImgDigestHelperPtr = profile->installedDigestHelperAddress | 1;
    if((profile->flags & RAWIMG_PROFILE_EARLY_R5) != 0)
    {
        rawImgContentSizeCompareOp1 = 0x404A;  // eors r2, r1
        rawImgContentSizeCompareOp2 = 0x4310;  // orrs r0, r2
        rawImgContentSizeOwnerLoad = 0x6A6A;   // ldr r2, [r5, #0x24]
    }
    else
    {
        rawImgContentSizeCompareOp1 = 0x4071;  // eors r1, r6
        rawImgContentSizeCompareOp2 = 0x4308;  // orrs r0, r1
        rawImgContentSizeOwnerLoad = 0x6A62;   // ldr r2, [r4, #0x24]
    }
    rawImgBackendAddress = backendAddress;
    rawImgRawFactoryOpenPtr = command45HandlerAddress +
        (u32)(rawImgRawFactoryOpen - rawImgDiagPatch) + 1;
    rawImgRawFactoryReleasePtr = command45HandlerAddress +
        (u32)(rawImgRawFactoryRelease - rawImgDiagPatch) + 1;
    rawImgBackendRawFileVtablePtr = backendAddress + 4;
    rawImgBackendInnerReadPtr = backendAddress +
        (u32)(rawImgBackendInnerRead - rawImgBackendPatch) + 1;
    rawImgBackendExtendedReadPtr = lazyRawSource ? (u32)rawSourceRead :
        backendAddress + (u32)(rawImgBackendRead - rawImgBackendPatch) + 1;
    rawImgBackendSpecialReadPtr = command45HandlerAddress +
        (u32)(rawImgRawFactoryOpenFailed - rawImgDiagPatch) + 1;
    rawImgBackendReadContinuePtr = command45HandlerAddress +
        (u32)(rawImgRawFileReadContinue - rawImgDiagPatch) + 1;
    rawImgBackendGetSizePtr = command45HandlerAddress +
        (u32)(rawImgRawFileGetSize - rawImgDiagPatch) + 1;

    // Heap diagnostics read the global heap object and its free-list table
    // from the literals of the verified 11.8-11.17 allocator thunk and size
    // class lookup.  Old and New 3DS place these objects at different
    // addresses, so take them from the image being patched.
    static const u8 expectedHeapThunk[] = { 0x10, 0xB5, 0x02, 0x49 };
    static const u8 expectedHeapClassLookup[] = {
        0x38, 0xB5, 0x01, 0x68, 0x04, 0x00, 0x80, 0x29,
    };
    u32 heapThunkOffset, heapLiteralOffset;
    u32 heapClassLookupOffset, heapClassLiteralOffset;
    u32 heapAddress = 0, heapClassesAddress = 0;
    if(lazyRawSource &&
       rawImgResolveRangeOffset(0x0802B0D8, process9MemAddr, size,
                                sizeof(expectedHeapThunk), &heapThunkOffset) &&
       rawImgResolveRangeOffset(0x0802B0E4, process9MemAddr, size, 4,
                                &heapLiteralOffset) &&
       rawImgResolveRangeOffset(0x08030998, process9MemAddr, size,
                                sizeof(expectedHeapClassLookup),
                                &heapClassLookupOffset) &&
       rawImgResolveRangeOffset(0x08030A28, process9MemAddr, size, 4,
                                &heapClassLiteralOffset) &&
       memcmp(pos + heapThunkOffset, expectedHeapThunk,
              sizeof(expectedHeapThunk)) == 0 &&
       memcmp(pos + heapClassLookupOffset, expectedHeapClassLookup,
              sizeof(expectedHeapClassLookup)) == 0)
    {
        memcpy(&heapAddress, pos + heapLiteralOffset, 4);
        memcpy(&heapClassesAddress, pos + heapClassLiteralOffset, 4);
        if((heapAddress & 3) != 0 || heapAddress < 0x08000000 ||
           heapAddress >= 0x08200000 || (heapClassesAddress & 3) != 0 ||
           heapClassesAddress < 0x08000000 || heapClassesAddress >= 0x08200000)
            heapAddress = heapClassesAddress = 0;
    }

    if(lazyRawSource)
    {
        RawSourceApi api = {
            .backend = (uintptr_t *)backendAddress,
            .factoryVtable = (const void *)(command45HandlerAddress +
                (u32)(rawImgRawFactoryVtable - rawImgDiagPatch)),
            .allocate = (void *(*)(size_t))profile->allocatorVeneerAddress,
            .open = (int32_t (*)(void *, void **, uint32_t, void **,
                                 uint32_t, uint32_t, uint32_t))0x08078EA1,
            .close = (void (*)(void *, void *))0x08079C01,
            .pathRetain = (void (*)(void **, void **))0x08061BD1,
            .pathRelease = (void (*)(void **))0x08061CC9,
            .pathCreate = (void (*)(void **, const uint16_t *))0x08061CED,
            .lock = (void (*)(uintptr_t *, uint32_t *))0x08061BE1,
            .unlock = (void (*)(uintptr_t *))0x08061C07,
            .heap = heapAddress == 0 ? NULL :
                (const volatile uintptr_t *)heapAddress,
            .heapClasses = heapClassesAddress == 0 ? NULL :
                (const volatile uintptr_t *)heapClassesAddress,
        };
        rawSourceInitialize(&api);
    }
    memcpy(pos + backendOffset, rawImgBackendPatch, rawImgBackendPatchSize);
    memcpy(pos + primaryOffset, rawImgDiagPatch, rawImgDiagPatchSize);
    if(lazyRawSource)
    {
        memcpy(pos + primaryOffset, lazyCommandStub,
               sizeof(lazyCommandStub));
        memcpy(pos + primaryOffset +
                   (u32)(rawImgOpenCaptureHook - rawImgDiagPatch),
               lazyCaptureStub, sizeof(lazyCaptureStub));
    }
    if(hookNcchReturn)
    {
        memcpy(pos + primaryOffset + lazyNcchReturnStubDelta,
               lazyNcchReturnStub, sizeof(lazyNcchReturnStub));
        memcpy(pos + ncchReturnStoreOffset, ncchReturnHookCall,
               sizeof(ncchReturnHookCall));
    }
    memcpy(pos + openCaptureOffset, openHookCall, sizeof(openHookCall));
    memcpy(pos + installedStatePostInitOffset, installedStateHookCall,
           sizeof(installedStateHookCall));
    memcpy(pos + contentSizeCompareOffset, contentSizeCompareHookCall,
           sizeof(contentSizeCompareHookCall));
    memcpy(pos + installedContentCheckOffset, installedContentHookCall,
           sizeof(installedContentHookCall));
    if(singleVtableDigest)
    {
        const u32 installedDigestHookPointer = installedDigestHookAddress | 1;
        memcpy(pos + installedDigestMode1CallOffset,
               &installedDigestHookPointer, sizeof(installedDigestHookPointer));
    }
    else
    {
        memcpy(pos + installedDigestMode1CallOffset,
               installedDigestMode1HookCall,
               sizeof(installedDigestMode1HookCall));
        memcpy(pos + installedDigestMode0CallOffset,
               installedDigestMode0HookCall,
               sizeof(installedDigestMode0HookCall));
    }
    return true;
}

u8 *getProcess9Info(u8 *pos, u32 size, u32 *process9Size, u32 *process9MemAddr)
{
    u8 *temp = memsearch(pos, "NCCH", size, 4);

    if(temp == NULL) error("Failed to get Process9 data.");

    Cxi *off = (Cxi *)(temp - 0x100);

    *process9MemAddr = off->exHeader.systemControlInfo.textCodeSet.address;

    // Prototype FW has a different NCCH format
    if (firmProtoVersion && firmProtoVersion <= 243)
    {
        *process9Size = off->ncch.exeFsSize;
        return (u8 *)off + off->ncch.exeFsOffset;
    }
    else
    {
        *process9Size = (off->ncch.exeFsSize - 1) * 0x200;
        return (u8 *)off + (off->ncch.exeFsOffset + 1) * 0x200;
    }

}

u32 *getKernel11Info(u8 *pos, u32 size, u32 *baseK11VA, u8 **freeK11Space, u32 **arm11SvcHandler, u32 **arm11ExceptionsPage)
{
    static const u8 pattern[] = {0x00, 0xB0, 0x9C, 0xE5};
    *arm11ExceptionsPage = (u32 *)memsearch(pos, pattern, size, sizeof(pattern));

    if(*arm11ExceptionsPage == NULL) error("Failed to get Kernel11 data.");

    u32 *arm11SvcTable;

    *arm11ExceptionsPage -= 0xB;
    u32 svcOffset = (-(((*arm11ExceptionsPage)[2] & 0xFFFFFF) << 2) & (0xFFFFFF << 2)) - 8; //Branch offset + 8 for prefetch
    u32 pointedInstructionVA = 0xFFFF0008 - svcOffset;
    *baseK11VA = pointedInstructionVA & 0xFFFF0000; //This assumes that the pointed instruction has an offset < 0x10000, iirc that's always the case
    arm11SvcTable = *arm11SvcHandler = (u32 *)(pos + *(u32 *)(pos + pointedInstructionVA - *baseK11VA + 8) - *baseK11VA); //SVC handler address
    while(*arm11SvcTable) arm11SvcTable++; //Look for SVC0 (NULL)

    u32 *freeSpace;
    for(freeSpace = *arm11ExceptionsPage; freeSpace < *arm11ExceptionsPage + 0x400 && *freeSpace != 0xFFFFFFFF; freeSpace++);
    *freeK11Space = (u8 *) freeSpace;

    return arm11SvcTable;
}

// For Arm prologs in the form of: push {regs} ... sub sp, #off (this obviously doesn't intend to cover all cases)
static inline u32 computeArmFrameSize(const u32 *prolog)
{
    const u32 *off;

    for(off = prolog; (*off >> 16) != 0xE92D; off++); // look for stmfd sp! = push
    u32 nbPushedRegs = 0;
    for(u32 val = *off & 0xFFFF; val != 0; val >>= 1) // 1 bit = 1 pushed register
        nbPushedRegs += val & 1;
    for(; (*off >> 8) != 0xE24DD0; off++); // look for sub sp, #offset
    u32 localVariablesSpaceSize = *off & 0xFF;

    return 4 * nbPushedRegs + localVariablesSpaceSize;
}

static inline u32 *getKernel11HandlerVAPos(u8 *pos, u32 *arm11ExceptionsPage, u32 baseK11VA, u32 id)
{
    u32 off = ((-((arm11ExceptionsPage[id] & 0xFFFFFF) << 2)) & (0xFFFFFF << 2)) - 8;
    u32 pointedInstructionVA = 0xFFFF0000 + 4 * id - off;
    return (u32 *)(pos + pointedInstructionVA - baseK11VA + 8);
}

u32 installK11Extension(u8 *pos, u32 size, bool needToInitSd, u32 baseK11VA, u32 *arm11ExceptionsPage, u8 **freeK11Space)
{
    //The parameters to be passed on to the kernel ext
    //Please keep that in sync with the definition in k11_extension/source/main.c
    struct KExtParameters
    {
        u32 basePA;
        u32 stolenSystemMemRegionSize;
        void *originalHandlers[4];
        u32 L1MMUTableAddrs[4];

        volatile bool done;

        struct CfwInfo
        {
            char magic[4];

            u8 versionMajor;
            u8 versionMinor;
            u8 versionBuild;
            u8 flags;

            u32 commitHash;

            u16 configFormatVersionMajor, configFormatVersionMinor;
            u32 config, multiConfig, bootConfig;
            u32 splashDurationMsec;
            s8 volumeSliderOverride;
            u64 hbldr3dsxTitleId;
            u32 rosalinaMenuCombo;
            u32 pluginLoaderFlags;
            s16 ntpTzOffetMinutes;

            ScreenFiltersCfgData topScreenFilter;
            ScreenFiltersCfgData bottomScreenFilter;

            u64 autobootTwlTitleId;
            u8 autobootCtrAppmemtype;

            u16 launchedPath[80+1];
        } info;
    };

    static const u8 patternHook1[] = {0x02, 0xC2, 0xA0, 0xE3, 0xFF}; //MMU setup hook
    static const u8 patternHook2[] = {0x08, 0x00, 0xA4, 0xE5, 0x02, 0x10, 0x80, 0xE0, 0x08, 0x10, 0x84, 0xE5}; //FCRAM layout setup hook
    static const u8 patternHook3_4[] = {0x00, 0x00, 0xA0, 0xE1, 0x03, 0xF0, 0x20, 0xE3, 0xFD, 0xFF, 0xFF, 0xEA}; //SGI0 setup code, etc.

    //Our kernel11 extension is initially loaded in VRAM
    u32 kextTotalSize = *(u32 *)0x18000020 - K11EXT_VA;
    u32 stolenSystemMemRegionSize = kextTotalSize; // no need to steal any more mem on N3DS. Currently, everything fits in BASE on O3DS too (?)
    u32 dstKextPA = (ISN3DS ? 0x2E000000 : 0x26C00000) - stolenSystemMemRegionSize; // start of BASE memregion (note: linear heap ---> <--- the rest)

    u32 *hookVeneers = (u32 *)*freeK11Space;
    u32 relocBase = 0xFFFF0000 + (*freeK11Space - (u8 *)arm11ExceptionsPage);

    hookVeneers[0] = 0xE51FF004; //ldr pc, [pc, #-8+4]
    hookVeneers[1] = 0x18000004;
    hookVeneers[2] = 0xE51FF004;
    hookVeneers[3] = K11EXT_VA;
    hookVeneers[4] = 0xE51FF004;
    hookVeneers[5] = K11EXT_VA + 8;
    hookVeneers[6] = 0xE51FF004;
    hookVeneers[7] = K11EXT_VA + 0xC;

    (*freeK11Space) += 32;

    //MMU setup hook
    u32 *off = (u32 *)memsearch(pos, patternHook1, size, sizeof(patternHook1));
    if(off == NULL) return 1;
    *off = MAKE_BRANCH_LINK(off, hookVeneers);

    //Most important hook: FCRAM layout setup hook
    off = (u32 *)memsearch(pos, patternHook2, size, sizeof(patternHook2));
    if(off == NULL) return 1;
    off += 2;
    *off = MAKE_BRANCH_LINK(baseK11VA + ((u8 *)off - pos), relocBase + 8);

    //Bind SGI0 hook
    //Look for cpsie i and place our hook in the nop 2 instructions before
    off = (u32 *)memsearch(pos, patternHook3_4, size, 12);
    if(off == NULL) return 1;
    for(; *off != 0xF1080080; off--);
    off -= 2;
    *off = MAKE_BRANCH_LINK(baseK11VA + ((u8 *)off - pos), relocBase + 16);

    //Config hook (after the configuration memory fields have been filled)
    for(; *off != 0xE1A00000; off++);
    off += 4;
    *off = MAKE_BRANCH_LINK(baseK11VA + ((u8 *)off - pos), relocBase + 24);

    struct KExtParameters *p = (struct KExtParameters *)(*(u32 *)0x18000024 - K11EXT_VA + 0x18000000);
    p->basePA = dstKextPA;
    p->done = false;
    p->stolenSystemMemRegionSize = stolenSystemMemRegionSize;

    for(u32 i = 0; i < 4; i++)
    {
        u32 *handlerPos = getKernel11HandlerVAPos(pos, arm11ExceptionsPage, baseK11VA, 1 + i);
        p->originalHandlers[i] = (void *)*handlerPos;
        *handlerPos = K11EXT_VA + 0x10 + 4 * i;
    }

    struct CfwInfo *info = &p->info;
    memcpy(&info->magic, "LUMA", 4);
    info->commitHash = COMMIT_HASH;
    info->configFormatVersionMajor = configData.formatVersionMajor;
    info->configFormatVersionMinor = configData.formatVersionMinor;
    info->config = configData.config;
    info->multiConfig = configData.multiConfig;
    info->bootConfig = configData.bootConfig;
    info->splashDurationMsec = configData.splashDurationMsec;
    info->volumeSliderOverride = configData.volumeSliderOverride;
    info->hbldr3dsxTitleId = configData.hbldr3dsxTitleId;
    info->rosalinaMenuCombo = configData.rosalinaMenuCombo;
    info->pluginLoaderFlags = configData.pluginLoaderFlags;
    info->ntpTzOffetMinutes = configData.ntpTzOffetMinutes;
    info->topScreenFilter = configData.topScreenFilter;
    info->bottomScreenFilter = configData.bottomScreenFilter;
    info->autobootTwlTitleId = configData.autobootTwlTitleId;
    info->autobootCtrAppmemtype = configData.autobootCtrAppmemtype;
    info->versionMajor = VERSION_MAJOR;
    info->versionMinor = VERSION_MINOR;
    info->versionBuild = VERSION_BUILD;

    if(ISRELEASE) info->flags = 1;
    if(ISN3DS) info->flags |= 1 << 4;
    if(needToInitSd) info->flags |= 1 << 5;
    if(isSdMode) info->flags |= 1 << 6;

    memcpy(info->launchedPath, launchedPath, sizeof(info->launchedPath));

    return 0;
}

u32 patchKernel11(u8 *pos, u32 size, u32 baseK11VA, u32 *arm11SvcTable, u32 *arm11ExceptionsPage)
{
    static const u8 patternKPanic[] = {0x02, 0x0B, 0x44, 0xE2};
    static const u8 patternKThreadDebugReschedule[] = {0x34, 0x20, 0xD4, 0xE5, 0x00, 0x00, 0x55, 0xE3, 0x80, 0x00, 0xA0, 0x13};

    //Assumption: ControlMemory, DebugActiveProcess and KernelSetState are in the first 0x20000 bytes
    //Patch ControlMemory
    u8 *instrPos = pos + (arm11SvcTable[1] + 20 - baseK11VA);
    s32 displ = (*(u32 *)instrPos & 0xFFFFFF) << 2;
    displ = (displ << 6) >> 6; // sign extend

    u8 *ControlMemoryPos = instrPos + 8 + displ;
    u32 *off;

    /*
        Here we replace currentProcess->processID == 1 by additionnalParameter == 1.
        This patch should be generic enough to work even on firmware version 5.0.

        It effectively changes the prototype of the ControlMemory function which
        only caller is the svc 0x01 handler on OFW.
    */
    for(off = (u32 *)ControlMemoryPos; (off[0] & 0xFFF0FFFF) != 0xE3500001 || (off[1] & 0xFFFF0FFF) != 0x13A00000; off++);
    off -= 2;
    *off = 0xE59D0000 | (*off & 0x0000F000) | (8 + computeArmFrameSize((u32 *)ControlMemoryPos)); // ldr r0, [sp, #(frameSize + 8)]

    //Patch DebugActiveProcess
    for(off = (u32 *)(pos + (arm11SvcTable[0x60] - baseK11VA)); *off != 0xE3110001; off++);
    *off = 0xE3B01001; // tst r1, #1 -> movs r1, #1

    for(off = (u32 *)(pos + (arm11SvcTable[0x7C] - baseK11VA)); off[0] != 0xE5D00001 || off[1] != 0xE3500000; off++);
    off[2] = 0xE1A00000; // in case 6: beq -> nop

    //Patch kernelpanic
    off = (u32 *)memsearch(pos, patternKPanic, size, sizeof(patternKPanic));
    if(off == NULL)
        return 1;

    off[-6] = 0xE12FFF7E;

    //Redirect enableUserExceptionHandlersForCPUExc (= true)
    for(off = arm11ExceptionsPage; *off != 0x96007F9; off++);
    off[1] = K11EXT_VA + 0x28;

    off = (u32 *)memsearch(pos, patternKThreadDebugReschedule, size, sizeof(patternKThreadDebugReschedule));
    if(off == NULL)
        return 1;

    off[-5] = 0xE51FF004;
    off[-4] = K11EXT_VA + 0x2C;

    if (ISN3DS)
    {
        // Patch SvcSetProcessIdealProcessor and SvcCreate thread to always allow
        // for core2 and core3 to be used. Normally, processes with the 0x2000 kernel flag
        // have access to core2, and BASE processes have access to both core2 and core3.
        // We're patching the if (memory region == BASE) check to be always true.
        off = (u32 *)pos;
        for (u32 i = 0; i < 2 && (u8 *)off < pos + size; i++)
        {
            // cmp r2, #0x300; beq...
            for (; (off[0] != 0xE3520C03 || off[1] != 0x0A000003) && (u8 *)off < pos + size; off++);
            if ((u8 *)off > pos + size)
                return 1;
            off[1] = 0xEA000003;
        }
    }

    return 0;
}

u32 patchSignatureChecks(u8 *pos, u32 size)
{
    //Look for signature checks
    static const u8 pattern[] = {0xC0, 0x1C, 0x76, 0xE7},
                    pattern2[] = {0xB5, 0x22, 0x4D, 0x0C};

    u16 *off = (u16 *)memsearch(pos, pattern, size, sizeof(pattern));
    u8 *temp = memsearch(pos, pattern2, size, sizeof(pattern2));

    if(off == NULL || temp == NULL) return 1;

    u16 *off2 = (u16 *)(temp - 1);
    *off = off2[0] = 0x2000;
    off2[1] = 0x4770;

    return 0;
}

u32 patchOldSignatureChecks(u8 *pos, u32 size)
{
    // Look for signature checks
    static const u8 pattern[] = {0xC0, 0x1C, 0xBD, 0xE7},
                    pattern2[] = {0xB5, 0x23, 0x4E, 0x0C};

    u16 *off = (u16 *)memsearch(pos, pattern, size, sizeof(pattern));
    u8 *temp = memsearch(pos, pattern2, size, sizeof(pattern2));

    if(off == NULL || temp == NULL) return 1;

    u16 *off2 = (u16 *)(temp - 1);
    *off = off2[0] = 0x2000;
    off2[1] = 0x4770;

    return 0;
}

void patchRawImageBackend(u8 *pos, u32 size, u32 process9MemAddr)
{
    // Install the generic catalog-aware backend independently of SD contents.
    // Rosalina discovers and registers ROMs after Process9 is running; an empty
    // catalog leaves every official title path untouched.
    if(!rawImgInstallNcchFileDiagnostic(pos, size, process9MemAddr))
    {
        static const char diagnosticError[] =
            "state=generic-raw-catalog-patch-unsupported\n";
        fileWrite(diagnosticError, "sdmc:/luma/logs/rawimg-backend-diag.txt",
                  sizeof(diagnosticError) - 1);
    }
}

u32 patchFirmlaunches(u8 *pos, u32 size, u32 process9MemAddr)
{
    //Look for firmlaunch code
    static const u8 pattern[] = {0xE2, 0x20, 0x20, 0x90};

    patchRawImageBackend(pos, size, process9MemAddr);

    u32 pathLen;
    for(pathLen = 0; pathLen < sizeof(launchedPath)/2 && launchedPath[pathLen] != 0; pathLen++);

    if(launchedPath[pathLen] != 0) return 1;

    u8 *off = memsearch(pos, pattern, size, sizeof(pattern));

    if(off == NULL) return 1;

    off -= 0x13;

    if(off + rebootPatchSize > pos + size)
        return 1;

    //Firmlaunch function offset - offset in BLX opcode (A4-16 - Arm DDI 0100E) + 1
    u32 fOpenOffset = (u32)(off + 9 - (-((*(u32 *)off & 0x00FFFFFF) << 2) & (0xFFFFFF << 2)) - pos + process9MemAddr);

    //Put the fOpen offset in the right location
    rebootPatchFopenPtr = fOpenOffset;

    //Copy the launched path
    memcpy(rebootPatchFileName, launchedPath, 2 * (1 + pathLen));

    //Copy firmlaunch code
    memcpy(off, rebootPatch, rebootPatchSize);

    return 0;
}

u32 patchFirmWrites(u8 *pos, u32 size)
{
    //Look for FIRM writing code
    u8 *off = memsearch(pos, "exe:", size, 4);

    if(off == NULL) return 1;

    static const u8 pattern[] = {0x00, 0x28, 0x01, 0xDA};

    u16 *off2 = (u16 *)memsearch(off - 0x100, pattern, 0x100, sizeof(pattern));

    if(off2 == NULL) return 1;

    off2[0] = 0x2000;
    off2[1] = 0x46C0;

    return 0;
}

u32 patchOldFirmWrites(u8 *pos, u32 size)
{
    //Look for FIRM writing code
    static const u8 pattern[] = {0x04, 0x1E, 0x1D, 0xDB};

    u16 *off = (u16 *)memsearch(pos, pattern, size, sizeof(pattern));

    if(off == NULL) return 1;

    off[0] = 0x2400;
    off[1] = 0xE01D;

    return 0;
}

u32 patchTitleInstallMinVersionChecks(u8 *pos, u32 size, u32 firmVersion)
{
    static const u8 pattern[] = {0xFF, 0x00, 0x00, 0x02};

    u8 *off = memsearch(pos, pattern, size, sizeof(pattern));

    if(off == NULL) return firmVersion == 0xFFFFFFFF ? 0 : 1;

    off++;

    //Zero out the first TitleID in the list
    memset(off, 0, 8);

    return 0;
}

u32 patchZeroKeyNcchEncryptionCheck(u8 *pos, u32 size)
{
    static const u8 pattern[] = {0x28, 0x2A, 0xD0, 0x08};

    u8 *temp = memsearch(pos, pattern, size, sizeof(pattern));

    if(temp == NULL) return 1;

    u16 *off = (u16 *)(temp - 1);
    *off = 0x2001; //mov r0, #1

    return 0;
}

u32 patchNandNcchEncryptionCheck(u8 *pos, u32 size)
{
    static const u8 pattern[] = {0x07, 0xD1, 0x28, 0x7A};

    u16 *off = (u16 *)memsearch(pos, pattern, size, sizeof(pattern));

    if(off == NULL) return 1;

    off--;
    *off = 0x2001; //mov r0, #1

    return 0;
}

u32 patchCheckForDevCommonKey(u8 *pos, u32 size)
{
    static const u8 pattern[] = {0x03, 0x7C, 0x28, 0x00};

    u16 *off = (u16 *)memsearch(pos, pattern, size, sizeof(pattern));

    if(off == NULL) return 1;

    *off = 0x2301; //mov r3, #1

    return 0;
}

u32 patchK11ModuleLoading(u32 oldKipSectionSize, u32 newKipSectionSize, u32 numKips, u8 *pos, u32 size)
{
    static const u8 moduleLoadingPattern[]  = {0xE2, 0x05, 0x00, 0x57},
                    modulePidPattern[] = {0x06, 0xA0, 0xE1, 0xF2}; //GetSystemInfo

    u8 *off = memsearch(pos, moduleLoadingPattern, size, 4);

    if(off == NULL) return 1;

    off[1] = (u8)numKips;

    u32 *off32;
    for(off32 = (u32 *)(off - 3); *off32 != 0xE59F0000; off32++);
    off32 += 2;
    off32[1] = off32[0] + newKipSectionSize;
    for(; *off32 != oldKipSectionSize; off32++);
    *off32 = ((newKipSectionSize + 0x1FF) >> 9) << 9;

    off = memsearch(pos, modulePidPattern, size, 4);

    if(off == NULL) return 1;

    off[0xB] = (u8)numKips;

    return 0;
}

u32 patchK11ModuleLoadingLgy(u32 newKipSectionSize, u8 *pos, u32 size)
{
    // Patch the function where TwlBg/AgbBg is copied from 18000000 (VRAM) to 21000000 (FCRAM).
    // This is where we can also automatically obtain the section size

    u16 *off = (u16 *)pos;
    for (; (u8 *)off < pos + size && (off[0] != 0x06C9 || off[1] != 0x0600); off++);
    if ((u8 *)off >= pos + size)
        return 3;

    off += 7;
    u32 oldKipSectionSize = *(u32 *)off;
    *(u32 *)off = newKipSectionSize;
    off += 2;

    u32 *off2 = (u32 *)off;
    for (; (u8 *)off2 < pos + size && *off2 != oldKipSectionSize; off2++);
    if ((u8 *)off2 >= pos + size)
        return 4;
    *off2 = newKipSectionSize;

    return 0;
}

u32 patchArm9ExceptionHandlersInstall(u8 *pos, u32 size)
{
    static const u8 pattern[] = {0x80, 0xE5, 0x40, 0x1C};

    u8 *temp = memsearch(pos, pattern, size, sizeof(pattern));

    if(temp == NULL) return 1;

    u32 *off;

    for(off = (u32 *)(temp - 2); *off != 0xE5801000; off--); //Until str r1, [r0]

    for(u32 r0 = 0x08000000; *off != 0xE3A01040; off++) //Until mov r1, #0x40
    {
        //Discard everything that's not str rX, [r0, #imm](!)
        if((*off & 0xFE5F0000) != 0xE4000000) continue;

        u32 rD = (*off >> 12) & 0xF,
            offset = (*off & 0xFFF) * ((((*off >> 23) & 1) == 0) ? -1 : 1);
        bool writeback = ((*off >> 21) & 1) != 0,
             pre = ((*off >> 24) & 1) != 0;

        u32 addr = r0 + ((pre || !writeback) ? offset : 0);
        if((addr & 7) != 0 && addr != 0x08000014 && addr != 0x08000004) *off = 0xE1A00000; //nop
        else *off = 0xE5800000 | (rD << 12) | (addr & 0xFFF); //Preserve IRQ and SVC handlers

        if(!pre) addr += offset;
        if(writeback) r0 = addr;
    }

    return 0;
}

u32 patchSvcBreak9(u8 *pos, u32 size, u32 kernel9Address)
{
    //Stub svcBreak with "bkpt 65535" so we can debug the panic

    //Look for the svc handler
    static const u8 pattern[] = {0x00, 0xE0, 0x4F, 0xE1}; //mrs lr, spsr

    u32 *arm9SvcTable = (u32 *)memsearch(pos, pattern, size, sizeof(pattern));

    if(arm9SvcTable == NULL) return 1;

    while(*arm9SvcTable != 0) arm9SvcTable++; //Look for SVC0 (NULL)

    u32 *addr = (u32 *)(pos + arm9SvcTable[0x3C] - kernel9Address);

    /*
        mov r8, sp
        bkpt 0xffff
    */
    addr[0] = 0xE1A0800D;
    addr[1] = 0xE12FFF7F;

    arm9ExceptionHandlerSvcBreakAddress = arm9SvcTable[0x3C]; //BreakPtr

    return 0;
}

u32 patchKernel9Panic(u8 *pos, u32 size)
{
    static const u8 pattern[] = {0x00, 0x20, 0x92, 0x15};

    u8 *temp = memsearch(pos, pattern, size, sizeof(pattern));

    if(temp == NULL) return 1;

    u32 *off = (u32 *)(temp - 0x34);
    *off = 0xE12FFF7E;

    return 0;
}

u32 patchP9AccessChecks(u8 *pos, u32 size)
{
    static const u8 pattern[] = {0x00, 0x08, 0x49, 0x68};

    u8 *temp = memsearch(pos, pattern, size, sizeof(pattern));

    if(temp == NULL) return 1;

    u16 *off = (u16 *)(temp - 3);
    off[0] = 0x2001; //mov r0, #1
    off[1] = 0x4770; //bx lr

    return 0;
}

static bool p9RangeContains(u32 base, u32 size, u32 address, u32 length)
{
    return address >= base && length <= size && address - base <= size - length;
}

static u16 p9ReadU16(const u8 *address)
{
    u16 value;
    memcpy(&value, address, sizeof(value));
    return value;
}

static u32 p9ReadU32(const u8 *address)
{
    u32 value;
    memcpy(&value, address, sizeof(value));
    return value;
}

static bool p9FindVtable(u8 *pos, u32 size, u32 process9MemAddr,
                         const u8 *pattern, u32 patternSize, s32 instructionOffset,
                         u32 *vtableAddress)
{
    u8 *match = memsearch(pos, pattern, size, patternSize);
    if(match == NULL)
        return false;

    u32 matchOffset = (u32)(match - pos);
    if((instructionOffset < 0 && matchOffset < (u32)-instructionOffset) ||
       (instructionOffset >= 0 && (u32)instructionOffset > size - matchOffset))
        return false;

    u32 instructionFileOffset = matchOffset + instructionOffset;
    if(instructionFileOffset > size - sizeof(u16))
        return false;

    u16 instruction = p9ReadU16(pos + instructionFileOffset);
    if((instruction & 0xF800) != 0x4800) // Thumb LDR literal
        return false;

    u32 instructionAddress = process9MemAddr + instructionFileOffset;
    u32 literalAddress = ((instructionAddress + 4) & ~3U) + 4 * (instruction & 0xFF);
    if(!p9RangeContains(process9MemAddr, size, literalAddress, sizeof(u32)))
        return false;

    u32 address = p9ReadU32(pos + literalAddress - process9MemAddr);
    if(!p9RangeContains(process9MemAddr, size, address, 13 * sizeof(u32)))
        return false;

    *vtableAddress = address;
    return true;
}

static bool p9IsReadFileShaStub(u8 *pos, u32 size, u32 process9MemAddr, u32 function)
{
    static const u8 stub[] = {0x00, 0x48, 0x70, 0x47, 0xF8, 0x46, 0xC0, 0xE0};
    u32 address = function & ~1U;

    return (function & 1) != 0 &&
           p9RangeContains(process9MemAddr, size, address, sizeof(stub)) &&
           memcmp(pos + address - process9MemAddr, stub, sizeof(stub)) == 0;
}

bool patchReadFileSHA256Vtab11(u8 *pos, u32 size, u32 process9MemAddr)
{
    static const u8 ncchVtableRefPattern[] = {0x77, 0x46, 0x06, 0x74, 0x47, 0x74};
    static const u8 shaVtable1RefPattern[] = {0x00, 0x1F, 0x01, 0x60, 0x20, 0x30};
    static const u8 shaVtable2RefPattern[] = {0x00, 0x1F, 0x01, 0x60, 0x01, 0x00, 0x20, 0x31};
    u32 ncchVtable, shaVtable1, shaVtable2;

    if(size < 13 * sizeof(u32) ||
       !p9FindVtable(pos, size, process9MemAddr, ncchVtableRefPattern,
                     sizeof(ncchVtableRefPattern), sizeof(ncchVtableRefPattern), &ncchVtable) ||
       !p9FindVtable(pos, size, process9MemAddr, shaVtable1RefPattern,
                     sizeof(shaVtable1RefPattern), -2, &shaVtable1) ||
       !p9FindVtable(pos, size, process9MemAddr, shaVtable2RefPattern,
                     sizeof(shaVtable2RefPattern), -2, &shaVtable2) ||
       ncchVtable == shaVtable1 || ncchVtable == shaVtable2 || shaVtable1 == shaVtable2)
        return false;

    u8 *ncchSlot11 = pos + ncchVtable - process9MemAddr + 11 * sizeof(u32);
    u8 *shaSlot11_1 = pos + shaVtable1 - process9MemAddr + 11 * sizeof(u32);
    u8 *shaSlot11_2 = pos + shaVtable2 - process9MemAddr + 11 * sizeof(u32);
    u32 ncchWrite = p9ReadU32(ncchSlot11);
    u32 shaWrite1 = p9ReadU32(shaSlot11_1);
    u32 shaWrite2 = p9ReadU32(shaSlot11_2);

    if((ncchWrite & 1) == 0 ||
       !p9IsReadFileShaStub(pos, size, process9MemAddr, shaWrite1) ||
       !p9IsReadFileShaStub(pos, size, process9MemAddr, shaWrite2))
        return false;

    u32 ncchWriteAddress = ncchWrite & ~1U;
    if(!p9RangeContains(process9MemAddr, size, ncchWriteAddress, sizeof(u32)) ||
       p9ReadU32(pos + ncchWriteAddress - process9MemAddr) != 0x0005B5F0)
        return false;

    u32 constructor = 0, init = 0, process = 0;
    u32 writeOffset = ncchWriteAddress - process9MemAddr;
    bool foundReturn = false;

    // The known Write method is short. Keep the scan bounded even if a future
    // Process9 happens to contain the entry signature but not the same routine.
    for(u32 offset = writeOffset; offset + 4 <= size && offset < writeOffset + 0x400; offset += 2)
    {
        u16 first = p9ReadU16(pos + offset);
        if((first & 0xFF00) == 0xBD00) // pop {..., pc}
        {
            foundReturn = true;
            break;
        }

        u16 second = p9ReadU16(pos + offset + 2);
        if((first & 0xF800) != 0xF000 || (second & 0xF800) != 0xF800)
            continue;

        s32 callOffset = ((first & 0x07FF) << 11) | (second & 0x07FF);
        callOffset = (callOffset & 0x1FFFFF) - (callOffset & 0x200000);
        u32 callAddress = process9MemAddr + offset;
        u32 target = callAddress + 4 + 2 * callOffset;
        if(!p9RangeContains(process9MemAddr, size, target, sizeof(u32)))
            return false;

        switch(p9ReadU32(pos + target - process9MemAddr))
        {
            case 0x60422201: constructor = target | 1; break;
            case 0x000DB538: init = target | 1; break;
            case 0x0006B5F0: process = target | 1; break;
        }
    }

    if(!foundReturn || constructor == 0 || init == 0 || process == 0)
        return false;

    readFileSHA256Vtab11PatchCtorPtr = constructor;
    readFileSHA256Vtab11PatchInitPtr = init;
    readFileSHA256Vtab11PatchProcessPtr = process;

    u32 replacement = (u32)readFileSHA256Vtab11Patch;
    memcpy(shaSlot11_1, &replacement, sizeof(replacement));
    memcpy(shaSlot11_2, &replacement, sizeof(replacement));
    return true;
}

u32 patchUnitInfoValueSet(u8 *pos, u32 size)
{
    //Look for UNITINFO value being set during kernel sync
    static const u8 pattern[] = {0x01, 0x10, 0xA0, 0x13};

    u8 *off = memsearch(pos, pattern, size, sizeof(pattern));

    if(off == NULL) return 1;

    off[0] = ISDEVUNIT ? 0 : 1;
    off[3] = 0xE3;

    return 0;
}

u32 patchP9AMTicketWrapperZeroKeyIV(u8 *pos, u32 size, u32 firmVersion)
{
    static const u8 __rt_memclr_pattern[] = {0x00, 0x20, 0xA0, 0xE3, 0x04, 0x00, 0x51, 0xE3, 0x07, 0x00, 0x00, 0x3A};
    static const u8 pattern[] = {0x20, 0x21, 0xA6, 0xA8};

    u32 function = (u32)memsearch(pos, __rt_memclr_pattern, size, sizeof(__rt_memclr_pattern));
    u16 *off = (u16 *)memsearch(pos, pattern, size, sizeof(pattern));

    if(function == 0 || off == NULL) return firmVersion == 0xFFFFFFFF ? 0 : 1;

    //After the found code it's a BL call (at &off[2]), that will be replaced
    //From Thumb, op distance for setting in BLX can be got with,
    //(Destination_offset - blx_op_offset+2) / 2
    s32 opjumpdistance = (s32)(function - ((u32)&off[3])) / 2;

    //Beyond limit
    if(opjumpdistance < -0x1fffff || opjumpdistance > 0x1fffff) return 1;

    //r0 and r1 for old call are already correct for this one
    //BLX __rt_memclr
    u32 op = (0xE800F000U | (((u32)opjumpdistance & 0x7FF) << 16) | (((u32)opjumpdistance >> 11) & 0x3FF) | (((u32)opjumpdistance >> 21) & 0x400)) & ~(1<<16);

    off[2] = op;
    off[3] = op >> 16;

    return 0;
}

u32 patchLgySignatureChecks(u8 *pos, u32 size)
{
    static const u8 pattern[] = {0x47, 0xC1, 0x17, 0x49};

    u8 *temp = memsearch(pos, pattern, size, sizeof(pattern));

    if(temp == NULL) return 1;

    u16 *off = (u16 *)(temp + 1);
    off[0] = 0x2000;
    off[1] = 0xB04E;
    off[2] = 0xBD70;

    return 0;
}

u32 patchTwlInvalidSignatureChecks(u8 *pos, u32 size)
{
    static const u8 pattern[] = {0x20, 0xF6, 0xE7, 0x7F};

    u8 *temp = memsearch(pos, pattern, size, sizeof(pattern));

    if(temp == NULL) return 1;

    u16 *off = (u16 *)(temp - 1);
    *off = 0x2001; //mov r0, #1

    return 0;
}

u32 patchTwlNintendoLogoChecks(u8 *pos, u32 size)
{
    static const u8 pattern[] = {0xC0, 0x30, 0x06, 0xF0};

    u16 *off = (u16 *)memsearch(pos, pattern, size, sizeof(pattern));

    if(off == NULL) return 1;

    off[1] = 0x2000;
    off[2] = 0;

    return 0;
}

u32 patchTwlWhitelistChecks(u8 *pos, u32 size)
{
    static const u8 pattern[] = {0x22, 0x00, 0x20, 0x30};

    u16 *off = (u16 *)memsearch(pos, pattern, size, sizeof(pattern));

    if(off == NULL) return 1;

    off[2] = 0x2000;
    off[3] = 0;

    return 0;
}

u32 patchTwlFlashcartChecks(u8 *pos, u32 size, u32 firmVersion)
{
    static const u8 pattern[] = {0x25, 0x20, 0x00, 0x0E};

    u8 *temp = memsearch(pos, pattern, size, sizeof(pattern));

    if(temp == NULL)
    {
        if(firmVersion == 0xFFFFFFFF) return patchOldTwlFlashcartChecks(pos, size);

        return 1;
    }

    u16 *off = (u16 *)(temp + 3);
    off[0] = off[6] = off[0xC] = 0x2001; //mov r0, #1
    off[1] = off[7] = off[0xD] = 0; //nop

    return 0;
}

u32 patchOldTwlFlashcartChecks(u8 *pos, u32 size)
{
    static const u8 pattern[] = {0x06, 0xF0, 0xA0, 0xFD};

    u16 *off = (u16 *)memsearch(pos, pattern, size, sizeof(pattern));

    if(off == NULL) return 1;

    off[0] = off[6] = 0x2001; //mov r0, #1
    off[1] = off[7] = 0; //nop

    return 0;
}

u32 patchTwlShaHashChecks(u8 *pos, u32 size)
{
    static const u8 pattern[] = {0x10, 0xB5, 0x14, 0x22};

    u16 *off = (u16 *)memsearch(pos, pattern, size, sizeof(pattern));

    if(off == NULL) return 1;

    off[0] = 0x2001; //mov r0, #1
    off[1] = 0x4770;

    return 0;
}

u32 patchAgbBootSplash(u8 *pos, u32 size)
{
    static const u8 pattern[] = {0x00, 0x00, 0x01, 0xEF};

    u8 *off = memsearch(pos, pattern, size, sizeof(pattern));

    if(off == NULL) return 1;

    off[2] = 0x26;

    return 0;
}

void patchTwlBg(u8 *pos, u32 size)
{
    // You can use the following Python code to convert something like below
    // into twl_upscaling_filter.bin:
    // import struct; open("twl_upscaling_filter.bin", "wb+").write(struct.pack("<30H", [array contents]))
    static const u16 nintendoFilterTwl[] = {
        0x0000, 0x004E, 0x011D, 0x01E3, 0x01C1,
        0x0000, 0xFCA5, 0xF8D0, 0xF69D, 0xF873,
        0x0000, 0x0D47, 0x1E35, 0x2F08, 0x3B6F,
        0x4000, 0x3B6F, 0x2F08, 0x1E35, 0x0D47,
        0x0000, 0xF873, 0xF69D, 0xF8D0, 0xFCA5,
        0x0000, 0x01C1, 0x01E3, 0x011D, 0x004E,
    };

    // "error" func doesn't seem to work here
    if (CONFIG(ENABLEDSIEXTFILTER))
    {
        u16 filter[5*6] = { 0 };
        u32 rd = fileRead(filter, "twl_upscaling_filter.bin", sizeof(filter));
        if (rd == sizeof(filter))
        {
            // else error("Failed to apply enable_dsi_external_filter:\n\ntwl_upscaling_filter.bin is missing or invalid.");
            u8 *off = memsearch(pos, nintendoFilterTwl, size, sizeof(nintendoFilterTwl));
            if (off != NULL)
                memcpy(off, filter, sizeof(filter));
            // else error("Failed to apply enable_dsi_external_filter.");
        }
    }
}

u32 patchLgyK11(u8 *section1, u32 section1Size, u8 *section2, u32 section2Size)
{
    u32 *off;

    // Fix a bug where Legacy K11 maps user TLS with "user no access" permissions
    // Map it as RWX (just like the rest of other user-accessible pages) instead
    for (off = (u32 *)section1; (u8 *)off <= section1 + section1Size && *off != 0xE0100000; off++);

    if ((u8 *)off >= section1 + section1Size)
        return 1;

    ++off;

    *off &= ~0x231; // clear APX mask and XN
    *off |= 0x030; // re-set APX (to user/kernel RW)

    // Patch two pointer-to-bool to point to a non-zero byte, enabling user exception handling.
    // It is impossible to enable it by normal means, otherwise
    for (off = (u32 *)section2; (u8 *)off <= section2 + section2Size && *off != 0x100021F; off++);
    if ((u8 *)off >= section2 + section2Size)
        return 1;
    off[1] = 0xFFFF0F00;
    off[2] = 0xFFFF0F04;

    // Dispatch-to-user code checks for memory block type and permissions (etc.), but
    // LGY K11 doesn't do any memory management, so these checks will always fail.
    // Patch with b +0x38 to skip all those checks
    u16 *off2;
    for (off2 = (u16 *)section2; (u8 *)off2 <= section2 + section2Size && (off2[0] != 0xDB1F || off2[1] != 0x4915); off2++);
    if ((u8 *)off2 >= section2 + section2Size)
        return 1;
    *off2 = 0xE01A;

    // Patch kernelpanic to skip devunit check, so that it sets the LCD fill regs
    // which are useful to detect such panics
    u16 *off3;
    for (off3 = (u16 *)section1; (u8 *)off3 <= section1 + section1Size && (off3[0] != 0x481D || off3[1] != 0xB570); off3++);
    if ((u8 *)off3 >= section1 + section1Size)
        return 1;
    off3[2] = 0x2001; // movs r0, #1

    // Patch kernel to avoid allocating the two "configuration memory" pages, freeing
    // 0x2000 bytes of kernel "heap" (which is 0xD000 AXIWRAM bytes on LGY K11 instead
    // of the entire FCRAM on NFIRM). This is indeed a bug because if prevents two of the
    // 12 KThread objects from being created
    u16 *off4;
    for (off4 = (u16 *)section1; (u8 *)off4 <= section1 + section1Size && (off4[0] != 0xB570 || off4[1] != 0x2200); off4++);
    if ((u8 *)off4 >= section1 + section1Size)
        return 1;
    *off4 = 0x4770; // bx lr

    return 0;
}

u32 patchProtoNandSignatureCheck(u8 *pos, u32 size) {
    if (firmProtoVersion == 243) {
        static const u8 pattern[] = {0x08, 0x31, 0x9F, 0xE5};

        // Signature check function returns 0 if failed and 1 if succeeded.
        // Proc9 breaks if the returned value is 0, change it to break if
        // the returned value is 2 (never).
        u8 *off = memsearch(pos, pattern, size, sizeof(pattern));
        if (!off)
            return 1;

        off[0x20] = 2;
    }

    else if (firmProtoVersion == 238 || firmProtoVersion == 236) { // SDK 0.10.0 (early 0.10.0) and SDK 0.10.2
        // Same patch as for v243 ported to the different ncsd_read() function
        static const u8 pattern[] = {
            0x00, 0x11, 0x9f, 0xe5,
            0x00, 0x51, 0x9f, 0xe5,
        };

        u8 *off = memsearch(pos, pattern, size, sizeof(pattern));
        if (!off)
            return 1;

        off[0x20] = 2;
    }
    
    else if (firmProtoVersion == 1200) { // SDK 0.12
        // Same patch as for v238 and v243 ported to the different ncsd_read() function
        static const u8 pattern[] = {
            0x4C, 0x10, 0x9F, 0xE5,
            0x4C, 0x50, 0x9F, 0xE5,
        };
    
        u8 *off = memsearch(pos, pattern, size, sizeof(pattern));
        if (!off)
            return 1;
    
        off[0x20] = 2;
                    
        static const u8 pattern_sigcheck[] = {
            0x33, 0x10, 0xa0, 0xe3, // mov r1, #0x33
        };
        u32* off2 = (u32*)memsearch(pos, pattern_sigcheck, size, sizeof(pattern_sigcheck));
        if (!off2) return 1;
        for (; off2 < (u32*)&pos[size] && off2[0] != 0xD8E003FF; off2++) {}
        if (off2 >= (u32*)&pos[size]) return 1;
        off2[0] = 0; // patch failing result to success.

    }

    else return 1;

    return 0;
}

static u32 patchSingleInstruction(u8 *pos, u32 size, void *pattern, u32 patternSize, s32 offset, u32 newInsn, u8 **out_pos) {
    u32 *off = (u32 *)memsearch(pos, pattern, size, patternSize);
    if (!off) return 1;
    *out_pos = (u8 *)off;
    off += offset;
    *off = newInsn;
    return 0;
}

u32 patchProtoUnitinfo1200(u8 *pos, u32 size, u8 *arm9Section, u32 arm9SectionSize) {
    u8 *tmp_pos = NULL;
    u8 pattern0[] = { 0x64, 0x10, 0x9F, 0xE5,   /* LDR R1, #0x10010000 */
                      0x10, 0x30, 0xD1, 0xE5 }; /* LDRB R3, [R1, #0x10] */
    if (patchSingleInstruction(pos, size, pattern0, sizeof(pattern0), +1, 0xE3A03001, &tmp_pos)) /* mov r3, #1 */
        return 1;
    
    u8 pattern1[] = { 0x10, 0x00, 0x9F, 0xE5,   /* LDR R0, #0x10010000 */
                      0x10, 0x00, 0xD0, 0xE5 }; /* LRDB R0, [R0, #0x10] */
    if (patchSingleInstruction(pos, size, pattern1, sizeof(pattern1), +1, 0xE3A00001, &tmp_pos)) /* mov r0, #1 */
        return 1;
    tmp_pos += 8;
    /* there are two of these */
    if (patchSingleInstruction(tmp_pos, size, pattern1, sizeof(pattern1), +1, 0xE3A00001, &tmp_pos)) /* mov r0, #1 */
        return 1;
    
    u8 pattern2[] = { 0xB8, 0x00, 0x9F, 0xE5,   /* LDR R0, #0x10010000 */
                      0x10, 0x00, 0xD0, 0xE5 }; /* LDRB R0, [R0, #0x10] */
    if (patchSingleInstruction(pos, size, pattern2, sizeof(pattern2), +1, 0xE3A00001, &tmp_pos)) /* mov r0, #1 */
        return 1;
    
    u8 pattern3[] = { 0x03, 0x50, 0x04, 0xE2,   /* AND R5, R4, #3 */
                      0x10, 0x10, 0xD0, 0xE5 }; /* LDRB R1, [R0, #0x10] */
    if (patchSingleInstruction(pos, size, pattern3, sizeof(pattern3), +1, 0xE3A01001, &tmp_pos)) /* mov r1, #1 */
        return 1;
    
    u8 pattern4[] = { 0x97, 0x00, 0x00, 0x1A,   /* BNE #0x8050D8C */
                      0x10, 0x00, 0xD0, 0xE5 }; /* LDRB R0, [R0, #0x10] */
    if (patchSingleInstruction(pos, size, pattern4, sizeof(pattern4), +1, 0xE3A00001, &tmp_pos)) /* mov r0, #1 */
        return 1;
    
    u8 pattern5[] = { 0x20, 0x01, 0x9F, 0x15,   /* LDRNE R0, #0x10010000 */
                      0x10, 0x00, 0xD0, 0x15 }; /* LDRBNE R0, [R0, #0x10] */
    if (patchSingleInstruction(pos, size, pattern5, sizeof(pattern5), +1, 0xE3A00001, &tmp_pos)) /* mov r0, #1 */
        return 1;
    
    u8 pattern6[] = { 0x10, 0x40, 0x2D, 0xE9,   /* PUSH {R4, LR} */
                      0x10, 0x00, 0xD1, 0xE5 }; /* LDRB R0, [R1, #0x10] */
    if (patchSingleInstruction(pos, size, pattern6, sizeof(pattern6), +1, 0xE3A00001, &tmp_pos)) /* mov r0, #1 */
        return 1;
    
    u8 pattern7[] = { 0x24, 0xD0, 0x4D, 0xE2,   /* SUB SP, SP, #0x24 */
                      0x10, 0x00, 0xD0, 0xE5 }; /* LDRB R0, [R0, #0x10] */
    if (patchSingleInstruction(pos, size, pattern7, sizeof(pattern7), +1, 0xE3A00001, &tmp_pos)) /* mov r0, #1 */
        return 1;
    
    u8 pattern8[] = { 0x01, 0x00, 0x50, 0xE1,   /* CMP R0, R1 */
                      0xB8, 0xA4, 0xFF, 0x1B }; /* BLNE svcBreak */
    if (patchSingleInstruction(pos, size, pattern8, sizeof(pattern8), +1, 0xE320F000, &tmp_pos)) /* mov r0, #1 */
        return 1;
    
    /* k9 sync function, sends unitinfo to k11(?) */
    u8 syncpattern[] = {
        0x09, 0x00, 0x00, 0x1A, /* BNE 0x808E7A0 */
        0x10, 0x30, 0xDC, 0xE5, /* LDRB R3, [R12, #0x10] */
        0x01, 0x00, 0x53, 0xE3  /* CMP R3, #1 */
    };
                                        
    u8 *syncaddr = memsearch(arm9Section, syncpattern, arm9SectionSize, sizeof(syncpattern));
    if (!syncaddr) return 1;
    syncaddr += 4;
    *(u32 *)syncaddr = 0xE3A03001; /* MOV R3, #1 */
    
    return 0;
}
