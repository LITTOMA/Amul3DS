# Process9 SD outer-IFile lifetime (retail 11.17 O3DS)

This note records the ownership model recovered from the decrypted Process9
image loaded at `0x08028000`.  The raw Ghidra export is
`analysis/process9/ifile-lifetime.txt`; the repeatable read-only exporter is
`tools/ghidra/Process9IFileLifetime.java`.

## Result

The captured SD outer IFile does **not** contain a COM-style reference count,
and its vtable has no AddRef operation.  Its `vtable+4` method only frees the
12-byte outer wrapper.  The shared backing object's reference count belongs to
the enclosing filesystem context and is stored in a 36-entry table.

Consequently, copying the captured pointer, or copying its three words without
also acquiring a table reference, is unsafe.  When the ARM11 handle closes,
Process9 deletes that wrapper and decrements the table reference; if it was the
last reference, the copied wrapper's `inner` pointer becomes dangling.

An independent reference can be made, but it requires all of the following:

1. retain the filesystem context passed as `r0` to `0x08078EA0`;
2. allocate and copy a new 12-byte outer wrapper;
3. while holding the context lock at `context+0x268`, locate its table entry and
   increment the entry reference count;
4. release the clone with `0x08079C00(context, clone)`, not merely with the
   clone's `vtable+4` method.

## Object layout

```c
typedef struct SdOuterFile {
    const void *vtable;             // +0x00 = 0x08091FE0
    struct SdInnerFileState *inner; // +0x04
    uint32_t openFlags;             // +0x08; bit 1 gates mutating methods
} SdOuterFile;                       // sizeof = 0x0C

typedef struct SdInnerFileState {
    const void *vtable;             // +0x00 = 0x080919D8
    uint8_t unknown04[0x20];
    struct SdBackingFile *backing;  // +0x24
} SdInnerFileState;                  // sizeof = 0x28

typedef struct SdBackingFile {
    const void *vtable;             // +0x00 = 0x08090B28
    uint32_t unknown04;
    uint32_t unknown08;
    void *ownerContext;             // +0x0C
    void *openedObject;             // +0x10
    uint32_t unknown14;
    uint32_t tableKeyLo;            // +0x18
    uint32_t tableKeyHi;            // +0x1C
} SdBackingFile;                     // sizeof = 0x20

typedef struct SdFileTableEntry {
    uint32_t keyLo;                 // context + 0x28 + i*0x10
    uint32_t keyHi;                 // context + 0x2C + i*0x10
    uint32_t refCount;              // context + 0x30 + i*0x10
    SdInnerFileState *inner;        // context + 0x34 + i*0x10
} SdFileTableEntry;

typedef struct SdFileSystemContext {
    uint8_t unknown00[0x28];
    SdFileTableEntry files[36];     // +0x28 .. +0x267
    RecursiveLock fileTableLock;    // +0x268
    uint8_t unknownAfterLock[0x04];
} SdFileSystemContext;               // deleting destructor uses size 0x278
```

`0x080650C8` initializes `SdBackingFile` and obtains the two table keys at
`+0x18/+0x1C`.  The official close path reads exactly these fields before it
deletes the outer wrapper.

## Outer vtable `0x08091FE0`

| Slot | Target | Behaviour |
|---:|---:|---|
| `+0x04` | `0x0806EB18` | `sized_delete(this, 0x0C)` only |
| `+0x08` | `0x08064788` | forwards all arguments to `inner->vtable+0x08` |
| `+0x0C` | `0x0806EAB8` | requires `openFlags & 2`, then forwards to inner `+0x0C` |
| `+0x10` | `0x08064778` | forwards to inner `+0x10` |
| `+0x14` | `0x0806EB00` | requires `openFlags & 2`, then forwards to inner `+0x14` |
| `+0x18..+0x20` | `0` | unused |
| `+0x24` | `0x08064770` | forwards to inner `+0x24` |
| `+0x28` | `0x080646E6` | forwards to inner `+0x28` |
| `+0x2C` | `0` | unused |
| `+0x30` | `0x0806471C` | forwards to inner `+0x30` |
| `+0x34` | `0x0806473A` | forwards to inner `+0x34` |
| `+0x38` | `0x0806475C` | Read; forwards to inner `+0x38` |
| `+0x3C` | `0x0806EAD8` | requires `openFlags & 2`, then forwards to inner `+0x3C` |
| `+0x40` | `0x080646B0` | forwards to inner `+0x40` |
| `+0x44` | `0` | unused |
| `+0x48` | `0x080646BE` | forwards to inner `+0x48` |
| `+0x4C` | `0x080646F6` | forwards to inner `+0x4C` |

The confirmed Read ABI at `+0x38` is:

```c
Result Read(SdOuterFile *file, uint32_t *bytesRead,
            uint64_t offset, BufferObject destination,
            uint32_t destinationOffset, uint32_t size);
```

None of the non-null slots increments the filesystem table reference count.

## Construction and official reference counting

`0x08078EA0` is the SD OpenFile allocation/construction path.  Relevant
behaviour, omitting path resolution and error translation, is:

```c
Result OpenSdFile(SdFileSystemContext *context, SdOuterFile **out, /* ... */,
                  uint32_t openFlags, /* ... */)
{
    SdOuterFile *outer = operator_new(0x0C); // call at 0x08078F40
    outer->vtable = (void *)0x08091FE0;
    outer->inner = NULL;
    outer->openFlags = 0;

    lock(context->fileTableLock);
    int i = FindEntryByKeys(context, keyLo, keyHi); // 0x08078E28
    if (i >= 0) {
        context->files[i].refCount++;              // 0x08078F7E..82
    } else {
        SdInnerFileState *inner = CreateInnerState();
        i = RegisterEntry(context, keyLo, keyHi, inner); // 0x080797A0
        // RegisterEntry sets refCount = 1.
    }
    outer->inner = context->files[i].inner;
    outer->openFlags = openFlags;
    *out = outer;
    unlock(context->fileTableLock);
    return 0;
}
```

The existing hook at `0x08078F52` executes immediately after allocation and
initial vtable/zero initialization.  At that exact point `outer->inner` and
`outer->openFlags` have not yet been assigned.  It may capture the wrapper
address and `r7` (the filesystem context), but cloning must wait until the
official OpenFile call has returned successfully.

`0x08078E28` has the effective ABI:

```c
Result FindEntryByKeys(SdFileSystemContext *context, uint32_t *outIndex,
                       uint32_t keyLo, uint32_t keyHi);
```

It searches 36 entries and requires both a non-null `inner` and matching keys.
There is no standalone official AddRef function: the only normal increment is
the inline sequence at `0x08078F7E..0x08078F82`.

`0x08079B10` assumes the caller holds `context+0x268` and has the effective ABI:

```c
Result ReleaseEntryByKeys(SdFileSystemContext *context, uint32_t ignored,
                          uint32_t keyLo, uint32_t keyHi)
{
    uint32_t i;
    Result r = FindEntryByKeys(context, &i, keyLo, keyHi);
    if (R_FAILED(r)) return error;
    if (--context->files[i].refCount == 0) {
        DestroyRegisteredInnerFileState(context, context->files[i].inner);
        context->files[i].inner = NULL;
        context->files[i].refCount = 0;
    }
    return 0;
}
```

The `ignored` second register is overwritten before use.  Keys are passed in
`r2/r3`.

## Exact close operation

`0x08079C00` is the operation needed to release an independently acquired
outer clone.  Its effective ABI is:

```c
void CloseSdOuterFile(SdFileSystemContext *context, SdOuterFile *outer)
{
    SdBackingFile *backing = outer->inner->backing;
    uint32_t keyLo = backing->tableKeyLo;
    uint32_t keyHi = backing->tableKeyHi;

    outer->vtable->deletingDestructor(outer); // frees only the 0x0C wrapper

    lock(context->fileTableLock);             // context + 0x268
    ReleaseEntryByKeys(context, 0, keyLo, keyHi);
    unlock(context->fileTableLock);
}
```

The Thumb entry is `0x08079C01`.  It reads the keys before freeing the wrapper.
The zero-count destroy routine is `0x08035D26`; it closes/deletes the backing
object and then calls the inner object's `vtable+4` deleting destructor.

Calling only `outer->vtable+4` leaks a table reference.  Calling
`0x08079C00` for a clone whose table reference was never incremented causes an
under-release and can destroy a still-live inner object.

## Implementable independent-clone sequence

```c
Result AcquireSdOuterClone(SdFileSystemContext *context,
                           const SdOuterFile *original,
                           SdOuterFile **out)
{
    if (context == NULL || original == NULL || original->inner == NULL ||
        original->inner->backing == NULL)
        return INVALID_ARGUMENT;

    SdOuterFile *clone = operator_new(0x0C); // 0x0802B0CC
    if (clone == NULL)
        return OUT_OF_MEMORY;

    clone->vtable = original->vtable;
    clone->inner = original->inner;
    clone->openFlags = original->openFlags;

    uint32_t keyLo = clone->inner->backing->tableKeyLo;
    uint32_t keyHi = clone->inner->backing->tableKeyHi;
    uint32_t i;

    lock(context->fileTableLock);             // 0x08061BE0
    Result r = FindEntryByKeys(context, &i, keyLo, keyHi);
    if (R_SUCCEEDED(r))
        context->files[i].refCount++;         // same operation as 0x08078F7E
    unlock(context->fileTableLock);           // 0x08061C06

    if (R_FAILED(r)) {
        clone->vtable->deletingDestructor(clone);
        return r;
    }

    *out = clone;
    return 0;
}

void ReleaseSdOuterClone(RawSource *source, SdOuterFile *clone)
{
    CloseSdOuterFile(source->fileSystemContext, clone); // 0x08079C01
}
```

The increment must complete before the ARM11 IFile handle can close.  A
production implementation must additionally prove that the captured
`SdFileSystemContext` remains alive for the clone's full lifetime.  If the
context is not a mount-lifetime singleton, an outer clone alone does not pin
it; retaining the original ARM11-side archive/session or acquiring its owner
reference remains necessary until that ownership edge is recovered.

## NCCH source-factory adapter ownership

The official `NcchBackingFactory` vtable begins at `0x08091ED4`:

- Open `+0x08` -> `0x0806F840`
- Release `+0x0C` -> `0x0806F854`

The factory keeps its source at `factory+4`.  Both adapters substitute that
source as `r0` and preserve the remaining arguments:

```c
Result FactoryOpen(NcchBackingFactory *factory, IFile **out,
                   uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5)
{
    Source *source = factory->source;
    return source->vtable->Open(source, out, a2, a3, a4, a5);
}

void FactoryRelease(NcchBackingFactory *factory, IFile *file)
{
    Source *source = factory->source;
    source->vtable->Release(source, file);
}
```

`0x0806E068` transfers a successful Open result into the NCCH object at `+8`.
However, the NCCH object's `vtable+4` method at `0x0806E164` only performs
`sized_delete(ncch, 0x1A0)`; it does not release `ncch+8`.  In the official
path, `0x08057134` in the persistent factory lifetime invokes source Release
for the cached NCCH backing and then deletes the NCCH.

Therefore a direct path that creates a factory on the stack, calls
`0x0806E068`, discards the factory, and registers only the returned NCCH object
must not assume that archive close will call the backing IFile's `vtable+4`.
The raw source/factory must have an explicit persistent ownership and Release
edge.

## Open-file limit

`0x080797A0` registers a new backing file in the first free slot of the
36-entry table and returns `0xD860465A` when every slot is used;
`OpenSdFile` propagates that error.  The table is per SD filesystem context,
so it is shared by every SD user in the system (title databases, extdata,
saves, sysmodules and HOME Menu).  The original reboot-pinned design kept one
distinct ROM file open per catalog entry until reboot, so each additional
`/games` image permanently removed one slot that the rest of the system needs.

## Process9 heap limit and the NCCH factory cache

The general Process9 heap is initialised at `0x080858BC` with base
`0x0809E620` and size `0x157A0` (about 86 KiB) on Old 3DS; `0x0802B0CC` and
the NCCH allocator `0x0805FAF4` both use it.  Worker thread stacks are also
carved from it.  A device crash dump showed the failure mode once it is
exhausted: `0x08066768` receives NULL for a 0x3C-byte allocation and
`0x0803ADE4` dereferences it.

The heap object (`0x080D07E0` Old, `0x080E8860` New) is a two-ended bump
region: `+0x0C` low cursor, `+0x10` high cursor, `+0x14` base, `+0x18` end.
`0x0803AAB6` first pops a block from the free list of the request's size
class (`0x08030998`: 8-byte classes up to 0x80, 32-byte classes up to 0x400,
then a 32-entry table of exact larger sizes at table `+0xB0`; the 33rd
distinct large size panics).  Only when that list is empty does it bump a
cursor.  `0x0803A67C` pushes freed blocks back onto their class list; memory
never returns to the bump region and cannot serve another size class.  Every
class therefore permanently keeps its historical peak of live blocks.
`RAW_SOURCE_QUERY_STATS` exposes the remaining bump bytes and the bytes held
by free lists, and `RAW_SOURCE_QUERY_HEAP_CLASS` the per-class free counts;
Rosalina logs both to `/luma/logs/p9heap.log`.

`NcchFactoryOpenOrGet` (`0x0806E068`) takes a parsed 0x1A0-byte NCCH from the
factory's one-slot cache at `factory+0x0C`, and InstalledTitleState returns
it through the vtable method `0x0806C588`, which stores it back with
`mov r0, sp; str r5, [r4, #12]` at `0x0806C59E` under the factory lock.
Official factories are destroyed with their title state (`0x08057134`
releases the cached NCCH), but raw factories are permanent, so every title
HOME Menu touched kept one parsed NCCH in the heap until reboot.  The lazy
profile replaces that store with a call into `rawSourceReturnNcch`, which
keeps the official store for official factories and, for raw factories,
performs the same release/delete sequence as `0x0806E044` instead.  The
patched bytes are identical in every 11.8--11.17 Old/New Process9 image and
are verified before patching.

## Implemented lifecycle: bounded LRU source cache

The implementation deliberately does not clone a captured outer file object.
For the verified 11.8--11.17 Process9 profile it:

1. captures the mount-lifetime filesystem context and the official shared
   path object while the ARM11 temporary open is still alive, after which
   Rosalina closes its ARM11 file;
2. copies only the path's UTF-16 text (path object `+4` buffer, `+8` length)
   and releases the path object immediately: each one is a 0x400-byte heap
   block, so retaining one per ROM consumed about 1 KiB of the ~86 KiB heap
   per catalog title and exhausted it during boot with 29 titles;
3. stores the path copy, open arguments, TitleID, NCCH range and static
   factory/view metadata in a catalog sized by Rosalina's BEGIN count;
4. opens a ROM with the official `OpenSdFile` on its first Read, building a
   temporary path object with `0x08061CEC` and releasing it right after the
   open, and keeps that outer object in a cache of at most
   `RAW_SOURCE_MAX_OPEN` (2) files;
5. when the cache is full, closes the least recently used file that has no
   Read in flight through `0x08079C01(context, outer)`, including its
   filesystem-table reference;
6. if every cached file is busy, serves the Read through a temporary file that
   is closed immediately afterwards.

A running game is the most recently used source and therefore keeps its ROM
open for its whole lifetime, including while suspended under HOME; HOME
browsing can at most cause one reopen.  No ARM11 process participates in the
lifecycle.

The catalog lock is held only for bookkeeping and for the official open/close
calls, which also keeps at most one temporary path object alive at a time; it
is never held across the SD Read itself.  The capture hook runs inside every SD open in
Process9, so it returns without taking the lock unless boot preparation has
armed it.  Arming is rejected after publication, which also guarantees that
the cache's own opens are never captured.

Older profiles continue to use the reboot-pinned fallback until their exact
OpenSdFile, close, path-retain and lock ABIs are independently verified.
