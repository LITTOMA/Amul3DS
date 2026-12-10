// SPDX-License-Identifier: GPL-3.0-or-later
#include "raw_source.h"

#define RAW_ERROR ((int32_t)0xD9004586U)
#define RAW_BUSY ((int32_t)0xD9004589U)

typedef struct {
    const void *vtable;
    uint32_t unused[2];
    void *cachedNcch;
    uint32_t lock[3];
} RawFactory;

typedef struct {
    const void *vtable;
    uint32_t unused[2];
    uint32_t offset, size, reserved;
    uintptr_t specialRead, continuation;
    void *outer; // Always NULL: never borrow a Rosalina-owned file object.
} RawView;

typedef struct RawSource {
    struct RawSource *next;
    uint32_t titleLow, titleHigh;
    RawFactory factory;
    RawView view;
    void *context;
    uint16_t *pathText;
    uint32_t arg2, arg4, attributes;
    uint64_t containerSize;
    void *outer;
    uint32_t readers;
    uint32_t lastUse;
    uint32_t opens;
} RawSource;

// Header of the official 0x400-byte shared path object.
typedef struct {
    uint32_t references;
    const uint16_t *text;
    uint32_t length;
} RawPathHeader;

#ifndef RAW_SOURCE_HOST_TEST
_Static_assert(offsetof(RawPathHeader, text) == 4 &&
               offsetof(RawPathHeader, length) == 8, "path object ABI");
_Static_assert(offsetof(RawSource, factory) == 0x0c, "factory ABI");
_Static_assert(sizeof(RawFactory) == 0x1c, "factory size ABI");
_Static_assert(offsetof(RawSource, view) == 0x28, "RawFile ABI");
_Static_assert(sizeof(RawView) == 0x24, "RawFile size ABI");
#endif

typedef int32_t (*RawGetSizeMethod)(void *, uint64_t *);
typedef int32_t (*RawReadMethod)(void *, uint32_t *, uint64_t, void *,
                                 uint32_t, uint32_t);

static RawSourceApi api;
static uint32_t sourceLock[3];
static RawSource *sources;
static uint32_t count, capacity, allocated, openSources, useClock;
static bool armed, published;
static volatile uint32_t cachedReads, transientReads;
static volatile uint32_t openCount, closeCount, evictionCount, peakOpen;
static volatile uint32_t ncchReleased, replacementCount;
static struct {
    void *outer, *context, *path;
    uint32_t arg2, arg4, attributes;
} capture;

typedef uintptr_t RawLockGuard[2];

static void clearWords(void *memory, size_t size)
{
    // Do not call bootloader memset: its ARM9-RAM code is overwritten by FIRM.
    volatile uint8_t *p = memory;
    while(size--) *p++ = 0;
}

void rawSourceInitialize(const RawSourceApi *newApi)
{
    api = *newApi;
    sourceLock[0] = 1;
    sourceLock[1] = UINT32_MAX;
    sourceLock[2] = 0;
    sources = NULL;
    count = openSources = useClock = allocated = 0;
    capacity = RAW_SOURCE_MAX_ENTRIES;
    armed = published = false;
    cachedReads = transientReads = 0;
    openCount = closeCount = evictionCount = peakOpen = 0;
    ncchReleased = replacementCount = 0;
    clearWords(&capture, sizeof(capture));
}

// Replaces the store in InstalledTitleState's NCCH return path, which runs
// with the factory lock held.  Official factories are destroyed with their
// title state, but raw factories are permanent: caching here would pin one
// parsed NCCH per catalog title in Process9's ~86 KiB heap.
void rawSourceReturnNcch(void *factoryPointer, void *ncch)
{
    RawFactory *factory = factoryPointer;
    if(factory->vtable != api.factoryVtable)
    {
        factory->cachedNcch = ncch;
        return;
    }

    // Same order as the official cache flush: release the backing file, then
    // delete the NCCH object.
    const uintptr_t *factoryVtable = factory->vtable;
    ((void (*)(void *, void *))factoryVtable[0x0c / 4])(
        factory, ((void **)ncch)[0x08 / 4]);
    const uintptr_t *ncchVtable = *(const uintptr_t **)ncch;
    ((void (*)(void *))ncchVtable[0x04 / 4])(ncch);
    ncchReleased++;
}

static int32_t getOuterSize(void *outer, uint64_t *size)
{
    uintptr_t *vtable = *(uintptr_t **)outer;
    return ((RawGetSizeMethod)vtable[0x10 / 4])(outer, size);
}

static void closeOuter(RawSource *source, void *outer)
{
    // The official close also drops the filesystem-table reference.
    api.close(source->context, outer);
    closeCount++;
}

// The official shared path object is a 0x400-byte heap block, so it exists
// only for the duration of an open.  An open SD file does not reference it.
static int32_t openOuter(RawSource *source, void **outer)
{
    *outer = NULL;
    void *path = NULL;
    api.pathCreate(&path, source->pathText);
    if(path == NULL)
        return RAW_ERROR;
    int32_t result = api.open(source->context, outer, source->arg2, &path,
                              source->arg4, 1, source->attributes);
    api.pathRelease(&path);
    if(*outer == NULL)
        return result < 0 ? result : RAW_ERROR;
    openCount++;

    uint64_t size = 0;
    if(result >= 0)
        result = getOuterSize(*outer, &size);
    if(result >= 0 && size != source->containerSize)
        result = RAW_ERROR;
    if(result < 0)
    {
        closeOuter(source, *outer);
        *outer = NULL;
    }
    else
        source->opens++;
    return result;
}

static void evictLeastRecentlyUsed(void)
{
    RawSource *victim = NULL;
    for(uint32_t i = 0; i < count; ++i)
    {
        RawSource *source = &sources[i];
        if(source->outer != NULL && source->readers == 0 &&
           (victim == NULL || (int32_t)(source->lastUse - victim->lastUse) < 0))
            victim = source;
    }
    if(victim == NULL) return;

    closeOuter(victim, victim->outer);
    victim->outer = NULL;
    openSources--;
    evictionCount++;
}

static void cancelCapture(void)
{
    if(capture.path != NULL) api.pathRelease(&capture.path);
    clearWords(&capture, sizeof(capture));
    armed = false;
}

static void dropLast(void)
{
    RawSource *source = &sources[--count];
    if(source->outer != NULL)
    {
        closeOuter(source, source->outer);
        openSources--;
    }
    // pathText is not reclaimed: entries are dropped only when boot-time
    // preparation fails.
    clearWords(source, sizeof(*source));
}

static bool isRawGamesPath(const RawPathHeader *path)
{
    static const char prefix[] = "/games/";
    const uint16_t *text = path->text;
    if(text == NULL || path->length <= 7 || path->length > 0xfd)
        return false;
    for(uint32_t i = 0; i < 7; i++)
    {
        uint16_t c = text[i];
        if(c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
        if(c != (uint16_t)prefix[i])
            return false;
    }
    return true;
}

void rawSourceCapture(void *outer, void *context, const uintptr_t *stack)
{
    // Every SD open in Process9 passes through this hook.  Capture is armed
    // only while Rosalina opens a ROM under /games/ and must ignore unrelated
    // SD opens from other sysmodules/HOME (which may close and free `outer`
    // before configure() runs).
    if(!armed) return;

    RawLockGuard guard;
    api.lock(guard, sourceLock);
    if(armed && outer != NULL && capture.outer == NULL)
    {
        // Proven OpenSdFile prologue: stack[0x44/4]=arg2,
        // stack[0x48/4]=shared path owner. Retain NOW, not after its destructor.
        void **pathOwner = (void **)stack[0x48 / 4];
        if(pathOwner != NULL && *pathOwner != NULL && stack[0x64 / 4] == 1 &&
           isRawGamesPath((const RawPathHeader *)*pathOwner))
        {
            capture.outer = outer;
            capture.context = context;
            capture.arg2 = stack[0x44 / 4];
            capture.arg4 = stack[0x60 / 4];
            capture.attributes = stack[0x68 / 4];
            api.pathRetain(&capture.path, pathOwner);
        }
    }
    api.unlock(guard);
}

static bool utf16Matches(const uint16_t *stored, const uint16_t *text,
                         uint32_t length)
{
    if(stored == NULL) return false;
    for(uint32_t i = 0; i < length; i++)
        if(stored[i] != text[i])
            return false;
    return stored[length] == 0;
}

static uint16_t *findExistingPathText(const uint16_t *text, uint32_t length)
{
    for(uint32_t i = 0; i < count; i++)
        if(utf16Matches(sources[i].pathText, text, length))
            return sources[i].pathText;
    return NULL;
}

static int32_t initEntry(RawSource *source, const uint32_t *command,
                         uint64_t size)
{
    const RawPathHeader *capturedPath = capture.path;
    const uint16_t *text = capturedPath->text;
    uint32_t length = capturedPath->length;
    if(text == NULL || length == 0 || length > 0xfd)
        return RAW_ERROR;

    // Stored path strings live until reboot; reuse an identical path when
    // toggling back to a previously used variant to avoid Process9 heap churn.
    uint16_t *pathText = findExistingPathText(text, length);
    if(pathText == NULL)
    {
        pathText = api.allocate((length + 1) * sizeof(uint16_t));
        if(pathText == NULL) return RAW_ERROR;
        for(uint32_t i = 0; i < length; i++)
            pathText[i] = text[i];
        pathText[length] = 0;
    }

    source->titleLow = command[6];
    source->titleHigh = command[7];
    source->factory.vtable = api.factoryVtable;
    source->factory.lock[0] = 1;
    source->factory.lock[1] = UINT32_MAX;
    source->view.vtable = (void *)api.backend[1];
    source->view.offset = command[2];
    source->view.size = command[4];
    source->view.continuation = api.backend[0x44 / 4];
    source->context = capture.context;
    source->pathText = pathText;
    source->arg2 = capture.arg2;
    source->arg4 = capture.arg4;
    source->attributes = capture.attributes;
    source->containerSize = size;
    source->opens = 0;
    return 0;
}

static int32_t configure(const uint32_t *command)
{
    if(!armed || published || capture.outer == NULL || capture.path == NULL ||
       command[3] != 0 || command[5] != 0 || command[4] < 0x200 ||
       command[2] > UINT32_MAX - command[4] || count == capacity)
        return RAW_ERROR;

    for(uint32_t i = 0; i < count; ++i)
        if(sources[i].titleLow == command[6] && sources[i].titleHigh == command[7])
            return RAW_ERROR;

    // Configure is sent only after ARM11's OpenFile has returned success.
    // The captured outer is not fully constructed at the capture hook itself.
    uint64_t size = 0;
    int32_t result = getOuterSize(capture.outer, &size);
    if(result < 0) return result;
    if(size < (uint64_t)command[2] + command[4]) return RAW_ERROR;

    if(sources == NULL)
    {
        uint32_t totalSlots = capacity + RAW_SOURCE_REPLACE_SLOTS;
        sources = api.allocate(totalSlots * sizeof(*sources));
        if(sources == NULL) return RAW_ERROR;
        allocated = totalSlots;
        clearWords(sources, totalSlots * sizeof(*sources));
    }

    RawSource *source = &sources[count];
    result = initEntry(source, command, size);
    if(result < 0) return result;
    source->next = count == 0 ? NULL : &sources[count - 1];
    ++count;
    cancelCapture(); // Also releases the captured 0x400-byte path object.
    return 0;
}

static int32_t replace(const uint32_t *command)
{
    if(!armed || !published || sources == NULL || capture.outer == NULL ||
       capture.path == NULL || command[5] != 0 || command[4] < 0x200 ||
       command[2] > UINT32_MAX - command[4] || count >= allocated)
        return RAW_ERROR;

    RawSource *head = (RawSource *)api.backend[0x2c / 4];
    RawSource *existing = NULL;
    for(RawSource *cursor = head; cursor != NULL; cursor = cursor->next)
        if(cursor->titleLow == command[6] && cursor->titleHigh == command[7])
        {
            existing = cursor;
            break;
        }
    if(existing == NULL)
        return RAW_ERROR;

    uint64_t size = 0;
    int32_t result = getOuterSize(capture.outer, &size);
    if(result < 0) return result;
    if(size != command[3] || size < (uint64_t)command[2] + command[4])
        return RAW_ERROR;

    RawSource *source = &sources[count];
    result = initEntry(source, command, size);
    if(result < 0) return result;

    source->next = head;
    __asm__ volatile("" ::: "memory");
    api.backend[0x2c / 4] = (uintptr_t)source;
    ++count;
    replacementCount++;
    if(existing->outer != NULL && existing->readers == 0)
    {
        closeOuter(existing, existing->outer);
        existing->outer = NULL;
        openSources--;
    }
    cancelCapture();
    return 0;
}

// Process9's global heap is a two-ended bump region (+0x0C low cursor, +0x10
// high cursor, +0x14 base, +0x18 end).  Freed blocks are pushed onto a list
// for their size class and are never returned to the bump region.
static bool heapClass(uint32_t index, uint32_t *size, uintptr_t *head)
{
    const volatile uintptr_t *table = api.heapClasses;
    if(table == NULL) return false;
    if(index < 16)
    {
        *size = 8 * (index + 1);
        *head = table[index];
        return true;
    }
    index -= 16;
    if(index < 28)
    {
        *size = 32 * (index + 5);
        *head = table[0x40 / 4 + index];
        return true;
    }
    index -= 28;
    if(index < 32)
    {
        *size = table[0xb0 / 4 + 2 * index];
        *head = table[0xb0 / 4 + 2 * index + 1];
        return true;
    }
    return false;
}

static uint32_t countFreeBlocks(uintptr_t node)
{
    // Other threads may push or pop concurrently; stay within the heap and
    // bound the walk so a stale link can only skew the count.
    uintptr_t base = api.heap[0x14 / 4], end = api.heap[0x18 / 4];
    uint32_t blocks = 0;
    while(node != 0 && blocks < 0xffff && node >= base && node < end &&
          (node & 3) == 0)
    {
        blocks++;
        node = *(const volatile uintptr_t *)node;
    }
    return blocks;
}

static int32_t queryHeapClass(uint32_t index)
{
    uint32_t size;
    uintptr_t head;
    if(api.heap == NULL || !heapClass(index, &size, &head))
        return RAW_ERROR;
    uint32_t units = size / 8 > 0x7fff ? 0x7fff : size / 8;
    return (int32_t)(units << 16 | countFreeBlocks(head));
}

static int32_t queryHeapTotals(uint32_t stat)
{
    if(api.heap == NULL) return RAW_ERROR;
    if(stat == RAW_SOURCE_STAT_HEAP_BUMP_FREE)
        return (int32_t)(api.heap[0x10 / 4] - api.heap[0x0c / 4]);

    uint32_t listed = 0, largeClasses = 0;
    for(uint32_t i = 0; i < RAW_SOURCE_HEAP_CLASSES; i++)
    {
        uint32_t size;
        uintptr_t head;
        if(!heapClass(i, &size, &head)) continue;
        if(i >= 16 + 28 && size != 0) largeClasses++;
        listed += size * countFreeBlocks(head);
    }
    return (int32_t)(stat == RAW_SOURCE_STAT_HEAP_LISTED_FREE ? listed :
                                                               largeClasses);
}

static int32_t queryStat(uint32_t index)
{
    switch(index)
    {
        case RAW_SOURCE_STAT_CACHED_READS: return cachedReads;
        case RAW_SOURCE_STAT_TRANSIENT_READS: return transientReads;
        case RAW_SOURCE_STAT_OPENS: return openCount;
        case RAW_SOURCE_STAT_CLOSES: return closeCount;
        case RAW_SOURCE_STAT_EVICTIONS: return evictionCount;
        case RAW_SOURCE_STAT_OPEN_NOW: return openSources;
        case RAW_SOURCE_STAT_PEAK_OPEN: return peakOpen;
        case RAW_SOURCE_STAT_NCCH_RELEASED: return ncchReleased;
        case RAW_SOURCE_STAT_HEAP_BUMP_FREE:
        case RAW_SOURCE_STAT_HEAP_LISTED_FREE:
        case RAW_SOURCE_STAT_HEAP_LARGE_CLASSES: return queryHeapTotals(index);
        case RAW_SOURCE_STAT_REPLACEMENTS: return replacementCount;
        default: return RAW_ERROR;
    }
}

void rawSourceCommand(uint32_t *command)
{
    RawLockGuard guard;
    api.lock(guard, sourceLock);
    int32_t result = RAW_ERROR;
    switch(command[1])
    {
        case RAW_SOURCE_STATUS: result = 0; break;
        case RAW_SOURCE_QUERY_CAPABILITIES: result = RAW_SOURCE_CAPABILITIES; break;
        case RAW_SOURCE_ARM:
            if(!armed) { armed = true; result = 0; }
            break;
        case RAW_SOURCE_CONFIGURE: result = configure(command); break;
        case RAW_SOURCE_REPLACE: result = replace(command); break;
        case RAW_SOURCE_CANCEL: cancelCapture(); result = 0; break;
        case RAW_SOURCE_BEGIN:
        case RAW_SOURCE_ABORT:
            if(published) { result = RAW_BUSY; break; }
            cancelCapture();
            while(count != 0) dropLast();
            if(command[1] == RAW_SOURCE_BEGIN)
            {
                // Size the catalog for exactly the images Rosalina found.
                capacity = command[2] == 0 || command[2] > RAW_SOURCE_MAX_ENTRIES ?
                           RAW_SOURCE_MAX_ENTRIES : command[2];
                if(sources != NULL)
                {
                    uint32_t maxCapacity = allocated > RAW_SOURCE_REPLACE_SLOTS ?
                                           allocated - RAW_SOURCE_REPLACE_SLOTS :
                                           allocated;
                    if(capacity > maxCapacity)
                        capacity = maxCapacity;
                }
            }
            result = 0;
            break;
        case RAW_SOURCE_DROP_LAST:
            if(!published && count != 0) { dropLast(); result = 0; }
            break;
        case RAW_SOURCE_COMMIT:
            if(!published && !armed && count != 0)
            {
                // Publication is one pointer store, after all entries are valid.
                api.backend[0x2c / 4] = (uintptr_t)&sources[count - 1];
                published = true;
                result = 0;
            }
            break;
        case RAW_SOURCE_QUERY_STATS: result = queryStat(command[2]); break;
        case RAW_SOURCE_QUERY_HEAP_CLASS: result = queryHeapClass(command[2]); break;
        case RAW_SOURCE_QUERY_ENTRY:
            result = sources != NULL && command[2] < count ?
                     (int32_t)sources[command[2]].opens : RAW_ERROR;
            break;
    }
    command[0] = 0x00450040;
    command[1] = result;
    api.unlock(guard);
}

int32_t rawSourceRead(void *viewPointer, uint32_t *bytesRead, uint64_t offset,
                      void *buffer, uint32_t bufferOffset, uint32_t length)
{
    RawView *view = viewPointer;
    RawSource *source = (RawSource *)((uint8_t *)view - offsetof(RawSource, view));
    *bytesRead = 0;
    if(offset > view->size || length > view->size - (uint32_t)offset)
        return RAW_ERROR;
    if(length == 0) return 0;

    RawLockGuard guard;
    api.lock(guard, sourceLock);
    void *outer = source->outer;
    bool cached = true;
    if(outer == NULL)
    {
        if(openSources >= RAW_SOURCE_MAX_OPEN)
            evictLeastRecentlyUsed();
        int32_t result = openOuter(source, &outer);
        if(result < 0)
        {
            api.unlock(guard);
            return result;
        }
        if(openSources < RAW_SOURCE_MAX_OPEN)
        {
            source->outer = outer;
            if(++openSources > peakOpen) peakOpen = openSources;
        }
        else
            cached = false; // Every cached file is in use by another read.
    }
    if(cached)
    {
        source->readers++;
        cachedReads++;
    }
    else
        transientReads++;
    source->lastUse = ++useClock;
    api.unlock(guard);

    // Never hold sourceLock across the SD read itself.  A cached outer cannot
    // be evicted while this read is counted in source->readers.
    uintptr_t *vtable = *(uintptr_t **)outer;
    int32_t result = ((RawReadMethod)vtable[0x38 / 4])(
        outer, bytesRead, offset + view->offset, buffer, bufferOffset, length);

    api.lock(guard, sourceLock);
    if(cached)
        source->readers--;
    else
        closeOuter(source, outer);
    api.unlock(guard);
    return result;
}
