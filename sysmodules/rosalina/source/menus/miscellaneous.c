/*
*   This file is part of Luma3DS
*   Copyright (C) 2016-2021 Aurora Wright, TuxSH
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

#include <3ds.h>
#include "menus/miscellaneous.h"
#include "luma_config.h"
#include "input_redirection.h"
#include "ntp.h"
#include "memory.h"
#include "draw.h"
#include "fmt.h"
#include "utils.h" // for makeArmBranch
#include "minisoc.h"
#include "ifile.h"
#include "pmdbgext.h"
#include "plugin.h"
#include "process_patches.h"
#include "pxi_trace_client.h"

typedef struct DspFirmSegmentHeader {
    u32 offset;
    u32 loadAddrHalfwords;
    u32 size;
    u8 _0x0C[3];
    u8 memType;
    u8 hash[0x20];
} DspFirmSegmentHeader;

typedef struct DspFirm {
    u8 signature[0x100];
    char magic[4];
    u32 totalSize; // no more than 0x10000
    u16 layoutBitfield;
    u8 _0x10A[3];
    u8 surroundSegmentMemType;
    u8 numSegments; // no more than 10
    u8 flags;
    u32 surroundSegmentLoadAddrHalfwords;
    u32 surroundSegmentSize;
    u8 _0x118[8];
    DspFirmSegmentHeader segmentHdrs[10];
    u8 data[];
} DspFirm;

Menu miscellaneousMenu = {
    "Miscellaneous options menu",
    {
        { "Switch the hb. title to the current app.", METHOD, .method = &MiscellaneousMenu_SwitchBoot3dsxTargetTitle },
        { "Change the menu combo", METHOD, .method = &MiscellaneousMenu_ChangeMenuCombo },
        { "Start InputRedirection", METHOD, .method = &MiscellaneousMenu_InputRedirection },
        { "Update time and date via NTP", METHOD, .method = &MiscellaneousMenu_UpdateTimeDateNtp },
        { "Nullify user time offset", METHOD, .method = &MiscellaneousMenu_NullifyUserTimeOffset },
        { "Dump DSP firmware", METHOD, .method = &MiscellaneousMenu_DumpDspFirm },
        { "Prepare donorless raw-image backend", METHOD, .method = &MiscellaneousMenu_ArmRawImageTest },
        { "Clear virtual-title AM trace", METHOD, .method = &MiscellaneousMenu_ClearPxiTrace },
        { "Dump virtual-title AM trace", METHOD, .method = &MiscellaneousMenu_DumpPxiTrace },
        {},
    }
};

Menu romLauncherMenu = {
    "ROM Launcher",
    {
        { "Select ROM variant", METHOD,
          .method = &MiscellaneousMenu_SelectRawVariant },
        {},
    }
};

int lastNtpTzOffset = 0;

static inline bool compareTids(u64 tidA, u64 tidB)
{
    // Just like p9 clears them, ignore platform/N3DS bits
    return ((tidA ^ tidB) & ~0xF0000000ull) == 0;
}

void MiscellaneousMenu_SwitchBoot3dsxTargetTitle(void)
{
    Result res;
    char failureReason[64];
    u64 currentTid = Luma_SharedConfig->selected_hbldr_3dsx_tid;
    u64 newTid = currentTid;

    FS_ProgramInfo progInfo;
    u32 pid;
    u32 launchFlags;
    res = PMDBG_GetCurrentAppInfo(&progInfo, &pid, &launchFlags);
    bool appRunning = R_SUCCEEDED(res);

    if(compareTids(currentTid, HBLDR_DEFAULT_3DSX_TID))
    {
        if(appRunning)
            newTid = progInfo.programId;
        else
        {
            res = -1;
            strcpy(failureReason, "no suitable process found");
        }
    }
    else
    {
        res = 0;
        newTid = HBLDR_DEFAULT_3DSX_TID;
    }

    Luma_SharedConfig->selected_hbldr_3dsx_tid = newTid;

    // Move "selected" field to "current" if no app is currently running.
    // Otherwise, PM will do it on app exit.
    // There's a small possibility of race condition but it shouldn't matter
    // here.
    // We need to do that to ensure that the ExHeader at init matches the ExHeader
    // at termination at all times, otherwise the process refcounts of sysmodules
    // get all messed up.
    if (!appRunning)
        Luma_SharedConfig->hbldr_3dsx_tid = newTid;

    if (compareTids(newTid, HBLDR_DEFAULT_3DSX_TID))
        miscellaneousMenu.items[0].title = "Switch the hb. title to the current app.";
    else
        miscellaneousMenu.items[0].title = "Switch the hb. title to " HBLDR_DEFAULT_3DSX_TITLE_NAME;

    Draw_Lock();
    Draw_ClearFramebuffer();
    Draw_FlushFramebuffer();
    Draw_Unlock();
    do
    {
        Draw_Lock();
        Draw_DrawString(10, 10, COLOR_TITLE, "Miscellaneous options menu");

        if(R_SUCCEEDED(res))
            Draw_DrawString(10, 30, COLOR_WHITE, "Operation succeeded.");
        else
            Draw_DrawFormattedString(10, 30, COLOR_WHITE, "Operation failed (%s).", failureReason);

        Draw_FlushFramebuffer();
        Draw_Unlock();
    }
    while(!(waitInput() & KEY_B) && !menuShouldExit);
}

void MiscellaneousMenu_ChangeMenuCombo(void)
{
    char comboStrOrig[128], comboStr[128];
    u32 posY;

    Draw_Lock();
    Draw_ClearFramebuffer();
    Draw_FlushFramebuffer();
    Draw_Unlock();

    LumaConfig_ConvertComboToString(comboStrOrig, menuCombo);

    Draw_Lock();
    Draw_DrawString(10, 10, COLOR_TITLE, "Miscellaneous options menu");

    posY = Draw_DrawFormattedString(10, 30, COLOR_WHITE, "The current menu combo is:  %s", comboStrOrig);
    posY = Draw_DrawString(10, posY + SPACING_Y, COLOR_WHITE, "Please enter the new combo:");

    menuCombo = waitCombo();
    LumaConfig_ConvertComboToString(comboStr, menuCombo);

    do
    {
        Draw_Lock();
        Draw_DrawString(10, 10, COLOR_TITLE, "Miscellaneous options menu");

        posY = Draw_DrawFormattedString(10, 30, COLOR_WHITE, "The current menu combo is:  %s", comboStrOrig);
        posY = Draw_DrawFormattedString(10, posY + SPACING_Y, COLOR_WHITE, "Please enter the new combo: %s", comboStr) + SPACING_Y;

        posY = Draw_DrawString(10, posY + SPACING_Y, COLOR_WHITE, "Successfully changed the menu combo.");

        Draw_FlushFramebuffer();
        Draw_Unlock();
    }
    while(!(waitInput() & KEY_B) && !menuShouldExit);
}

void MiscellaneousMenu_InputRedirection(void)
{
    bool done = false;

    Result res;
    char buf[65];
    bool wasEnabled = inputRedirectionEnabled;
    bool cantStart = false;

    if(wasEnabled)
    {
        res = InputRedirection_Disable(5 * 1000 * 1000 * 1000LL);
        if(res != 0)
            sprintf(buf, "Failed to stop InputRedirection (0x%08lx).", (u32)res);
        else
            miscellaneousMenu.items[2].title = "Start InputRedirection";
    }
    else
    {
        s64     dummyInfo;
        bool    isN3DS = svcGetSystemInfo(&dummyInfo, 0x10001, 0) == 0;
        bool    isSocURegistered;

        res = srvIsServiceRegistered(&isSocURegistered, "soc:U");
        cantStart = R_FAILED(res) || !isSocURegistered;

        if(!cantStart && isN3DS)
        {
            bool    isIrRstRegistered;

            res = srvIsServiceRegistered(&isIrRstRegistered, "ir:rst");
            cantStart = R_FAILED(res) || !isIrRstRegistered;
        }
    }

    Draw_Lock();
    Draw_ClearFramebuffer();
    Draw_FlushFramebuffer();
    Draw_Unlock();

    do
    {
        Draw_Lock();
        Draw_DrawString(10, 10, COLOR_TITLE, "Miscellaneous options menu");

        if(!wasEnabled && cantStart)
            Draw_DrawString(10, 30, COLOR_WHITE, "Can't start the input redirection before the system\nhas finished loading.");
        else if(!wasEnabled)
        {
            Draw_DrawString(10, 30, COLOR_WHITE, "Starting InputRedirection...");
            if(!done)
            {
                res = InputRedirection_DoOrUndoPatches();
                if(R_SUCCEEDED(res))
                {
                    res = svcCreateEvent(&inputRedirectionThreadStartedEvent, RESET_STICKY);
                    if(R_SUCCEEDED(res))
                    {
                        inputRedirectionCreateThread();
                        res = svcWaitSynchronization(inputRedirectionThreadStartedEvent, 10 * 1000 * 1000 * 1000LL);
                        if(res == 0)
                            res = (Result)inputRedirectionStartResult;

                        if(res != 0)
                        {
                            svcCloseHandle(inputRedirectionThreadStartedEvent);
                            InputRedirection_DoOrUndoPatches();
                            inputRedirectionEnabled = false;
                        }
                        inputRedirectionStartResult = 0;
                    }
                }

                if(res != 0)
                    sprintf(buf, "Starting InputRedirection... failed (0x%08lx).", (u32)res);
                else
                    miscellaneousMenu.items[2].title = "Stop InputRedirection";

                done = true;
            }

            if(res == 0)
                Draw_DrawString(10, 30, COLOR_WHITE, "Starting InputRedirection... OK.");
            else
                Draw_DrawString(10, 30, COLOR_WHITE, buf);
        }
        else
        {
            if(res == 0)
            {
                u32 posY = 30;
                posY = Draw_DrawString(10, posY, COLOR_WHITE, "InputRedirection stopped successfully.\n\n");
                if (isN3DS)
                {
                    posY = Draw_DrawString(
                        10,
                        posY,
                        COLOR_WHITE,
                        "This might cause a key press to be repeated in\n"
                        "HOME Menu for no reason.\n\n"
                        "Just pressing ZL/ZR on the console is enough to fix\nthis.\n"
                    );
                }
            }
            else
                Draw_DrawString(10, 30, COLOR_WHITE, buf);
        }

        Draw_FlushFramebuffer();
        Draw_Unlock();
    }
    while(!(waitInput() & KEY_B) && !menuShouldExit);
}

void MiscellaneousMenu_UpdateTimeDateNtp(void)
{
    u32 posY;
    u32 input = 0;

    Result res;
    bool cantStart = false;

    bool isSocURegistered;

    u64 msSince1900, samplingTick;

    res = srvIsServiceRegistered(&isSocURegistered, "soc:U");
    cantStart = R_FAILED(res) || !isSocURegistered;

    int dt = 12*60 + lastNtpTzOffset;
    int utcOffset = dt / 60;
    int utcOffsetMinute = dt%60;
    int absOffset;

    Draw_Lock();
    Draw_ClearFramebuffer();
    Draw_FlushFramebuffer();
    Draw_Unlock();

    do
    {
        Draw_Lock();
        Draw_DrawString(10, 10, COLOR_TITLE, "Miscellaneous options menu");

        absOffset = utcOffset - 12;
        absOffset = absOffset < 0 ? -absOffset : absOffset;
        posY = Draw_DrawFormattedString(10, 30, COLOR_WHITE, "Current UTC offset:  %c%02d%02d", utcOffset < 12 ? '-' : '+', absOffset, utcOffsetMinute);
        posY = Draw_DrawFormattedString(10, posY + SPACING_Y, COLOR_WHITE, "Use DPAD Left/Right to change hour offset.\nUse DPAD Up/Down to change minute offset.\nPress A when done.") + SPACING_Y;

        Draw_FlushFramebuffer();
        Draw_Unlock();

        input = waitInput();
        if(input & KEY_LEFT) utcOffset = (27 + utcOffset - 1) % 27; // ensure utcOffset >= 0
        if(input & KEY_RIGHT) utcOffset = (utcOffset + 1) % 27;
        if(input & KEY_UP) utcOffsetMinute = (utcOffsetMinute + 1) % 60;
        if(input & KEY_DOWN) utcOffsetMinute = (60 + utcOffsetMinute - 1) % 60;
    }
    while(!(input & (KEY_A | KEY_B)) && !menuShouldExit);

    if (input & KEY_B)
        return;

    utcOffset -= 12;
    lastNtpTzOffset = 60 * utcOffset + utcOffsetMinute;

    res = srvIsServiceRegistered(&isSocURegistered, "soc:U");
    cantStart = R_FAILED(res) || !isSocURegistered;
    res = 0;
    if(!cantStart)
    {
        res = ntpGetTimeStamp(&msSince1900, &samplingTick);
        if(R_SUCCEEDED(res))
        {
            msSince1900 += 1000 * (3600 * utcOffset + 60 * utcOffsetMinute);
            res = ntpSetTimeDate(msSince1900, samplingTick);
        }
    }

    do
    {
        Draw_Lock();
        Draw_DrawString(10, 10, COLOR_TITLE, "Miscellaneous options menu");

        absOffset = utcOffset;
        absOffset = absOffset < 0 ? -absOffset : absOffset;
        Draw_DrawFormattedString(10, 30, COLOR_WHITE, "Current UTC offset:  %c%02d", utcOffset < 0 ? '-' : '+', absOffset);
        if (cantStart)
            Draw_DrawFormattedString(10, posY + 2 * SPACING_Y, COLOR_WHITE, "Can't sync time/date before the system\nhas finished loading.") + SPACING_Y;
        else if (R_FAILED(res))
            Draw_DrawFormattedString(10, posY + 2 * SPACING_Y, COLOR_WHITE, "Operation failed (%08lx).", (u32)res) + SPACING_Y;
        else
            Draw_DrawFormattedString(10, posY + 2 * SPACING_Y, COLOR_WHITE, "Time/date updated successfully.") + SPACING_Y;

        Draw_FlushFramebuffer();
        Draw_Unlock();
    }
    while(!(waitInput() & KEY_B) && !menuShouldExit);
}

void MiscellaneousMenu_NullifyUserTimeOffset(void)
{
    Result res = ntpNullifyUserTimeOffset();

    Draw_Lock();
    Draw_ClearFramebuffer();
    Draw_FlushFramebuffer();
    Draw_Unlock();

    do
    {
        Draw_Lock();
        Draw_DrawString(10, 10, COLOR_TITLE, "Miscellaneous options menu");
        if(R_SUCCEEDED(res))
            Draw_DrawString(10, 30, COLOR_WHITE, "Operation succeeded.\n\nPlease reboot to finalize the changes.");
        else
            Draw_DrawFormattedString(10, 30, COLOR_WHITE, "Operation failed (0x%08lx).", res);
        Draw_FlushFramebuffer();
        Draw_Unlock();
    }
    while(!(waitInput() & KEY_B) && !menuShouldExit);
}

static Result MiscellaneousMenu_DumpDspFirmCallback(Handle procHandle, u32 textSz, u32 roSz, u32 rwSz)
{
    (void)procHandle;
    Result res = 0;

    // NOTE: we suppose .text, .rodata, .data+.bss are contiguous & in that order
    u32 rwStart = 0x00100000 + textSz + roSz;
    u32 rwEnd = rwStart + rwSz;

    // Locate the DSP firm (it's in .data, not .rodata, suprisingly)
    u32 magic;
    memcpy(&magic, "DSP1", 4);
    const u32 *off = (u32 *)rwStart;

    for (; off < (u32 *)rwEnd && *off != magic; off++);

    if (off >= (u32 *)rwEnd || off < (u32 *)(rwStart + 0x100))
        return -2;

    // Do some sanity checks
    const DspFirm *firm = (const DspFirm *)((u32)off - 0x100);
    if (firm->totalSize > 0x10000 || firm->numSegments > 10)
        return -3;
    if ((u32)firm + firm->totalSize >= rwEnd)
        return -3;

    // Dump to SD card (no point in dumping to CTRNAND as 3dsx stuff doesn't work there)
    IFile file;
    FS_Archive archive;

    // Create sdmc:/3ds directory if it doesn't exist yet
    res = FSUSER_OpenArchive(&archive, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""));
    if(R_SUCCEEDED(res))
    {
        res = FSUSER_CreateDirectory(archive, fsMakePath(PATH_ASCII, "/3ds"), 0);
        if((u32)res == 0xC82044BE) // directory already exists
            res = 0;
        FSUSER_CloseArchive(archive);
    }

    if (R_SUCCEEDED(res))
        res = IFile_Open(
            &file, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""),
            fsMakePath(PATH_ASCII, "/3ds/dspfirm.cdc"), FS_OPEN_CREATE | FS_OPEN_WRITE
        );

    u64 total;
    if(R_SUCCEEDED(res))
        res = IFile_Write(&file, &total, firm, firm->totalSize, 0);
    if(R_SUCCEEDED(res))
        res = IFile_SetSize(&file, firm->totalSize); // truncate accordingly

    IFile_Close(&file);

    return res;
}
void MiscellaneousMenu_DumpDspFirm(void)
{
    Result res = OperateOnProcessByName("menu", MiscellaneousMenu_DumpDspFirmCallback);

    Draw_Lock();
    Draw_ClearFramebuffer();
    Draw_FlushFramebuffer();
    Draw_Unlock();

    do
    {
        Draw_Lock();
        Draw_DrawString(10, 10, COLOR_TITLE, "Miscellaneous options menu");
        if(R_SUCCEEDED(res))
            Draw_DrawString(10, 30, COLOR_WHITE, "DSP firm. successfully written to /3ds/dspfirm.cdc\non the SD card.");
        else
            Draw_DrawFormattedString(
                10, 30, COLOR_WHITE,
                "Operation failed (0x%08lx).\n\nMake sure that HOME Menu is running and that your\nSD card is inserted.",
                res
            );
        Draw_FlushFramebuffer();
        Draw_Unlock();
    }
    while(!(waitInput() & KEY_B) && !menuShouldExit);
}

static PxiTraceRecord pxiTraceRecords[PXI_TRACE_RECORD_CAPACITY];
#define RAWIMG_FILE_POOL_CAPACITY RAW_PROGRAM_MAX_ENTRIES
#define RAWIMG_VARIANT_POOL_CAPACITY 96
#define RAWIMG_DIRECTORY_BATCH 8
static IFile rawImgHeldFiles[RAWIMG_FILE_POOL_CAPACITY] = {0};
static u32 rawImgHeldCount;
static bool rawImgUsingLazySources;
static u32 rawImgAutoPrepareStage;
static u32 rawImgAutoPrepareIndex;
static u32 rawImgAutoPrepareCaptured;
static Result rawImgAutoPrepareResult;
static u32 rawImgAutoPrepareSnapshot[RAWIMG_DIAGNOSTIC_WORDS];

static const char *MiscellaneousMenu_GetRawImageAutoPrepareStageName(u32 stage)
{
    static const char *const names[] = {
        "not-run", "detect-image", "initial-status", "already-held",
        "reset", "arm-capture", "open-sd-file", "verify-capture",
        "configure-offset", "ready", "prepare-save-directory",
        "initialize-title-database"
    };
    return stage < sizeof(names) / sizeof(names[0]) ? names[stage] : "unknown";
}

static void MiscellaneousMenu_RecordRawImageAutoPrepare(u32 stage, u32 index,
                                                         Result result,
                                                         const u32 *snapshot)
{
    rawImgAutoPrepareStage = stage;
    rawImgAutoPrepareIndex = index;
    rawImgAutoPrepareResult = result;
    if(snapshot != NULL)
        memcpy(rawImgAutoPrepareSnapshot, snapshot,
               sizeof(rawImgAutoPrepareSnapshot));
}

static Result MiscellaneousMenu_WritePxiTraceLine(IFile *file, const char *line, u32 length)
{
    u64 written = 0;
    Result res = IFile_Write(file, &written, line, length, 0);
    if(R_SUCCEEDED(res) && written != length)
        return (Result)-1;
    return res;
}

static Result MiscellaneousMenu_CreateDirectoryIfNeeded(FS_Archive archive, const char *path)
{
    Result res = FSUSER_CreateDirectory(archive, fsMakePath(PATH_ASCII, path), 0);
    return (u32)res == 0xC82044BE ? 0 : res;
}

#define RAWIMG_ROM_DIRECTORY      "/games"
#define RAWIMG_SAVE_DIRECTORY     "/luma/saves"
#define RAWIMG_SAVE_ACTIVE_PATH   RAWIMG_SAVE_DIRECTORY "/.active"
#define RAWIMG_CONFIG_DIRECTORY   "/luma/config"
#define RAWIMG_CONFIG_PATH        RAWIMG_CONFIG_DIRECTORY "/romlauncher.cfg"
#define RAWIMG_DATABASE_LOG_PATH  "/luma/logs/romlauncher-db-init.log"
#define RAWIMG_VARIANT_LOG_PATH   "/luma/logs/romlauncher-variant.log"
#define RAWIMG_MENU_TEST_TAG      0x49574152U /* "RAWI" */
#define RAWIMG_APPLICATION_TID_HIGH 0x00040000U
#define RAWIMG_CIA_MAIN_CONTENT_INDEX 0U
#define RAWIMG_SD_DATABASE_UNAVAILABLE 0xC8A0802BU

#define RAWIMG_SELECTION_DEFAULT       1U
#define RAWIMG_SELECTION_CONFIGURED    2U
#define RAWIMG_SELECTION_STALE_CONFIG  3U

typedef struct
{
    char path[256];
    u64 fileSize;
    u64 ncchOffset;
    u64 ncchSize;
    u32 titleIdLow;
    u32 titleIdHigh;
    u32 partitionIndex;
    u32 sourceKind;
    u32 titleVersion;
    u32 contentDiscriminator;
    u8 ncchFlags;
    u64 romId;
    u32 variantCount;
    u32 selectionReason;
} RawImageMenuInfo;

typedef struct
{
    u32 titleIdLow;
    u32 titleIdHigh;
    u64 romId;
} RawImageSelection;

static RawImageMenuInfo rawImgHeldInfo[RAWIMG_FILE_POOL_CAPACITY];
static RawImageMenuInfo rawImgDetectedInfo[RAWIMG_FILE_POOL_CAPACITY];
static RawImageMenuInfo rawImgVariantInfo[RAWIMG_VARIANT_POOL_CAPACITY];
static FS_DirectoryEntry rawImgDirectoryEntries[RAWIMG_DIRECTORY_BATCH];
/*
 * The Rosalina startup thread has a 4 KiB stack.  Keep the complete raw-image
 * scan scratch space in .bss: the nested scanner/CIA parser used to place more
 * than one stack page of arrays in initSystem(), so even an empty or missing
 * /games directory could fault on the next function prologue.
 *
 * Startup preparation and the Rosalina menu use this workspace serially.
 */
static RawImageSelection rawImgSelectionScratch[RAWIMG_VARIANT_POOL_CAPACITY];
static IFile rawImgPendingFiles[RAWIMG_FILE_POOL_CAPACITY];
static RawImageMenuInfo rawImgCandidateInfo;
static char rawImgScanFileName[240];
static char rawImgScanPath[256];
static u8 rawImgFileHeader[0x200];
static u8 rawImgCiaTmdHeader[0xA0];
static u8 rawImgCiaSignatureBytes[4];
static u8 rawImgCiaContentRecord[0x30];
static u8 rawImgCiaNcchHeader[0x200];
static bool rawImgSawUnsupportedCiaEncryption;
static bool rawImgSawNonApplicationCia;
static bool rawImgSawCiaWithoutExecutableMain;
static bool rawImgVariantScanTruncated;
static u32 rawImgVariantCount;
static char rawImgConfigBuffer[4096];
static char rawImgDatabaseLogBuffer[512];

typedef enum
{
    RAWIMG_DATABASE_READY = 0,
    RAWIMG_DATABASE_CREATED = 1,          // created and already reported usable
    RAWIMG_DATABASE_CREATED_PENDING = 2,  // created, usable only after reboot
    RAWIMG_DATABASE_USE_COMPATIBILITY = 3,
} RawImageDatabaseState;

// Written right before the automatic first-boot reboot.  If the database
// still needs creating on the next boot, do not reboot again.
#define RAWIMG_DATABASE_REBOOT_MARKER RAWIMG_CONFIG_DIRECTORY "/.dbinit-reboot"
// 0 disables the boot-time SD query hold (rollback switch).
#define RAWIMG_HOME_QUERY_HOLD_MS 10000U

static Result MiscellaneousMenu_QueryRawTitleDatabase(Handle amHandle,
                                                       bool *available)
{
    *available = false;
    u32 *cmdbuf = getThreadCommandBuffer();
    cmdbuf[0] = IPC_MakeHeader(0x19, 1, 0); // QueryAvailableTitleDatabase
    cmdbuf[1] = MEDIATYPE_SD;

    Result res = svcSendSyncRequest(amHandle);
    if(R_FAILED(res))
        return res;

    res = (Result)cmdbuf[1];
    if(R_SUCCEEDED(res))
        *available = cmdbuf[2] != 0;
    return res;
}

static Result MiscellaneousMenu_InitializeRawTitleDatabase(Handle amHandle)
{
    u32 *cmdbuf = getThreadCommandBuffer();
    cmdbuf[0] = IPC_MakeHeader(0x18, 2, 0); // InitializeTitleDatabase
    cmdbuf[1] = MEDIATYPE_SD;
    cmdbuf[2] = 0; // normal system initialization mode

    Result res = svcSendSyncRequest(amHandle);
    return R_FAILED(res) ? res : (Result)cmdbuf[1];
}

static void MiscellaneousMenu_WriteRawTitleDatabaseLog(
    const char *serviceName, Result serviceResult, Result queryResult,
    bool queryAvailable, Result initializeResult, Result verifyResult,
    bool verifyAvailable, RawImageDatabaseState state)
{
    FS_Archive archive = 0;
    Result res = FSUSER_OpenArchive(&archive, ARCHIVE_SDMC,
                                    fsMakePath(PATH_EMPTY, ""));
    if(R_SUCCEEDED(res))
        res = MiscellaneousMenu_CreateDirectoryIfNeeded(archive, "/luma");
    if(R_SUCCEEDED(res))
        res = MiscellaneousMenu_CreateDirectoryIfNeeded(archive, "/luma/logs");
    if(archive != 0)
        FSUSER_CloseArchive(archive);
    if(R_FAILED(res))
        return;

    const char *decision = state == RAWIMG_DATABASE_READY ? "ready" :
                           state == RAWIMG_DATABASE_CREATED ? "created" :
                           state == RAWIMG_DATABASE_CREATED_PENDING ?
                           "created-pending" : "compatibility-fallback";
    int length = sprintf(
        rawImgDatabaseLogBuffer,
        "ROM Launcher SD title database initialization\n"
        "service=%s service_result=%08lx query_result=%08lx query_available=%u\n"
        "initialize_result=%08lx verify_result=%08lx verify_available=%u decision=%s\n",
        serviceName, (u32)serviceResult, (u32)queryResult,
        queryAvailable ? 1 : 0, (u32)initializeResult, (u32)verifyResult,
        verifyAvailable ? 1 : 0, decision
    );

    IFile file = {0};
    res = IFile_Open(
        &file, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""),
        fsMakePath(PATH_ASCII, RAWIMG_DATABASE_LOG_PATH),
        FS_OPEN_CREATE | FS_OPEN_WRITE
    );
    if(R_SUCCEEDED(res))
    {
        u64 written = 0;
        res = IFile_Write(&file, &written, rawImgDatabaseLogBuffer,
                          (u32)length, FS_WRITE_FLUSH);
        if(R_SUCCEEDED(res) && written == (u64)length)
            IFile_SetSize(&file, (u64)length);
        IFile_Close(&file);
    }
}

static RawImageDatabaseState MiscellaneousMenu_EnsureRawTitleDatabase(void)
{
    Handle amHandle = 0;
    Result serviceResult = (Result)-1;
    Result queryResult = (Result)-1;
    Result initializeResult = (Result)-1;
    Result verifyResult = (Result)-1;
    bool queryAvailable = false;
    bool verifyAvailable = false;
    const char *serviceName = "none";

    // AM starts in parallel with Rosalina.  Retry briefly so a fresh boot does
    // not fall back merely because the service has not registered yet.
    srvSetBlockingPolicy(true);
    for(u32 attempt = 0; attempt < 100 && R_FAILED(serviceResult); attempt++)
    {
        serviceResult = srvGetServiceHandle(&amHandle, "am:sys");
        if(R_SUCCEEDED(serviceResult))
        {
            serviceName = "am:sys";
            break;
        }

        serviceResult = srvGetServiceHandle(&amHandle, "am:u");
        if(R_SUCCEEDED(serviceResult))
        {
            serviceName = "am:u";
            break;
        }
        svcSleepThread(10 * 1000 * 1000LL);
    }
    srvSetBlockingPolicy(false);

    RawImageDatabaseState state = RAWIMG_DATABASE_USE_COMPATIBILITY;
    if(R_SUCCEEDED(serviceResult))
    {
        queryResult = MiscellaneousMenu_QueryRawTitleDatabase(
            amHandle, &queryAvailable
        );
        if(R_SUCCEEDED(queryResult) && queryAvailable)
            state = RAWIMG_DATABASE_READY;
        else if((R_SUCCEEDED(queryResult) && !queryAvailable) ||
                (u32)queryResult == RAWIMG_SD_DATABASE_UNAVAILABLE)
        {
            initializeResult =
                MiscellaneousMenu_InitializeRawTitleDatabase(amHandle);
            verifyResult = MiscellaneousMenu_QueryRawTitleDatabase(
                amHandle, &verifyAvailable
            );
            if(R_SUCCEEDED(verifyResult) && verifyAvailable)
                state = RAWIMG_DATABASE_CREATED;
            else if(R_SUCCEEDED(initializeResult))
                state = RAWIMG_DATABASE_CREATED_PENDING;
        }
        svcCloseHandle(amHandle);
    }

    MiscellaneousMenu_WriteRawTitleDatabaseLog(
        serviceName, serviceResult, queryResult, queryAvailable,
        initializeResult, verifyResult, verifyAvailable, state
    );
    return state;
}

static bool MiscellaneousMenu_RawSdFileExists(const char *path)
{
    IFile file = {0};
    if(R_FAILED(IFile_Open(&file, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""),
                           fsMakePath(PATH_ASCII, path), FS_OPEN_READ)))
        return false;
    IFile_Close(&file);
    return true;
}

static void MiscellaneousMenu_DeleteRawSdFile(const char *path)
{
    FS_Archive archive = 0;
    if(R_SUCCEEDED(FSUSER_OpenArchive(&archive, ARCHIVE_SDMC,
                                      fsMakePath(PATH_EMPTY, ""))))
    {
        FSUSER_DeleteFile(archive, fsMakePath(PATH_ASCII, path));
        FSUSER_CloseArchive(archive);
    }
}

static bool MiscellaneousMenu_CreateRawSdFile(const char *directory,
                                              const char *path)
{
    FS_Archive archive = 0;
    Result res = FSUSER_OpenArchive(&archive, ARCHIVE_SDMC,
                                    fsMakePath(PATH_EMPTY, ""));
    if(R_SUCCEEDED(res))
        res = MiscellaneousMenu_CreateDirectoryIfNeeded(archive, "/luma");
    if(R_SUCCEEDED(res))
        res = MiscellaneousMenu_CreateDirectoryIfNeeded(archive, directory);
    if(archive != 0)
        FSUSER_CloseArchive(archive);

    IFile file = {0};
    if(R_SUCCEEDED(res))
        res = IFile_Open(&file, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""),
                         fsMakePath(PATH_ASCII, path),
                         FS_OPEN_CREATE | FS_OPEN_WRITE);
    if(R_SUCCEEDED(res))
        IFile_Close(&file);
    return R_SUCCEEDED(res);
}

static void MiscellaneousMenu_AppendRawTitleDatabaseLog(u32 length)
{
    IFile file = {0};
    u64 size = 0, written = 0;
    if(R_FAILED(IFile_Open(&file, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""),
                           fsMakePath(PATH_ASCII, RAWIMG_DATABASE_LOG_PATH),
                           FS_OPEN_CREATE | FS_OPEN_WRITE)))
        return;
    if(R_SUCCEEDED(IFile_GetSize(&file, &size)))
    {
        file.pos = size;
        IFile_Write(&file, &written, rawImgDatabaseLogBuffer, length,
                    FS_WRITE_FLUSH);
    }
    IFile_Close(&file);
}

static const char *MiscellaneousMenu_GetRawHoldOutcomeName(u32 outcome)
{
    switch(outcome)
    {
        case RAW_HOLD_NONE:               return "none";
        case RAW_HOLD_ACTIVE:             return "active";
        case RAW_HOLD_RELEASED_BY_COMMIT: return "released-by-commit";
        case RAW_HOLD_RELEASED:           return "released";
        case RAW_HOLD_TIMED_OUT:          return "timed-out";
        default:                          return "unknown";
    }
}

static void MiscellaneousMenu_LogRawPublicationLine(
    const char *outcome, Result holdResult, Result statusResult,
    const RawProgramStatus *status)
{
    const u32 ticksPerMs = SYSCLOCK_ARM11 / 1000;
    int length = sprintf(
        rawImgDatabaseLogBuffer,
        "publication=%s hold_result=%08lx status_result=%08lx "
        "hold_outcome=%s held_requests=%lu early_sd_title_queries=%lu "
        "first_early_command=%lx first_early_ms=%lu released_ms=%lu "
        "published_ms=%lu\n",
        outcome, (u32)holdResult, (u32)statusResult,
        MiscellaneousMenu_GetRawHoldOutcomeName(status->holdOutcome),
        status->heldRequests, status->earlySdTitleQueries,
        status->firstEarlyCommand,
        (u32)(status->firstEarlyTick / ticksPerMs),
        (u32)(status->holdReleaseTick / ticksPerMs),
        (u32)(svcGetSystemTick() / ticksPerMs)
    );
    MiscellaneousMenu_AppendRawTitleDatabaseLog((u32)length);
}

// Logs the publication/hold summary on every boot and triggers a one-shot
// fallback reboot only when a newly created database still raced HOME Menu.
static void MiscellaneousMenu_FinishRawPublication(RawImageDatabaseState state,
                                                   Result holdResult)
{
    RawProgramStatus status;
    Result statusResult = PxiTraceClient_GetRawProgramStatus(&status);
    bool isFresh = state == RAWIMG_DATABASE_CREATED ||
                   state == RAWIMG_DATABASE_CREATED_PENDING;
    bool homeMayBeStale = state == RAWIMG_DATABASE_CREATED_PENDING ||
                          R_FAILED(statusResult) || R_FAILED(holdResult) ||
                          status.earlySdTitleQueries != 0 ||
                          status.holdOutcome == RAW_HOLD_TIMED_OUT;
    bool rebootedBefore = isFresh &&
        MiscellaneousMenu_RawSdFileExists(RAWIMG_DATABASE_REBOOT_MARKER);

    const char *outcome = !isFresh ? "not-fresh" :
                          !homeMayBeStale ? "shown-this-boot" :
                          rebootedBefore ? "reboot-suppressed-after-previous-attempt" :
                          "automatic-reboot";
    MiscellaneousMenu_LogRawPublicationLine(outcome, holdResult,
                                            statusResult, &status);

    if(!isFresh || !homeMayBeStale || rebootedBefore ||
       !MiscellaneousMenu_CreateRawSdFile(RAWIMG_CONFIG_DIRECTORY,
                                          RAWIMG_DATABASE_REBOOT_MARKER))
        return;

    // NS is already serving HOME Menu at this point; use its ordinary reset
    // path (as Rosalina's Reboot entry does), not an immediate hardware reset
    // that could interrupt HOME's first-boot extdata creation.
    Result rebootResult = (Result)-1;
    for(u32 attempt = 0; attempt < 50 && R_FAILED(rebootResult); attempt++)
    {
        rebootResult = APT_HardwareResetAsync();
        if(R_FAILED(rebootResult))
            svcSleepThread(100 * 1000 * 1000LL);
    }
    if(R_FAILED(rebootResult))
    {
        int length = sprintf(rawImgDatabaseLogBuffer,
                             "automatic-reboot-failed result=%08lx\n",
                             (u32)rebootResult);
        MiscellaneousMenu_AppendRawTitleDatabaseLog((u32)length);
    }
}

static u32 MiscellaneousMenu_ReadLe32(const u8 *p)
{
    return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

static u64 MiscellaneousMenu_ReadLe64(const u8 *p)
{
    return (u64)MiscellaneousMenu_ReadLe32(p) |
           (u64)MiscellaneousMenu_ReadLe32(p + 4) << 32;
}

static u16 MiscellaneousMenu_ReadBe16(const u8 *p)
{
    return (u16)((u16)p[0] << 8 | p[1]);
}

static u32 MiscellaneousMenu_ReadBe32(const u8 *p)
{
    return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
}

static u64 MiscellaneousMenu_ReadBe64(const u8 *p)
{
    return (u64)MiscellaneousMenu_ReadBe32(p) << 32 |
           MiscellaneousMenu_ReadBe32(p + 4);
}

static bool MiscellaneousMenu_AlignCiaSection(u64 value, u64 *aligned)
{
    if(value > ~(u64)0 - 0x3F)
        return false;
    *aligned = (value + 0x3F) & ~(u64)0x3F;
    return true;
}

static u64 MiscellaneousMenu_RomIdHashByte(u64 hash, u8 value)
{
    return (hash ^ value) * 0x100000001B3ULL;
}

static u64 MiscellaneousMenu_RomIdHashU64(u64 hash, u64 value)
{
    for(u32 i = 0; i < 8; i++)
    {
        hash = MiscellaneousMenu_RomIdHashByte(hash, (u8)value);
        value >>= 8;
    }
    return hash;
}

static u64 MiscellaneousMenu_CalculateRomId(const RawImageMenuInfo *info)
{
    u64 hash = 0xCBF29CE484222325ULL;

    for(const char *p = info->path; *p != 0; p++)
    {
        u8 value = (u8)*p;
        if(value == '\\')
            value = '/';
        else if(value >= 'A' && value <= 'Z')
            value += 'a' - 'A';
        hash = MiscellaneousMenu_RomIdHashByte(hash, value);
    }
    hash = MiscellaneousMenu_RomIdHashByte(hash, 0);
    hash = MiscellaneousMenu_RomIdHashU64(hash, info->fileSize);
    hash = MiscellaneousMenu_RomIdHashU64(hash, info->ncchOffset);
    hash = MiscellaneousMenu_RomIdHashU64(hash, info->ncchSize);
    hash = MiscellaneousMenu_RomIdHashU64(hash,
        (u64)info->sourceKind << 32 | info->contentDiscriminator);
    hash = MiscellaneousMenu_RomIdHashU64(hash,
        (u64)info->titleVersion << 32 | info->ncchFlags);

    return hash != 0 ? hash : 1;
}

static bool MiscellaneousMenu_IsExecutableNcch(const u8 header[0x200])
{
    return memcmp(header + 0x100, "NCCH", 4) == 0 &&
           (header[0x18D] & 2) != 0 &&
           MiscellaneousMenu_ReadLe32(header + 0x180) != 0 &&
           MiscellaneousMenu_ReadLe32(header + 0x1A0) != 0 &&
           MiscellaneousMenu_ReadLe32(header + 0x1A4) != 0 &&
           (MiscellaneousMenu_ReadLe32(header + 0x118) != 0 ||
            MiscellaneousMenu_ReadLe32(header + 0x11C) != 0);
}

static bool MiscellaneousMenu_GetNcchSize(const u8 header[0x200], u64 availableSize,
                                          u64 *ncchSize)
{
    u32 mediaUnitShift = 9 + header[0x18E];
    u32 mediaUnits = MiscellaneousMenu_ReadLe32(header + 0x104);

    if(mediaUnitShift >= 63 || mediaUnits == 0)
        return false;

    *ncchSize = (u64)mediaUnits << mediaUnitShift;
    return *ncchSize >= 0x200 && *ncchSize <= availableSize;
}

static bool MiscellaneousMenu_ReadHeader(IFile *file, u64 offset, u8 header[0x200])
{
    u32 bytesRead = 0;
    return R_SUCCEEDED(FSFILE_Read(file->handle, &bytesRead, offset, header, 0x200)) &&
           bytesRead == 0x200;
}

static bool MiscellaneousMenu_ReadExact(IFile *file, u64 offset, void *buffer,
                                        u32 size)
{
    u32 bytesRead = 0;
    return R_SUCCEEDED(FSFILE_Read(file->handle, &bytesRead, offset, buffer, size)) &&
           bytesRead == size;
}

static u32 MiscellaneousMenu_GetTmdSignatureBlockSize(u32 signatureType)
{
    switch(signatureType)
    {
        case 0x00010000:
        case 0x00010003:
            return 0x240;
        case 0x00010001:
        case 0x00010004:
            return 0x140;
        case 0x00010002:
        case 0x00010005:
            return 0x80;
        default:
            return 0;
    }
}

static bool MiscellaneousMenu_CiaContentIsPresent(IFile *file, u32 headerSize,
                                                   u16 contentIndex)
{
    const u32 byteIndex = contentIndex >> 3;
    u8 present = 0;

    return byteIndex < headerSize - 0x20 &&
           MiscellaneousMenu_ReadExact(file, 0x20 + byteIndex, &present, 1) &&
           (present & (0x80 >> (contentIndex & 7))) != 0;
}

static bool MiscellaneousMenu_TryCia(IFile *file, const char *path, u64 fileSize,
                                     const u8 ciaHeader[0x200],
                                     RawImageMenuInfo *info)
{
    const u32 headerSize = MiscellaneousMenu_ReadLe32(ciaHeader);
    const u32 certificateSize = MiscellaneousMenu_ReadLe32(ciaHeader + 0x08);
    const u32 ticketSize = MiscellaneousMenu_ReadLe32(ciaHeader + 0x0C);
    const u32 tmdSize = MiscellaneousMenu_ReadLe32(ciaHeader + 0x10);
    const u64 contentSize = MiscellaneousMenu_ReadLe64(ciaHeader + 0x18);
    u64 certificateOffset, ticketOffset, tmdOffset, contentOffset, contentEnd;

    if(headerSize < 0x2020 || headerSize > fileSize || tmdSize < 0xA0 ||
       !MiscellaneousMenu_AlignCiaSection(headerSize, &certificateOffset) ||
       certificateSize > fileSize - certificateOffset ||
       !MiscellaneousMenu_AlignCiaSection(certificateOffset + certificateSize,
                                          &ticketOffset) ||
       ticketSize > fileSize - ticketOffset ||
       !MiscellaneousMenu_AlignCiaSection(ticketOffset + ticketSize, &tmdOffset) ||
       tmdSize > fileSize - tmdOffset ||
       !MiscellaneousMenu_AlignCiaSection(tmdOffset + tmdSize, &contentOffset) ||
       contentOffset > fileSize)
        return false;
    // Some CIA packers store a header content size larger than the contents
    // actually present.  The TMD records are authoritative, and every present
    // content is still bounded by the real file size below.
    contentEnd = contentOffset +
        (contentSize < fileSize - contentOffset ? contentSize :
                                                  fileSize - contentOffset);

    if(!MiscellaneousMenu_ReadExact(file, tmdOffset, rawImgCiaSignatureBytes,
                                     sizeof(rawImgCiaSignatureBytes)))
        return false;
    const u32 signatureBlockSize = MiscellaneousMenu_GetTmdSignatureBlockSize(
        MiscellaneousMenu_ReadBe32(rawImgCiaSignatureBytes)
    );
    const u64 tmdBodyOffset = tmdOffset + signatureBlockSize;
    if(signatureBlockSize == 0 || tmdBodyOffset < tmdOffset ||
       tmdBodyOffset + sizeof(rawImgCiaTmdHeader) > tmdOffset + tmdSize ||
       !MiscellaneousMenu_ReadExact(file, tmdBodyOffset, rawImgCiaTmdHeader,
                                     sizeof(rawImgCiaTmdHeader)))
        return false;

    const u32 titleIdHigh = MiscellaneousMenu_ReadBe32(rawImgCiaTmdHeader + 0x4C);
    const u32 titleIdLow = MiscellaneousMenu_ReadBe32(rawImgCiaTmdHeader + 0x50);
    const u32 titleVersion = MiscellaneousMenu_ReadBe16(rawImgCiaTmdHeader + 0x9C);
    const u32 contentCount = MiscellaneousMenu_ReadBe16(rawImgCiaTmdHeader + 0x9E);
    const u64 contentRecordsOffset = tmdBodyOffset + 0xC4 + 64 * 0x24;
    if((titleIdLow == 0 && titleIdHigh == 0) || contentCount == 0 ||
       contentCount > 64 || contentRecordsOffset < tmdBodyOffset ||
       contentRecordsOffset + (u64)contentCount * 0x30 > tmdOffset + tmdSize)
        return false;

    /*
     * Content index 0 is the CIA's main/boot content, but it is not by itself
     * proof of a launchable base game: patch titles also carry an executable
     * index-0 CXI, while DLC index 0 is a data archive.  Publish only normal
     * CTR application titles here.  Installed 0004000E updates stay in the
     * official title database and are composed with this raw base by PxiPM.
     */
    if(titleIdHigh != RAWIMG_APPLICATION_TID_HIGH)
    {
        rawImgSawNonApplicationCia = true;
        return false;
    }

    u64 nextContentOffset = contentOffset;
    bool found = false;
    for(u32 i = 0; i < contentCount; i++)
    {
        if(!MiscellaneousMenu_ReadExact(file, contentRecordsOffset + i * 0x30,
                                         rawImgCiaContentRecord,
                                         sizeof(rawImgCiaContentRecord)))
            return false;

        const u16 contentIndex = MiscellaneousMenu_ReadBe16(rawImgCiaContentRecord + 4);
        const u16 contentType = MiscellaneousMenu_ReadBe16(rawImgCiaContentRecord + 6);
        const u64 currentContentSize = MiscellaneousMenu_ReadBe64(rawImgCiaContentRecord + 8);
        if(!MiscellaneousMenu_CiaContentIsPresent(file, headerSize, contentIndex))
            continue;
        if(currentContentSize == 0 || nextContentOffset > contentEnd ||
           currentContentSize > contentEnd - nextContentOffset)
            return false;
        /*
         * Title-key CIA encryption is AES-CBC around the complete content and
         * is intentionally outside this direct NCCH-view backend.  Reject the
         * entire CIA when any included content requests that layer; do not
         * guess from plaintext-looking bytes or mix encrypted and direct data.
         */
        if((contentType & 1) != 0)
        {
            rawImgSawUnsupportedCiaEncryption = true;
            return false;
        }

        if(!found && contentIndex == RAWIMG_CIA_MAIN_CONTENT_INDEX &&
           currentContentSize >= sizeof(rawImgCiaNcchHeader) &&
           MiscellaneousMenu_ReadHeader(file, nextContentOffset,
                                        rawImgCiaNcchHeader) &&
           MiscellaneousMenu_IsExecutableNcch(rawImgCiaNcchHeader) &&
           MiscellaneousMenu_ReadLe32(rawImgCiaNcchHeader + 0x118) == titleIdLow &&
           MiscellaneousMenu_ReadLe32(rawImgCiaNcchHeader + 0x11C) == titleIdHigh)
        {
            u64 ncchSize = 0;
            if(!MiscellaneousMenu_GetNcchSize(rawImgCiaNcchHeader,
                                              currentContentSize,
                                              &ncchSize))
                return false;

            strncpy(info->path, path, sizeof(info->path) - 1);
            info->path[sizeof(info->path) - 1] = 0;
            info->fileSize = fileSize;
            info->ncchOffset = nextContentOffset;
            info->ncchSize = ncchSize;
            info->titleIdLow = titleIdLow;
            info->titleIdHigh = titleIdHigh;
            info->partitionIndex = 0;
            info->sourceKind = RAW_PROGRAM_SOURCE_CIA;
            info->titleVersion = titleVersion;
            info->contentDiscriminator = contentIndex;
            info->ncchFlags = rawImgCiaNcchHeader[0x18F];
            found = true;
        }

        nextContentOffset += currentContentSize;
    }
    if(!found)
        rawImgSawCiaWithoutExecutableMain = true;
    return found;
}

static u16 rawImgOpenPath[256];

// FS treats every PATH_ASCII byte as one character, so a UTF-8 name such as a
// Chinese ROM file name only resolves through PATH_UTF16.
static FS_Path MiscellaneousMenu_MakeRawImagePath(const char *path)
{
    ssize_t units = utf8_to_utf16(rawImgOpenPath, (const u8 *)path,
                                  sizeof(rawImgOpenPath) / sizeof(u16) - 1);
    rawImgOpenPath[units > 0 ? units : 0] = 0;
    return fsMakePath(PATH_UTF16, rawImgOpenPath);
}

static bool MiscellaneousMenu_TryRawImage(const char *path, RawImageMenuInfo *info)
{
    IFile file = {0};
    u64 fileSize = 0;
    bool found = false;

    Result res = IFile_Open(
        &file, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""),
        MiscellaneousMenu_MakeRawImagePath(path), FS_OPEN_READ
    );
    if(R_FAILED(res) || R_FAILED(IFile_GetSize(&file, &fileSize)) ||
       fileSize < sizeof(rawImgFileHeader) ||
       !MiscellaneousMenu_ReadHeader(&file, 0, rawImgFileHeader))
        goto cleanup;

    if(MiscellaneousMenu_IsExecutableNcch(rawImgFileHeader))
    {
        u64 ncchSize = 0;
        if(!MiscellaneousMenu_GetNcchSize(rawImgFileHeader, fileSize, &ncchSize))
            goto cleanup;

        strncpy(info->path, path, sizeof(info->path) - 1);
        info->path[sizeof(info->path) - 1] = 0;
        info->fileSize = fileSize;
        info->ncchOffset = 0;
        info->ncchSize = ncchSize;
        info->titleIdLow = MiscellaneousMenu_ReadLe32(rawImgFileHeader + 0x118);
        info->titleIdHigh = MiscellaneousMenu_ReadLe32(rawImgFileHeader + 0x11C);
        info->partitionIndex = 0;
        info->sourceKind = RAW_PROGRAM_SOURCE_CXI;
        info->titleVersion = 0;
        info->contentDiscriminator = 0;
        info->ncchFlags = rawImgFileHeader[0x18F];
        found = true;
        goto cleanup;
    }

    if(memcmp(rawImgFileHeader + 0x100, "NCSD", 4) != 0)
    {
        found = MiscellaneousMenu_TryCia(&file, path, fileSize,
                                         rawImgFileHeader, info);
        goto cleanup;
    }

    for(u32 partition = 0; partition < 8; partition++)
    {
        u32 offsetUnits = MiscellaneousMenu_ReadLe32(rawImgFileHeader + 0x120 + 8 * partition);
        u32 sizeUnits = MiscellaneousMenu_ReadLe32(rawImgFileHeader + 0x124 + 8 * partition);
        u64 ncchOffset = (u64)offsetUnits << 9;
        u64 partitionSize = (u64)sizeUnits << 9;

        if(offsetUnits == 0 || sizeUnits == 0 || ncchOffset > fileSize ||
           partitionSize > fileSize - ncchOffset ||
           !MiscellaneousMenu_ReadHeader(&file, ncchOffset, rawImgFileHeader) ||
           !MiscellaneousMenu_IsExecutableNcch(rawImgFileHeader))
            continue;

        u64 ncchSize = 0;
        if(!MiscellaneousMenu_GetNcchSize(rawImgFileHeader, partitionSize,
                                          &ncchSize))
            continue;

        strncpy(info->path, path, sizeof(info->path) - 1);
        info->path[sizeof(info->path) - 1] = 0;
        info->fileSize = fileSize;
        info->ncchOffset = ncchOffset;
        info->ncchSize = ncchSize;
        info->titleIdLow = MiscellaneousMenu_ReadLe32(rawImgFileHeader + 0x118);
        info->titleIdHigh = MiscellaneousMenu_ReadLe32(rawImgFileHeader + 0x11C);
        info->partitionIndex = partition;
        info->sourceKind = RAW_PROGRAM_SOURCE_NCSD;
        info->titleVersion = 0;
        info->contentDiscriminator = partition;
        info->ncchFlags = rawImgFileHeader[0x18F];
        found = true;
        break;
    }

cleanup:
    IFile_Close(&file);
    if(found)
        info->romId = MiscellaneousMenu_CalculateRomId(info);
    return found;
}

static u32 MiscellaneousMenu_Utf16Length(const u16 *text)
{
    u32 length = 0;
    while(text[length] != 0)
        length++;
    return length;
}

static bool MiscellaneousMenu_IsRawImageName(const u16 *name)
{
    u32 length = MiscellaneousMenu_Utf16Length(name);
    if(length < 5 || name[length - 4] != '.')
        return false;

    u16 a = name[length - 3] | 0x20;
    u16 b = name[length - 2] | 0x20;
    u16 c = name[length - 1] | 0x20;
    return (a == '3' && b == 'd' && c == 's') ||
           (a == 'c' && b == 'x' && c == 'i') ||
           (a == 'c' && b == 'i' && c == 'a');
}

// Fast directory-entry check so boot preparation can finish AM database work
// and arm the SD query hold before parsing headers of every ROM in /games.
// Deliberately does not create /games or open any file.
static bool MiscellaneousMenu_RawGamesDirectoryHasImages(void)
{
    FS_Archive archive = 0;
    Handle directory = 0;
    bool hasImages = false;
    u32 entriesRead = 0;

    if(R_FAILED(FSUSER_OpenArchive(&archive, ARCHIVE_SDMC,
                                   fsMakePath(PATH_EMPTY, ""))))
        return false;
    if(R_FAILED(FSUSER_OpenDirectory(&directory, archive,
                                     fsMakePath(PATH_ASCII,
                                                RAWIMG_ROM_DIRECTORY))))
        goto cleanup;

    while(!hasImages &&
          R_SUCCEEDED(FSDIR_Read(directory, &entriesRead,
                                 RAWIMG_DIRECTORY_BATCH,
                                 rawImgDirectoryEntries)) &&
          entriesRead != 0)
    {
        for(u32 i = 0; i < entriesRead; i++)
        {
            const FS_DirectoryEntry *entry = &rawImgDirectoryEntries[i];
            if((entry->attributes & 1) == 0 &&
               MiscellaneousMenu_IsRawImageName(entry->name))
            {
                hasImages = true;
                break;
            }
        }
    }

cleanup:
    if(directory != 0)
        FSDIR_Close(directory);
    if(archive != 0)
        FSUSER_CloseArchive(archive);
    return hasImages;
}

static const char *MiscellaneousMenu_GetRawSourceName(u32 sourceKind)
{
    switch(sourceKind)
    {
        case RAW_PROGRAM_SOURCE_NCSD: return "NCSD";
        case RAW_PROGRAM_SOURCE_CXI:  return "CXI";
        case RAW_PROGRAM_SOURCE_CIA:  return "CIA";
        default:                      return "unknown";
    }
}

static const char *MiscellaneousMenu_GetRawCryptoName(u8 ncchFlags)
{
    if((ncchFlags & 0x04) != 0)
        return "plain";
    if((ncchFlags & 0x01) != 0)
        return "fixed/0-key";
    return (ncchFlags & 0x20) != 0 ? "seed" : "standard";
}

static const char *MiscellaneousMenu_GetRawSelectionReasonName(u32 reason)
{
    switch(reason)
    {
        case RAWIMG_SELECTION_CONFIGURED:   return "configured";
        case RAWIMG_SELECTION_STALE_CONFIG: return "stale-config-path-fallback";
        case RAWIMG_SELECTION_DEFAULT:      return "path-default";
        default:                            return "not-selected";
    }
}

static char MiscellaneousMenu_FoldRawPathChar(char value)
{
    if(value == '\\')
        return '/';
    if(value >= 'A' && value <= 'Z')
        return value + ('a' - 'A');
    return value;
}

static int MiscellaneousMenu_CompareRawPaths(const char *left,
                                              const char *right)
{
    for(u32 i = 0;; i++)
    {
        char a = MiscellaneousMenu_FoldRawPathChar(left[i]);
        char b = MiscellaneousMenu_FoldRawPathChar(right[i]);
        if(a != b)
            return (u8)a < (u8)b ? -1 : 1;
        if(a == 0)
            break;
    }
    return strcmp(left, right);
}

static int MiscellaneousMenu_CompareRawImages(const RawImageMenuInfo *left,
                                               const RawImageMenuInfo *right)
{
    if(left->titleIdHigh != right->titleIdHigh)
        return left->titleIdHigh < right->titleIdHigh ? -1 : 1;
    if(left->titleIdLow != right->titleIdLow)
        return left->titleIdLow < right->titleIdLow ? -1 : 1;

    int pathOrder = MiscellaneousMenu_CompareRawPaths(left->path, right->path);
    if(pathOrder != 0)
        return pathOrder;
    if(left->fileSize != right->fileSize)
        return left->fileSize < right->fileSize ? -1 : 1;
    if(left->romId != right->romId)
        return left->romId < right->romId ? -1 : 1;
    return 0;
}

static void MiscellaneousMenu_SortRawImages(RawImageMenuInfo *infos, u32 count)
{
    for(u32 i = 1; i < count; i++)
    {
        RawImageMenuInfo value = infos[i];
        u32 position = i;
        while(position != 0 &&
              MiscellaneousMenu_CompareRawImages(&value,
                                                  &infos[position - 1]) < 0)
        {
            infos[position] = infos[position - 1];
            position--;
        }
        infos[position] = value;
    }
}

static s32 MiscellaneousMenu_RawHexValue(char value)
{
    if(value >= '0' && value <= '9') return value - '0';
    if(value >= 'a' && value <= 'f') return value - 'a' + 10;
    if(value >= 'A' && value <= 'F') return value - 'A' + 10;
    return -1;
}

static bool MiscellaneousMenu_ParseRawHex64(const char *text, u64 *value)
{
    u64 result = 0;
    for(u32 i = 0; i < 16; i++)
    {
        s32 digit = MiscellaneousMenu_RawHexValue(text[i]);
        if(digit < 0)
            return false;
        result = result << 4 | (u32)digit;
    }
    *value = result;
    return true;
}

static void MiscellaneousMenu_FormatRawHex64(char text[17], u64 value)
{
    static const char hexDigits[] = "0123456789ABCDEF";
    for(u32 i = 0; i < 16; i++)
        text[i] = hexDigits[(value >> (60 - 4 * i)) & 0xF];
    text[16] = 0;
}

static u32 MiscellaneousMenu_LoadRawSelections(RawImageSelection *selections,
                                               u32 capacity)
{
    IFile file = {0};
    u64 fileSize = 0;
    u32 count = 0;
    u32 bytesRead = 0;

    if(R_FAILED(IFile_Open(&file, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""),
                           fsMakePath(PATH_ASCII, RAWIMG_CONFIG_PATH),
                           FS_OPEN_READ)) ||
       R_FAILED(IFile_GetSize(&file, &fileSize)) ||
       fileSize >= sizeof(rawImgConfigBuffer) ||
       R_FAILED(FSFILE_Read(file.handle, &bytesRead, 0, rawImgConfigBuffer,
                            (u32)fileSize)) || bytesRead != fileSize)
        goto cleanup;
    rawImgConfigBuffer[fileSize] = 0;

    char *line = rawImgConfigBuffer;
    while(*line != 0)
    {
        char *next = line;
        while(*next != 0 && *next != '\r' && *next != '\n')
            next++;
        if(*next != 0)
        {
            *next++ = 0;
            while(*next == '\r' || *next == '\n')
                next++;
        }

        while(*line == ' ' || *line == '\t')
            line++;
        if(strlen(line) < 33)
        {
            line = next;
            continue;
        }
        char *separator = line + 16;
        while(*separator == ' ' || *separator == '\t')
            separator++;
        if(*line != 0 && *line != '#' && *separator == '=')
        {
            char *romIdText = separator + 1;
            while(*romIdText == ' ' || *romIdText == '\t')
                romIdText++;
            u64 titleId, romId;
            if(MiscellaneousMenu_ParseRawHex64(line, &titleId) &&
               MiscellaneousMenu_ParseRawHex64(romIdText, &romId))
            {
                u32 index = 0;
                while(index < count &&
                      (selections[index].titleIdLow != (u32)titleId ||
                       selections[index].titleIdHigh != (u32)(titleId >> 32)))
                    index++;
                if(index < count || count < capacity)
                {
                    if(index == count)
                        count++;
                    selections[index].titleIdLow = (u32)titleId;
                    selections[index].titleIdHigh = (u32)(titleId >> 32);
                    selections[index].romId = romId;
                }
            }
        }
        line = next;
    }

cleanup:
    if(file.handle != 0)
        IFile_Close(&file);
    return count;
}

static const RawImageSelection *MiscellaneousMenu_FindRawSelection(
    const RawImageSelection *selections, u32 count,
    u32 titleIdLow, u32 titleIdHigh)
{
    for(u32 i = 0; i < count; i++)
        if(selections[i].titleIdLow == titleIdLow &&
           selections[i].titleIdHigh == titleIdHigh)
            return &selections[i];
    return NULL;
}

static Result MiscellaneousMenu_SaveRawSelection(u32 titleIdLow,
                                                  u32 titleIdHigh,
                                                  u64 romId)
{
    u32 count = MiscellaneousMenu_LoadRawSelections(
        rawImgSelectionScratch, RAWIMG_VARIANT_POOL_CAPACITY
    );
    u32 selected = 0;
    while(selected < count &&
          (rawImgSelectionScratch[selected].titleIdLow != titleIdLow ||
           rawImgSelectionScratch[selected].titleIdHigh != titleIdHigh))
        selected++;
    if(selected == count)
    {
        if(count == RAWIMG_VARIANT_POOL_CAPACITY)
            return (Result)-1;
        count++;
    }
    rawImgSelectionScratch[selected].titleIdLow = titleIdLow;
    rawImgSelectionScratch[selected].titleIdHigh = titleIdHigh;
    rawImgSelectionScratch[selected].romId = romId;

    for(u32 i = 1; i < count; i++)
    {
        RawImageSelection value = rawImgSelectionScratch[i];
        u64 valueTitleId = (u64)value.titleIdHigh << 32 | value.titleIdLow;
        u32 position = i;
        while(position != 0)
        {
            u64 previousTitleId =
                (u64)rawImgSelectionScratch[position - 1].titleIdHigh << 32 |
                rawImgSelectionScratch[position - 1].titleIdLow;
            if(previousTitleId <= valueTitleId)
                break;
            rawImgSelectionScratch[position] =
                rawImgSelectionScratch[position - 1];
            position--;
        }
        rawImgSelectionScratch[position] = value;
    }

    u32 outputSize = 0;
    for(u32 i = 0; i < count; i++)
    {
        char titleId[17], selectedRomId[17];
        MiscellaneousMenu_FormatRawHex64(
            titleId, (u64)rawImgSelectionScratch[i].titleIdHigh << 32 |
                     rawImgSelectionScratch[i].titleIdLow
        );
        MiscellaneousMenu_FormatRawHex64(selectedRomId,
                                         rawImgSelectionScratch[i].romId);
        if(outputSize + 34 > sizeof(rawImgConfigBuffer))
            return (Result)-1;
        memcpy(rawImgConfigBuffer + outputSize, titleId, 16);
        rawImgConfigBuffer[outputSize + 16] = '=';
        memcpy(rawImgConfigBuffer + outputSize + 17, selectedRomId, 16);
        rawImgConfigBuffer[outputSize + 33] = '\n';
        outputSize += 34;
    }

    FS_Archive archive = 0;
    IFile file = {0};
    u64 written = 0;
    Result res = FSUSER_OpenArchive(&archive, ARCHIVE_SDMC,
                                    fsMakePath(PATH_EMPTY, ""));
    if(R_SUCCEEDED(res))
        res = MiscellaneousMenu_CreateDirectoryIfNeeded(archive, "/luma");
    if(R_SUCCEEDED(res))
        res = MiscellaneousMenu_CreateDirectoryIfNeeded(
            archive, RAWIMG_CONFIG_DIRECTORY
        );
    if(R_SUCCEEDED(res))
        res = IFile_OpenFromArchive(
            &file, archive, fsMakePath(PATH_ASCII, RAWIMG_CONFIG_PATH),
            FS_OPEN_CREATE | FS_OPEN_WRITE
        );
    if(R_SUCCEEDED(res))
        res = IFile_SetSize(&file, 0);
    if(R_SUCCEEDED(res))
        res = IFile_Write(&file, &written, rawImgConfigBuffer, outputSize, 0);
    if(R_SUCCEEDED(res) && written != outputSize)
        res = (Result)-1;
    if(R_SUCCEEDED(res))
        res = IFile_SetSize(&file, outputSize);
    if(R_SUCCEEDED(res))
        res = IFile_Flush(&file);

    if(file.handle != 0)
        IFile_Close(&file);
    if(archive != 0)
        FSUSER_CloseArchive(archive);
    return res;
}

static u32 MiscellaneousMenu_ScanRawImages(RawImageMenuInfo *infos,
                                            u32 capacity)
{
    FS_Archive archive = 0;
    Handle directory = 0;
    u32 count = 0;
    u32 entriesRead = 0;

    memset(infos, 0, capacity * sizeof(*infos));
    rawImgSawUnsupportedCiaEncryption = false;
    rawImgSawNonApplicationCia = false;
    rawImgSawCiaWithoutExecutableMain = false;
    rawImgVariantScanTruncated = false;
    if(R_FAILED(FSUSER_OpenArchive(&archive, ARCHIVE_SDMC,
                                   fsMakePath(PATH_EMPTY, ""))))
        return 0;
    if(R_FAILED(MiscellaneousMenu_CreateDirectoryIfNeeded(
                    archive, RAWIMG_ROM_DIRECTORY)))
        goto cleanup;
    if(R_FAILED(FSUSER_OpenDirectory(&directory, archive,
                                     fsMakePath(PATH_ASCII,
                                                RAWIMG_ROM_DIRECTORY))))
        goto cleanup;

    while(count < capacity &&
          R_SUCCEEDED(FSDIR_Read(directory, &entriesRead,
                                 RAWIMG_DIRECTORY_BATCH,
                                 rawImgDirectoryEntries)) &&
          entriesRead != 0)
    {
        for(u32 i = 0; i < entriesRead && count < capacity; i++)
        {
            FS_DirectoryEntry *entry = &rawImgDirectoryEntries[i];
            if((entry->attributes & 1) != 0 ||
               !MiscellaneousMenu_IsRawImageName(entry->name))
                continue;

            int units = utf16_to_utf8((u8 *)rawImgScanFileName, entry->name,
                                      sizeof(rawImgScanFileName) - 1);
            if(units < 0 || (u32)units >= sizeof(rawImgScanFileName))
                continue;
            rawImgScanFileName[units] = 0;

            u32 nameLength = strlen(rawImgScanFileName);
            if(sizeof(RAWIMG_ROM_DIRECTORY) + nameLength >=
               sizeof(rawImgScanPath))
                continue;
            memcpy(rawImgScanPath, RAWIMG_ROM_DIRECTORY,
                   sizeof(RAWIMG_ROM_DIRECTORY) - 1);
            rawImgScanPath[sizeof(RAWIMG_ROM_DIRECTORY) - 1] = '/';
            memcpy(rawImgScanPath + sizeof(RAWIMG_ROM_DIRECTORY),
                   rawImgScanFileName,
                   nameLength + 1);

            memset(&rawImgCandidateInfo, 0, sizeof(rawImgCandidateInfo));
            if(MiscellaneousMenu_TryRawImage(rawImgScanPath,
                                             &rawImgCandidateInfo))
                infos[count++] = rawImgCandidateInfo;
        }
    }
    if(count == capacity)
        rawImgVariantScanTruncated = true;

cleanup:
    if(directory != 0)
        FSDIR_Close(directory);
    if(archive != 0)
        FSUSER_CloseArchive(archive);
    return count;
}

static u32 MiscellaneousMenu_DetectRawImages(RawImageMenuInfo *infos,
                                              u32 capacity)
{
    u32 selectionCount = MiscellaneousMenu_LoadRawSelections(
        rawImgSelectionScratch, RAWIMG_VARIANT_POOL_CAPACITY
    );
    rawImgVariantCount = MiscellaneousMenu_ScanRawImages(
        rawImgVariantInfo, RAWIMG_VARIANT_POOL_CAPACITY
    );
    MiscellaneousMenu_SortRawImages(rawImgVariantInfo, rawImgVariantCount);

    u32 selectedCount = 0;
    for(u32 start = 0; start < rawImgVariantCount;)
    {
        u32 end = start + 1;
        while(end < rawImgVariantCount &&
              rawImgVariantInfo[end].titleIdLow ==
                  rawImgVariantInfo[start].titleIdLow &&
              rawImgVariantInfo[end].titleIdHigh ==
                  rawImgVariantInfo[start].titleIdHigh)
            end++;

        u32 selected = start;
        u32 reason = RAWIMG_SELECTION_DEFAULT;
        const RawImageSelection *configured = MiscellaneousMenu_FindRawSelection(
            rawImgSelectionScratch, selectionCount,
            rawImgVariantInfo[start].titleIdLow,
            rawImgVariantInfo[start].titleIdHigh
        );
        if(configured != NULL)
        {
            reason = RAWIMG_SELECTION_STALE_CONFIG;
            for(u32 i = start; i < end; i++)
                if(rawImgVariantInfo[i].romId == configured->romId)
                {
                    selected = i;
                    reason = RAWIMG_SELECTION_CONFIGURED;
                    break;
                }
        }

        for(u32 i = start; i < end; i++)
            rawImgVariantInfo[i].variantCount = end - start;
        rawImgVariantInfo[selected].selectionReason = reason;
        if(selectedCount < capacity)
        {
            infos[selectedCount] = rawImgVariantInfo[selected];
            selectedCount++;
        }
        start = end;
    }
    return selectedCount;
}

static bool MiscellaneousMenu_DetectRawImage(RawImageMenuInfo *info)
{
    u32 count = MiscellaneousMenu_DetectRawImages(rawImgDetectedInfo,
                                                   RAWIMG_FILE_POOL_CAPACITY);
    if(count != 0)
        *info = rawImgDetectedInfo[0];
    else
        memset(info, 0, sizeof(*info));
    return count != 0;
}

static void MiscellaneousMenu_FormatRawTitleId(char titleId[17],
                                                u32 titleIdLow,
                                                u32 titleIdHigh)
{
    MiscellaneousMenu_FormatRawHex64(
        titleId, ((u64)titleIdHigh << 32) | titleIdLow
    );
}

static u32 MiscellaneousMenu_CountRawVariantGroups(void)
{
    u32 count = 0;
    for(u32 start = 0; start < rawImgVariantCount;)
    {
        u32 end = start + rawImgVariantInfo[start].variantCount;
        if(rawImgVariantInfo[start].variantCount > 1)
            count++;
        start = end;
    }
    return count;
}

static u32 MiscellaneousMenu_GetRawVariantGroupStart(u32 ordinal)
{
    for(u32 start = 0; start < rawImgVariantCount;)
    {
        u32 variantCount = rawImgVariantInfo[start].variantCount;
        if(variantCount > 1)
        {
            if(ordinal == 0)
                return start;
            ordinal--;
        }
        start += variantCount;
    }
    return rawImgVariantCount;
}

static const char *MiscellaneousMenu_GetRawPathName(const char *path)
{
    const char *name = path;
    for(const char *cursor = path; *cursor != 0; cursor++)
        if(*cursor == '/' || *cursor == '\\')
            name = cursor + 1;
    return name;
}

typedef enum
{
    RAWIMG_LIVE_APPLIED = 0,
    RAWIMG_LIVE_LEGACY_BACKEND,
    RAWIMG_LIVE_TITLE_RUNNING,
    RAWIMG_LIVE_NOT_PUBLISHED,
    RAWIMG_LIVE_NO_SLOTS,
    RAWIMG_LIVE_PROCESS9_FAILED,
    RAWIMG_LIVE_PARTIAL,
} RawImageLiveSwitchResult;

static const RawImageMenuInfo *MiscellaneousMenu_FindHeldRawImage(
    u32 titleIdLow, u32 titleIdHigh)
{
    for(u32 i = 0; i < rawImgHeldCount; i++)
        if(rawImgHeldInfo[i].titleIdLow == titleIdLow &&
           rawImgHeldInfo[i].titleIdHigh == titleIdHigh)
            return &rawImgHeldInfo[i];
    return NULL;
}

static bool MiscellaneousMenu_IsRawTitleRunning(u32 titleIdLow, u32 titleIdHigh)
{
    FS_ProgramInfo progInfo;
    u32 pid = 0, launchFlags = 0;
    u64 titleId = ((u64)titleIdHigh << 32) | titleIdLow;
    return R_SUCCEEDED(PMDBG_GetCurrentAppInfo(&progInfo, &pid, &launchFlags)) &&
           progInfo.programId == titleId;
}

static void MiscellaneousMenu_LogRawVariantSwitch(
    u64 titleId, u64 oldRomId, u64 newRomId, const char *outcome,
    Result p9Result, Result pxiResult, Result saveResult);

static RawImageLiveSwitchResult MiscellaneousMenu_ApplyRawVariantLive(
    const RawImageMenuInfo *choice, Result *outDetailResult);

void MiscellaneousMenu_SelectRawVariant(void)
{
    MiscellaneousMenu_DetectRawImages(rawImgDetectedInfo,
                                      RAWIMG_FILE_POOL_CAPACITY);
    u32 groupCount = MiscellaneousMenu_CountRawVariantGroups();
    u32 groupIndex = 0;
    u32 variantIndex = 0;
    bool choosingVariant = false;

    if(groupCount == 0)
    {
        do
        {
            Draw_Lock();
            Draw_ClearFramebuffer();
            Draw_DrawString(10, 10, COLOR_TITLE, "ROM Launcher");
            Draw_DrawString(10, 35, COLOR_WHITE,
                            rawImgVariantCount == 0 ?
                            "No supported ROM images were found in /games." :
                            "No duplicate TitleIDs were found in /games.");
            if(rawImgVariantScanTruncated)
                Draw_DrawString(10, 210, COLOR_RED,
                                "Warning: the scan reached its image limit.");
            Draw_DrawString(10, 225, COLOR_WHITE, "B: Back");
            Draw_FlushFramebuffer();
            Draw_Unlock();
        }
        while(!(waitInput() & KEY_B) && !menuShouldExit);
        return;
    }

    while(!menuShouldExit)
    {
        u32 groupStart = MiscellaneousMenu_GetRawVariantGroupStart(groupIndex);
        u32 variants = rawImgVariantInfo[groupStart].variantCount;
        char titleId[17];
        MiscellaneousMenu_FormatRawTitleId(
            titleId, rawImgVariantInfo[groupStart].titleIdLow,
            rawImgVariantInfo[groupStart].titleIdHigh
        );

        Draw_Lock();
        Draw_ClearFramebuffer();
        Draw_DrawString(10, 10, COLOR_TITLE,
                        choosingVariant ? "Select ROM variant" :
                                          "Duplicate ROM titles");
        if(!choosingVariant)
        {
            u32 first = groupIndex > 7 ? groupIndex - 7 : 0;
            u32 last = first + 8 < groupCount ? first + 8 : groupCount;
            for(u32 i = first; i < last; i++)
            {
                u32 start = MiscellaneousMenu_GetRawVariantGroupStart(i);
                char rowTitleId[17];
                MiscellaneousMenu_FormatRawTitleId(
                    rowTitleId, rawImgVariantInfo[start].titleIdLow,
                    rawImgVariantInfo[start].titleIdHigh
                );
                Draw_DrawFormattedString(
                    10, 38 + 18 * (i - first),
                    i == groupIndex ? COLOR_GREEN : COLOR_WHITE,
                    "%c %s  (%lu variants)",
                    i == groupIndex ? '>' : ' ', rowTitleId,
                    rawImgVariantInfo[start].variantCount
                );
            }
            Draw_DrawString(10, 205, COLOR_WHITE,
                            "A: Choose title    B: Back");
        }
        else
        {
            const RawImageMenuInfo *held = MiscellaneousMenu_FindHeldRawImage(
                rawImgVariantInfo[groupStart].titleIdLow,
                rawImgVariantInfo[groupStart].titleIdHigh
            );
            Draw_DrawFormattedString(10, 32, COLOR_WHITE,
                                     "TitleID: %s", titleId);
            u32 first = variantIndex > 6 ? variantIndex - 6 : 0;
            u32 last = first + 7 < variants ? first + 7 : variants;
            for(u32 i = first; i < last; i++)
            {
                const RawImageMenuInfo *info =
                    &rawImgVariantInfo[groupStart + i];
                bool isActive = held != NULL && info->romId == held->romId;
                bool isConfigured = info->selectionReason != 0;
                char marker = isActive ? '*' :
                              isConfigured ? (held == NULL ? '*' : '+') : ' ';
                Draw_DrawFormattedString(
                    10, 55 + 18 * (i - first),
                    i == variantIndex ? COLOR_GREEN : COLOR_WHITE,
                    "%c%c %.42s", i == variantIndex ? '>' : ' ',
                    marker,
                    MiscellaneousMenu_GetRawPathName(info->path)
                );
            }
            char romId[17];
            MiscellaneousMenu_FormatRawHex64(
                romId, rawImgVariantInfo[groupStart + variantIndex].romId
            );
            Draw_DrawFormattedString(10, 190, COLOR_WHITE,
                                     "RomId: %s", romId);
            Draw_DrawString(10, 208, COLOR_WHITE,
                            "* active this boot   + next reboot");
            Draw_DrawString(10, 225, COLOR_WHITE,
                            "A: Select variant    B: Titles");
        }
        if(rawImgVariantScanTruncated)
            Draw_DrawString(250, 10, COLOR_RED, "Scan truncated");
        Draw_FlushFramebuffer();
        Draw_Unlock();

        u32 pressed = waitInput();
        if(pressed & KEY_B)
        {
            if(choosingVariant)
                choosingVariant = false;
            else
                return;
        }
        else if(pressed & KEY_UP)
        {
            if(choosingVariant)
                variantIndex = variantIndex == 0 ? variants - 1 :
                                                   variantIndex - 1;
            else
                groupIndex = groupIndex == 0 ? groupCount - 1 :
                                               groupIndex - 1;
        }
        else if(pressed & KEY_DOWN)
        {
            if(choosingVariant)
                variantIndex = (variantIndex + 1) % variants;
            else
                groupIndex = (groupIndex + 1) % groupCount;
        }
        else if(pressed & KEY_A)
        {
            if(!choosingVariant)
            {
                const RawImageMenuInfo *held = MiscellaneousMenu_FindHeldRawImage(
                    rawImgVariantInfo[groupStart].titleIdLow,
                    rawImgVariantInfo[groupStart].titleIdHigh
                );
                choosingVariant = true;
                variantIndex = 0;
                for(u32 i = 0; i < variants; i++)
                {
                    const RawImageMenuInfo *info =
                        &rawImgVariantInfo[groupStart + i];
                    if(held != NULL ? info->romId == held->romId :
                                      info->selectionReason != 0)
                    {
                        variantIndex = i;
                        break;
                    }
                }
            }
            else
            {
                const RawImageMenuInfo *choice =
                    &rawImgVariantInfo[groupStart + variantIndex];
                const RawImageMenuInfo *held = MiscellaneousMenu_FindHeldRawImage(
                    choice->titleIdLow, choice->titleIdHigh
                );
                Result res = 0;
                Result liveDetail = 0;
                RawImageLiveSwitchResult liveResult = RAWIMG_LIVE_PROCESS9_FAILED;
                if(rawImgUsingLazySources && held != NULL &&
                   held->romId != choice->romId &&
                   MiscellaneousMenu_IsRawTitleRunning(choice->titleIdLow,
                                                       choice->titleIdHigh))
                {
                    u64 tid = ((u64)choice->titleIdHigh << 32) |
                              choice->titleIdLow;
                    MiscellaneousMenu_LogRawVariantSwitch(
                        tid, held->romId, choice->romId,
                        "title-running", 0, 0, 0
                    );
                    liveResult = RAWIMG_LIVE_TITLE_RUNNING;
                }
                else
                {
                    res = MiscellaneousMenu_SaveRawSelection(
                        choice->titleIdLow, choice->titleIdHigh, choice->romId
                    );
                    if(R_SUCCEEDED(res))
                        liveResult = MiscellaneousMenu_ApplyRawVariantLive(
                            choice, &liveDetail
                        );
                }
                do
                {
                    Draw_Lock();
                    Draw_ClearFramebuffer();
                    Draw_DrawString(10, 10, COLOR_TITLE, "ROM Launcher");
                    if(R_FAILED(res))
                        Draw_DrawFormattedString(
                            10, 38, COLOR_RED,
                            "Failed to save selection (0x%08lx).", res
                        );
                    else if(liveResult == RAWIMG_LIVE_APPLIED)
                        Draw_DrawString(
                            10, 38, COLOR_WHITE,
                            "Variant switched.\n"
                            "It will be used the next time you start the game.\n"
                            "The HOME Menu icon updates after a reboot."
                        );
                    else if(liveResult == RAWIMG_LIVE_TITLE_RUNNING)
                        Draw_DrawString(
                            10, 38, COLOR_WHITE,
                            "Close the game first, then select the variant again.\n"
                            "No changes were made."
                        );
                    else if(liveResult == RAWIMG_LIVE_PARTIAL)
                        Draw_DrawFormattedString(
                            10, 38, COLOR_RED,
                            "Variant switched, but the save catalog could not be\n"
                            "updated (0x%08lx).\nReboot before playing.",
                            (u32)liveDetail
                        );
                    else
                    {
                        const char *reason =
                            liveResult == RAWIMG_LIVE_LEGACY_BACKEND ?
                                "live switching requires 11.8+ lazy backend" :
                            liveResult == RAWIMG_LIVE_NOT_PUBLISHED ?
                                "title was not published at boot" :
                            liveResult == RAWIMG_LIVE_NO_SLOTS ?
                                "live switch limit reached for this boot" :
                                "live switch failed";
                        Draw_DrawFormattedString(
                            10, 38, COLOR_WHITE,
                            "Selection saved.\n\nReboot to activate this ROM variant.\n"
                            "(%s: 0x%08lx)",
                            reason, (u32)liveDetail
                        );
                    }
                    Draw_DrawString(10, 225, COLOR_WHITE, "B: Back");
                    Draw_FlushFramebuffer();
                    Draw_Unlock();
                }
                while(!(waitInput() & KEY_B) && !menuShouldExit);
                return;
            }
        }
    }
}

static void MiscellaneousMenu_ClearRawSaveActiveMarker(void)
{
    FS_Archive archive = 0;
    if(R_SUCCEEDED(FSUSER_OpenArchive(&archive, ARCHIVE_SDMC,
                                      fsMakePath(PATH_EMPTY, ""))))
    {
        FSUSER_DeleteFile(archive,
                          fsMakePath(PATH_ASCII, RAWIMG_SAVE_ACTIVE_PATH));
        FSUSER_CloseArchive(archive);
    }
}

static Result MiscellaneousMenu_PrepareRawSaveCatalog(
    const RawImageMenuInfo *infos, u32 count)
{
    char titleId[17];
    char romId[17];
    char titlePath[] = RAWIMG_SAVE_DIRECTORY "/0000000000000000";
    char variantPath[] =
        RAWIMG_SAVE_DIRECTORY "/0000000000000000/0000000000000000";
    FS_Archive archive = 0;
    IFile marker = {0};
    u64 written = 0;
    Result res;

    res = FSUSER_OpenArchive(&archive, ARCHIVE_SDMC,
                             fsMakePath(PATH_EMPTY, ""));
    if(R_SUCCEEDED(res))
        res = MiscellaneousMenu_CreateDirectoryIfNeeded(archive, "/luma");
    if(R_SUCCEEDED(res))
        res = MiscellaneousMenu_CreateDirectoryIfNeeded(archive,
                                                         "/luma/roms");
    if(R_SUCCEEDED(res))
        res = MiscellaneousMenu_CreateDirectoryIfNeeded(
            archive, RAWIMG_SAVE_DIRECTORY
        );
    for(u32 i = 0; R_SUCCEEDED(res) && i < count; i++)
    {
        MiscellaneousMenu_FormatRawTitleId(titleId, infos[i].titleIdLow,
                                            infos[i].titleIdHigh);
        memcpy(titlePath + sizeof(titlePath) - sizeof(titleId), titleId,
               sizeof(titleId));
        res = MiscellaneousMenu_CreateDirectoryIfNeeded(archive, titlePath);
        if(R_SUCCEEDED(res))
        {
            MiscellaneousMenu_FormatRawHex64(romId, infos[i].romId);
            memcpy(variantPath + 12, titleId, 16);
            memcpy(variantPath + 29, romId, sizeof(romId));
            res = MiscellaneousMenu_CreateDirectoryIfNeeded(archive,
                                                             variantPath);
        }
    }
    if(R_SUCCEEDED(res))
        res = IFile_OpenFromArchive(
            &marker, archive, fsMakePath(PATH_ASCII, RAWIMG_SAVE_ACTIVE_PATH),
            FS_OPEN_CREATE | FS_OPEN_WRITE
        );
    if(R_SUCCEEDED(res))
        res = IFile_SetSize(&marker, 0);
    for(u32 i = 0; R_SUCCEEDED(res) && i < count; i++)
    {
        MiscellaneousMenu_FormatRawTitleId(titleId, infos[i].titleIdLow,
                                            infos[i].titleIdHigh);
        MiscellaneousMenu_FormatRawHex64(romId, infos[i].romId);
        written = 0;
        res = IFile_Write(&marker, &written, titleId, 16, 0);
        if(R_SUCCEEDED(res) && written != 16)
            res = (Result)-1;
        if(R_SUCCEEDED(res))
        {
            written = 0;
            res = IFile_Write(&marker, &written, romId, 16, 0);
            if(R_SUCCEEDED(res) && written != 16)
                res = (Result)-1;
        }
    }
    if(R_SUCCEEDED(res))
        res = IFile_SetSize(&marker, 32 * count);
    if(R_SUCCEEDED(res))
        res = IFile_Flush(&marker);

    if(marker.handle != 0)
        IFile_Close(&marker);
    if(archive != 0)
        FSUSER_CloseArchive(archive);
    return res;
}

static void MiscellaneousMenu_MakeRawProgram(RawProgramRecord *record,
                                              const RawImageMenuInfo *info)
{
    memset(record, 0, sizeof(*record));
    record->magic = RAW_PROGRAM_MAGIC;
    record->abiVersion = RAW_PROGRAM_ABI_VERSION;
    record->flags = RAW_PROGRAM_FLAG_ENABLED |
                    (info->sourceKind == RAW_PROGRAM_SOURCE_NCSD ?
                     RAW_PROGRAM_FLAG_NCSD : 0) |
                    (info->sourceKind == RAW_PROGRAM_SOURCE_CIA ?
                     RAW_PROGRAM_FLAG_CIA : 0);
    if((info->ncchFlags & 0x04) != 0)
        record->flags |= RAW_PROGRAM_FLAG_NCCH_NO_CRYPTO;
    else if((info->ncchFlags & 0x01) != 0)
        record->flags |= RAW_PROGRAM_FLAG_NCCH_FIXED_KEY;
    if((info->ncchFlags & 0x20) != 0)
        record->flags |= RAW_PROGRAM_FLAG_NCCH_SEED;
    record->titleIdLow = info->titleIdLow;
    record->titleIdHigh = info->titleIdHigh;
    record->mediaType = MEDIATYPE_SD;
    record->partitionIndex = info->partitionIndex;
    record->sourceKind = info->sourceKind;
    record->fileSizeLow = (u32)info->fileSize;
    record->fileSizeHigh = (u32)(info->fileSize >> 32);
    record->ncchOffsetLow = (u32)info->ncchOffset;
    record->ncchOffsetHigh = (u32)(info->ncchOffset >> 32);
    record->ncchSizeLow = (u32)info->ncchSize;
    record->ncchSizeHigh = (u32)(info->ncchSize >> 32);
    record->titleType = 0x40;
    record->titleVersion = info->titleVersion;
    record->contentDiscriminator = info->contentDiscriminator;
}

static void MiscellaneousMenu_LogRawVariantSwitch(
    u64 titleId, u64 oldRomId, u64 newRomId, const char *outcome,
    Result p9Result, Result pxiResult, Result saveResult)
{
    FS_Archive archive = 0;
    Result res = FSUSER_OpenArchive(&archive, ARCHIVE_SDMC,
                                    fsMakePath(PATH_EMPTY, ""));
    if(R_SUCCEEDED(res))
        res = MiscellaneousMenu_CreateDirectoryIfNeeded(archive, "/luma");
    if(R_SUCCEEDED(res))
        res = MiscellaneousMenu_CreateDirectoryIfNeeded(archive, "/luma/logs");
    if(archive != 0)
        FSUSER_CloseArchive(archive);
    if(R_FAILED(res))
        return;

    int length = sprintf(
        rawImgDatabaseLogBuffer,
        "variant-switch tid=%016llx old_romid=%016llx new_romid=%016llx "
        "outcome=%s p9_result=%08lx pxi_result=%08lx save_result=%08lx\n",
        titleId, oldRomId, newRomId, outcome,
        (u32)p9Result, (u32)pxiResult, (u32)saveResult
    );

    IFile file = {0};
    u64 size = 0, written = 0;
    if(R_FAILED(IFile_Open(&file, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""),
                           fsMakePath(PATH_ASCII, RAWIMG_VARIANT_LOG_PATH),
                           FS_OPEN_CREATE | FS_OPEN_WRITE)))
        return;
    if(R_SUCCEEDED(IFile_GetSize(&file, &size)))
    {
        file.pos = size;
        IFile_Write(&file, &written, rawImgDatabaseLogBuffer, (u32)length,
                    FS_WRITE_FLUSH);
    }
    IFile_Close(&file);
}

static Result MiscellaneousMenu_CreateRawSaveVariantDirectory(
    const RawImageMenuInfo *info)
{
    char titleId[17];
    char romId[17];
    char titlePath[] = RAWIMG_SAVE_DIRECTORY "/0000000000000000";
    char variantPath[] =
        RAWIMG_SAVE_DIRECTORY "/0000000000000000/0000000000000000";
    FS_Archive archive = 0;

    Result res = FSUSER_OpenArchive(&archive, ARCHIVE_SDMC,
                                    fsMakePath(PATH_EMPTY, ""));
    if(R_SUCCEEDED(res))
        res = MiscellaneousMenu_CreateDirectoryIfNeeded(archive, "/luma");
    if(R_SUCCEEDED(res))
        res = MiscellaneousMenu_CreateDirectoryIfNeeded(archive, "/luma/roms");
    if(R_SUCCEEDED(res))
        res = MiscellaneousMenu_CreateDirectoryIfNeeded(
            archive, RAWIMG_SAVE_DIRECTORY
        );
    if(R_SUCCEEDED(res))
    {
        MiscellaneousMenu_FormatRawTitleId(titleId, info->titleIdLow,
                                            info->titleIdHigh);
        memcpy(titlePath + sizeof(titlePath) - sizeof(titleId), titleId,
               sizeof(titleId));
        res = MiscellaneousMenu_CreateDirectoryIfNeeded(archive, titlePath);
    }
    if(R_SUCCEEDED(res))
    {
        MiscellaneousMenu_FormatRawHex64(romId, info->romId);
        memcpy(variantPath + 12, titleId, 16);
        memcpy(variantPath + 29, romId, sizeof(romId));
        res = MiscellaneousMenu_CreateDirectoryIfNeeded(archive, variantPath);
    }
    if(archive != 0)
        FSUSER_CloseArchive(archive);
    return res;
}

static RawImageLiveSwitchResult MiscellaneousMenu_ApplyRawVariantLive(
    const RawImageMenuInfo *choice, Result *outDetailResult)
{
    u64 titleId = ((u64)choice->titleIdHigh << 32) | choice->titleIdLow;
    u64 oldRomId = 0;
    Result p9Res = 0, pxiRes = 0, saveRes = 0;

    if(outDetailResult != NULL)
        *outDetailResult = 0;

    if(!rawImgUsingLazySources)
    {
        MiscellaneousMenu_LogRawVariantSwitch(
            titleId, 0, choice->romId, "legacy-backend", 0, 0, 0
        );
        return RAWIMG_LIVE_LEGACY_BACKEND;
    }

    u32 heldIndex = rawImgHeldCount;
    for(u32 i = 0; i < rawImgHeldCount; i++)
    {
        if(rawImgHeldInfo[i].titleIdLow == choice->titleIdLow &&
           rawImgHeldInfo[i].titleIdHigh == choice->titleIdHigh)
        {
            heldIndex = i;
            oldRomId = rawImgHeldInfo[i].romId;
            break;
        }
    }
    if(heldIndex == rawImgHeldCount)
    {
        MiscellaneousMenu_LogRawVariantSwitch(
            titleId, 0, choice->romId, "not-published", 0, 0, 0
        );
        return RAWIMG_LIVE_NOT_PUBLISHED;
    }
    if(oldRomId == choice->romId)
    {
        MiscellaneousMenu_LogRawVariantSwitch(
            titleId, oldRomId, choice->romId, "already-active", 0, 0, 0
        );
        return RAWIMG_LIVE_APPLIED;
    }

    if(MiscellaneousMenu_IsRawTitleRunning(choice->titleIdLow,
                                           choice->titleIdHigh))
    {
        MiscellaneousMenu_LogRawVariantSwitch(
            titleId, oldRomId, choice->romId, "title-running", 0, 0, 0
        );
        return RAWIMG_LIVE_TITLE_RUNNING;
    }

    if((choice->fileSize >> 32) != 0 || choice->fileSize == 0 ||
       (choice->ncchOffset >> 32) != 0 || (choice->ncchSize >> 32) != 0 ||
       choice->ncchSize < 0x200 || choice->ncchOffset > choice->fileSize ||
       choice->ncchSize > choice->fileSize - choice->ncchOffset)
    {
        p9Res = (Result)-1;
        if(outDetailResult != NULL)
            *outDetailResult = p9Res;
        MiscellaneousMenu_LogRawVariantSwitch(
            titleId, oldRomId, choice->romId, "invalid-layout", p9Res, 0, 0
        );
        return RAWIMG_LIVE_PROCESS9_FAILED;
    }

    Result replStat = PxiTraceClient_RawImageControl(
        RAWIMG_ACTION_QUERY_SOURCE_STATS, RAWIMG_SOURCE_STAT_REPLACEMENTS,
        0, 0, 0, NULL
    );
    if(R_SUCCEEDED(replStat) && (u32)replStat >= RAWIMG_REPLACE_SLOTS)
    {
        MiscellaneousMenu_LogRawVariantSwitch(
            titleId, oldRomId, choice->romId, "no-slots", 0, 0, 0
        );
        return RAWIMG_LIVE_NO_SLOTS;
    }

    saveRes = MiscellaneousMenu_CreateRawSaveVariantDirectory(choice);
    if(R_FAILED(saveRes))
    {
        if(outDetailResult != NULL)
            *outDetailResult = saveRes;
        MiscellaneousMenu_LogRawVariantSwitch(
            titleId, oldRomId, choice->romId, "save-dir-failed", 0, 0, saveRes
        );
        return RAWIMG_LIVE_PROCESS9_FAILED;
    }

    p9Res = (Result)-1;
    for(u32 attempt = 0; attempt < 2; attempt++)
    {
        IFile romFile = {0};
        p9Res = PxiTraceClient_RawImageControl(
            RAWIMG_ACTION_ARM_CAPTURE, 0, 0,
            choice->titleIdLow, choice->titleIdHigh, NULL
        );
        if(R_SUCCEEDED(p9Res))
            p9Res = IFile_Open(
                &romFile, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""),
                MiscellaneousMenu_MakeRawImagePath(choice->path), FS_OPEN_READ
            );
        if(R_SUCCEEDED(p9Res))
            p9Res = PxiTraceClient_ReplaceRawSource(
                (u32)choice->ncchOffset, (u32)choice->fileSize,
                (u32)choice->ncchSize, choice->titleIdLow,
                choice->titleIdHigh, NULL
            );
        if(romFile.handle != 0)
            IFile_Close(&romFile);
        if(R_SUCCEEDED(p9Res))
            break;
        PxiTraceClient_RawImageControl(RAWIMG_ACTION_CANCEL, 0, 0, 0, 0, NULL);
    }
    if(R_FAILED(p9Res))
    {
        if(outDetailResult != NULL)
            *outDetailResult = p9Res;
        MiscellaneousMenu_LogRawVariantSwitch(
            titleId, oldRomId, choice->romId, "process9-failed", p9Res, 0, 0
        );
        return RAWIMG_LIVE_PROCESS9_FAILED;
    }

    RawProgramRecord rawProgram;
    MiscellaneousMenu_MakeRawProgram(&rawProgram, choice);
    pxiRes = PxiTraceClient_ReplaceRawProgram(&rawProgram, NULL);
    if(R_FAILED(pxiRes))
    {
        if(outDetailResult != NULL)
            *outDetailResult = pxiRes;
        MiscellaneousMenu_LogRawVariantSwitch(
            titleId, oldRomId, choice->romId, "partial-pxi", p9Res, pxiRes, 0
        );
        return RAWIMG_LIVE_PARTIAL;
    }

    rawImgHeldInfo[heldIndex] = *choice;
    rawImgHeldInfo[heldIndex].selectionReason = RAWIMG_SELECTION_CONFIGURED;
    saveRes = MiscellaneousMenu_PrepareRawSaveCatalog(rawImgHeldInfo,
                                                      rawImgHeldCount);
    if(R_FAILED(saveRes))
    {
        if(outDetailResult != NULL)
            *outDetailResult = saveRes;
        MiscellaneousMenu_LogRawVariantSwitch(
            titleId, oldRomId, choice->romId, "partial-save",
            p9Res, pxiRes, saveRes
        );
        return RAWIMG_LIVE_PARTIAL;
    }

    MiscellaneousMenu_LogRawVariantSwitch(
        titleId, oldRomId, choice->romId, "applied", p9Res, pxiRes, saveRes
    );
    return RAWIMG_LIVE_APPLIED;
}

bool MiscellaneousMenu_AutoPrepareRawImageBridge(void)
{
    RawProgramRecord rawProgram;
    u32 diagnostic[RAWIMG_DIAGNOSTIC_WORDS] = {0};
    u32 detectedCount;
    u32 successfulCount = 0;
    u32 publishedCount = 0;
    u32 generation = 0;
    Result res = 0;
    bool lazySources = false;
    bool sourceStaging = false;
    bool sourcesPublished = false;

    // The lazy backend retains only path metadata; legacy Process9 profiles
    // still borrow these exact IFile objects until reboot.  In both cases a
    // second invocation must not replace the already published catalog.
    if(rawImgHeldCount != 0)
    {
        rawImgAutoPrepareCaptured = rawImgHeldCount;
        MiscellaneousMenu_RecordRawImageAutoPrepare(3, rawImgHeldCount, 0,
                                                     NULL);
        return true;
    }

    rawImgAutoPrepareCaptured = 0;
    rawImgUsingLazySources = false;
    memset(rawImgAutoPrepareSnapshot, 0, sizeof(rawImgAutoPrepareSnapshot));
    MiscellaneousMenu_ClearRawSaveActiveMarker();
    MiscellaneousMenu_RecordRawImageAutoPrepare(1, 0xFFFFFFFF, 0, NULL);
    if(!MiscellaneousMenu_RawGamesDirectoryHasImages())
    {
        MiscellaneousMenu_RecordRawImageAutoPrepare(1, 0, (Result)-1, NULL);
        return false;
    }

    RawImageDatabaseState databaseState =
        MiscellaneousMenu_EnsureRawTitleDatabase();
    if(databaseState == RAWIMG_DATABASE_READY)
        MiscellaneousMenu_DeleteRawSdFile(RAWIMG_DATABASE_REBOOT_MARKER);

    Result holdResult = 0;
    if(RAWIMG_HOME_QUERY_HOLD_MS != 0)
        holdResult = PxiTraceClient_HoldSdTitleQueries(
            RAWIMG_HOME_QUERY_HOLD_MS
        );

    detectedCount = MiscellaneousMenu_DetectRawImages(
        rawImgDetectedInfo, RAWIMG_FILE_POOL_CAPACITY
    );
    if(detectedCount == 0)
    {
        res = (Result)-1;
        MiscellaneousMenu_RecordRawImageAutoPrepare(1, 0, res, NULL);
        goto failure;
    }

    res = PxiTraceClient_GetRawImageDiagnostic(diagnostic);
    MiscellaneousMenu_RecordRawImageAutoPrepare(2, detectedCount, res,
                                                 diagnostic);
    if(R_SUCCEEDED(res) && diagnostic[0] != RAWIMG_DIAGNOSTIC_MAGIC)
        res = (Result)-1;
    if(R_FAILED(res))
        goto failure;

    Result capability = PxiTraceClient_RawImageControl(
        RAWIMG_ACTION_QUERY_CAPABILITIES, 0, 0, 0, 0, diagnostic
    );
    lazySources = (u32)capability == RAWIMG_CAPABILITY_LAZY_SOURCE;
    rawImgUsingLazySources = lazySources;

    res = PxiTraceClient_BeginRawPrograms(&generation);
    MiscellaneousMenu_RecordRawImageAutoPrepare(4, detectedCount, res,
                                                 diagnostic);
    if(R_FAILED(res))
        goto failure;

    res = PxiTraceClient_RawImageControl(
        lazySources ? RAWIMG_ACTION_BEGIN_SOURCES : RAWIMG_ACTION_CANCEL,
        lazySources ? detectedCount : 0, 0, 0, 0, diagnostic
    );
    if(R_FAILED(res))
        goto failure;
    sourceStaging = lazySources;

    for(u32 i = 0; i < detectedCount; i++)
    {
        const RawImageMenuInfo *info = &rawImgDetectedInfo[i];
        Result entryRes = 0;
        u32 catalogIndex = 0;
        bool sourceConfigured = false;

        // The compact Process9 RawFile performs 32-bit range translation.
        // FAT32 images normally satisfy this by construction; reject corrupt
        // NCSD headers explicitly before they reach the ARM9 control ABI.
        if((info->ncchOffset >> 32) != 0 ||
           (info->ncchSize >> 32) != 0 || info->ncchSize == 0)
            entryRes = (Result)-1;

        if(R_SUCCEEDED(entryRes))
        {
            MiscellaneousMenu_RecordRawImageAutoPrepare(5, i, entryRes,
                                                         diagnostic);
            entryRes = PxiTraceClient_RawImageControl(
                RAWIMG_ACTION_ARM_CAPTURE, 0, 0, info->titleIdLow,
                info->titleIdHigh, diagnostic
            );
        }
        if(R_SUCCEEDED(entryRes))
        {
            MiscellaneousMenu_RecordRawImageAutoPrepare(6, i, entryRes,
                                                         diagnostic);
            entryRes = IFile_Open(
                &rawImgPendingFiles[successfulCount], ARCHIVE_SDMC,
                fsMakePath(PATH_EMPTY, ""),
                MiscellaneousMenu_MakeRawImagePath(info->path), FS_OPEN_READ
            );
        }
        if(R_SUCCEEDED(entryRes))
        {
            MiscellaneousMenu_RecordRawImageAutoPrepare(7, i, entryRes,
                                                         diagnostic);
            entryRes = PxiTraceClient_GetRawImageDiagnostic(diagnostic);
        }
        if(R_SUCCEEDED(entryRes) &&
           (diagnostic[0] != RAWIMG_DIAGNOSTIC_MAGIC ||
            (diagnostic[RAWIMG_DIAG_FLAGS] & 1) != 0 ||
            diagnostic[RAWIMG_DIAG_OUTER] == 0))
            entryRes = (Result)-1;
        if(R_SUCCEEDED(entryRes))
        {
            MiscellaneousMenu_RecordRawImageAutoPrepare(8, i, entryRes,
                                                         diagnostic);
            entryRes = PxiTraceClient_RawImageControl(
                RAWIMG_ACTION_CONFIGURE, info->ncchOffset, info->ncchSize,
                info->titleIdLow, info->titleIdHigh, diagnostic
            );
            sourceConfigured = R_SUCCEEDED(entryRes);
        }
        if(lazySources && rawImgPendingFiles[successfulCount].handle != 0)
        {
            IFile_Close(&rawImgPendingFiles[successfulCount]);
            // IFile_Close currently clears the handle, but make ownership
            // transfer explicit so no later failure path can close it twice.
            rawImgPendingFiles[successfulCount].handle = 0;
        }
        if(R_SUCCEEDED(entryRes))
        {
            MiscellaneousMenu_MakeRawProgram(&rawProgram, info);
            entryRes = PxiTraceClient_AddRawProgram(&rawProgram,
                                                     &catalogIndex);
        }

        if(R_SUCCEEDED(entryRes))
        {
            rawImgHeldInfo[successfulCount] = *info;
            successfulCount++;
            rawImgAutoPrepareCaptured = successfulCount;
            MiscellaneousMenu_RecordRawImageAutoPrepare(9, i, entryRes,
                                                         diagnostic);
        }
        else
        {
            PxiTraceClient_RawImageControl(
                lazySources && sourceConfigured ?
                    RAWIMG_ACTION_DROP_LAST_SOURCE : RAWIMG_ACTION_CANCEL,
                0, 0, 0, 0, diagnostic
            );
            if(rawImgPendingFiles[successfulCount].handle != 0)
                IFile_Close(&rawImgPendingFiles[successfulCount]);
            MiscellaneousMenu_RecordRawImageAutoPrepare(
                rawImgAutoPrepareStage, i, entryRes, diagnostic
            );
        }
    }

    if(successfulCount == 0)
    {
        res = (Result)-1;
        goto failure;
    }

    res = MiscellaneousMenu_PrepareRawSaveCatalog(rawImgHeldInfo,
                                                   successfulCount);
    MiscellaneousMenu_RecordRawImageAutoPrepare(10, successfulCount, res,
                                                 diagnostic);
    if(R_FAILED(res))
        goto failure;

    if(lazySources)
    {
        res = PxiTraceClient_RawImageControl(
            RAWIMG_ACTION_COMMIT_SOURCES, 0, 0, 0, 0, diagnostic
        );
        if(R_FAILED(res))
            goto failure;
        sourcesPublished = true;
    }

    res = PxiTraceClient_CommitRawPrograms(&publishedCount, &generation);
    if(R_SUCCEEDED(res) && publishedCount != successfulCount)
        res = (Result)-1;
    MiscellaneousMenu_RecordRawImageAutoPrepare(9, publishedCount, res,
                                                 diagnostic);
    if(R_FAILED(res))
        goto failure;

    for(u32 i = 0; i < successfulCount; i++)
    {
        if(!lazySources)
        {
            rawImgHeldFiles[i] = rawImgPendingFiles[i];
            rawImgPendingFiles[i].handle = 0;
        }
    }
    rawImgHeldCount = successfulCount;
    MiscellaneousMenu_FinishRawPublication(databaseState, holdResult);
    return true;

failure:
    {
        u32 failedStage = rawImgAutoPrepareStage;
        u32 failedIndex = rawImgAutoPrepareIndex;
        u32 failedSnapshot[RAWIMG_DIAGNOSTIC_WORDS];
        memcpy(failedSnapshot, rawImgAutoPrepareSnapshot,
               sizeof(failedSnapshot));
        PxiTraceClient_RawImageControl(
            lazySources && sourceStaging && !sourcesPublished ?
                RAWIMG_ACTION_ABORT_SOURCES : RAWIMG_ACTION_CANCEL,
            0, 0, 0, 0, diagnostic
        );
        // Hide every staged record and release any active SD query hold.
        // Dynamic Process9 entries remain unreachable and are reclaimed by
        // reboot together with Process9.
        PxiTraceClient_BeginRawPrograms(NULL);
        if(R_FAILED(PxiTraceClient_CommitRawPrograms(NULL, NULL)) &&
           RAWIMG_HOME_QUERY_HOLD_MS != 0)
            PxiTraceClient_HoldSdTitleQueries(0);
        RawProgramStatus failedStatus;
        Result failedStatusResult =
            PxiTraceClient_GetRawProgramStatus(&failedStatus);
        MiscellaneousMenu_LogRawPublicationLine(
            "prepare-failed", holdResult, failedStatusResult, &failedStatus
        );
        MiscellaneousMenu_ClearRawSaveActiveMarker();
        for(u32 i = 0; i < RAWIMG_FILE_POOL_CAPACITY; i++)
            if(rawImgPendingFiles[i].handle != 0)
            {
                IFile_Close(&rawImgPendingFiles[i]);
                rawImgPendingFiles[i].handle = 0;
            }
        MiscellaneousMenu_RecordRawImageAutoPrepare(
            failedStage, failedIndex, res, failedSnapshot
        );
        rawImgUsingLazySources = false;
    }
    return false;
}

bool MiscellaneousMenu_RawSourcesUseLazyBackend(void)
{
    return rawImgUsingLazySources;
}

void MiscellaneousMenu_ArmRawImageTest(void)
{
    RawImageMenuInfo info;
    u32 diagnostic[RAWIMG_DIAGNOSTIC_WORDS] = {0};
    bool found = MiscellaneousMenu_DetectRawImage(&info);
    Result diagnosticRes = found ? PxiTraceClient_GetRawImageDiagnostic(diagnostic) : (Result)-1;
    bool hookReady = R_SUCCEEDED(diagnosticRes) && diagnostic[0] == RAWIMG_DIAGNOSTIC_MAGIC;
    Result prepareRes = (Result)-1;
    Result clearRes = (Result)-1;
    Result openArchiveRes = (Result)-1;
    Result openIconRes = (Result)-1;
    Result readIconRes = (Result)-1;
    FS_Archive rawArchive = 0;
    Handle rawIcon = 0;
    u32 iconBytesRead = 0;
    u32 iconSample[16] = {0};

    if(found && hookReady)
    {
        prepareRes = MiscellaneousMenu_AutoPrepareRawImageBridge() ? 0 : (Result)-1;
        if(R_SUCCEEDED(prepareRes))
            clearRes = PxiTraceClient_Clear();
        PxiTraceClient_GetRawImageDiagnostic(diagnostic);
    }

    bool bridgeReady = R_SUCCEEDED(prepareRes) && R_SUCCEEDED(clearRes);
    if(bridgeReady)
    {
        u32 rawProgramInfo[4] = {
            info.titleIdLow, info.titleIdHigh, 1, RAWIMG_MENU_TEST_TAG
        };
        FS_Path rawArchivePath = {
            PATH_BINARY, sizeof(rawProgramInfo), rawProgramInfo
        };

        openArchiveRes = FSUSER_OpenArchive(
            &rawArchive, 0x2345678A, rawArchivePath
        );
        if(R_SUCCEEDED(openArchiveRes))
        {
            openIconRes = FSUSER_OpenFile(
                &rawIcon, rawArchive, fsMakePath(PATH_ASCII, "/icon"),
                FS_OPEN_READ, 0
            );
            if(R_SUCCEEDED(openIconRes))
                readIconRes = FSFILE_Read(
                    rawIcon, &iconBytesRead, 0, iconSample,
                    sizeof(iconSample)
                );
        }
        if(rawIcon != 0)
            FSFILE_Close(rawIcon);
        if(rawArchive != 0)
            FSUSER_CloseArchive(rawArchive);
        PxiTraceClient_GetRawImageDiagnostic(diagnostic);
    }

    Draw_Lock();
    Draw_ClearFramebuffer();
    Draw_FlushFramebuffer();
    Draw_Unlock();

    do
    {
        Draw_Lock();
        Draw_DrawString(10, 10, COLOR_TITLE, "Raw installed-title source");
        if(!found)
        {
            if(rawImgSawUnsupportedCiaEncryption)
                Draw_DrawString(
                    10, 30, COLOR_WHITE,
                    "Unsupported encrypted CIA.\n\n"
                    "CIA title-key/AES-CBC content encryption is not read.\n"
                    "Use a CIA whose outer content layer is decrypted.\n\n"
                    "Inner NCCH standard, fixed/0-key and plain crypto are supported."
                );
            else if(rawImgSawNonApplicationCia)
                Draw_DrawString(
                    10, 30, COLOR_WHITE,
                    "CIA is not a base application.\n\n"
                    "Update and DLC CIAs are not published as games.\n"
                    "Use a decrypted 00040000 base-game CIA."
                );
            else if(rawImgSawCiaWithoutExecutableMain)
                Draw_DrawString(
                    10, 30, COLOR_WHITE,
                    "CIA has no executable main CXI.\n\n"
                    "TMD content index 0 must be an executable NCCH image."
                );
            else
                Draw_DrawString(
                    10, 30, COLOR_WHITE,
                    "No executable NCCH found.\n\n"
                    "Copy .3ds, .cxi or decrypted .cia files into:\n"
                    RAWIMG_ROM_DIRECTORY "\n\n"
                    "Subdirectories are not scanned. Reboot after copying."
                );
        }
        else if(!hookReady)
        {
            Draw_DrawFormattedString(
                10, 30, COLOR_WHITE,
                "Image: %s\nTitle ID: %08lx%08lx\nContainer: %s\n\n"
                "The boot hook is not armed.\nReboot with this image in place.\n"
                "Diagnostic result: %08lx",
                info.path, info.titleIdHigh, info.titleIdLow,
                MiscellaneousMenu_GetRawSourceName(info.sourceKind),
                (u32)diagnosticRes
            );
        }
        else if(!bridgeReady)
        {
            Draw_DrawFormattedString(
                10, 30, COLOR_WHITE,
                "Capture failed safely; redirect is disabled.\n\n"
                "prepare=%08lx clear=%08lx\n"
                "stage=%lu (%s) index=%lu result=%08lx captured=%lu\n"
                "flags=%08lx outer=%08lx",
                (u32)prepareRes, (u32)clearRes,
                rawImgAutoPrepareStage,
                MiscellaneousMenu_GetRawImageAutoPrepareStageName(rawImgAutoPrepareStage),
                rawImgAutoPrepareIndex, (u32)rawImgAutoPrepareResult,
                rawImgAutoPrepareCaptured,
                diagnostic[RAWIMG_DIAG_FLAGS], diagnostic[RAWIMG_DIAG_OUTER]
            );
        }
        else
        {
            Draw_DrawFormattedString(
                10, 30, COLOR_WHITE,
                "INSTALLED-STATE RAW SOURCE PROBE\nImage: %s\nROM Title ID: %08lx%08lx\n"
                "Container: %s  NCCH offset: %08llx\n"
                "ARM9 outer: %08lx\n\n"
                "OpenArchive=%08lx  Open /icon=%08lx\n"
                "Read /icon=%08lx bytes=%lu magic=%08lx\n"
                "flags=%08lx\n\n"
                "Press B, then dump the PXI trace.",
                info.path, info.titleIdHigh, info.titleIdLow,
                MiscellaneousMenu_GetRawSourceName(info.sourceKind),
                info.ncchOffset, diagnostic[RAWIMG_DIAG_OUTER],
                (u32)openArchiveRes, (u32)openIconRes,
                (u32)readIconRes, iconBytesRead, iconSample[0],
                diagnostic[RAWIMG_DIAG_FLAGS]
            );
        }
        Draw_FlushFramebuffer();
        Draw_Unlock();
    }
    while(!(waitInput() & KEY_B) && !menuShouldExit);
}

static const char *MiscellaneousMenu_GetPxiServiceName(u32 serviceId)
{
    static const char *const names[] = {
        "pxi:mc", "PxiFS0", "PxiFS1", "PxiFSB", "PxiFSR",
        "PxiPM", "pxi:dev", "pxi:am9", "pxi:ps9", "pxi:srv11",
    };
    return serviceId < sizeof(names) / sizeof(names[0]) ? names[serviceId] : "unknown";
}

Result MiscellaneousMenu_WritePxiTraceFile(u32 *outCount, u32 *outDropped)
{
    u32 count = 0;
    u32 total = 0;
    u32 dropped = 0;
    Result res = PxiTraceClient_Get(
        pxiTraceRecords, PXI_TRACE_RECORD_CAPACITY, &count, &total, &dropped
    );
    if(R_FAILED(res))
        return res;

    u32 rawImageDiagnostic[RAWIMG_DIAGNOSTIC_WORDS] = {0};
    Result rawImageDiagnosticRes =
        PxiTraceClient_GetRawImageDiagnostic(rawImageDiagnostic);
    u32 sourceStats[RAWIMG_SOURCE_STAT_COUNT] = {0};
    u32 sourceReplacements = 0;
    if(rawImgUsingLazySources)
    {
        for(u32 i = 0; i < RAWIMG_SOURCE_STAT_COUNT; i++)
            sourceStats[i] = (u32)PxiTraceClient_RawImageControl(
                RAWIMG_ACTION_QUERY_SOURCE_STATS, i, 0, 0, 0, NULL
            );
        Result replStat = PxiTraceClient_RawImageControl(
            RAWIMG_ACTION_QUERY_SOURCE_STATS,
            RAWIMG_SOURCE_STAT_REPLACEMENTS, 0, 0, 0, NULL
        );
        if(R_SUCCEEDED(replStat))
            sourceReplacements = (u32)replStat;
    }

    FS_Archive archive = 0;
    res = FSUSER_OpenArchive(&archive, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""));
    if(R_SUCCEEDED(res))
        res = MiscellaneousMenu_CreateDirectoryIfNeeded(archive, "/luma");
    if(R_SUCCEEDED(res))
        res = MiscellaneousMenu_CreateDirectoryIfNeeded(archive, "/luma/logs");
    if(archive != 0)
        FSUSER_CloseArchive(archive);
    if(R_FAILED(res))
        return res;

    IFile file = {0};
    res = IFile_Open(
        &file, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""),
        fsMakePath(PATH_ASCII, "/luma/logs/virtual-title-am9.log"), FS_OPEN_CREATE | FS_OPEN_WRITE
    );
    if(R_FAILED(res))
        return res;

    // This writer is also called from the 0xD00-byte ErrDisp thread stack.
    // Keep the formatting scratch buffer out of that constrained stack.
    static char line[1280];
    int length = sprintf(
        line,
            "Luma3DS raw NCCH content provider VTE69-cia-main-update (format v%lu)\n"
            "home_am=virtual-title-injection-enabled media_identity=official-sd\n"
        "focus=multi-ROM TitleID catalog; content=ROM save=directory-redirection source_lifecycle=%s\n"
        "autoprep_stage=%lu name=%s index=%lu result=%08lx captured=%lu target=%lu snapshot_magic=%08lx snapshot_flags=%08lx snapshot_outer=%08lx\n"
        "rawimg_diag_result=%08lx magic=%08lx flags=%08lx active_outer=%08lx last_result=%08lx ncch_size=%08lx installed_metadata_bypass=raw-content-size-check pool_capacity=%u\n"
        "source_stats cached_reads=%lu transient_reads=%lu opens=%lu closes=%lu evictions=%lu currently_open=%lu peak_open=%lu ncch_released=%lu replacements=%lu\n"
        "cia_outer_titlekey_aes_cbc_unsupported=1 encrypted_cia_seen=%u\n"
        "cia_policy=00040000-index0-executable-cxi non_application_cia_seen=%u invalid_main_cxi_seen=%u\n"
        "variants=%lu duplicate_titleids=%lu scan_truncated=%u config=%s\n"
        "records=%lu total=%lu dropped=%lu\n"
        "format: seq tick direction service command header words\n\n",
        (u32)PXI_TRACE_VERSION,
        rawImgUsingLazySources ? "bounded-lru-cache" : "reboot-pinned",
        rawImgAutoPrepareStage,
        MiscellaneousMenu_GetRawImageAutoPrepareStageName(rawImgAutoPrepareStage),
        rawImgAutoPrepareIndex, (u32)rawImgAutoPrepareResult,
        rawImgAutoPrepareCaptured, rawImgHeldCount,
        rawImgAutoPrepareSnapshot[0],
        rawImgAutoPrepareSnapshot[RAWIMG_DIAG_FLAGS],
        rawImgAutoPrepareSnapshot[RAWIMG_DIAG_OUTER],
        (u32)rawImageDiagnosticRes,
        rawImageDiagnostic[0], rawImageDiagnostic[RAWIMG_DIAG_FLAGS],
        rawImageDiagnostic[RAWIMG_DIAG_OUTER],
        rawImageDiagnostic[RAWIMG_DIAG_LAST_RESULT],
        rawImageDiagnostic[RAWIMG_DIAG_NCCH_SIZE],
        RAWIMG_FILE_POOL_CAPACITY,
        sourceStats[0], sourceStats[1], sourceStats[2], sourceStats[3],
        sourceStats[4], sourceStats[5], sourceStats[6], sourceStats[7],
        sourceReplacements,
        rawImgSawUnsupportedCiaEncryption ? 1 : 0,
        rawImgSawNonApplicationCia ? 1 : 0,
        rawImgSawCiaWithoutExecutableMain ? 1 : 0,
        rawImgVariantCount, MiscellaneousMenu_CountRawVariantGroups(),
        rawImgVariantScanTruncated ? 1 : 0, RAWIMG_CONFIG_PATH,
        count, total, dropped
    );
    res = MiscellaneousMenu_WritePxiTraceLine(&file, line, (u32)length);

    for(u32 i = 0; R_SUCCEEDED(res) && i < rawImgHeldCount; i++)
    {
        const RawImageMenuInfo *info = &rawImgHeldInfo[i];
        length = sprintf(
            line,
            "catalog[%lu] tid=%08lx%08lx romid=%08lx%08lx variants=%lu "
            "reason=%s container=%s partition=%lu content=%lu crypto=%s "
            "offset=%08lx size=%08lx path=%s\n",
            i, info->titleIdHigh, info->titleIdLow,
            (u32)(info->romId >> 32), (u32)info->romId, info->variantCount,
            MiscellaneousMenu_GetRawSelectionReasonName(info->selectionReason),
            MiscellaneousMenu_GetRawSourceName(info->sourceKind),
            info->partitionIndex, info->contentDiscriminator,
            MiscellaneousMenu_GetRawCryptoName(info->ncchFlags),
            (u32)info->ncchOffset, (u32)info->ncchSize, info->path
        );
        res = MiscellaneousMenu_WritePxiTraceLine(&file, line, (u32)length);
    }
    if(R_SUCCEEDED(res) && rawImgHeldCount != 0)
        res = MiscellaneousMenu_WritePxiTraceLine(&file, "\n", 1);

    if(R_SUCCEEDED(res) && rawImgUsingLazySources)
    {
        u32 totalEntries = rawImgHeldCount + sourceReplacements;
        if(totalEntries > RAWIMG_FILE_POOL_CAPACITY + RAWIMG_REPLACE_SLOTS)
            totalEntries = RAWIMG_FILE_POOL_CAPACITY + RAWIMG_REPLACE_SLOTS;
        for(u32 i = 0; R_SUCCEEDED(res) && i < totalEntries; i++)
        {
            u32 opens = 0;
            if(R_FAILED(PxiTraceClient_QueryRawSourceEntry(i, &opens)))
                break;
            length = sprintf(line, "source_entry[%lu] opens=%lu\n", i, opens);
            res = MiscellaneousMenu_WritePxiTraceLine(&file, line, (u32)length);
        }
        if(R_SUCCEEDED(res) && totalEntries != 0)
            res = MiscellaneousMenu_WritePxiTraceLine(&file, "\n", 1);
    }

    for(u32 i = 0; R_SUCCEEDED(res) && i < rawImgVariantCount; i++)
    {
        const RawImageMenuInfo *info = &rawImgVariantInfo[i];
        length = sprintf(
            line,
            "variant[%lu] tid=%08lx%08lx romid=%08lx%08lx selected=%u "
            "reason=%s group_size=%lu container=%s size=%08lx path=%s\n",
            i, info->titleIdHigh, info->titleIdLow,
            (u32)(info->romId >> 32), (u32)info->romId,
            info->selectionReason != 0 ? 1 : 0,
            MiscellaneousMenu_GetRawSelectionReasonName(info->selectionReason),
            info->variantCount,
            MiscellaneousMenu_GetRawSourceName(info->sourceKind),
            (u32)info->fileSize, info->path
        );
        res = MiscellaneousMenu_WritePxiTraceLine(&file, line, (u32)length);
    }
    if(R_SUCCEEDED(res) && rawImgVariantCount != 0)
        res = MiscellaneousMenu_WritePxiTraceLine(&file, "\n", 1);

    for(u32 i = 0; R_SUCCEEDED(res) && i < count; i++)
    {
        const PxiTraceRecord *record = &pxiTraceRecords[i];
        u64 tick = ((u64)record->tickHigh << 32) | record->tickLow;
        u32 capturedWords = record->wordCount < PXI_TRACE_CAPTURE_WORDS ?
                            record->wordCount : PXI_TRACE_CAPTURE_WORDS;

        length = sprintf(
            line,
            "%04lu %016llx %s %-7s cmd=%04lx hdr=%08lx wc=%lu words=",
            record->sequence,
            tick,
            record->direction == PXI_TRACE_REQUEST ? "REQ" :
            record->direction == PXI_TRACE_REPLY ? "RSP" : "FINAL",
            MiscellaneousMenu_GetPxiServiceName(record->serviceId),
            record->commandId,
            record->header,
            record->wordCount
        );

        for(u32 j = 0; j < capturedWords; j++)
            length += sprintf(line + length, "%s%08lx", j == 0 ? "" : ",", record->words[j]);

        length += sprintf(line + length, "\n");
        res = MiscellaneousMenu_WritePxiTraceLine(&file, line, (u32)length);

        if(R_SUCCEEDED(res) && record->pxiBufferTablePa != 0)
        {
            length = sprintf(
                line, "     pxi_buffer id=%lu size=%08lx table_pa=%08lx table=",
                record->pxiBufferId, record->pxiBufferSize, record->pxiBufferTablePa
            );
            for(u32 j = 0; j < PXI_TRACE_TABLE_WORDS; j++)
                length += sprintf(line + length, "%s%08lx", j == 0 ? "" : ",",
                                  record->pxiTableWords[j]);
            length += sprintf(line + length, "\n     data_pa=%08lx data=",
                              record->pxiBufferDataPa);
            for(u32 j = 0; j < PXI_TRACE_BUFFER_WORDS; j++)
                length += sprintf(line + length, "%s%08lx", j == 0 ? "" : ",",
                                  record->pxiBufferWords[j]);
            length += sprintf(line + length, "\n");
            res = MiscellaneousMenu_WritePxiTraceLine(&file, line, (u32)length);
        }

        if(R_SUCCEEDED(res) && record->serviceId == 7 &&
           record->direction != PXI_TRACE_REQUEST && record->virtualFlags != 0)
        {
            length = sprintf(
                line,
                "     virtual_diag flags=%08lx io=%lu request_p1=%08lx request_p2=%08lx desired_count=%lu tail_off=%08lx tail_read=%lu tail=%08lx,%08lx front_read=%lu front=%08lx,%08lx\n",
                record->virtualFlags, record->virtualIoTransferred,
                record->virtualRequestParam1, record->virtualRequestParam2,
                record->virtualResponseCount, record->virtualTailOffset,
                record->virtualTailRead, record->virtualTailWords[0],
                record->virtualTailWords[1], record->virtualFrontRead,
                record->virtualFrontWords[0], record->virtualFrontWords[1]
            );
            res = MiscellaneousMenu_WritePxiTraceLine(&file, line, (u32)length);
        }
    }

    if(R_SUCCEEDED(res))
        res = IFile_SetSize(&file, file.pos);
    if(R_SUCCEEDED(res))
        res = IFile_Flush(&file);
    IFile_Close(&file);

    if(outCount != NULL)
        *outCount = count;
    if(outDropped != NULL)
        *outDropped = dropped;
    return res;
}

void MiscellaneousMenu_ClearPxiTrace(void)
{
    Result res = PxiTraceClient_Clear();

    Draw_Lock();
    Draw_ClearFramebuffer();
    Draw_FlushFramebuffer();
    Draw_Unlock();

    do
    {
        Draw_Lock();
        Draw_DrawString(10, 10, COLOR_TITLE, "Miscellaneous options menu");
        if(R_SUCCEEDED(res))
            Draw_DrawString(10, 30, COLOR_WHITE,
                            "AM trace cleared.\n\nReboot to capture HOME Menu's early title enumeration.");
        else
            Draw_DrawFormattedString(10, 30, COLOR_WHITE, "Operation failed (0x%08lx).", res);
        Draw_FlushFramebuffer();
        Draw_Unlock();
    }
    while(!(waitInput() & KEY_B) && !menuShouldExit);
}

void MiscellaneousMenu_DumpPxiTrace(void)
{
    u32 count = 0;
    u32 dropped = 0;
    Result res = MiscellaneousMenu_WritePxiTraceFile(&count, &dropped);

    Draw_Lock();
    Draw_ClearFramebuffer();
    Draw_FlushFramebuffer();
    Draw_Unlock();

    do
    {
        Draw_Lock();
        Draw_DrawString(10, 10, COLOR_TITLE, "Miscellaneous options menu");
        if(R_SUCCEEDED(res))
            Draw_DrawFormattedString(
                10, 30, COLOR_WHITE,
                "AM trace written to:\n/luma/logs/virtual-title-am9.log\n\n"
                "Records: %lu\nDropped: %lu",
                count, dropped
            );
        else
            Draw_DrawFormattedString(10, 30, COLOR_WHITE, "Operation failed (0x%08lx).", res);
        Draw_FlushFramebuffer();
        Draw_Unlock();
    }
    while(!(waitInput() & KEY_B) && !menuShouldExit);
}
