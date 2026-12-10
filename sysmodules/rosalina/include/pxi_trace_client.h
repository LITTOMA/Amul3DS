#pragma once

#include <3ds.h>
#include "pxi_trace.h"
#include "raw_program.h"

#define RAWIMG_DIAGNOSTIC_MAGIC 0x424F5352U
#define RAWIMG_DIAGNOSTIC_WORDS 5

#define RAWIMG_ACTION_STATUS          0
#define RAWIMG_ACTION_ARM_CAPTURE     1
#define RAWIMG_ACTION_CONFIGURE       2
#define RAWIMG_ACTION_STORE_SAVE      3
#define RAWIMG_ACTION_CANCEL          4
#define RAWIMG_ACTION_QUERY_CAPABILITIES 5
#define RAWIMG_ACTION_BEGIN_SOURCES   6
#define RAWIMG_ACTION_COMMIT_SOURCES  7
#define RAWIMG_ACTION_ABORT_SOURCES   8
#define RAWIMG_ACTION_DROP_LAST_SOURCE 9
#define RAWIMG_ACTION_REPLACE_SOURCE  10
#define RAWIMG_ACTION_QUERY_SOURCE_STATS 12
#define RAWIMG_ACTION_QUERY_HEAP_CLASS 13
#define RAWIMG_ACTION_QUERY_ENTRY     14

#define RAWIMG_CAPABILITY_LAZY_SOURCE 0x524C0001U
#define RAWIMG_REPLACE_SLOTS          16
#define RAWIMG_SOURCE_STAT_COUNT      11
#define RAWIMG_SOURCE_STAT_REPLACEMENTS 11
#define RAWIMG_HEAP_CLASS_COUNT       76

#define RAWIMG_DIAG_FLAGS             1
#define RAWIMG_DIAG_OUTER             2
#define RAWIMG_DIAG_LAST_RESULT       3
#define RAWIMG_DIAG_NCCH_SIZE         4

void PxiTraceClient_Init(void);
Result PxiTraceClient_Get(PxiTraceRecord *records, u32 maxRecords, u32 *count, u32 *total, u32 *dropped);
Result PxiTraceClient_Clear(void);
Result PxiTraceClient_RawImageControl(u32 action, u64 ncchOffset, u64 ncchSize,
                                      u32 titleIdLow, u32 titleIdHigh,
                                      u32 snapshot[RAWIMG_DIAGNOSTIC_WORDS]);
Result PxiTraceClient_ReplaceRawSource(u32 ncchOffset, u32 fileSize, u32 ncchSize,
                                       u32 titleIdLow, u32 titleIdHigh,
                                       u32 snapshot[RAWIMG_DIAGNOSTIC_WORDS]);
Result PxiTraceClient_QueryRawSourceEntry(u32 index, u32 *opens);
Result PxiTraceClient_GetRawImageDiagnostic(u32 snapshot[RAWIMG_DIAGNOSTIC_WORDS]);
// Sends `count` raw-image requests over one pxi:dev session, one argument each.
Result PxiTraceClient_RawImageQueries(u32 action, const u32 *arguments,
                                      u32 *results, u32 count);
Result PxiTraceClient_BeginRawPrograms(u32 *generation);
Result PxiTraceClient_AddRawProgram(RawProgramRecord *record, u32 *index);
Result PxiTraceClient_CommitRawPrograms(u32 *count, u32 *generation);
Result PxiTraceClient_ReplaceRawProgram(const RawProgramRecord *record, u32 *index);
typedef struct RawProgramStatus
{
    u32 earlySdTitleQueries;
    u32 firstEarlyCommand;
    u64 firstEarlyTick;
    u32 heldRequests;
    u32 holdOutcome;
    u64 holdReleaseTick;
} RawProgramStatus;

Result PxiTraceClient_GetRawProgram(u32 index, RawProgramRecord *record);
Result PxiTraceClient_HoldSdTitleQueries(u32 timeoutMs);
// Reports early SD title-list queries (cmd 1/2 sent before publication) and
// the boot-time SD query hold state.
Result PxiTraceClient_GetRawProgramStatus(RawProgramStatus *status);
