// SPDX-License-Identifier: GPL-3.0-or-later
// ROM source catalog. Runtime code/data must remain resident after FIRM launch.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RAW_SOURCE_CAPABILITIES 0x524C0001U
#define RAW_SOURCE_MAX_ENTRIES 32U
#define RAW_SOURCE_REPLACE_SLOTS 16U
// Every open SD file keeps Process9 heap objects alive, and that ~86 KiB heap
// is shared with the whole system: keep the running game plus one metadata
// source open at most.
#define RAW_SOURCE_MAX_OPEN 2U

enum {
    RAW_SOURCE_STATUS = 0,
    RAW_SOURCE_ARM = 1,
    RAW_SOURCE_CONFIGURE = 2,
    RAW_SOURCE_CANCEL = 4,
    RAW_SOURCE_QUERY_CAPABILITIES = 5,
    RAW_SOURCE_BEGIN = 6,           // command[2]: number of entries to stage
    RAW_SOURCE_COMMIT = 7,
    RAW_SOURCE_ABORT = 8,
    RAW_SOURCE_DROP_LAST = 9,
    RAW_SOURCE_REPLACE = 10,
    RAW_SOURCE_QUERY_STATS = 12,
    RAW_SOURCE_QUERY_HEAP_CLASS = 13,
    RAW_SOURCE_QUERY_ENTRY = 14,
};

// Process9 heap free lists: 16 classes of 8..0x80 bytes, 28 classes of
// 0xA0..0x400 bytes, then 32 exact-size classes for larger blocks.
#define RAW_SOURCE_HEAP_CLASSES (16U + 28U + 32U)

enum {
    RAW_SOURCE_STAT_CACHED_READS,
    RAW_SOURCE_STAT_TRANSIENT_READS,
    RAW_SOURCE_STAT_OPENS,
    RAW_SOURCE_STAT_CLOSES,
    RAW_SOURCE_STAT_EVICTIONS,
    RAW_SOURCE_STAT_OPEN_NOW,
    RAW_SOURCE_STAT_PEAK_OPEN,
    RAW_SOURCE_STAT_NCCH_RELEASED,
    RAW_SOURCE_STAT_HEAP_BUMP_FREE,
    RAW_SOURCE_STAT_HEAP_LISTED_FREE,
    RAW_SOURCE_STAT_HEAP_LARGE_CLASSES,
    RAW_SOURCE_STAT_REPLACEMENTS,
};

typedef struct {
    uintptr_t *backend;
    const void *factoryVtable;
    void *(*allocate)(size_t);
    int32_t (*open)(void *, void **, uint32_t, void **, uint32_t, uint32_t, uint32_t);
    void (*close)(void *, void *);
    void (*pathRetain)(void **, void **);
    void (*pathRelease)(void **);
    void (*pathCreate)(void **, const uint16_t *);
    void (*lock)(uintptr_t *, uint32_t *);
    void (*unlock)(uintptr_t *);
    // Diagnostics only; NULL when the heap layout could not be verified.
    const volatile uintptr_t *heap;
    const volatile uintptr_t *heapClasses;
} RawSourceApi;

// Called only by the boot-time installer, before Process9 starts.
void rawSourceInitialize(const RawSourceApi *api);
void rawSourceCommand(uint32_t *command);
void rawSourceCapture(void *outer, void *context, const uintptr_t *originalStack);
int32_t rawSourceRead(void *view, uint32_t *bytesRead, uint64_t offset,
                      void *buffer, uint32_t bufferOffset, uint32_t length);
void rawSourceReturnNcch(void *factory, void *ncch);

extern const uint8_t rawSourceCommandBridge[], rawSourceCaptureBridge[];
extern const uint8_t rawSourceNcchReturnBridge[];
