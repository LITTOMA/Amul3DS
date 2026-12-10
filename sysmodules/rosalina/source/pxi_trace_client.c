#include <string.h>

#include "pxi_trace_client.h"

static RecursiveLock g_pxiDevLock;
static bool g_pxiDevLockInitialized;
static u32 g_rawImageDiagnosticFlags;
static u32 g_rawImageDiagnosticOuter;
static u32 g_rawImageDiagnosticLastResult = 0xFFFFFFFF;
static u32 g_rawImageDiagnosticNcchSize;

void PxiTraceClient_Init(void)
{
    if(!g_pxiDevLockInitialized)
    {
        RecursiveLock_Init(&g_pxiDevLock);
        g_pxiDevLockInitialized = true;
    }
}

static Result pxiDevOpenSession(Handle *handle)
{
    if(!g_pxiDevLockInitialized)
        PxiTraceClient_Init();

    RecursiveLock_Lock(&g_pxiDevLock);
    Result res = (Result)-1;
    for(u32 attempt = 0; attempt < 20; attempt++)
    {
        res = srvGetServiceHandle(handle, "pxi:dev");
        if(R_SUCCEEDED(res))
            return 0;
        svcSleepThread(5 * 1000 * 1000LL);
    }
    RecursiveLock_Unlock(&g_pxiDevLock);
    return res;
}

static void pxiDevCloseSession(Handle handle)
{
    svcCloseHandle(handle);
    RecursiveLock_Unlock(&g_pxiDevLock);
}

static void rawImageFillDiagnostic(u32 snapshot[RAWIMG_DIAGNOSTIC_WORDS])
{
    if(snapshot == NULL)
        return;
    snapshot[0] = RAWIMG_DIAGNOSTIC_MAGIC;
    snapshot[RAWIMG_DIAG_FLAGS] = g_rawImageDiagnosticFlags;
    snapshot[RAWIMG_DIAG_OUTER] = g_rawImageDiagnosticOuter;
    snapshot[RAWIMG_DIAG_LAST_RESULT] = g_rawImageDiagnosticLastResult;
    snapshot[RAWIMG_DIAG_NCCH_SIZE] = g_rawImageDiagnosticNcchSize;
}

Result PxiTraceClient_Get(PxiTraceRecord *records, u32 maxRecords, u32 *count, u32 *total, u32 *dropped)
{
    Handle handle = 0;
    Result res = pxiDevOpenSession(&handle);
    if(R_FAILED(res))
        return res;

    u32 *cmdbuf = getThreadCommandBuffer();
    cmdbuf[0] = IPC_MakeHeader(PXI_TRACE_CMD_GET, 2, 2);
    cmdbuf[1] = 0; // first record
    cmdbuf[2] = maxRecords;
    cmdbuf[3] = IPC_Desc_Buffer(maxRecords * sizeof(PxiTraceRecord), IPC_BUFFER_W);
    cmdbuf[4] = (u32)records;

    res = svcSendSyncRequest(handle);
    if(R_SUCCEEDED(res))
    {
        res = cmdbuf[1];
        if(R_SUCCEEDED(res))
        {
            if(count != NULL)
                *count = cmdbuf[2];
            if(total != NULL)
                *total = cmdbuf[3];
            if(dropped != NULL)
                *dropped = cmdbuf[4];
        }
    }

    pxiDevCloseSession(handle);
    return res;
}

Result PxiTraceClient_Clear(void)
{
    Handle handle = 0;
    Result res = pxiDevOpenSession(&handle);
    if(R_FAILED(res))
        return res;

    u32 *cmdbuf = getThreadCommandBuffer();
    cmdbuf[0] = IPC_MakeHeader(PXI_TRACE_CMD_CLEAR, 0, 0);

    res = svcSendSyncRequest(handle);
    if(R_SUCCEEDED(res))
        res = cmdbuf[1];

    pxiDevCloseSession(handle);
    return res;
}

Result PxiTraceClient_RawImageControl(u32 action, u64 ncchOffset, u64 ncchSize,
                                      u32 titleIdLow, u32 titleIdHigh,
                                      u32 snapshot[RAWIMG_DIAGNOSTIC_WORDS])
{
    Handle handle = 0;
    Result res = pxiDevOpenSession(&handle);
    if(R_FAILED(res))
        return res;

    u32 *cmdbuf = getThreadCommandBuffer();
    cmdbuf[0] = IPC_MakeHeader(PXI_TRACE_CMD_RAWIMG_DIAG, 7, 0);
    cmdbuf[1] = action;
    cmdbuf[2] = (u32)ncchOffset;
    cmdbuf[3] = (u32)(ncchOffset >> 32);
    cmdbuf[4] = (u32)ncchSize;
    cmdbuf[5] = (u32)(ncchSize >> 32);
    cmdbuf[6] = titleIdLow;
    cmdbuf[7] = titleIdHigh;

    res = svcSendSyncRequest(handle);
    if(R_SUCCEEDED(res))
    {
        if(cmdbuf[0] != IPC_MakeHeader(0x45, 1, 0))
            res = (Result)-1;
        else
            res = cmdbuf[1];
    }

    g_rawImageDiagnosticLastResult = res;
    if(R_SUCCEEDED(res))
    {
        if(action == RAWIMG_ACTION_ARM_CAPTURE)
        {
            g_rawImageDiagnosticFlags = 1;
            g_rawImageDiagnosticOuter = 0;
        }
        else if(action == RAWIMG_ACTION_CONFIGURE)
        {
            g_rawImageDiagnosticFlags = 4;
            g_rawImageDiagnosticOuter = 1;
            g_rawImageDiagnosticNcchSize = (u32)ncchSize;
        }
        else if(action == RAWIMG_ACTION_CANCEL &&
                (g_rawImageDiagnosticFlags & 4) == 0)
        {
            g_rawImageDiagnosticFlags = 0;
            g_rawImageDiagnosticOuter = 0;
        }
    }
    rawImageFillDiagnostic(snapshot);

    pxiDevCloseSession(handle);
    return res;
}

Result PxiTraceClient_ReplaceRawSource(u32 ncchOffset, u32 fileSize, u32 ncchSize,
                                       u32 titleIdLow, u32 titleIdHigh,
                                       u32 snapshot[RAWIMG_DIAGNOSTIC_WORDS])
{
    Handle handle = 0;
    Result res = pxiDevOpenSession(&handle);
    if(R_FAILED(res))
        return res;

    u32 *cmdbuf = getThreadCommandBuffer();
    cmdbuf[0] = IPC_MakeHeader(PXI_TRACE_CMD_RAWIMG_DIAG, 7, 0);
    cmdbuf[1] = RAWIMG_ACTION_REPLACE_SOURCE;
    cmdbuf[2] = ncchOffset;
    cmdbuf[3] = fileSize;
    cmdbuf[4] = ncchSize;
    cmdbuf[5] = 0;
    cmdbuf[6] = titleIdLow;
    cmdbuf[7] = titleIdHigh;

    res = svcSendSyncRequest(handle);
    if(R_SUCCEEDED(res))
    {
        if(cmdbuf[0] != IPC_MakeHeader(0x45, 1, 0))
            res = (Result)-1;
        else
            res = cmdbuf[1];
    }

    g_rawImageDiagnosticLastResult = res;
    if(R_SUCCEEDED(res))
    {
        g_rawImageDiagnosticFlags = 4;
        g_rawImageDiagnosticOuter = 1;
        g_rawImageDiagnosticNcchSize = ncchSize;
    }
    rawImageFillDiagnostic(snapshot);

    pxiDevCloseSession(handle);
    return res;
}

Result PxiTraceClient_QueryRawSourceEntry(u32 index, u32 *opens)
{
    u32 value = 0;
    Result res = PxiTraceClient_RawImageQueries(RAWIMG_ACTION_QUERY_ENTRY,
                                                &index, &value, 1);
    if(R_FAILED(res))
        return res;
    if((s32)value < 0)
        return (Result)value;
    if(opens != NULL)
        *opens = value;
    return 0;
}

Result PxiTraceClient_RawImageQueries(u32 action, const u32 *arguments,
                                      u32 *results, u32 count)
{
    Handle handle = 0;
    Result res = pxiDevOpenSession(&handle);
    if(R_FAILED(res))
        return res;

    u32 *cmdbuf = getThreadCommandBuffer();
    for(u32 i = 0; i < count && R_SUCCEEDED(res); i++)
    {
        cmdbuf[0] = IPC_MakeHeader(PXI_TRACE_CMD_RAWIMG_DIAG, 7, 0);
        cmdbuf[1] = action;
        cmdbuf[2] = arguments[i];
        cmdbuf[3] = cmdbuf[4] = cmdbuf[5] = cmdbuf[6] = cmdbuf[7] = 0;
        res = svcSendSyncRequest(handle);
        if(R_SUCCEEDED(res) && cmdbuf[0] != IPC_MakeHeader(0x45, 1, 0))
            res = (Result)-1;
        if(R_SUCCEEDED(res))
            results[i] = cmdbuf[1];
    }

    pxiDevCloseSession(handle);
    return res;
}

Result PxiTraceClient_GetRawImageDiagnostic(u32 snapshot[RAWIMG_DIAGNOSTIC_WORDS])
{
    Result res = PxiTraceClient_RawImageControl(RAWIMG_ACTION_STATUS, 0, 0,
                                                0, 0,
                                                snapshot);
    if(R_SUCCEEDED(res) && g_rawImageDiagnosticFlags == 1)
    {
        // The status query in the prepare sequence follows a successful
        // IFile_Open.  Configure remains the authoritative Process9 check.
        g_rawImageDiagnosticFlags = 0;
        g_rawImageDiagnosticOuter = 1;
        rawImageFillDiagnostic(snapshot);
    }
    return res;
}

Result PxiTraceClient_BeginRawPrograms(u32 *generation)
{
    Handle handle = 0;
    Result res = pxiDevOpenSession(&handle);
    if(R_FAILED(res))
        return res;

    u32 *cmdbuf = getThreadCommandBuffer();
    cmdbuf[0] = IPC_MakeHeader(RAW_PROGRAM_CMD_BEGIN, 0, 0);

    res = svcSendSyncRequest(handle);
    if(R_SUCCEEDED(res))
    {
        if(cmdbuf[0] != IPC_MakeHeader(RAW_PROGRAM_CMD_BEGIN, 2, 0))
            res = (Result)-1;
        else
        {
            res = cmdbuf[1];
            if(R_SUCCEEDED(res) && generation != NULL)
                *generation = cmdbuf[2];
        }
    }

    pxiDevCloseSession(handle);
    return res;
}

Result PxiTraceClient_AddRawProgram(RawProgramRecord *record, u32 *index)
{
    Handle handle = 0;
    Result res = pxiDevOpenSession(&handle);
    if(R_FAILED(res))
        return res;

    u32 *cmdbuf = getThreadCommandBuffer();
    cmdbuf[0] = IPC_MakeHeader(RAW_PROGRAM_CMD_ADD,
                               RAW_PROGRAM_RECORD_WORDS, 0);
    memcpy(cmdbuf + 1, record, sizeof(*record));

    res = svcSendSyncRequest(handle);
    if(R_SUCCEEDED(res))
    {
        if(cmdbuf[0] != IPC_MakeHeader(RAW_PROGRAM_CMD_ADD, 3, 0))
            res = (Result)-1;
        else
        {
            res = cmdbuf[1];
            if(R_SUCCEEDED(res))
            {
                if(index != NULL)
                    *index = cmdbuf[2];
                record->generation = cmdbuf[3];
            }
        }
    }

    pxiDevCloseSession(handle);
    return res;
}

Result PxiTraceClient_CommitRawPrograms(u32 *count, u32 *generation)
{
    Handle handle = 0;
    Result res = pxiDevOpenSession(&handle);
    if(R_FAILED(res))
        return res;

    u32 *cmdbuf = getThreadCommandBuffer();
    cmdbuf[0] = IPC_MakeHeader(RAW_PROGRAM_CMD_COMMIT, 0, 0);
    res = svcSendSyncRequest(handle);
    if(R_SUCCEEDED(res))
    {
        if(cmdbuf[0] != IPC_MakeHeader(RAW_PROGRAM_CMD_COMMIT, 3, 0))
            res = (Result)-1;
        else
        {
            res = cmdbuf[1];
            if(R_SUCCEEDED(res))
            {
                if(count != NULL)
                    *count = cmdbuf[2];
                if(generation != NULL)
                    *generation = cmdbuf[3];
            }
        }
    }

    pxiDevCloseSession(handle);
    return res;
}

Result PxiTraceClient_ReplaceRawProgram(const RawProgramRecord *record, u32 *index)
{
    Handle handle = 0;
    Result res = pxiDevOpenSession(&handle);
    if(R_FAILED(res))
        return res;

    u32 *cmdbuf = getThreadCommandBuffer();
    cmdbuf[0] = IPC_MakeHeader(RAW_PROGRAM_CMD_REPLACE,
                               RAW_PROGRAM_RECORD_WORDS, 0);
    memcpy(cmdbuf + 1, record, sizeof(*record));

    res = svcSendSyncRequest(handle);
    if(R_SUCCEEDED(res))
    {
        if(cmdbuf[0] != IPC_MakeHeader(RAW_PROGRAM_CMD_REPLACE, 2, 0))
            res = (Result)-1;
        else
        {
            res = cmdbuf[1];
            if(R_SUCCEEDED(res) && index != NULL)
                *index = cmdbuf[2];
        }
    }

    pxiDevCloseSession(handle);
    return res;
}

Result PxiTraceClient_HoldSdTitleQueries(u32 timeoutMs)
{
    Handle handle = 0;
    Result res = pxiDevOpenSession(&handle);
    if(R_FAILED(res))
        return res;

    u32 *cmdbuf = getThreadCommandBuffer();
    cmdbuf[0] = IPC_MakeHeader(RAW_PROGRAM_CMD_HOLD_SD_QUERIES, 1, 0);
    cmdbuf[1] = timeoutMs;
    res = svcSendSyncRequest(handle);
    if(R_SUCCEEDED(res))
    {
        if(cmdbuf[0] != IPC_MakeHeader(RAW_PROGRAM_CMD_HOLD_SD_QUERIES, 1, 0))
            res = (Result)-1;
        else
            res = cmdbuf[1];
    }

    pxiDevCloseSession(handle);
    return res;
}

Result PxiTraceClient_GetRawProgramStatus(RawProgramStatus *status)
{
    if(status != NULL)
        memset(status, 0, sizeof(*status));

    Handle handle = 0;
    Result res = pxiDevOpenSession(&handle);
    if(R_FAILED(res))
        return res;

    u32 *cmdbuf = getThreadCommandBuffer();
    cmdbuf[0] = IPC_MakeHeader(RAW_PROGRAM_CMD_STATUS, 0, 0);
    res = svcSendSyncRequest(handle);
    if(R_SUCCEEDED(res))
    {
        if(cmdbuf[0] != IPC_MakeHeader(RAW_PROGRAM_CMD_STATUS, 9, 0))
            res = (Result)-1;
        else
        {
            res = cmdbuf[1];
            if(R_SUCCEEDED(res) && status != NULL)
            {
                status->earlySdTitleQueries = cmdbuf[2];
                status->firstEarlyCommand = cmdbuf[3];
                status->firstEarlyTick = (u64)cmdbuf[5] << 32 | cmdbuf[4];
                status->heldRequests = cmdbuf[6];
                status->holdOutcome = cmdbuf[7];
                status->holdReleaseTick = (u64)cmdbuf[9] << 32 | cmdbuf[8];
            }
        }
    }

    pxiDevCloseSession(handle);
    return res;
}

Result PxiTraceClient_GetRawProgram(u32 index, RawProgramRecord *record)
{
    Handle handle = 0;
    Result res = pxiDevOpenSession(&handle);
    if(R_FAILED(res))
        return res;

    u32 *cmdbuf = getThreadCommandBuffer();
    cmdbuf[0] = IPC_MakeHeader(RAW_PROGRAM_CMD_GET, 1, 0);
    cmdbuf[1] = index;
    res = svcSendSyncRequest(handle);
    if(R_SUCCEEDED(res))
    {
        if(cmdbuf[0] != IPC_MakeHeader(RAW_PROGRAM_CMD_GET,
                                       1 + RAW_PROGRAM_RECORD_WORDS, 0))
            res = (Result)-1;
        else
        {
            res = cmdbuf[1];
            if(R_SUCCEEDED(res))
                memcpy(record, cmdbuf + 2, sizeof(*record));
        }
    }

    pxiDevCloseSession(handle);
    return res;
}
