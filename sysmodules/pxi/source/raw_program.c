#include <string.h>

#include "common.h"
#include "raw_program.h"

static RecursiveLock g_rawProgramLock;
static RawProgramRecord g_rawPrograms[RAW_PROGRAM_MAX_ENTRIES];
static u32 g_rawProgramStagedCount;
static u32 g_rawProgramPublishedCount;
static u32 g_rawProgramGeneration;
static bool g_rawProgramStaging;
static bool g_rawProgramPublished;
static u32 g_earlySdTitleQueries;
static u32 g_firstEarlySdTitleCommand;
static u64 g_firstEarlySdTitleTick;
static Handle g_holdTimer;
static bool g_holdActive;
static bool g_holdUsed;
static bool g_holdReleasePending;
static u32 g_heldRequests;
static u32 g_holdOutcome;
static u64 g_holdReleaseTick;

static bool isSdTitleQuery(u32 commandId, u32 param1, u32 param2)
{
    return (commandId == 1 && (param1 & 0xFF) == MEDIATYPE_SD) ||
           (commandId == 2 && (param2 & 0xFF) == MEDIATYPE_SD) ||
           (commandId == 0x48 && param1 == MEDIATYPE_SD);
}

static bool isEarlySdTitleQuery(u32 commandId, u32 param1, u32 param2)
{
    return (commandId == 1 && (param1 & 0xFF) == MEDIATYPE_SD) ||
           (commandId == 2 && (param2 & 0xFF) == MEDIATYPE_SD);
}

static void releaseHoldLocked(u32 outcome, bool signalSender)
{
    if(!g_holdActive)
        return;

    g_holdActive = false;
    svcCancelTimer(g_holdTimer);
    svcClearTimer(g_holdTimer);
    g_holdOutcome = outcome;
    g_holdReleaseTick = svcGetSystemTick();
    if(signalSender)
        g_holdReleasePending = true;
}

static bool rawProgramRecordIsValid(const RawProgramRecord *record)
{
    u64 fileSize = ((u64)record->fileSizeHigh << 32) | record->fileSizeLow;
    u64 ncchOffset = ((u64)record->ncchOffsetHigh << 32) | record->ncchOffsetLow;
    u64 ncchSize = ((u64)record->ncchSizeHigh << 32) | record->ncchSizeLow;

    return record->magic == RAW_PROGRAM_MAGIC &&
           record->abiVersion == RAW_PROGRAM_ABI_VERSION &&
           (record->flags & RAW_PROGRAM_FLAG_ENABLED) != 0 &&
           (record->titleIdLow != 0 || record->titleIdHigh != 0) &&
           record->mediaType <= MEDIATYPE_GAME_CARD &&
           record->partitionIndex < 8 &&
           (record->sourceKind == RAW_PROGRAM_SOURCE_NCSD ||
            record->sourceKind == RAW_PROGRAM_SOURCE_CXI ||
            record->sourceKind == RAW_PROGRAM_SOURCE_CIA) &&
           ncchSize >= 0x200 && ncchOffset <= fileSize &&
           ncchSize <= fileSize - ncchOffset;
}

void RawProgram_Init(void)
{
    memset(g_rawPrograms, 0, sizeof(g_rawPrograms));
    g_rawProgramStagedCount = 0;
    g_rawProgramPublishedCount = 0;
    g_rawProgramGeneration = 0;
    g_rawProgramStaging = false;
    g_rawProgramPublished = false;
    g_earlySdTitleQueries = 0;
    g_firstEarlySdTitleCommand = 0;
    g_firstEarlySdTitleTick = 0;
    g_holdTimer = 0;
    g_holdActive = false;
    g_holdUsed = false;
    g_holdReleasePending = false;
    g_heldRequests = 0;
    g_holdOutcome = RAW_HOLD_NONE;
    g_holdReleaseTick = 0;
    RecursiveLock_Init(&g_rawProgramLock);
    assertSuccess(svcCreateTimer(&g_holdTimer, RESET_ONESHOT));
}

void RawProgram_Exit(void)
{
    if(g_holdTimer != 0)
    {
        svcCancelTimer(g_holdTimer);
        svcCloseHandle(g_holdTimer);
        g_holdTimer = 0;
    }
}

Handle RawProgram_GetHoldTimer(void)
{
    return g_holdTimer;
}

bool RawProgram_ShouldHold(u32 commandId, u32 param1, u32 param2)
{
    if(!isSdTitleQuery(commandId, param1, param2))
        return false;

    RecursiveLock_Lock(&g_rawProgramLock);
    bool shouldHold = g_holdActive;
    RecursiveLock_Unlock(&g_rawProgramLock);
    return shouldHold;
}

void RawProgram_NoteAmReceived(u32 commandId, u32 param1, u32 param2)
{
    if(!isSdTitleQuery(commandId, param1, param2))
        return;

    RecursiveLock_Lock(&g_rawProgramLock);
    if(g_holdActive)
        g_heldRequests++;
    RecursiveLock_Unlock(&g_rawProgramLock);
}

void RawProgram_NoteAmSent(u32 commandId, u32 param1, u32 param2)
{
    // Count only SD title count/list queries (commands 1 and 2) actually
    // forwarded to Process9 before catalog publication.  0x48 is excluded
    // because Rosalina's own database check issues it before arming the hold.
    if(!isEarlySdTitleQuery(commandId, param1, param2))
        return;

    RecursiveLock_Lock(&g_rawProgramLock);
    if(!g_rawProgramPublished)
    {
        if(g_earlySdTitleQueries++ == 0)
        {
            g_firstEarlySdTitleCommand = commandId;
            g_firstEarlySdTitleTick = svcGetSystemTick();
        }
    }
    RecursiveLock_Unlock(&g_rawProgramLock);
}

void RawProgram_ExpireHold(void)
{
    RecursiveLock_Lock(&g_rawProgramLock);
    releaseHoldLocked(RAW_HOLD_TIMED_OUT, false);
    RecursiveLock_Unlock(&g_rawProgramLock);
}

bool RawProgram_TakeHoldRelease(void)
{
    RecursiveLock_Lock(&g_rawProgramLock);
    bool pending = g_holdReleasePending;
    g_holdReleasePending = false;
    RecursiveLock_Unlock(&g_rawProgramLock);
    return pending;
}

bool RawProgram_IsReady(void)
{
    RecursiveLock_Lock(&g_rawProgramLock);
    bool ready = g_rawProgramPublishedCount != 0;
    RecursiveLock_Unlock(&g_rawProgramLock);
    return ready;
}

u32 RawProgram_Count(void)
{
    RecursiveLock_Lock(&g_rawProgramLock);
    u32 count = g_rawProgramPublishedCount;
    RecursiveLock_Unlock(&g_rawProgramLock);
    return count;
}

bool RawProgram_GetAt(u32 index, RawProgramRecord *record)
{
    RecursiveLock_Lock(&g_rawProgramLock);
    bool found = index < g_rawProgramPublishedCount;
    if(found && record != NULL)
        *record = g_rawPrograms[index];
    RecursiveLock_Unlock(&g_rawProgramLock);
    return found;
}

bool RawProgram_Find(u32 titleIdLow, u32 titleIdHigh,
                     RawProgramRecord *record)
{
    bool found = false;
    RecursiveLock_Lock(&g_rawProgramLock);
    for(u32 i = 0; i < g_rawProgramPublishedCount; i++)
    {
        if(g_rawPrograms[i].titleIdLow == titleIdLow &&
           g_rawPrograms[i].titleIdHigh == titleIdHigh)
        {
            if(record != NULL)
                *record = g_rawPrograms[i];
            found = true;
            break;
        }
    }
    RecursiveLock_Unlock(&g_rawProgramLock);
    return found;
}

bool RawProgram_HandleLocalCommand(u32 *cmdbuf)
{
    u32 commandId = cmdbuf[0] >> 16;

    if(commandId == RAW_PROGRAM_CMD_BEGIN)
    {
        if(cmdbuf[0] != IPC_MakeHeader(RAW_PROGRAM_CMD_BEGIN, 0, 0))
        {
            cmdbuf[0] = IPC_MakeHeader(RAW_PROGRAM_CMD_BEGIN, 1, 0);
            cmdbuf[1] = (Result)-1;
            return true;
        }

        RecursiveLock_Lock(&g_rawProgramLock);
        g_rawProgramGeneration++;
        if(g_rawProgramGeneration == 0)
            g_rawProgramGeneration = 1;
        g_rawProgramStagedCount = 0;
        g_rawProgramPublishedCount = 0;
        g_rawProgramStaging = true;
        memset(g_rawPrograms, 0, sizeof(g_rawPrograms));
        u32 generation = g_rawProgramGeneration;
        RecursiveLock_Unlock(&g_rawProgramLock);

        cmdbuf[0] = IPC_MakeHeader(RAW_PROGRAM_CMD_BEGIN, 2, 0);
        cmdbuf[1] = 0;
        cmdbuf[2] = generation;
        return true;
    }

    if(commandId == RAW_PROGRAM_CMD_ADD)
    {
        if(cmdbuf[0] != IPC_MakeHeader(RAW_PROGRAM_CMD_ADD,
                                       RAW_PROGRAM_RECORD_WORDS, 0))
        {
            cmdbuf[0] = IPC_MakeHeader(RAW_PROGRAM_CMD_ADD, 1, 0);
            cmdbuf[1] = (Result)-1;
            return true;
        }

        RawProgramRecord next;
        memcpy(&next, cmdbuf + 1, sizeof(next));
        if(!rawProgramRecordIsValid(&next))
        {
            cmdbuf[0] = IPC_MakeHeader(RAW_PROGRAM_CMD_ADD, 1, 0);
            cmdbuf[1] = (Result)-1;
            return true;
        }

        RecursiveLock_Lock(&g_rawProgramLock);
        bool accepted = g_rawProgramStaging &&
                        g_rawProgramStagedCount < RAW_PROGRAM_MAX_ENTRIES;
        for(u32 i = 0; accepted && i < g_rawProgramStagedCount; i++)
            if(g_rawPrograms[i].titleIdLow == next.titleIdLow &&
               g_rawPrograms[i].titleIdHigh == next.titleIdHigh)
                accepted = false;

        u32 index = g_rawProgramStagedCount;
        if(accepted)
        {
            next.generation = g_rawProgramGeneration;
            g_rawPrograms[g_rawProgramStagedCount++] = next;
        }
        u32 generation = g_rawProgramGeneration;
        RecursiveLock_Unlock(&g_rawProgramLock);

        cmdbuf[0] = IPC_MakeHeader(RAW_PROGRAM_CMD_ADD,
                                   accepted ? 3 : 1, 0);
        cmdbuf[1] = accepted ? 0 : (Result)-1;
        if(accepted)
        {
            cmdbuf[2] = index;
            cmdbuf[3] = generation;
        }
        return true;
    }

    if(commandId == RAW_PROGRAM_CMD_COMMIT)
    {
        if(cmdbuf[0] != IPC_MakeHeader(RAW_PROGRAM_CMD_COMMIT, 0, 0))
        {
            cmdbuf[0] = IPC_MakeHeader(RAW_PROGRAM_CMD_COMMIT, 1, 0);
            cmdbuf[1] = (Result)-1;
            return true;
        }

        RecursiveLock_Lock(&g_rawProgramLock);
        bool accepted = g_rawProgramStaging;
        if(accepted)
        {
            g_rawProgramPublishedCount = g_rawProgramStagedCount;
            g_rawProgramStaging = false;
            g_rawProgramPublished = true;
        }
        releaseHoldLocked(RAW_HOLD_RELEASED_BY_COMMIT, true);
        g_holdUsed = true;
        u32 count = g_rawProgramPublishedCount;
        u32 generation = g_rawProgramGeneration;
        RecursiveLock_Unlock(&g_rawProgramLock);

        cmdbuf[0] = IPC_MakeHeader(RAW_PROGRAM_CMD_COMMIT,
                                   accepted ? 3 : 1, 0);
        cmdbuf[1] = accepted ? 0 : (Result)-1;
        if(accepted)
        {
            cmdbuf[2] = count;
            cmdbuf[3] = generation;
        }
        return true;
    }

    if(commandId == RAW_PROGRAM_CMD_GET)
    {
        if(cmdbuf[0] != IPC_MakeHeader(RAW_PROGRAM_CMD_GET, 1, 0))
        {
            cmdbuf[0] = IPC_MakeHeader(RAW_PROGRAM_CMD_GET, 1, 0);
            cmdbuf[1] = (Result)-1;
            return true;
        }

        u32 index = cmdbuf[1];
        RecursiveLock_Lock(&g_rawProgramLock);
        bool ready = index < g_rawProgramPublishedCount;
        cmdbuf[0] = IPC_MakeHeader(RAW_PROGRAM_CMD_GET,
                                   1 + RAW_PROGRAM_RECORD_WORDS, 0);
        cmdbuf[1] = ready ? 0 : (Result)-1;
        if(ready)
            memcpy(cmdbuf + 2, &g_rawPrograms[index],
                   sizeof(g_rawPrograms[index]));
        else
            memset(cmdbuf + 2, 0, sizeof(RawProgramRecord));
        RecursiveLock_Unlock(&g_rawProgramLock);
        return true;
    }

    if(commandId == RAW_PROGRAM_CMD_STATUS)
    {
        if(cmdbuf[0] != IPC_MakeHeader(RAW_PROGRAM_CMD_STATUS, 0, 0))
        {
            cmdbuf[0] = IPC_MakeHeader(RAW_PROGRAM_CMD_STATUS, 1, 0);
            cmdbuf[1] = (Result)-1;
            return true;
        }

        RecursiveLock_Lock(&g_rawProgramLock);
        cmdbuf[0] = IPC_MakeHeader(RAW_PROGRAM_CMD_STATUS, 9, 0);
        cmdbuf[1] = 0;
        cmdbuf[2] = g_earlySdTitleQueries;
        cmdbuf[3] = g_firstEarlySdTitleCommand;
        cmdbuf[4] = (u32)g_firstEarlySdTitleTick;
        cmdbuf[5] = (u32)(g_firstEarlySdTitleTick >> 32);
        cmdbuf[6] = g_heldRequests;
        cmdbuf[7] = g_holdOutcome;
        cmdbuf[8] = (u32)g_holdReleaseTick;
        cmdbuf[9] = (u32)(g_holdReleaseTick >> 32);
        RecursiveLock_Unlock(&g_rawProgramLock);
        return true;
    }

    if(commandId == RAW_PROGRAM_CMD_HOLD_SD_QUERIES)
    {
        if(cmdbuf[0] != IPC_MakeHeader(RAW_PROGRAM_CMD_HOLD_SD_QUERIES, 1, 0))
        {
            cmdbuf[0] = IPC_MakeHeader(RAW_PROGRAM_CMD_HOLD_SD_QUERIES, 1, 0);
            cmdbuf[1] = (Result)-1;
            return true;
        }

        u32 timeoutMs = cmdbuf[1];
        Result res = (Result)-1;

        RecursiveLock_Lock(&g_rawProgramLock);
        if(timeoutMs == 0)
        {
            releaseHoldLocked(RAW_HOLD_RELEASED, true);
            res = 0;
        }
        else if(!g_holdUsed && !g_holdActive && !g_rawProgramPublished &&
                g_rawProgramPublishedCount == 0)
        {
            if(timeoutMs > RAW_PROGRAM_HOLD_MAX_MS)
                timeoutMs = RAW_PROGRAM_HOLD_MAX_MS;
            svcClearTimer(g_holdTimer);
            res = svcSetTimer(g_holdTimer, (s64)timeoutMs * 1000000LL, 0);
            if(R_SUCCEEDED(res))
            {
                g_holdActive = true;
                g_holdUsed = true;
                g_holdOutcome = RAW_HOLD_ACTIVE;
            }
        }
        RecursiveLock_Unlock(&g_rawProgramLock);

        cmdbuf[0] = IPC_MakeHeader(RAW_PROGRAM_CMD_HOLD_SD_QUERIES, 1, 0);
        cmdbuf[1] = res;
        return true;
    }

    if(commandId == RAW_PROGRAM_CMD_REPLACE)
    {
        if(cmdbuf[0] != IPC_MakeHeader(RAW_PROGRAM_CMD_REPLACE,
                                       RAW_PROGRAM_RECORD_WORDS, 0))
        {
            cmdbuf[0] = IPC_MakeHeader(RAW_PROGRAM_CMD_REPLACE, 1, 0);
            cmdbuf[1] = (Result)-1;
            return true;
        }

        RawProgramRecord next;
        memcpy(&next, cmdbuf + 1, sizeof(next));
        if(!rawProgramRecordIsValid(&next))
        {
            cmdbuf[0] = IPC_MakeHeader(RAW_PROGRAM_CMD_REPLACE, 1, 0);
            cmdbuf[1] = (Result)-1;
            return true;
        }

        RecursiveLock_Lock(&g_rawProgramLock);
        bool accepted = g_rawProgramPublished && !g_rawProgramStaging &&
                        g_rawProgramPublishedCount != 0;
        u32 index = 0;
        if(accepted)
        {
            accepted = false;
            for(u32 i = 0; i < g_rawProgramPublishedCount; i++)
            {
                if(g_rawPrograms[i].titleIdLow == next.titleIdLow &&
                   g_rawPrograms[i].titleIdHigh == next.titleIdHigh)
                {
                    next.generation = g_rawPrograms[i].generation;
                    g_rawPrograms[i] = next;
                    index = i;
                    accepted = true;
                    break;
                }
            }
        }
        RecursiveLock_Unlock(&g_rawProgramLock);

        cmdbuf[0] = IPC_MakeHeader(RAW_PROGRAM_CMD_REPLACE,
                                   accepted ? 2 : 1, 0);
        cmdbuf[1] = accepted ? 0 : (Result)-1;
        if(accepted)
            cmdbuf[2] = index;
        return true;
    }

    return false;
}
