#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define RAW_SOURCE_HOST_TEST 1
#include "../source/raw_source_runtime.c"

#define MOCK_OUTERS 8
#define CONTAINER_SIZE 0x4000
#define NCCH_OFFSET 0x200
#define NCCH_SIZE 0x1000
#define TEST_SOURCES 6

typedef struct {
    uintptr_t *vtable;
    uint64_t size;
    int open;
} MockOuter;

static uintptr_t backend[0x4c / 4];
static uintptr_t outerVtable[0x3c / 4 + 1];
static MockOuter captureOuter;
static MockOuter outers[MOCK_OUTERS];
// Starts with the same header as the official 0x400-byte path object.
typedef struct {
    uint32_t refs;
    uint16_t *buffer;
    uint32_t length;
    uint16_t text[0x100];
    int created;
} MockPath;
_Static_assert(offsetof(MockPath, buffer) == offsetof(RawPathHeader, text) &&
               offsetof(MockPath, length) == offsetof(RawPathHeader, length),
               "mock path header");

static const char pathAscii[] = "/games/raw.3ds";
static uint8_t arena[RAW_SOURCE_MAX_ENTRIES * sizeof(RawSource) + 0x1000];
static size_t arenaUsed;
static size_t catalogSize;
static MockPath capturedPath;
static MockPath createdPaths[4];
static unsigned livePaths;
static unsigned opens;
static unsigned closes;
static unsigned reads;
static unsigned activeFiles;
static unsigned maxActiveFiles;
static int32_t openResult;
static int32_t getSizeResult;
static uint64_t openedSize = CONTAINER_SIZE;
static int32_t readResult;
static void (*duringRead)(void);

static void *mockAllocate(size_t size)
{
    // The first allocation is the catalog; later ones are path copies.
    if(catalogSize == 0)
        catalogSize = size;
    else
        assert(size == (sizeof(pathAscii)) * sizeof(uint16_t));
    size = (size + 7) & ~(size_t)7;
    assert(arenaUsed + size <= sizeof(arena));
    void *block = arena + arenaUsed;
    memset(block, 0xCC, size);
    arenaUsed += size;
    return block;
}

static int pathMatches(const MockPath *path)
{
    if(path->length != sizeof(pathAscii) - 1)
        return 0;
    for(uint32_t i = 0; i <= path->length; i++)
        if(path->buffer[i] != (uint16_t)pathAscii[i])
            return 0;
    return 1;
}

static int32_t mockGetSize(void *object, uint64_t *size)
{
    if(getSizeResult < 0)
        return getSizeResult;
    *size = ((MockOuter *)object)->size;
    return 0;
}

static int32_t mockRead(void *object, uint32_t *bytesRead, uint64_t offset,
                        void *buffer, uint32_t bufferOffset, uint32_t length)
{
    assert(((MockOuter *)object)->open);
    assert(offset == NCCH_OFFSET + 0x30);
    assert(bufferOffset == 4);
    assert(buffer != NULL);
    reads++;
    if(duringRead != NULL)
        duringRead();
    if(readResult < 0)
        return readResult;
    *bytesRead = length;
    return 0;
}

static int32_t mockOpen(void *context, void **result, uint32_t arg2,
                        void **path, uint32_t arg4, uint32_t flags,
                        uint32_t attributes)
{
    assert(context == (void *)0x87654321);
    assert(arg2 == 0x22);
    assert(path != NULL && *path != NULL);
    MockPath *openPath = *path;
    assert(openPath->created && openPath->refs == 1 && pathMatches(openPath));
    assert(capturedPath.refs == 0);
    assert(arg4 == 0x44);
    assert(flags == 1);
    assert(attributes == 0x66);
    if(openResult < 0)
        return openResult;
    for(unsigned i = 0; i < MOCK_OUTERS; i++)
    {
        if(outers[i].open)
            continue;
        outers[i].vtable = outerVtable;
        outers[i].size = openedSize;
        outers[i].open = 1;
        opens++;
        if(++activeFiles > maxActiveFiles)
            maxActiveFiles = activeFiles;
        *result = &outers[i];
        return 0;
    }
    assert(!"mock outer pool exhausted");
    return -1;
}

static void mockClose(void *context, void *object)
{
    MockOuter *outer = object;
    assert(context == (void *)0x87654321);
    assert(outer >= outers && outer < outers + MOCK_OUTERS && outer->open);
    outer->open = 0;
    closes++;
    activeFiles--;
}

static void mockPathRetain(void **destination, void **source)
{
    assert(source != NULL && *source == &capturedPath);
    *destination = *source;
    capturedPath.refs++;
}

static void mockPathRelease(void **holder)
{
    assert(holder != NULL && *holder != NULL);
    MockPath *path = *holder;
    assert(path->refs != 0);
    if(--path->refs == 0 && path->created)
    {
        path->created = 0;
        livePaths--;
    }
}

static void mockPathCreate(void **holder, const uint16_t *text)
{
    for(unsigned i = 0; i < sizeof(createdPaths) / sizeof(createdPaths[0]); i++)
    {
        MockPath *path = &createdPaths[i];
        if(path->created)
            continue;
        memset(path, 0, sizeof(*path));
        path->refs = 1;
        path->created = 1;
        path->buffer = path->text;
        while(text[path->length] != 0)
        {
            path->text[path->length] = text[path->length];
            path->length++;
        }
        livePaths++;
        *holder = path;
        return;
    }
    *holder = NULL;
}

static void mockLock(uintptr_t *guard, uint32_t *lock)
{
    assert(lock != NULL);
    guard[0] = 0xAAAAAAAA;
    guard[1] = 0xBBBBBBBB;
}

static void mockUnlock(uintptr_t *guard)
{
    assert(guard[0] == 0xAAAAAAAA);
    assert(guard[1] == 0xBBBBBBBB);
}

static int32_t control(uint32_t action, uint32_t offset, uint32_t size,
                       uint32_t titleLow, uint32_t titleHigh)
{
    uint32_t command[8] = {0};
    command[1] = action;
    command[2] = offset;
    command[4] = size;
    command[6] = titleLow;
    command[7] = titleHigh;
    rawSourceCommand(command);
    assert(command[0] == 0x00450040);
    return (int32_t)command[1];
}

static void capturePathOf(MockPath *path)
{
    uintptr_t stack[0x6c / 4] = {0};
    void *pathOwner = path;
    stack[0x44 / 4] = 0x22;
    stack[0x48 / 4] = (uintptr_t)&pathOwner;
    stack[0x60 / 4] = 0x44;
    stack[0x64 / 4] = 1;
    stack[0x68 / 4] = 0x66;
    rawSourceCapture(&captureOuter, (void *)0x87654321, stack);
}

static void capturePath(void)
{
    capturePathOf(&capturedPath);
}

static void configureSource(uint32_t titleLow)
{
    assert(control(RAW_SOURCE_ARM, 0, 0, 0, 0) == 0);
    capturePath();
    assert(control(RAW_SOURCE_CONFIGURE, NCCH_OFFSET, NCCH_SIZE,
                   titleLow, 0x00040000) == 0);
}

static RawSource *sourceFor(uint32_t titleLow)
{
    for(uint32_t i = 0; i < count; i++)
        if(sources[i].titleLow == titleLow)
            return &sources[i];
    assert(!"unknown source");
    return NULL;
}

static int32_t readSource(uint32_t titleLow)
{
    uint8_t buffer[32] = {0};
    uint32_t bytesRead = 99;
    int32_t result = rawSourceRead(&sourceFor(titleLow)->view, &bytesRead,
                                   0x30, buffer, 4, sizeof(buffer));
    assert(result < 0 ? bytesRead == 0 : bytesRead == sizeof(buffer));
    return result;
}

static int isOpen(uint32_t titleLow)
{
    return sourceFor(titleLow)->outer != NULL;
}

typedef struct {
    uintptr_t *vtable;
    uint32_t unused;
    void *backing;
} MockNcch;

static uintptr_t factoryVtable[4];
static uintptr_t ncchVtable[2];
static void *expectedReleaseFactory;
static unsigned factoryReleases, ncchDeletes;
static unsigned eventOrder, releaseOrder, deleteOrder;

static void mockFactoryRelease(void *factory, void *backing)
{
    assert(factory == expectedReleaseFactory);
    assert(backing == (void *)0x5A5A5A5A);
    factoryReleases++;
    releaseOrder = ++eventOrder;
}

static void mockNcchDelete(void *ncch)
{
    assert(((MockNcch *)ncch)->vtable == ncchVtable);
    ncchDeletes++;
    deleteOrder = ++eventOrder;
}

static uint32_t nestedTitles[RAW_SOURCE_MAX_OPEN + 1];
static unsigned nestedDepth;
static unsigned transientDuringNest;

static void readNextNested(void)
{
    if(nestedDepth + 1 >= sizeof(nestedTitles) / sizeof(nestedTitles[0]))
    {
        // Every cached file has a read in flight, so the last read must use a
        // transient file and still respect the cache bound afterwards.
        transientDuringNest = activeFiles;
        return;
    }
    assert(readSource(nestedTitles[++nestedDepth]) == 0);
}

int main(void)
{
    capturedPath.buffer = capturedPath.text;
    capturedPath.length = sizeof(pathAscii) - 1;
    for(uint32_t i = 0; i < sizeof(pathAscii); i++)
        capturedPath.text[i] = (uint16_t)pathAscii[i];
    memset(backend, 0, sizeof(backend));
    memset(outerVtable, 0, sizeof(outerVtable));
    outerVtable[0x10 / 4] = (uintptr_t)mockGetSize;
    outerVtable[0x38 / 4] = (uintptr_t)mockRead;
    captureOuter.vtable = outerVtable;
    captureOuter.size = CONTAINER_SIZE;
    backend[1] = (uintptr_t)0x11111111;
    backend[0x44 / 4] = (uintptr_t)0x22222222;

    factoryVtable[3] = (uintptr_t)mockFactoryRelease;
    ncchVtable[1] = (uintptr_t)mockNcchDelete;

    RawSourceApi testApi = {
        .backend = backend,
        .factoryVtable = factoryVtable,
        .allocate = mockAllocate,
        .open = mockOpen,
        .close = mockClose,
        .pathRetain = mockPathRetain,
        .pathRelease = mockPathRelease,
        .pathCreate = mockPathCreate,
        .lock = mockLock,
        .unlock = mockUnlock,
    };
    rawSourceInitialize(&testApi);

    assert(control(RAW_SOURCE_QUERY_CAPABILITIES, 0, 0, 0, 0) ==
           (int32_t)RAW_SOURCE_CAPABILITIES);
    assert(control(RAW_SOURCE_BEGIN, TEST_SOURCES, 0, 0, 0) == 0);

    // An unarmed capture hook must ignore unrelated SD opens.
    capturePath();
    assert(capturedPath.refs == 0 && capture.outer == NULL);

    // Even while armed, non-/games/ SD opens from other processes must be
    // ignored so a quickly-closed file cannot leave a dangling capture.outer.
    static const char otherAscii[] = "/Nintendo 3DS/title.db";
    MockPath otherPath = {0};
    otherPath.buffer = otherPath.text;
    otherPath.length = sizeof(otherAscii) - 1;
    for(uint32_t i = 0; i < sizeof(otherAscii); i++)
        otherPath.text[i] = (uint16_t)otherAscii[i];
    assert(control(RAW_SOURCE_ARM, 0, 0, 0, 0) == 0);
    capturePathOf(&otherPath);
    assert(otherPath.refs == 0 && capture.outer == NULL);
    assert(control(RAW_SOURCE_CANCEL, 0, 0, 0, 0) == 0);

    // The 0x400-byte path object is copied and released during configure.
    configureSource(1);
    assert(capturedPath.refs == 0);
    assert(catalogSize == TEST_SOURCES * sizeof(RawSource));
    assert(control(RAW_SOURCE_DROP_LAST, 0, 0, 0, 0) == 0);

    configureSource(1);
    assert(control(RAW_SOURCE_CONFIGURE, NCCH_OFFSET, NCCH_SIZE,
                   1, 0x00040000) == RAW_ERROR);
    assert(control(RAW_SOURCE_ABORT, 0, 0, 0, 0) == 0);
    assert(capturedPath.refs == 0);

    for(uint32_t title = 1; title <= TEST_SOURCES; title++)
        configureSource(title);
    assert(capturedPath.refs == 0);
    // BEGIN sized the catalog; one more entry does not fit.
    assert(control(RAW_SOURCE_ARM, 0, 0, 0, 0) == 0);
    capturePath();
    assert(capturedPath.refs == 1);
    assert(control(RAW_SOURCE_CONFIGURE, NCCH_OFFSET, NCCH_SIZE,
                   TEST_SOURCES + 1, 0x00040000) == RAW_ERROR);
    assert(control(RAW_SOURCE_CANCEL, 0, 0, 0, 0) == 0);
    assert(capturedPath.refs == 0);
    for(uint32_t title = 1; title <= TEST_SOURCES; title++)
        assert(sourceFor(title)->pathText[sizeof(pathAscii) - 1] == 0 &&
               sourceFor(title)->pathText[0] == '/');
    assert(control(RAW_SOURCE_COMMIT, 0, 0, 0, 0) == 0);
    assert((RawSource *)backend[0x2c / 4] == sourceFor(TEST_SOURCES));
    assert(control(RAW_SOURCE_ARM, 0, 0, 0, 0) == RAW_ERROR);
    assert(control(RAW_SOURCE_ABORT, 0, 0, 0, 0) == RAW_BUSY);
    assert(activeFiles == 0);

    // The first read opens the ROM once; later reads reuse that SD object.
    // Each open builds a temporary path object and releases it afterwards.
    assert(readSource(1) == 0);
    assert(opens == 1 && closes == 0 && activeFiles == 1 && isOpen(1));
    assert(livePaths == 0);
    for(unsigned i = 0; i < 100; i++)
        assert(readSource(1) == 0);
    assert(opens == 1 && closes == 0 && reads == 101);

    assert(readSource(2) == 0);
    assert(opens == 2 && activeFiles == RAW_SOURCE_MAX_OPEN);

    // A third ROM evicts the least recently used idle file, never more.
    assert(readSource(3) == 0);
    assert(opens == 3 && closes == 1 && activeFiles == RAW_SOURCE_MAX_OPEN);
    assert(!isOpen(1) && isOpen(2) && isOpen(3));

    assert(readSource(2) == 0);
    assert(readSource(4) == 0);
    assert(!isOpen(3) && isOpen(2) && isOpen(4));
    assert(opens == 4 && closes == 2 && activeFiles == RAW_SOURCE_MAX_OPEN);

    // The running game's file is reopened once after HOME browses other ROMs.
    assert(readSource(1) == 0);
    assert(readSource(1) == 0);
    assert(opens == 5 && closes == 3 && isOpen(1) && !isOpen(2));
    assert(livePaths == 0);

    // With a read in flight on every cached file, an extra ROM is read through
    // a temporary file instead of evicting a busy one.
    nestedTitles[0] = 1;
    nestedTitles[1] = 4;
    nestedTitles[2] = 3;
    nestedDepth = 0;
    duringRead = readNextNested;
    assert(readSource(nestedTitles[0]) == 0);
    duringRead = NULL;
    assert(transientDuringNest == RAW_SOURCE_MAX_OPEN + 1);
    assert(activeFiles == RAW_SOURCE_MAX_OPEN && !isOpen(3));
    assert(isOpen(1) && isOpen(4));
    assert(livePaths == 0);
    for(uint32_t title = 1; title <= TEST_SOURCES; title++)
        assert(sourceFor(title)->readers == 0);

    // Failed opens and size mismatches are never cached.
    unsigned opensBefore = opens, closesBefore = closes;
    openResult = RAW_ERROR;
    assert(readSource(2) == RAW_ERROR);
    openResult = 0;
    assert(!isOpen(2) && opens == opensBefore);
    assert(livePaths == 0);

    getSizeResult = RAW_ERROR;
    assert(readSource(2) == RAW_ERROR);
    getSizeResult = 0;
    openedSize = CONTAINER_SIZE + 1;
    assert(readSource(2) == RAW_ERROR);
    openedSize = CONTAINER_SIZE;
    assert(!isOpen(2) && opens == opensBefore + 2);
    assert(livePaths == 0);
    // Only the first failed attempt found the cache full and evicted a file.
    assert(closes == closesBefore + 3);
    assert(activeFiles == RAW_SOURCE_MAX_OPEN - 1);

    // A failed read keeps the healthy cached file.
    assert(readSource(6) == 0);
    readResult = RAW_ERROR;
    assert(readSource(6) == RAW_ERROR);
    readResult = 0;
    assert(isOpen(6) && sourceFor(6)->readers == 0);

    uint8_t buffer[1];
    uint32_t bytesRead = 0;
    assert(rawSourceRead(&sourceFor(6)->view, &bytesRead, NCCH_SIZE,
                         buffer, 0, 1) == RAW_ERROR);

    assert(activeFiles <= RAW_SOURCE_MAX_OPEN);
    assert(maxActiveFiles == RAW_SOURCE_MAX_OPEN + 1);
    assert(control(RAW_SOURCE_QUERY_STATS, RAW_SOURCE_STAT_TRANSIENT_READS,
                   0, 0, 0) == 1);
    assert(control(RAW_SOURCE_QUERY_STATS, RAW_SOURCE_STAT_OPENS, 0, 0, 0) ==
           (int32_t)opens);
    assert(control(RAW_SOURCE_QUERY_STATS, RAW_SOURCE_STAT_CLOSES, 0, 0, 0) ==
           (int32_t)closes);
    assert(control(RAW_SOURCE_QUERY_STATS, RAW_SOURCE_STAT_OPEN_NOW, 0, 0, 0) ==
           (int32_t)activeFiles);
    assert(control(RAW_SOURCE_QUERY_STATS, RAW_SOURCE_STAT_PEAK_OPEN, 0, 0, 0) ==
           (int32_t)RAW_SOURCE_MAX_OPEN);
    assert(control(RAW_SOURCE_QUERY_STATS, 99, 0, 0, 0) == RAW_ERROR);

    // A parsed NCCH returned to a permanent raw factory is released instead
    // of being cached; official factories keep their normal one-slot cache.
    MockNcch ncch = { ncchVtable, 0, (void *)0x5A5A5A5A };
    RawFactory *rawFactory = &sourceFor(2)->factory;
    expectedReleaseFactory = rawFactory;
    rawSourceReturnNcch(rawFactory, &ncch);
    assert(factoryReleases == 1 && ncchDeletes == 1);
    assert(releaseOrder < deleteOrder);
    assert(rawFactory->cachedNcch == NULL);
    assert(control(RAW_SOURCE_QUERY_STATS, RAW_SOURCE_STAT_NCCH_RELEASED,
                   0, 0, 0) == 1);

    RawFactory officialFactory = { .vtable = (void *)0x44444444 };
    rawSourceReturnNcch(&officialFactory, &ncch);
    assert(officialFactory.cachedNcch == &ncch);
    assert(factoryReleases == 1 && ncchDeletes == 1);

    // Heap diagnostics are unavailable until the installer verified them.
    assert(control(RAW_SOURCE_QUERY_STATS, RAW_SOURCE_STAT_HEAP_BUMP_FREE,
                   0, 0, 0) == RAW_ERROR);
    assert(control(RAW_SOURCE_QUERY_HEAP_CLASS, 0, 0, 0, 0) == RAW_ERROR);

    static uintptr_t heapArena[256];
    static uintptr_t heapObject[7];
    static uintptr_t classTable[0xb0 / 4 + 64];
    uintptr_t arenaBase = (uintptr_t)heapArena;
    heapObject[0x0c / 4] = arenaBase + 0x100;        // low cursor
    heapObject[0x10 / 4] = arenaBase + 0x340;        // high cursor
    heapObject[0x14 / 4] = arenaBase;
    heapObject[0x18 / 4] = arenaBase + sizeof(heapArena);
    // Class 0x10: two free blocks.  Class 0xA0: one block whose link leaves
    // the heap and must stop the walk.  Large class 0x800: one block.
    heapArena[0] = (uintptr_t)&heapArena[4];
    heapArena[4] = 0;
    classTable[1] = (uintptr_t)&heapArena[0];
    heapArena[8] = 0x12345678;
    classTable[0x40 / 4] = (uintptr_t)&heapArena[8];
    classTable[0xb0 / 4] = 0x800;
    classTable[0xb0 / 4 + 1] = (uintptr_t)&heapArena[12];
    heapArena[12] = 0;
    api.heap = heapObject;
    api.heapClasses = classTable;

    assert(control(RAW_SOURCE_QUERY_STATS, RAW_SOURCE_STAT_HEAP_BUMP_FREE,
                   0, 0, 0) == 0x240);
    assert(control(RAW_SOURCE_QUERY_STATS, RAW_SOURCE_STAT_HEAP_LISTED_FREE,
                   0, 0, 0) == 2 * 0x10 + 0xa0 + 0x800);
    assert(control(RAW_SOURCE_QUERY_STATS, RAW_SOURCE_STAT_HEAP_LARGE_CLASSES,
                   0, 0, 0) == 1);
    assert(control(RAW_SOURCE_QUERY_HEAP_CLASS, 1, 0, 0, 0) ==
           (int32_t)((0x10 / 8) << 16 | 2));
    assert(control(RAW_SOURCE_QUERY_HEAP_CLASS, 16, 0, 0, 0) ==
           (int32_t)((0xa0 / 8) << 16 | 1));
    assert(control(RAW_SOURCE_QUERY_HEAP_CLASS, 44, 0, 0, 0) ==
           (int32_t)((0x800 / 8) << 16 | 1));
    assert(control(RAW_SOURCE_QUERY_HEAP_CLASS, 45, 0, 0, 0) == 0);
    assert(control(RAW_SOURCE_QUERY_HEAP_CLASS, RAW_SOURCE_HEAP_CLASSES,
                   0, 0, 0) == RAW_ERROR);
    return 0;
}
