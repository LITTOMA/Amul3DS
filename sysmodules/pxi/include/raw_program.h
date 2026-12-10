#pragma once

#include <3ds.h>

/*
 * One catalog entry for a raw program.  Every word is explicit so this
 * structure has the same ABI in Rosalina and the PXI proxy.  PXI keeps the
 * official SD media identity; Process9 selects the matching NCCH byte source
 * by TitleID.
 */
#define RAW_PROGRAM_MAGIC              0x47525052U /* "RPRG" */
#define RAW_PROGRAM_ABI_VERSION        3U
#define RAW_PROGRAM_FLAG_ENABLED       (1U << 0)
#define RAW_PROGRAM_FLAG_NCSD          (1U << 1)
#define RAW_PROGRAM_FLAG_CIA           (1U << 2)
#define RAW_PROGRAM_FLAG_NCCH_FIXED_KEY (1U << 3)
#define RAW_PROGRAM_FLAG_NCCH_NO_CRYPTO (1U << 4)
#define RAW_PROGRAM_FLAG_NCCH_SEED      (1U << 5)

#define RAW_PROGRAM_SOURCE_NCSD        1U
#define RAW_PROGRAM_SOURCE_CXI         2U
#define RAW_PROGRAM_SOURCE_CIA         3U

#define RAW_PROGRAM_MAX_ENTRIES        32U

#define RAW_PROGRAM_CMD_BEGIN          0x103U
#define RAW_PROGRAM_CMD_ADD            0x104U
#define RAW_PROGRAM_CMD_COMMIT         0x105U
#define RAW_PROGRAM_CMD_GET            0x106U
// Reply (9 words): result, early SD title queries (cmd 1/2 sent before
// publication), first early AM command ID, first early tick (low/high),
// held request count, hold outcome, and hold release tick (low/high).
#define RAW_PROGRAM_CMD_STATUS         0x107U
// Request (1 word): timeoutMs (0 releases immediately; 1..30000 arms once).
// Reply (1 word): result.
#define RAW_PROGRAM_CMD_HOLD_SD_QUERIES 0x108U
// Request (RAW_PROGRAM_RECORD_WORDS): replacement record for an existing TID.
// Reply (2 words on success, 1 word on error): result, catalog index.
#define RAW_PROGRAM_CMD_REPLACE        0x109U

#define RAW_PROGRAM_HOLD_MAX_MS        30000U

enum
{
    RAW_HOLD_NONE = 0,
    RAW_HOLD_ACTIVE = 1,
    RAW_HOLD_RELEASED_BY_COMMIT = 2,
    RAW_HOLD_RELEASED = 3,
    RAW_HOLD_TIMED_OUT = 4,
};

typedef struct RawProgramRecord
{
    u32 magic;
    u32 abiVersion;
    u32 flags;
    u32 generation;
    u32 titleIdLow;
    u32 titleIdHigh;
    u32 mediaType;
    u32 partitionIndex;
    u32 sourceKind;
    u32 fileSizeLow;
    u32 fileSizeHigh;
    u32 ncchOffsetLow;
    u32 ncchOffsetHigh;
    u32 ncchSizeLow;
    u32 ncchSizeHigh;
    u32 titleType;
    u32 titleVersion;
    u32 contentDiscriminator;
} RawProgramRecord;

#define RAW_PROGRAM_RECORD_WORDS ((u32)(sizeof(RawProgramRecord) / sizeof(u32)))

void RawProgram_Init(void);
void RawProgram_Exit(void);
Handle RawProgram_GetHoldTimer(void);
bool RawProgram_IsReady(void);
u32 RawProgram_Count(void);
bool RawProgram_GetAt(u32 index, RawProgramRecord *record);
bool RawProgram_Find(u32 titleIdLow, u32 titleIdHigh,
                     RawProgramRecord *record);
bool RawProgram_HandleLocalCommand(u32 *cmdbuf);
bool RawProgram_ShouldHold(u32 commandId, u32 param1, u32 param2);
// Called when a pxi:am9 request is received from ARM11.
void RawProgram_NoteAmReceived(u32 commandId, u32 param1, u32 param2);
// Called right before a pxi:am9 request is forwarded to Process9.
void RawProgram_NoteAmSent(u32 commandId, u32 param1, u32 param2);
void RawProgram_ExpireHold(void);
bool RawProgram_TakeHoldRelease(void);
