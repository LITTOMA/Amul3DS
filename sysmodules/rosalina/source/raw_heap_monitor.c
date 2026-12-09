#include <3ds.h>
#include <string.h>
#include "MyThread.h"
#include "menu.h"
#include "fmt.h"
#include "ifile.h"
#include "pxi_trace_client.h"
#include "raw_heap_monitor.h"

#define RAW_HEAP_LOG_PATH      "/luma/logs/p9heap.log"
#define RAW_HEAP_LOG_LIMIT     (1024 * 1024)
#define RAW_HEAP_CLASS_STEP    256

enum
{
    STAT_CACHED_READS, STAT_TRANSIENT_READS, STAT_OPENS, STAT_CLOSES,
    STAT_EVICTIONS, STAT_OPEN_NOW, STAT_PEAK_OPEN, STAT_NCCH_RELEASED,
    STAT_BUMP_FREE, STAT_LISTED_FREE, STAT_LARGE_CLASSES,
};

extern bool preTerminationRequested;

static MyThread rawHeapMonitorThread;
static u8 CTR_ALIGN(8) rawHeapMonitorStack[0x1000];
static u32 rawHeapStatIds[RAWIMG_SOURCE_STAT_COUNT];
static u32 rawHeapStats[RAWIMG_SOURCE_STAT_COUNT];
static u32 rawHeapLastStats[RAWIMG_SOURCE_STAT_COUNT];
static u32 rawHeapClassIds[RAWIMG_HEAP_CLASS_COUNT];
static u32 rawHeapClasses[RAWIMG_HEAP_CLASS_COUNT];
static char rawHeapLine[1280];

static bool RawHeapMonitor_Write(IFile *file, u32 length)
{
    u64 written = 0;
    return R_SUCCEEDED(IFile_Write(file, &written, rawHeapLine, length,
                                   FS_WRITE_FLUSH)) &&
           written == length;
}

static u32 RawHeapMonitor_FormatClasses(u32 ms)
{
    int length = sprintf(rawHeapLine, "t=%lu classes", ms);
    for(u32 i = 0; i < RAWIMG_HEAP_CLASS_COUNT; i++)
    {
        u32 size = (rawHeapClasses[i] >> 16) * 8;
        u32 count = rawHeapClasses[i] & 0xFFFF;
        bool large = i >= 16 + 28;
        if(size == 0 || (!large && count == 0))
            continue;
        if(length > (int)sizeof(rawHeapLine) - 24)
            break;
        length += sprintf(rawHeapLine + length, large ? " L%lx:%lu" : " %lx:%lu",
                          size, count);
    }
    rawHeapLine[length++] = '\n';
    return (u32)length;
}

static void RawHeapMonitor_Main(void)
{
    FS_Archive archive = 0;
    if(R_SUCCEEDED(FSUSER_OpenArchive(&archive, ARCHIVE_SDMC,
                                      fsMakePath(PATH_EMPTY, ""))))
    {
        FSUSER_CreateDirectory(archive, fsMakePath(PATH_ASCII, "/luma/logs"), 0);
        FSUSER_CloseArchive(archive);
    }

    // Append across boots: a Process9 crash reboots the console, and the
    // samples leading up to it are exactly what this log exists to keep.
    IFile file = {0};
    u64 logged = 0;
    if(R_FAILED(IFile_Open(&file, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""),
                           fsMakePath(PATH_ASCII, RAW_HEAP_LOG_PATH),
                           FS_OPEN_CREATE | FS_OPEN_WRITE)) ||
       R_FAILED(IFile_GetSize(&file, &logged)) ||
       (logged >= RAW_HEAP_LOG_LIMIT && R_FAILED(IFile_SetSize(&file, 0))))
    {
        IFile_Close(&file);
        return;
    }
    if(logged >= RAW_HEAP_LOG_LIMIT)
        logged = 0;
    file.pos = logged;

    for(u32 i = 0; i < RAWIMG_SOURCE_STAT_COUNT; i++)
        rawHeapStatIds[i] = i;
    for(u32 i = 0; i < RAWIMG_HEAP_CLASS_COUNT; i++)
        rawHeapClassIds[i] = i;
    memset(rawHeapLastStats, 0xFF, sizeof(rawHeapLastStats));

    u32 length = sprintf(
        rawHeapLine,
        "# ---- boot ---- Process9 heap monitor: one line per second when a "
        "value changes. bump_free is the unallocated heap; listed_free is "
        "freed memory held by size classes (reusable only by the same size). "
        "classes lists size:free_blocks, L = exact large class.\n"
    );
    if(!RawHeapMonitor_Write(&file, length))
        goto done;
    logged += length;

    u32 lastClassBump = 0xFFFFFFFF;
    while(!preTerminationRequested && logged < RAW_HEAP_LOG_LIMIT)
    {
        svcSleepThread(1000 * 1000 * 1000LL);
        if(R_FAILED(PxiTraceClient_RawImageQueries(
               RAWIMG_ACTION_QUERY_SOURCE_STATS, rawHeapStatIds, rawHeapStats,
               RAWIMG_SOURCE_STAT_COUNT)))
            continue;
        if(memcmp(rawHeapStats, rawHeapLastStats, sizeof(rawHeapStats)) == 0)
            continue;
        memcpy(rawHeapLastStats, rawHeapStats, sizeof(rawHeapStats));

        u32 ms = (u32)(svcGetSystemTick() / (SYSCLOCK_ARM11 / 1000));
        length = sprintf(
            rawHeapLine,
            "t=%lu bump_free=%lu listed_free=%lu large_classes=%lu open=%lu "
            "peak=%lu opens=%lu closes=%lu evictions=%lu ncch_released=%lu "
            "cached_reads=%lu transient_reads=%lu\n",
            ms, rawHeapStats[STAT_BUMP_FREE], rawHeapStats[STAT_LISTED_FREE],
            rawHeapStats[STAT_LARGE_CLASSES], rawHeapStats[STAT_OPEN_NOW],
            rawHeapStats[STAT_PEAK_OPEN], rawHeapStats[STAT_OPENS],
            rawHeapStats[STAT_CLOSES], rawHeapStats[STAT_EVICTIONS],
            rawHeapStats[STAT_NCCH_RELEASED], rawHeapStats[STAT_CACHED_READS],
            rawHeapStats[STAT_TRANSIENT_READS]
        );
        if(!RawHeapMonitor_Write(&file, length))
            break;
        logged += length;

        u32 bump = rawHeapStats[STAT_BUMP_FREE];
        if(lastClassBump != 0xFFFFFFFF && bump + RAW_HEAP_CLASS_STEP > lastClassBump)
            continue;
        if(R_FAILED(PxiTraceClient_RawImageQueries(
               RAWIMG_ACTION_QUERY_HEAP_CLASS, rawHeapClassIds, rawHeapClasses,
               RAWIMG_HEAP_CLASS_COUNT)))
            continue;
        lastClassBump = bump;
        length = RawHeapMonitor_FormatClasses(ms);
        if(!RawHeapMonitor_Write(&file, length))
            break;
        logged += length;
    }

done:
    IFile_Close(&file);
}

void RawHeapMonitor_Start(void)
{
    MyThread_Create(&rawHeapMonitorThread, RawHeapMonitor_Main,
                    rawHeapMonitorStack, sizeof(rawHeapMonitorStack), 59,
                    CORE_SYSTEM);
}
