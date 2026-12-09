#include <3ds.h>
#include "patcher.h"
#include "bps_patcher.h"
#include "memory.h"
#include "strings.h"
#include "romfsredir.h"
#include "savedirredir.h"
#include "util.h"

static u32 patchMemory(u8 *start, u32 size, const void *pattern, u32 patSize, s32 offset, const void *replace, u32 repSize, u32 count)
{
    u32 i;

    for(i = 0; i < count; i++)
    {
        u8 *found = memsearch(start, pattern, size, patSize);

        if(found == NULL) break;

        memcpy(found + offset, replace, repSize);

        u32 at = (u32)(found - start);

        if(at + patSize > size) break;

        size -= at + patSize;
        start = found + patSize;
    }

    return i;
}

static Result fileOpen(IFile *file, FS_ArchiveID archiveId, const char *path, u32 flags)
{
    return IFile_Open(file, archiveId, fsMakePath(PATH_EMPTY, ""), fsMakePath(PATH_ASCII, path), flags);
}

typedef struct HomeMenuCodeDumpInfo
{
    u32 magic;
    u32 formatVersion;
    u32 titleIdLow;
    u32 titleIdHigh;
    u32 titleVersion;
    u32 codeSize;
    u32 textSize;
    u32 roSize;
    u32 dataSize;
    u32 roAddress;
    u32 dataAddress;
} HomeMenuCodeDumpInfo;

static void dumpHomeMenuCode(u64 progId, u16 progVer, const u8 *code,
                             u32 size, u32 textSize, u32 roSize, u32 dataSize,
                             u32 roAddress, u32 dataAddress)
{
    static bool dumped = false;
    if(dumped || !isSdMode)
        return;

    IFile codeFile = {0};
    Result res = fileOpen(&codeFile, ARCHIVE_SDMC,
                          "/luma/logs/homemenu-code.bin",
                          FS_OPEN_CREATE | FS_OPEN_WRITE);
    if(R_FAILED(res))
        return;

    dumped = true;
    u64 written = 0;
    res = IFile_SetSize(&codeFile, 0);
    if(R_SUCCEEDED(res))
        res = IFile_Write(&codeFile, &written, code, size, FS_WRITE_FLUSH);
    if(R_SUCCEEDED(res) && written == size)
        res = IFile_SetSize(&codeFile, size);
    IFile_Close(&codeFile);
    if(R_FAILED(res) || written != size)
        return;

    HomeMenuCodeDumpInfo info = {
        .magic = 0x50444D48, // "HMDP"
        .formatVersion = 1,
        .titleIdLow = (u32)progId,
        .titleIdHigh = (u32)(progId >> 32),
        .titleVersion = progVer,
        .codeSize = size,
        .textSize = textSize,
        .roSize = roSize,
        .dataSize = dataSize,
        .roAddress = roAddress,
        .dataAddress = dataAddress,
    };

    IFile infoFile = {0};
    written = 0;
    res = fileOpen(&infoFile, ARCHIVE_SDMC,
                   "/luma/logs/homemenu-info.bin",
                   FS_OPEN_CREATE | FS_OPEN_WRITE);
    if(R_SUCCEEDED(res))
    {
        res = IFile_SetSize(&infoFile, 0);
        if(R_SUCCEEDED(res))
            res = IFile_Write(&infoFile, &written, &info, sizeof(info),
                              FS_WRITE_FLUSH);
        if(R_SUCCEEDED(res) && written == sizeof(info))
            IFile_SetSize(&infoFile, sizeof(info));
        IFile_Close(&infoFile);
    }
}

static bool dirCheck(FS_ArchiveID archiveId, const char *path)
{
    bool ret;
    Handle handle;
    FS_Archive archive;

    if(R_FAILED(FSUSER_OpenArchive(&archive, archiveId, fsMakePath(PATH_EMPTY, "")))) ret = false;
    else
    {
        ret = R_SUCCEEDED(FSUSER_OpenDirectory(&handle, archive, fsMakePath(PATH_ASCII, path)));
        if(ret) FSDIR_Close(handle);
        FSUSER_CloseArchive(archive);
    }

    return ret;
}

static bool dirCheckNonEmpty(FS_ArchiveID archiveId, const char *path,
                             bool *nonEmpty)
{
    static FS_DirectoryEntry entry;
    FS_Archive archive;
    Handle handle;
    u32 entriesRead = 0;

    *nonEmpty = false;
    if(R_FAILED(FSUSER_OpenArchive(&archive, archiveId,
                                   fsMakePath(PATH_EMPTY, ""))))
        return false;

    Result res = FSUSER_OpenDirectory(&handle, archive,
                                      fsMakePath(PATH_ASCII, path));
    if(R_SUCCEEDED(res))
    {
        res = FSDIR_Read(handle, &entriesRead, 1, &entry);
        FSDIR_Close(handle);
    }
    FSUSER_CloseArchive(archive);

    if(R_FAILED(res)) return false;
    *nonEmpty = entriesRead != 0;
    return true;
}

static bool openLumaFile(IFile *file, const char *path)
{
    FS_ArchiveID archiveId = isSdMode ? ARCHIVE_SDMC : ARCHIVE_NAND_RW;

    return R_SUCCEEDED(fileOpen(file, archiveId, path, FS_OPEN_READ));
}

static u32 checkLumaDir(const char *path)
{
    FS_ArchiveID archiveId = isSdMode ? ARCHIVE_SDMC : ARCHIVE_NAND_RW;

    return dirCheck(archiveId, path) ? archiveId : 0;
}

static inline bool secureInfoExists(void)
{
    static bool exists = false;

    if(exists) return true;

    IFile file;
    if(R_SUCCEEDED(fileOpen(&file, ARCHIVE_NAND_RW, "/sys/SecureInfo_C", FS_OPEN_READ)))
    {
        exists = true;
        IFile_Close(&file);
    }

    return exists;
}

static inline void loadCustomVerString(u16 *out, u32 *verStringSize, u32 currentNand)
{
    static const char *paths[] = { "/luma/customversion_sys.txt",
                                   "/luma/customversion_emu.txt",
                                   "/luma/customversion_emu2.txt",
                                   "/luma/customversion_emu3.txt",
                                   "/luma/customversion_emu4.txt" };

    IFile file;

    if(!openLumaFile(&file, paths[currentNand])) return;

    u64 fileSize;

    if(R_FAILED(IFile_GetSize(&file, &fileSize)) || fileSize > 62) goto exit;

    u8 buf[62];
    u64 total;

    if(R_FAILED(IFile_Read(&file, &total, buf, fileSize))) goto exit;

    static const u8 bom[] = {0xEF, 0xBB, 0xBF};
    u32 finalSize = 0;

    //Convert from UTF-8 to UTF-16 (Nintendo doesn't support 4-byte UTF-16, so 4-byte UTF-8 is unsupported)
    for(u32 increase, fileSizeTmp = (u32)fileSize, i = (fileSizeTmp > 2 && memcmp(buf, bom, 3) == 0) ? 3 : 0;
        i < fileSizeTmp && finalSize < 19; i += increase, finalSize++)
    {
        if((buf[i] & 0x80) == 0 && !(buf[i] == 0xA || buf[i] == 0xD))
        {
            increase = 1;
            out[finalSize] = (u16)buf[i];
        }
        else if((buf[i] & 0xE0) == 0xC0 && i + 1 < fileSizeTmp && (buf[i + 1] & 0xC0) == 0x80)
        {
            increase = 2;
            out[finalSize] = (u16)(((buf[i] & 0x1F) << 6) | (buf[i + 1] & 0x3F));
        }
        else if((buf[i] & 0xF0) == 0xE0 && i + 2 < fileSizeTmp && (buf[i + 1] & 0xC0) == 0x80 && (buf[i + 2] & 0xC0) == 0x80)
        {
            increase = 3;
            out[finalSize] = (u16)(((buf[i] & 0xF) << 12) | ((buf[i + 1] & 0x3F) << 6) | (buf[i + 2] & 0x3F));
        }
        else break;
    }

    if(finalSize > 0)
    {
        if(finalSize > 5 && finalSize < 19) out[finalSize++] = 0;
        *verStringSize = finalSize * 2;
    }

exit:
    IFile_Close(&file);
}

static u32 findFunctionStart(u8 *code, u32 pos)
{
    while(pos >= 4)
    {
        pos -= 4;
        if(*(u16 *)(code + pos + 2) == 0xE92D) return pos;
    }

    return 0xFFFFFFFF;
}

static u32 findTextPayloadSpace(u8 *code, u32 textSize, u32 payloadSize)
{
    u32 roundedTextSize = (textSize + 4095) & 0xFFFFF000;
    u32 firstOffset = (textSize + 3) & ~3;

    if(payloadSize == 0 || firstOffset > roundedTextSize ||
       payloadSize > roundedTextSize - firstOffset)
        return 0xFFFFFFFF;

    for(u32 offset = firstOffset; offset <= roundedTextSize - payloadSize;
        offset += 4)
    {
        u32 i;
        for(i = 0; i < payloadSize && code[offset + i] == 0; i++);
        if(i == payloadSize) return offset;
    }

    return 0xFFFFFFFF;
}

static bool findWritableBssPaddingWord(u32 dataSize, u32 bssSize,
                                       u32 dataAddress, u32 *stateAddress)
{
    // BSS begins immediately after the initialized data bytes, including in
    // the same RW page.  The old implementation incorrectly treated that
    // boundary as unused data-page padding and corrupted the first BSS word.
    // Use only alignment slack after both data and BSS, which the codeset maps
    // but the title cannot own as an initialized or zero-filled object.
    u64 usedSize = (u64)dataSize + bssSize;
    u64 firstOffset = (usedSize + 3) & ~3ULL;
    u64 mappedSize = (usedSize + 4095) & ~4095ULL;

    if(firstOffset + 4 > mappedSize ||
       (u64)dataAddress + firstOffset > 0xFFFFFFFFULL)
        return false;

    *stateAddress = dataAddress + (u32)firstOffset;
    return true;
}

static u32 findGetThisSaveDataSecureValue(u8 *code, u32 size)
{
    // The command header is kept in a literal pool immediately following the
    // Nintendo SDK wrapper.  Resolve the PC-relative load instead of relying
    // on a title-specific function address or on one SDK prologue layout.
    for(u32 literal = 0; literal <= size - 4; literal += 4)
    {
        if(*(u32 *)(code + literal) != 0x086F0040) continue;

        u32 start = findFunctionStart(code, literal);
        if(start == 0xFFFFFFFF || literal - start > 0x80) continue;

        bool loadsHeader = false,
             sendsRequest = false;
        for(u32 pos = start; pos < literal; pos += 4)
        {
            u32 instruction = *(u32 *)(code + pos);
            if((instruction & 0xFFFFF000) == 0xE59F1000 &&
               pos + 8 + (instruction & 0xFFF) == literal)
                loadsHeader = true;
            if(instruction == 0xEF000032)
                sendsRequest = true;
        }

        if(loadsHeader && sendsRequest) return start;
    }

    return 0xFFFFFFFF;
}

static u32 findSetThisSaveDataSecureValue(u8 *code, u32 size)
{
    // SetThisSaveDataSecureValue is the write-side companion to the query
    // above.  Some games issue it only after all save files have already
    // been written successfully; leaving it on the official SaveData path
    // makes a directory-backed raw title fail its final save-completion step.
    // Locate the complete SDK IPC wrapper from its command-header literal so
    // this remains independent of the title and of a fixed code address.
    for(u32 literal = 0; literal <= size - 4; literal += 4)
    {
        if(*(u32 *)(code + literal) != 0x08750180) continue;

        u32 start = findFunctionStart(code, literal);
        if(start == 0xFFFFFFFF || literal - start > 0x80) continue;

        bool loadsHeader = false,
             sendsRequest = false;
        for(u32 pos = start; pos < literal; pos += 4)
        {
            u32 instruction = *(u32 *)(code + pos);
            if((instruction & 0xFFFF0000) == 0xE59F0000 &&
               pos + 8 + (instruction & 0xFFF) == literal)
                loadsHeader = true;
            if(instruction == 0xEF000032)
                sendsRequest = true;
        }

        if(loadsHeader && sendsRequest) return start;
    }

    return 0xFFFFFFFF;
}

static u32 findFormatSaveData(u8 *code, u32 size)
{
    // FSUSER_FormatSaveData command header.  Locate the IPC wrapper from its
    // literal and verify both the PC-relative load and SendSyncRequest SVC.
    for(u32 literal = 0; literal <= size - 4; literal += 4)
    {
        if(*(u32 *)(code + literal) != 0x084C0242) continue;

        u32 start = findFunctionStart(code, literal);
        if(start == 0xFFFFFFFF || literal - start > 0x100) continue;

        bool loadsHeader = false,
             sendsRequest = false;
        for(u32 pos = start; pos < literal; pos += 4)
        {
            u32 instruction = *(u32 *)(code + pos);
            if((instruction & 0xFFFF0000) == 0xE59F0000 &&
               pos + 8 + (instruction & 0xFFF) == literal)
                loadsHeader = true;
            if(instruction == 0xEF000032)
                sendsRequest = true;
        }

        if(loadsHeader && sendsRequest) return start;
    }

    return 0xFFFFFFFF;
}

static u32 findDeleteSaveData(u8 *code, u32 size)
{
    // FSUSER_DeleteSaveData command header.  This wrapper owns the complete
    // SaveData-container deletion step used by the SDK's corruption recovery.
    for(u32 literal = 0; literal <= size - 4; literal += 4)
    {
        if(*(u32 *)(code + literal) != 0x08520100) continue;

        u32 start = findFunctionStart(code, literal);
        if(start == 0xFFFFFFFF || literal - start > 0x100) continue;

        bool loadsHeader = false,
             sendsRequest = false;
        for(u32 pos = start; pos < literal; pos += 4)
        {
            u32 instruction = *(u32 *)(code + pos);
            if((instruction & 0xFFFF0000) == 0xE59F0000 &&
               pos + 8 + (instruction & 0xFFF) == literal)
                loadsHeader = true;
            if(instruction == 0xEF000032)
                sendsRequest = true;
        }

        if(loadsHeader && sendsRequest) return start;
    }

    return 0xFFFFFFFF;
}

static bool findSaveDirSymbols(u8 *code, u32 size, u32 *fsMountArchive,
                               u32 *fsTryOpenFile,
                               u32 *fsTryOpenDirectory,
                               u32 *fsTryCreateFile,
                               u32 *fsTryDeleteFile,
                               u32 *fsTryCreateDirectory,
                               u32 *fsTryDeleteDirectory,
                               u32 *fsCommitSaveData,
                               u32 chainedOpenFile)
{
    *fsMountArchive = *fsTryOpenDirectory =
        *fsCommitSaveData = 0xFFFFFFFF;
    *fsTryCreateFile = *fsTryDeleteFile =
        *fsTryCreateDirectory = *fsTryDeleteDirectory = 0xFFFFFFFF;
    *fsTryOpenFile = chainedOpenFile;

    for(u32 addr = 0; addr <= size - 4; addr += 4)
    {
        u32 *addr32 = (u32 *)(code + addr);

        if(*fsMountArchive == 0xFFFFFFFF)
        {
            bool firstSignature = addr <= size - 12 &&
                                  addr32[0] == 0xE5970010 &&
                                  addr32[1] == 0xE1CD20D8 &&
                                  (addr32[2] & 0xFFFFFF) == 0x008D0000;
            bool secondSignature = addr <= size - 16 &&
                                   addr32[0] == 0xE24DD028 &&
                                   addr32[1] == 0xE1A04000 &&
                                   addr32[2] == 0xE59F60A8 &&
                                   addr32[3] == 0xE3A0C001;

            if(firstSignature || secondSignature)
                *fsMountArchive = findFunctionStart(code, addr);
        }

        if((addr32[0] == 0xE351003A ||
            addr32[0] == 0xE350003A) && addr <= size - 0x40)
        {
            if(*fsTryOpenFile == 0xFFFFFFFF &&
               addr32[0] == 0xE351003A &&
               addr32[1] == 0x1AFFFFFC &&
               addr32[0xD] == 0xE590C000 &&
               addr32[0xF] == 0xE12FFF3C)
                *fsTryOpenFile = findFunctionStart(code, addr);

            if(*fsTryOpenDirectory == 0xFFFFFFFF &&
               addr32[1] == 0x1AFFFFFC &&
               addr32[0xC] == 0xE5903004 &&
               addr32[0xE] == 0xE12FFF33)
                *fsTryOpenDirectory = findFunctionStart(code, addr);

            // The older CTR-SDK exposes the remaining single-path archive
            // operations as four separate mount-name resolvers.  Their
            // vtable slots identify the operation while the shared colon
            // loop identifies the path ABI.  These are optional because
            // newer games can create files through OpenFile + FS_OPEN_CREATE.
            if(*fsTryCreateFile == 0xFFFFFFFF &&
               (addr32[0] == 0xE351003A ||
                addr32[0] == 0xE350003A) &&
               addr32[1] == 0x1AFFFFFC &&
               addr32[0xD] == 0xE590C018 &&
               addr32[0xF] == 0xE12FFF3C)
                *fsTryCreateFile = findFunctionStart(code, addr);

            if(*fsTryDeleteFile == 0xFFFFFFFF &&
               addr32[0] == 0xE350003A &&
               addr32[1] == 0x1AFFFFFC &&
               addr32[0xB] == 0xE5902008 &&
               addr32[0xD] == 0xE12FFF32)
                *fsTryDeleteFile = findFunctionStart(code, addr);

            if(*fsTryCreateDirectory == 0xFFFFFFFF &&
               addr32[0] == 0xE350003A &&
               addr32[1] == 0x1AFFFFFC &&
               addr32[0xB] == 0xE590201C &&
               addr32[0xD] == 0xE12FFF32)
                *fsTryCreateDirectory = findFunctionStart(code, addr);

            if(*fsTryDeleteDirectory == 0xFFFFFFFF &&
               addr32[0] == 0xE350003A &&
               addr32[1] == 0x1AFFFFFC &&
               addr32[0xB] == 0xE5902010 &&
               addr32[0xD] == 0xE12FFF32)
                *fsTryDeleteDirectory = findFunctionStart(code, addr);
        }

        // Nintendo SDK SaveData shutdown helper.  It first issues the
        // SaveData-only commit command and only then unregisters data:.
        // ARCHIVE_SDMC has no such commit operation: ordinary file writes are
        // already persistent.  Locate the commit wrapper itself so the Raw
        // directory backend can replace it with a successful no-op without
        // weakening the subsequent unmount/cleanup path.
        if(*fsCommitSaveData == 0xFFFFFFFF)
        {
            bool currentSdkSignature = addr <= size - 0x54 &&
                                       addr32[0] == 0xE92D4010 &&
                                       addr32[1] == 0xE24DD020 &&
                                       (addr32[2] & 0xFF000000) == 0xEB000000 &&
                                       addr32[3] == 0xE3500000 &&
                                       addr32[4] == 0x059F003C &&
                                       addr32[5] == 0x0A00000C &&
                                       addr32[8] == 0xE59F0030 &&
                                       addr32[9] == 0xE3A04000 &&
                                       addr32[10] == 0xE5901010 &&
                                       addr32[19] == 0xE28DD020 &&
                                       addr32[20] == 0xE8BD8010;

            // Older CTR-SDK builds resolve the mount name themselves and
            // call FSUSER_ControlArchive with action 1.  Match both that
            // resolver's characteristic prefix and the action/epilogue so a
            // generic path helper cannot be mistaken for CommitSaveData.
            bool oldSdkSignature = addr <= size - 0x114 &&
                                   addr32[0] == 0xE92D43F0 &&
                                   addr32[1] == 0xE24DD024 &&
                                   addr32[2] == 0xE3A07000 &&
                                   addr32[3] == 0xE1A03007 &&
                                   addr32[4] == 0xE1A06007 &&
                                   addr32[5] == 0xE1A01007 &&
                                   addr32[6] == 0xE19020D1 &&
                                   addr32[7] == 0xE352003A &&
                                   addr32[53] == 0xE3A03001 &&
                                   (addr32[66] & 0xFF000000) == 0xEB000000 &&
                                   addr32[67] == 0xE28DD024 &&
                                   addr32[68] == 0xE8BD83F0;

            if(currentSdkSignature || oldSdkSignature)
                *fsCommitSaveData = addr;
        }

    }

    // Some early CTR-SDK applications never enumerate save directories and
    // consequently do not link the OpenDirectory mount-name resolver at all.
    // OpenFile is still mandatory because it is the minimum path operation
    // needed by the directory-backed save archive.  Hook OpenDirectory when
    // present, but do not reject a binary in which the API is genuinely
    // absent.  The operation-specific vtable slot checks above prevent a
    // different resolver from being mistaken for it.
    return *fsMountArchive != 0xFFFFFFFF &&
           *fsTryOpenFile != 0xFFFFFFFF &&
           *fsCommitSaveData != 0xFFFFFFFF;
}

static inline bool findLayeredFsSymbols(u8 *code, u32 size, u32 *fsMountArchive, u32 *fsRegisterArchive, u32 *fsTryOpenFile, u32 *fsOpenFileDirectly, u32 *fsUnMountArchive)
{
    u32 found = 0,
        *temp = NULL;

    for(u32 addr = 0; addr <= size - 4; addr += 4)
    {
        u32 *addr32 = (u32 *)(code + addr);

        switch(*addr32)
        {
            case 0xE5970010:
                if(addr <= size - 12 && *fsMountArchive == 0xFFFFFFFF && addr32[1] == 0xE1CD20D8 && (addr32[2] & 0xFFFFFF) == 0x008D0000) temp = fsMountArchive;
                break;
            case 0xE24DD028:
                if(addr <= size - 16 && *fsMountArchive == 0xFFFFFFFF && addr32[1] == 0xE1A04000 && addr32[2] == 0xE59F60A8 && addr32[3] == 0xE3A0C001) temp = fsMountArchive;
                break;
            case 0xE2844001:
                if(addr <= size - 12 && *fsUnMountArchive == 0xFFFFFFFF && addr32[1] == 0xE3540020 && addr32[2] == 0x3AFFFFF0) temp = fsUnMountArchive;
                break;
            case 0xE353003A:
                if(addr <= size - 12 && *fsUnMountArchive == 0xFFFFFFFF && (addr32[1] & 0xFFFFFF0F) == 0x0A000009 && (addr32[2] & 0xFFFF0FF0) == 0xE1A00400) temp = fsUnMountArchive;
                break;
            case 0xE3500008:
                if(addr <= size - 12 && *fsRegisterArchive == 0xFFFFFFFF && (addr32[1] & 0xFFF00FF0) == 0xE1800400 && (addr32[2] & 0xFFF00FF0) == 0xE1800FC0) temp = fsRegisterArchive;
                break;
            case 0xE351003A:
                if(addr <= size - 0x40 && *fsTryOpenFile == 0xFFFFFFFF && addr32[1] == 0x1AFFFFFC && addr32[0xD] == 0xE590C000 && addr32[0xF] == 0xE12FFF3C) temp = fsTryOpenFile;
                break;
            case 0x08030204:
                if(*fsOpenFileDirectly == 0xFFFFFFFF) temp = fsOpenFileDirectly;
                break;
        }

        if(temp != NULL)
        {
            *temp = findFunctionStart(code, addr);

            if(*temp != 0xFFFFFFFF)
            {
                found++;
                if(found == 5) break;
            }

            temp = NULL;
        }
    }

    return found == 5;
}

static inline bool findLayeredFsPayloadOffset(u8 *code, u32 size, u32 roSize, u32 dataSize, u32 roAddress, u32 dataAddress, u32 *payloadOffset, u32 *pathOffset, u32 *pathAddress)
{
    u32 roundedTextSize = ((size + 4095) & 0xFFFFF000),
        roundedRoSize = ((roSize + 4095) & 0xFFFFF000),
        roundedDataSize = ((dataSize + 4095) & 0xFFFFF000);

    // First check for a clear run in .text padding.  Other loader payloads
    // may already occupy the beginning of the padding.
    u32 textSpace = findTextPayloadSpace(code, size, romfsRedirPatchSize);
    if(textSpace != 0xFFFFFFFF) *payloadOffset = textSpace;
    else
    {
        //If there isn't enough padding look for the "throwFatalError" function to replace
        u32 svcConnectToPort = 0xFFFFFFFF;

        for(u32 addr = 4; svcConnectToPort == 0xFFFFFFFF && addr <= size - 4; addr += 4)
        {
            if(*(u32 *)(code + addr) == 0xEF00002D)
                svcConnectToPort = addr - 4;
        }

        if(svcConnectToPort != 0xFFFFFFFF)
        {
            u32 func = 0xFFFFFFFF;

            for(u32 i = 4; func == 0xFFFFFFFF && i <= size - 4; i += 4)
            {
                if(*(u32 *)(code + i) != MAKE_BRANCH_LINK(i, svcConnectToPort)) continue;

                func = findFunctionStart(code, i);

                for(u32 pos = func + 4; func != 0xFFFFFFFF && pos <= size - 4 && *(u16 *)(code + pos + 2) != 0xE92D; pos += 4)
                    if(*(u32 *)(code + pos) == 0xE200167E) func = 0xFFFFFFFF;
            }

            if(func != 0xFFFFFFFF) *payloadOffset = func;
        }
    }

    if(roundedRoSize - roSize >= 39)
    {
        *pathOffset = roundedTextSize + roSize;
        *pathAddress = roAddress + roSize;
    }
    else if(roundedDataSize - dataSize >= 39)
    {
        *pathOffset = roundedTextSize + roundedRoSize + dataSize;
        *pathAddress = dataAddress + dataSize;
    }
    else
    {
        u32 strSpace = 0xFFFFFFFF;

        for(u32 addr = 0; strSpace == 0xFFFFFFFF && addr <= size - 4; addr += 4)
        {
            if(*(u32 *)(code + addr) == 0xE3A00B42)
                strSpace = findFunctionStart(code, addr);
        }

        if(strSpace != 0xFFFFFFFF)
        {
            *pathOffset = strSpace;
            *pathAddress = 0x100000 + strSpace;
        }
    }

    return *payloadOffset != 0 && *pathOffset != 0;
}

static inline bool applyCodeIpsPatch(u64 progId, u8 *code, u32 size)
{
    /* Here we look for "/luma/titles/[u64 titleID in hex, uppercase]/code.ips"
       If it exists it should be an IPS format patch */

    bool isSysmodule = (progId >> 32) == 0x00040130;
    IFile file;

    if (isSysmodule)
    {
        char path[] = "/luma/sysmodules/0000000000000000.ips";
        progId &= ~0xF0000000ull; // clear N3DS bit
        progIdToStr(path + 32, progId);
        if(!openLumaFile(&file, path)) return true;
    }
    else
    {
        char path[] = "/luma/titles/0000000000000000/code.ips";
        progIdToStr(path + 28, progId);
        if(!openLumaFile(&file, path)) return true;
    }

    bool ret = false;
    u8 buffer[5];
    u64 total;

    if(R_FAILED(IFile_Read(&file, &total, buffer, 5)) || total != 5 || memcmp(buffer, "PATCH", 5) != 0) goto exit;

    while(R_SUCCEEDED(IFile_Read(&file, &total, buffer, 3)) && total == 3)
    {
        if(memcmp(buffer, "EOF", 3) == 0)
        {
            ret = true;
            break;
        }

        u32 offset = (buffer[0] << 16) | (buffer[1] << 8) | buffer[2];

        if(R_FAILED(IFile_Read(&file, &total, buffer, 2)) || total != 2) break;

        u32 patchSize = (buffer[0] << 8) | buffer[1];

        if(!patchSize)
        {
            if(R_FAILED(IFile_Read(&file, &total, buffer, 2)) || total != 2) break;

            u32 rleSize = (buffer[0] << 8) | buffer[1];

            if(offset + rleSize > size) break;

            if(R_FAILED(IFile_Read(&file, &total, buffer, 1)) || total != 1) break;

            for(u32 i = 0; i < rleSize; i++)
                code[offset + i] = buffer[0];

            continue;
        }

        if(offset + patchSize > size) break;

        if(R_FAILED(IFile_Read(&file, &total, code + offset, patchSize)) || total != patchSize) break;
    }

exit:
    IFile_Close(&file);

    return ret;
}

Result openSysmoduleCxi(IFile *outFile, u64 progId)
{
    progId &= ~0xF0000000ull; // clear N3DS bit
    char path[] = "/luma/sysmodules/0000000000000000.cxi";
    progIdToStr(path + sizeof("/luma/sysmodules/0000000000000000") - 2, progId);

    FS_ArchiveID archiveId = isSdMode ? ARCHIVE_SDMC : ARCHIVE_NAND_RW;
    return fileOpen(outFile, archiveId, path, FS_OPEN_READ);
}

bool readSysmoduleCxiNcchHeader(Ncch *outNcchHeader, IFile *file)
{
    u64 total = 0;
    return R_SUCCEEDED(IFile_ReadAt(file, &total, outNcchHeader, 0, sizeof(Ncch))) && total == sizeof(Ncch);
}

bool readSysmoduleCxiExHeaderInfo(ExHeader_Info *outExhi, const Ncch *ncchHeader, IFile *file)
{
    u64 total = 0;
    u32 size = ncchHeader->exHeaderSize;
    if (size < sizeof(ExHeader_Info))
        return false;
    return R_SUCCEEDED(IFile_ReadAt(file, &total, outExhi, sizeof(Ncch), size)) && total == size;
}

bool readSysmoduleCxiCode(u8 *outCode, u32 *outSize, u32 maxSize, IFile *file, const Ncch *ncchHeader)
{
    u32 contentUnitShift = 9 + ncchHeader->flags[6];
    u32 exeFsOffset = ncchHeader->exeFsOffset << contentUnitShift;
    u32 exeFsSize = ncchHeader->exeFsSize << contentUnitShift;

    if (exeFsSize < sizeof(ExeFsHeader) || exeFsOffset < 0x200 + ncchHeader->exHeaderSize)
        return false;

    // Read ExeFs header
    ExeFsHeader hdr;
    u64 total = 0;
    u32 size = sizeof(ExeFsHeader);
    Result res = IFile_ReadAt(file, &total, &hdr, exeFsOffset, size);

    if (R_FAILED(res) || total != size)
        return false;

    // Get .code section info
    ExeFsFileHeader *codeHdr = NULL;
    for (u32 i = 0; i < 8; i++)
    {
        ExeFsFileHeader *fileHdr = &hdr.fileHeaders[i];
        if (strncmp(fileHdr->name, ".code", 8) == 0)
            codeHdr = fileHdr;
    }

    if (codeHdr == NULL)
        return false;

    size = codeHdr->size;
    *outSize = size;
    if (size > maxSize)
        return false;

    res = IFile_ReadAt(file, &total, outCode, exeFsOffset + sizeof(ExeFsHeader) + codeHdr->offset, size);
    return R_SUCCEEDED(res) && total == size;
}

bool loadTitleCodeSection(u64 progId, u8 *code, u32 size)
{
    /* Here we look for "/luma/titles/[u64 titleID in hex, uppercase]/code.bin"
       If it exists it should be a decrypted and decompressed binary code file */

    char path[] = "/luma/titles/0000000000000000/code.bin";
    progIdToStr(path + 28, progId);

    IFile file;

    if(!openLumaFile(&file, path)) return false;

    u64 fileSize;

    if(R_FAILED(IFile_GetSize(&file, &fileSize)) || fileSize > size) goto error;
    else
    {
        u64 total;

        if(R_FAILED(IFile_Read(&file, &total, code, fileSize)) || total != fileSize) goto error;
    }

    IFile_Close(&file);

    return true;

error:
    IFile_Close(&file);

    svcBreak(USERBREAK_ASSERT);
    while(true);
}

bool loadTitleExheaderInfo(u64 progId, ExHeader_Info *exheaderInfo)
{
    /* Here we look for "/luma/titles/[u64 titleID in hex, uppercase]/exheader.bin"
       If it exists it should be a decrypted exheader / exheader info */

    char path[] = "/luma/titles/0000000000000000/exheader.bin";
    progIdToStr(path + 28, progId);

    IFile file;

    if(!openLumaFile(&file, path)) return false;

    u64 fileSize;

    if(R_FAILED(IFile_GetSize(&file, &fileSize)) || (fileSize != sizeof(ExHeader_Info) && fileSize != sizeof(ExHeader))) goto error;
    else
    {
        u64 total;

        if(R_FAILED(IFile_Read(&file, &total, exheaderInfo, sizeof(ExHeader_Info))) || total != sizeof(ExHeader_Info)) goto error;
    }

    IFile_Close(&file);

    return true;

error:
    IFile_Close(&file);

    svcBreak(USERBREAK_ASSERT);
    while(true);
}

static inline bool loadTitleLocaleConfig(u64 progId, u8 *mask, u8 *regionId, u8 *languageId, u8 *countryId, u8 *stateId)
{
    /* Here we look for "/luma/titles/[u64 titleID in hex, uppercase]/locale.txt"
       If it exists it should contain, for example, "EUR IT" */

    char path[] = "/luma/titles/0000000000000000/locale.txt";
    progIdToStr(path + 28, progId);
    *mask = *regionId = *languageId = *countryId = *stateId = 0;

    IFile file;

    if(!openLumaFile(&file, path)) return false;

    bool ret = false;
    u64 fileSize;

    if(R_FAILED(IFile_GetSize(&file, &fileSize)) || fileSize < 3) goto exit;
    if(fileSize >= 12) fileSize = 12;

    char buf[12+1] = "------------";
    u64 total;

    if(R_FAILED(IFile_Read(&file, &total, buf, fileSize))) goto exit;

    ret = true;

    static const char *regions[]   = {"---", "JPN", "USA", "EUR", "AUS", "CHN", "KOR", "TWN"},
                      *languages[] = {"--", "JP", "EN", "FR", "DE", "IT", "ES", "ZH", "KO", "NL", "PT", "RU", "TW"},
                      *countries[] = {"--", "JP", "--", "--", "--", "--", "--", "--", "AI", "AG", "AR", "AW",
                                      "BS", "BB", "BZ", "BO", "BR", "VG", "CA", "KY", "CL", "CO", "CR", "DM",
                                      "DO", "EC", "SV", "GF", "GD", "GP", "GT", "GY", "HT", "HN", "JM", "MQ",
                                      "MX", "MS", "AN", "NI", "PA", "PY", "PE", "KN", "LC", "VC", "SR", "TT",
                                      "TC", "US", "UY", "VI", "VE", "--", "--", "--", "--", "--", "--", "--",
                                      "--", "--", "--", "--", "AL", "AU", "AT", "BE", "BA", "BW", "BG", "HR",
                                      "CY", "CZ", "DK", "EE", "FI", "FR", "DE", "GR", "HU", "IS", "IE", "IT",
                                      "LV", "LS", "LI", "LT", "LU", "MK", "MT", "ME", "MZ", "NA", "NL", "NZ",
                                      "NO", "PL", "PT", "RO", "RU", "RS", "SK", "SI", "ZA", "ES", "SZ", "SE",
                                      "CH", "TR", "GB", "ZM", "ZW", "AZ", "MR", "ML", "NE", "TD", "SD", "ER",
                                      "DJ", "SO", "AD", "GI", "GG", "IM", "JE", "MC", "TW", "--", "--", "--",
                                      "--", "--", "--", "--", "KR", "--", "--", "--", "--", "--", "--", "--",
                                      "HK", "MO", "--", "--", "--", "--", "--", "--", "ID", "SG", "TH", "PH",
                                      "MY", "--", "--", "--", "CN", "--", "--", "--", "--", "--", "--", "--",
                                      "AE", "IN", "EG", "OM", "QA", "KW", "SA", "SY", "BH", "JO", "--", "--",
                                      "--", "--", "--", "--", "SM", "VA", "BM"};

    u32 i;
    for(i = 0; i < sizeof(regions) / sizeof(char *); i++)
    {
        if(memcmp(buf, regions[i], 3) == 0 && i != 0)
        {
            *regionId = (u8)(i - 1);
            *mask |= 1;
            break;
        }
    }

    for(i = 0; fileSize >= 6 && i < sizeof(languages) / sizeof(char *); i++)
    {
        if(memcmp(buf + 4, languages[i], 2) == 0 && i != 0)
        {
            *languageId = (u8)(i - 1);
            *mask |= 2;
            break;
        }
    }

    for(i = 0; fileSize >= 9 && i < sizeof(countries) / sizeof(char *); i++)
    {
        if(memcmp(buf + 7, countries[i], 2) == 0 && i != 0)
        {
            *countryId = (u8)i;
            *mask |= 4;
            break;
        }
    }

    if(fileSize >= 12 &&
        ((buf[10] >= '0' && buf[10] <= '9') || (buf[10] >= 'a' && buf[10] <= 'f') || (buf[10] >= 'A' && buf[10] <= 'F')) &&
        ((buf[11] >= '0' && buf[11] <= '9') || (buf[11] >= 'a' && buf[11] <= 'f') || (buf[11] >= 'A' && buf[11] <= 'F')))
    {
        if     (buf[10] >= '0' && buf[10] <= '9') *stateId = 16 * (buf[10] - '0');
        else if(buf[10] >= 'a' && buf[10] <= 'f') *stateId = 16 * (buf[10] - 'a' + 10);
        else if(buf[10] >= 'A' && buf[10] <= 'F') *stateId = 16 * (buf[10] - 'A' + 10);

        if     (buf[11] >= '0' && buf[11] <= '9') *stateId += buf[11] - '0';
        else if(buf[11] >= 'a' && buf[11] <= 'f') *stateId += buf[11] - 'a' + 10;
        else if(buf[11] >= 'A' && buf[11] <= 'F') *stateId += buf[11] - 'A' + 10;

        *mask |= 8;
    }

exit:
    IFile_Close(&file);

    return ret;
}

static bool rawSaveDirectoryIsActive(u64 progId, char romId[17],
                                     bool *initialized)
{
    static const char activePath[] = "/luma/saves/.active";
    char expectedTitleId[] = "0000000000000000";
    char catalogRecord[32];
    char savePath[] = "/luma/saves/0000000000000000/0000000000000000";
    IFile file;
    bool found = false;

    *initialized = false;

    if(!isSdMode) return false;

    progIdToStr(expectedTitleId + sizeof(expectedTitleId) - 2, progId);
    if(R_FAILED(fileOpen(&file, ARCHIVE_SDMC, activePath, FS_OPEN_READ)))
        return false;

    for(;;)
    {
        u64 total = 0;
        Result res = IFile_Read(&file, &total, catalogRecord,
                                sizeof(catalogRecord));
        if(R_FAILED(res) || total != sizeof(catalogRecord))
            break;
        if(memcmp(catalogRecord, expectedTitleId, 16) == 0)
        {
            bool valid = true;
            for(u32 i = 16; i < 32; i++)
                if(!((catalogRecord[i] >= '0' && catalogRecord[i] <= '9') ||
                     (catalogRecord[i] >= 'A' && catalogRecord[i] <= 'F')))
                    valid = false;
            if(valid)
            {
                memcpy(romId, catalogRecord + 16, 16);
                romId[16] = 0;
                memcpy(savePath + 12, expectedTitleId, 16);
                memcpy(savePath + 29, romId, 16);
                found = dirCheckNonEmpty(ARCHIVE_SDMC, savePath,
                                         initialized);
            }
            break;
        }
    }
    IFile_Close(&file);
    return found;
}

static u32 findSaveMountCallInstruction(u8 *code, u32 textSize,
                                        u32 fsMountArchive)
{
    for(u32 addr = 8; addr <= textSize - 4; addr += 4)
    {
        u32 *instruction = (u32 *)(code + addr);
        if(instruction[0] == MAKE_BRANCH_LINK(addr, fsMountArchive) &&
           instruction[-2] == 0xE3A01004 &&
           instruction[-1] == 0xE1A0000D)
            return addr;
    }

    return 0xFFFFFFFF;
}

enum
{
    RAW_SAVE_PATCH_APPLIED = 0,
    RAW_SAVE_PATCH_NO_SDK_SYMBOLS,
    RAW_SAVE_PATCH_NO_MOUNT_CALL,
    RAW_SAVE_PATCH_NO_PAYLOAD_SPACE,
    RAW_SAVE_PATCH_LAYEREDFS_CHAIN,
};

static void logRawSavePatchFailure(u64 progId, u32 stage)
{
    static const char *const reasons[] = {
        "applied", "sdk-save-functions-not-found", "save-mount-call-not-found",
        "no-text-padding-for-payload", "layeredfs-entry-not-a-branch",
    };
    char line[96];
    char titleId[] = "0000000000000000";
    progIdToStr(titleId + sizeof(titleId) - 2, progId);
    u32 length = 0;
    for(const char *p = titleId; *p != 0; p++) line[length++] = *p;
    for(const char *p = " raw-save-redirect-skipped reason="; *p != 0; p++)
        line[length++] = *p;
    const char *reason = stage < sizeof(reasons) / sizeof(reasons[0]) ?
                         reasons[stage] : "unknown";
    for(const char *p = reason; *p != 0 && length < sizeof(line) - 1; p++)
        line[length++] = *p;
    line[length++] = '\n';

    IFile file;
    u64 size = 0, written = 0;
    if(R_FAILED(fileOpen(&file, ARCHIVE_SDMC,
                         "/luma/logs/romlauncher-loader.log",
                         FS_OPEN_CREATE | FS_OPEN_WRITE)))
        return;
    if(R_SUCCEEDED(IFile_GetSize(&file, &size)))
    {
        file.pos = size;
        IFile_Write(&file, &written, line, length, FS_WRITE_FLUSH);
    }
    IFile_Close(&file);
}

// Returns RAW_SAVE_PATCH_APPLIED, or the stage that failed before any title
// code was modified.
static u32 patchRawSaveDirectory(u64 progId, u8 *code, u32 textSize,
                                 u32 dataSize, u32 bssSize,
                                 u32 dataAddress,
                                 u32 chainedOpenFile)
{
    char romId[17];
    bool saveInitialized;

    // Rosalina publishes the current boot's exact TID/RomId pairs.  Matching
    // both identities prevents another variant of the same title from using
    // this directory-backed save patch accidentally.
    if(!rawSaveDirectoryIsActive(progId, romId, &saveInitialized))
        return RAW_SAVE_PATCH_APPLIED;

    u32 fsMountArchive,
        fsTryOpenFile,
        fsTryOpenDirectory,
        fsTryCreateFile,
        fsTryDeleteFile,
        fsTryCreateDirectory,
        fsTryDeleteDirectory,
        fsCommitSaveData;
    if(!findSaveDirSymbols(code, textSize, &fsMountArchive, &fsTryOpenFile,
                          &fsTryOpenDirectory, &fsTryCreateFile,
                          &fsTryDeleteFile, &fsTryCreateDirectory,
                          &fsTryDeleteDirectory, &fsCommitSaveData,
                          chainedOpenFile))
        return RAW_SAVE_PATCH_NO_SDK_SYMBOLS;

    u32 saveMountCall = findSaveMountCallInstruction(code, textSize,
                                                     fsMountArchive);
    u32 fsFormatSaveData = findFormatSaveData(code, textSize);
    u32 fsDeleteSaveData = findDeleteSaveData(code, textSize);
    u32 fsGetThisSaveDataSecureValue =
        findGetThisSaveDataSecureValue(code, textSize);
    u32 fsSetThisSaveDataSecureValue =
        findSetThisSaveDataSecureValue(code, textSize);
    u32 stateAddress;
    u32 payloadOffset = findTextPayloadSpace(code, textSize,
                                             savedirRedirPatchSize);
    bool useFullBackend = fsFormatSaveData != 0xFFFFFFFF &&
                          payloadOffset != 0xFFFFFFFF &&
                          findWritableBssPaddingWord(dataSize, bssSize,
                                                     dataAddress,
                                                     &stateAddress);

    // The full backend includes recursive SaveData deletion and recreation.
    // Some older titles have less executable padding than that backend needs.
    // Fall back to the original compact directory backend instead of aborting
    // the title launch; it retains normal read/write/commit behavior and the
    // secure-value compatibility patches without consuming another page.
    if(!useFullBackend)
        payloadOffset = findTextPayloadSpace(code, textSize,
                                             savedirRedirCompactPatchSize);

    if(saveMountCall == 0xFFFFFFFF)
        return RAW_SAVE_PATCH_NO_MOUNT_CALL;
    if(payloadOffset == 0xFFFFFFFF)
        return RAW_SAVE_PATCH_NO_PAYLOAD_SPACE;

    const u8 *payload = useFullBackend ? savedirRedirPatch :
                                         savedirRedirCompactPatch;
    u32 payloadSize = useFullBackend ? savedirRedirPatchSize :
                                       savedirRedirCompactPatchSize;
    const u8 *directoryEntry = useFullBackend ?
        savedirRedirPatchDirectory : savedirRedirCompactPatchDirectory;
    u32 *fileSubstituted = useFullBackend ?
        &savedirRedirPatchSubstitutedFile :
        &savedirRedirCompactPatchSubstitutedFile;
    u32 *fileHook = useFullBackend ?
        &savedirRedirPatchHookFile : &savedirRedirCompactPatchHookFile;
    u32 *directorySubstituted = useFullBackend ?
        &savedirRedirPatchSubstitutedDirectory :
        &savedirRedirCompactPatchSubstitutedDirectory;
    u32 *directoryHook = useFullBackend ?
        &savedirRedirPatchHookDirectory :
        &savedirRedirCompactPatchHookDirectory;
    char *titleId = useFullBackend ? savedirRedirPatchTitleId :
                                     savedirRedirCompactPatchTitleId;
    char *selectedRomId = useFullBackend ? savedirRedirPatchRomId :
                                           savedirRedirCompactPatchRomId;
    const u8 *optionalEntries[4];
    u32 *optionalSubstituted[4];
    u32 *optionalHooks[4];
    if(useFullBackend)
    {
        optionalEntries[0] = savedirRedirPatchCreateFile;
        optionalEntries[1] = savedirRedirPatchDeleteFile;
        optionalEntries[2] = savedirRedirPatchCreateDirectory;
        optionalEntries[3] = savedirRedirPatchDeleteDirectory;
        optionalSubstituted[0] = &savedirRedirPatchSubstitutedCreateFile;
        optionalSubstituted[1] = &savedirRedirPatchSubstitutedDeleteFile;
        optionalSubstituted[2] = &savedirRedirPatchSubstitutedCreateDirectory;
        optionalSubstituted[3] = &savedirRedirPatchSubstitutedDeleteDirectory;
        optionalHooks[0] = &savedirRedirPatchHookCreateFile;
        optionalHooks[1] = &savedirRedirPatchHookDeleteFile;
        optionalHooks[2] = &savedirRedirPatchHookCreateDirectory;
        optionalHooks[3] = &savedirRedirPatchHookDeleteDirectory;
    }
    else
    {
        optionalEntries[0] = savedirRedirCompactPatchCreateFile;
        optionalEntries[1] = savedirRedirCompactPatchDeleteFile;
        optionalEntries[2] = savedirRedirCompactPatchCreateDirectory;
        optionalEntries[3] = savedirRedirCompactPatchDeleteDirectory;
        optionalSubstituted[0] = &savedirRedirCompactPatchSubstitutedCreateFile;
        optionalSubstituted[1] = &savedirRedirCompactPatchSubstitutedDeleteFile;
        optionalSubstituted[2] = &savedirRedirCompactPatchSubstitutedCreateDirectory;
        optionalSubstituted[3] = &savedirRedirCompactPatchSubstitutedDeleteDirectory;
        optionalHooks[0] = &savedirRedirCompactPatchHookCreateFile;
        optionalHooks[1] = &savedirRedirCompactPatchHookDeleteFile;
        optionalHooks[2] = &savedirRedirCompactPatchHookCreateDirectory;
        optionalHooks[3] = &savedirRedirCompactPatchHookDeleteDirectory;
    }
    u32 optionalFunctions[] = {
        fsTryCreateFile,
        fsTryDeleteFile,
        fsTryCreateDirectory,
        fsTryDeleteDirectory,
    };
    u32 directoryEntryOffset = (u32)directoryEntry - (u32)payload;
    u32 fileSubstitutedOffset = (u32)fileSubstituted - (u32)payload;
    u32 fileHookOffset = (u32)fileHook - (u32)payload;
    u32 directoryHookOffset = (u32)directoryHook - (u32)payload;

    u32 fileInstruction = *(u32 *)(code + fsTryOpenFile);
    if(chainedOpenFile != 0xFFFFFFFF)
    {
        // LayeredFS already owns the entry.  Re-encode its position-relative
        // branch at our substituted-instruction slot, producing the chain:
        // SaveDir -> LayeredFS -> original SDK function.
        if((fileInstruction & 0xFF000000) != 0xEA000000)
            return RAW_SAVE_PATCH_LAYEREDFS_CHAIN;
        s32 branchOffset = ((s32)(fileInstruction << 8)) >> 6;
        u32 layeredFsEntry = (u32)((s32)(fsTryOpenFile + 8) +
                                   branchOffset);
        *fileSubstituted =
            MAKE_BRANCH(payloadOffset + fileSubstitutedOffset,
                        layeredFsEntry);
    }
    else
        *fileSubstituted = fileInstruction;
    *fileHook = MAKE_BRANCH(payloadOffset + fileHookOffset,
                            fsTryOpenFile + 4);
    if(fsTryOpenDirectory != 0xFFFFFFFF)
    {
        *directorySubstituted = *(u32 *)(code + fsTryOpenDirectory);
        *directoryHook =
            MAKE_BRANCH(payloadOffset + directoryHookOffset,
                        fsTryOpenDirectory + 4);
    }
    for(u32 i = 0; i < 4; i++)
    {
        if(optionalFunctions[i] == 0xFFFFFFFF) continue;
        u32 hookOffset = (u32)optionalHooks[i] - (u32)payload;
        *optionalSubstituted[i] = *(u32 *)(code + optionalFunctions[i]);
        *optionalHooks[i] = MAKE_BRANCH(payloadOffset + hookOffset,
                                        optionalFunctions[i] + 4);
    }
    if(useFullBackend)
    {
        u32 mountOriginalOffset = (u32)&savedirRedirPatchMountOriginal -
                                  (u32)savedirRedirPatch;
        savedirRedirPatchMountOriginal =
            MAKE_BRANCH(payloadOffset + mountOriginalOffset, fsMountArchive);
        savedirRedirPatchInitializedAddress = stateAddress;
        savedirRedirPatchInitialState = saveInitialized ? 1 : 2;
    }
    memcpy(titleId, "0000000000000000", 16);
    progIdToStr(titleId + 15, progId);
    memcpy(selectedRomId, romId, 16);
    if(useFullBackend)
    {
        memcpy(savedirRedirPatchArchiveTitleId, titleId, 16);
        memcpy(savedirRedirPatchArchiveRomId, romId, 16);
    }

    memcpy(code + payloadOffset, payload, payloadSize);

    // Commit all supporting behavior first and the mount lifecycle last.
    // For an ordinary directory-backed archive, SaveData commit is a no-op;
    // the original caller still proceeds through its normal data: unmount.
    *(u32 *)(code + fsTryOpenFile) =
        MAKE_BRANCH(fsTryOpenFile, payloadOffset);
    if(fsTryOpenDirectory != 0xFFFFFFFF)
        *(u32 *)(code + fsTryOpenDirectory) =
            MAKE_BRANCH(fsTryOpenDirectory,
                        payloadOffset + directoryEntryOffset);
    for(u32 i = 0; i < 4; i++)
    {
        if(optionalFunctions[i] == 0xFFFFFFFF) continue;
        u32 entryOffset = (u32)optionalEntries[i] - (u32)payload;
        *(u32 *)(code + optionalFunctions[i]) =
            MAKE_BRANCH(optionalFunctions[i], payloadOffset + entryOffset);
    }
    *(u32 *)(code + fsCommitSaveData) = 0xE3A00000; // mov r0, #0
    *(u32 *)(code + fsCommitSaveData + 4) = 0xE12FFF1E; // bx lr
    if(fsGetThisSaveDataSecureValue != 0xFFFFFFFF)
    {
        // A directory-backed raw title has no entry in FS's anti-rollback
        // database.  Gamecard saves do not use that database, so make only
        // this raw-title SDK query succeed with the gamecard flag set.  The
        // complete stub is written in place and does not consume any of the
        // scarce text-padding payload space.
        static const u32 secureValueStub[] = {
            0xE3A0C000, // mov r12, #0
            0xE5C1C000, // strb r12, [r1]  (value does not exist)
            0xE3A00001, // mov r0, #1
            0xE5C20000, // strb r0, [r2]   (gamecard save semantics)
            0xE3A00000, // mov r0, #0
            0xE5830000, // str r0, [r3]
            0xE5830004, // str r0, [r3, #4]
            0xE12FFF1E, // bx lr           (Result success)
        };
        memcpy(code + fsGetThisSaveDataSecureValue, secureValueStub,
               sizeof(secureValueStub));
    }
    if(fsSetThisSaveDataSecureValue != 0xFFFFFFFF)
    {
        // The redirected archive persists ordinary SD files and has no entry
        // in FS's installed-title anti-rollback database.  Treat the paired
        // secure-value update as successfully completed for this active raw
        // title, matching the gamecard-style query semantics above.
        *(u32 *)(code + fsSetThisSaveDataSecureValue) = 0xE3A00000;
        *(u32 *)(code + fsSetThisSaveDataSecureValue + 4) = 0xE12FFF1E;
    }
    if(useFullBackend)
    {
        u32 mountEntryOffset = (u32)savedirRedirPatchMount -
                               (u32)savedirRedirPatch;
        u32 formatEntryOffset = (u32)savedirRedirPatchFormatSaveData -
                                (u32)savedirRedirPatch;
        u32 deleteSaveEntryOffset = (u32)savedirRedirPatchDeleteSaveData -
                                    (u32)savedirRedirPatch;
        *(u32 *)(code + fsFormatSaveData) =
            MAKE_BRANCH(fsFormatSaveData,
                        payloadOffset + formatEntryOffset);
        if(fsDeleteSaveData != 0xFFFFFFFF)
            *(u32 *)(code + fsDeleteSaveData) =
                MAKE_BRANCH(fsDeleteSaveData,
                            payloadOffset + deleteSaveEntryOffset);
        *(u32 *)(code + saveMountCall) =
            MAKE_BRANCH_LINK(saveMountCall,
                             payloadOffset + mountEntryOffset);
    }
    else
    {
        // The compact backend is the proven pre-lifecycle implementation:
        // keep the SDK mount call intact and substitute only ARCHIVE_SDMC.
        *(u32 *)(code + saveMountCall - 8) = 0xE3A01009;
    }

    return RAW_SAVE_PATCH_APPLIED;
}

static inline bool patchLayeredFs(u64 progId, u8 *code, u32 size,
                                  u32 textSize, u32 roSize, u32 dataSize,
                                  u32 roAddress, u32 dataAddress,
                                  u32 *patchedOpenFile)
{
    /* Here we look for "/luma/titles/[u64 titleID in hex, uppercase]/romfs"
       If it exists it should be a folder containing ROMFS files */

    *patchedOpenFile = 0xFFFFFFFF;

    char path[] = "/luma/titles/0000000000000000/romfs";
    progIdToStr(path + 28, progId);

    u32 archiveId = checkLumaDir(path);

    if(!archiveId) return true;

    u32 fsMountArchive = 0xFFFFFFFF,
        fsUnMountArchive = 0xFFFFFFFF,
        fsRegisterArchive = 0xFFFFFFFF,
        fsTryOpenFile = 0xFFFFFFFF,
        fsOpenFileDirectly = 0xFFFFFFFF,
        payloadOffset = 0,
        pathOffset = 0,
        pathAddress = 0xDEADCAFE;

    if(!findLayeredFsSymbols(code, textSize, &fsMountArchive, &fsRegisterArchive, &fsTryOpenFile, &fsOpenFileDirectly, &fsUnMountArchive) ||
       !findLayeredFsPayloadOffset(code, textSize, roSize, dataSize, roAddress, dataAddress, &payloadOffset, &pathOffset, &pathAddress)) return false;

    static const char *updateRomFsMounts[] = { "ro2:",
                                               "rom2:",
                                               "rex:",
                                               "patch:",
                                               "ext:",
                                               "rom:" };

    bool isMarioKart7 = (u32)progId == 0x00030600 || //JPN MK7
                        (u32)progId == 0x00030700 || //EUR MK7
                        (u32)progId == 0x00030800 || //USA MK7
                        (u32)progId == 0x00030A00 || //KOR MK7
                        (u32)progId == 0x0008B400;   //TWN MK7
                        // Exclude CHN as it never got updates

    const char *updateRomFsMount;

    if (isMarioKart7)
    {
        updateRomFsMount = "pat1"; // Isolated to prevent false-positives
    }

    else
    {
        u32 updateRomFsIndex;

        //Locate update RomFS
        for(updateRomFsIndex = 0; updateRomFsIndex < sizeof(updateRomFsMounts) / sizeof(char *) - 1; updateRomFsIndex++)
        {
            u32 patternSize = strlen(updateRomFsMounts[updateRomFsIndex]);
            u8 temp[7];
            temp[0] = 0;
            memcpy(temp + 1, updateRomFsMounts[updateRomFsIndex], patternSize);
            if(memsearch(code, temp, size, patternSize + 1) != NULL) break;
        }
        updateRomFsMount = updateRomFsMounts[updateRomFsIndex];
    }

    //Setup the payload
    u8 *payload = code + payloadOffset;

    romfsRedirPatchSubstituted1 = *(u32 *)(code + fsOpenFileDirectly);
    romfsRedirPatchHook1 = MAKE_BRANCH(payloadOffset + (u32)&romfsRedirPatchHook1 - (u32)romfsRedirPatch, fsOpenFileDirectly + 4);
    romfsRedirPatchSubstituted2 = *(u32 *)(code + fsTryOpenFile);
    romfsRedirPatchHook2 = MAKE_BRANCH(payloadOffset + (u32)&romfsRedirPatchHook2 - (u32)romfsRedirPatch, fsTryOpenFile + 4);
    romfsRedirPatchCustomPath = pathAddress;
    romfsRedirPatchFsMountArchive = MAKE_BRANCH_LINK(payloadOffset + (u32)&romfsRedirPatchFsMountArchive - (u32)romfsRedirPatch, fsMountArchive);
    romfsRedirPatchFsUnMountArchive = MAKE_BRANCH_LINK(payloadOffset + (u32)&romfsRedirPatchFsUnMountArchive - (u32)romfsRedirPatch, fsUnMountArchive);
    romfsRedirPatchFsRegisterArchive = MAKE_BRANCH_LINK(payloadOffset + (u32)&romfsRedirPatchFsRegisterArchive - (u32)romfsRedirPatch, fsRegisterArchive);
    romfsRedirPatchArchiveId = archiveId;
    memcpy(&romfsRedirPatchUpdateRomFsMount, updateRomFsMount, 4);

    memcpy(payload, romfsRedirPatch, romfsRedirPatchSize);

    memcpy(code + pathOffset, "lf:", 3);
    memcpy(code + pathOffset + 3, path, sizeof(path));

    //Place the hooks
    *(u32 *)(code + fsOpenFileDirectly) = MAKE_BRANCH(fsOpenFileDirectly, payloadOffset);
    *(u32 *)(code + fsTryOpenFile) = MAKE_BRANCH(fsTryOpenFile, payloadOffset + 12);
    *patchedOpenFile = fsTryOpenFile;

    return true;
}

void patchCode(u64 progId, u16 progVer, u8 *code, u32 size, u32 textSize, u32 roSize, u32 dataSize, u32 bssSize, u32 roAddress, u32 dataAddress)
{
    bool isHomeMenu = progId == 0x0004003000008F02LL || //USA HOME Menu
                      progId == 0x0004003000008202LL || //JPN HOME Menu
                      progId == 0x0004003000009802LL || //EUR HOME Menu
                      progId == 0x000400300000A902LL || //KOR HOME Menu
                      progId == 0x000400300000A102LL || //CHN HOME Menu
                      progId == 0x000400300000B102LL;   //TWN HOME Menu

    bool isApp = ((progId >> 32) & ~0x12) == 0x00040000;
    bool isApplet = (progId >> 32) == 0x00040030;
    bool isSysmodule = (progId >> 32) == 0x00040130;
    u32 layeredFsOpenFile = 0xFFFFFFFF;

    if(isHomeMenu)
    {
        // Preserve the exact decompressed image before any Luma patches.  A
        // HOME-side fatal Result only provides the reporting PC; this dump
        // lets us resolve that PC without guessing or hard-coding a firmware
        // revision.  It is written once per boot and never read at runtime.
        dumpHomeMenuCode(progId, progVer, code, size, textSize, roSize,
                         dataSize, roAddress, dataAddress);

        bool applyRegionFreePatch = true;

        switch(progId)
        {
            case 0x0004003000008F02LL: //USA HOME Menu
            case 0x0004003000008202LL: //JPN HOME Menu
            case 0x0004003000009802LL: //EUR HOME Menu
                if(progVer <= 4) applyRegionFreePatch = false;
                break;
            case 0x000400300000A902LL: //KOR HOME Menu
                if(!progVer) applyRegionFreePatch = false;
                break;
        }

        if(applyRegionFreePatch)
        {
            static const u8 pattern[] = {
                0x0A, 0x0C, 0x00, 0x10
            },
                            patch[] = {
                0x01, 0x00, 0xA0, 0xE3, 0x1E, 0xFF, 0x2F, 0xE1
            };

            //Patch SMDH region check
            if(!patchMemory(code, textSize,
                    pattern,
                    sizeof(pattern), -31,
                    patch,
                    sizeof(patch), 1
                )) goto error;
        }

        //Patch SMDH region check for manuals
        u32 i;
        for(i = 4; i < textSize; i += 4)
        {
            u32 *code32 = (u32 *)(code + i);
            if(code32[1] == 0xE1A0000D && (*code32 & 0xFFFFFF00) == 0x0A000000 && (code32[-1] & 0xFFFFFF00) == 0xE1110000)
                {
                    *code32 = 0xE320F000;
                    break;
                }
        }

        if(i == textSize) goto error;

        //Patch DS flashcart whitelist check
        static const u8 pattern[] = {
            0x10, 0xD1, 0xE5, 0x08, 0x00, 0x8D
        };

        u8 *temp = memsearch(code, pattern, textSize, sizeof(pattern));

        if(temp == NULL) goto error;

        u32 additive = findFunctionStart(code, (u32)(temp - code - 1));

        if(additive == 0xFFFFFFFF) goto error;

        u32 *off = (u32 *)(code + additive);

        off[0] = 0xE3A00000; //mov r0, #0
        off[1] = 0xE12FFF1E; //bx lr
    }

    else if((progId == 0x0004001000021000LL || //USA MSET
             progId == 0x0004001000020000LL || //JPN MSET
             progId == 0x0004001000022000LL || //EUR MSET
             progId == 0x0004001000026000LL || //CHN MSET
             progId == 0x0004001000027000LL || //KOR MSET
             progId == 0x0004001000028000LL)) //TWN MSET
    {
        if (CONFIG(PATCHVERSTRING))
        {
            static const u16 pattern[] = u"Ve";
            const u16 *patch;
            u32 patchSize = 0,
            currentNand = BOOTCFG_NAND;

            u16 customVerString[19];
            loadCustomVerString(customVerString, &patchSize, currentNand);

            if(patchSize != 0) patch = customVerString;
            else
            {
                patchSize = 8;

                static const u16 *const verStringNandEmu[] = { u" Emu", u"Emu2", u"Emu3", u"Emu4" };
                patch = currentNand == 0 ? u" Sys" : verStringNandEmu[BOOTCFG_EMUINDEX];
            }

            //Patch Ver. string
            if(!patchMemory(code, textSize,
                    pattern,
                    sizeof(pattern) - 2, 0,
                    patch,
                    patchSize, 1
                )) goto error;
        }

        // Allow date picker to select year up to 2099, not just 2050.
        // NNID user's year-of-birth seems to have a similar restriction,
        // I'm not removing that as long as any NNID stuff is still active.

        // Patch date picker check on entry (date load):
        // Look for:
        // 32 00 5x E3 CMP             Rx, #0x32
        // ...
        // 32 x0 A0 C3 MOVGT           Rx, #0x32
        u32 *off = (u32 *)code;
        for (; (u8 *)off < code + textSize && ((off[0] & 0xFFF0FFFF) != 0xE3500032 || (off[2] & 0xFFFF0FFF) != 0xC3A00032); off++)
        {
            if (((off[0] >> 16) & 0xF) != ((off[2] >> 12) & 0xF)) // ensure same register used
                continue;
        }
        if ((u8 *)off >= code + textSize) goto error;
        off[0] = (off[0] & ~0xFF) | 99;
        off[2] = (off[2] & ~0xFF) | 99;

        // Patch date picker actions:
        // Look for:
        // 01 00 80 E2 ADD             R0, R0, #1
        // 32 00 50 E3 CMP             R0, #0x32
        off = (u32 *)code;
        for (; (u8 *)off < code + textSize && (off[0] != 0xE2800001 || off[1] != 0xE3500032); off++);
        if ((u8 *)off >= code + textSize) goto error;

        off[1] = (off[1] & ~0xFF) | 99; // patch increment wrap-around compare instruction
        off[9] = (off[9] & ~0xFF) | 99; // patch decrement wrap-around conditional move instruction
    }

    else if(progId == 0x0004013000008002LL) //NS
    {
        if(progVer > 4)
        {
            static const u8 pattern[] = {
                0x0C, 0x18, 0xE1, 0xD8
            },
                            patch[] = {
                0x0B, 0x18, 0x21, 0xC8
            };

            //Disable updates from foreign carts (makes carts region-free)
            u32 ret = patchMemory(code, textSize,
                          pattern,
                          sizeof(pattern), 0,
                          patch,
                          sizeof(patch), 2
                      );

            if(ret == 0 || (ret == 1 && progVer > 0xB)) goto error;
        }

        if(isN3DS)
        {
            u32 cpuSetting = MULTICONFIG(NEWCPU);

            if(cpuSetting != 0)
            {
                static const u8 pattern[] = {
                    0x0C, 0x00, 0x94, 0x15
                };

                u32 *off = (u32 *)memsearch(code, pattern, textSize, sizeof(pattern));

                if(off == NULL) goto error;

                //Patch N3DS CPU Clock and L2 cache setting
                *(off - 4) = *(off - 3);
                *(off - 3) = *(off - 1);
                memmove(off - 1, off, 16);
                *(off + 3) = 0xE3800000 | cpuSetting;
            }
        }

        if(progVer > 0x12)
        {
            static const u8 pattern[] = {
                0x00, 0xB1, 0x15, 0x00
            };

            u8 *roStart = code + ((textSize + 4095) & 0xFFFFF000),
               *start = memsearch(roStart, pattern, roSize, sizeof(pattern));

            if(start == NULL) goto error;

            start++;
            u8 *end;
            for(end = start + 8; *(u32 *)end != 0xCC010000; end += 8)
                if(end >= roStart + roSize - 12) goto error;

            memset(start, 0, end - start);
        }
    }

    else if((progId & ~0xF0000001ULL) == 0x0004013000001702LL) //CFG, SAFE_FIRM CFG
    {
        static const u8 pattern[] = {
            0x06, 0x46, 0x10, 0x48
        },
                        patch[] = {
            0x00, 0x26
        };

        //Disable SecureInfo signature check (redundant)
        if(!patchMemory(code, textSize,
                pattern,
                sizeof(pattern), 0,
                patch,
                sizeof(patch), 1
            )) goto error;

        if(secureInfoExists())
        {
            static const u16 pattern[] = u"Sec",
                             patch[] = u"C";

            //Use SecureInfo_C
            if(patchMemory(code + ((textSize + 4095) & 0xFFFFF000), roSize,
                   pattern,
                   sizeof(pattern) - 2, 22,
                   patch,
                   sizeof(patch) - 2, 2
               ) != 2) goto error;
        }
    }

    else if(progId == 0x0004013000003702LL && progVer > 0) //RO
    {
        static const u8 pattern[] = {
            0x20, 0xA0, 0xE1, 0x8B
        },
                        pattern2[] = {
            0xE1, 0x30, 0x40, 0x2D
        },
                        pattern3[] = {
            0x2D, 0xE9, 0x01, 0x70
        },
                        patch[] = {
            0x00, 0x00, 0xA0, 0xE3, 0x1E, 0xFF, 0x2F, 0xE1 //mov r0, #0; bx lr
        };

        //Disable CRR0 signature (RSA2048 with SHA256) check (redundant) and CRO0/CRR0 SHA256 hash checks (section hashes, and hash table)
        if(!patchMemory(code, textSize,
                pattern,
                sizeof(pattern), -9,
                patch,
                sizeof(patch), 1
            ) ||
           !patchMemory(code, textSize,
                pattern2,
                sizeof(pattern2), 1,
                patch,
                sizeof(patch), 1
            ) ||
           !patchMemory(code, textSize,
                pattern3,
                sizeof(pattern3), -2,
                patch,
                sizeof(patch), 1
            )) goto error;
    }

    else if(progId == 0x0004013000002802LL) //DLP
    {
        static const u8 pattern[] = {
            0x0C, 0xAC, 0xC0, 0xD8
        },
                        patch[] = {
            0x00, 0x00, 0x00, 0x00
        };

        static const u8 pattern2[] = {
            0x20, 0x82, 0xa8, 0x7e, 0x00, 0x28, 0x00, 0xd0, 0x01, 0x20, 0xa0, 0x77
        },
                        pattern3[] = {
            0x42
        },
                        patch2[] = {
            0xC0, 0x46 // mov r8, r8
        };

        //Patch DLP region check
        if(!patchMemory(code, textSize,
                pattern,
                sizeof(pattern), 0,
                patch,
                sizeof(patch), 1
            )) goto error;

        // Patch DLP client region check
        u8 *found = memsearch(code, pattern2, textSize, sizeof(pattern2));

        if (!patchMemory(found, textSize,
               pattern3,
               sizeof(pattern3), 1,
               patch2,
               sizeof(patch2), 1
            )) goto error;
    }

    else if((progId & ~0xF0000001ULL) == 0x0004013000001A02LL) //DSP, SAFE_FIRM DSP
    {
        // This patch is redundant
        static const u8 pattern[] = {
            0xE3, 0x10, 0x10, 0x80, 0xE2
        },
                        patch[] = {
            0x00, 0x20, 0xA0, 0xE3
        };

        //Patch DSP signature check
        if(!patchMemory(code, textSize,
                pattern,
                sizeof(pattern), -3,
                patch,
                sizeof(patch), 1
            )) goto error;
    }

    if (isSysmodule && CONFIG(LOADEXTFIRMSANDMODULES))
    {
        if(!patcherApplyCodeBpsPatch(progId, code, size)) goto error;
        if(!applyCodeIpsPatch(progId, code, size)) goto error;
    }

    if(CONFIG(PATCHGAMES) && !(isApp && nextGamePatchDisabled))
    {
        if (!isSysmodule)
        {
            if(!patcherApplyCodeBpsPatch(progId, code, size)) goto error;
            if(!applyCodeIpsPatch(progId, code, size)) goto error;
        }

        if(isApp || isApplet)
        {
            u8 mask,
               regionId,
               languageId,
               countryId,
               stateId;

            if(isLumaWithKext && loadTitleLocaleConfig(progId, &mask, &regionId, &languageId, &countryId, &stateId))
                svcKernelSetState(0x10001, ((u32)stateId << 24) | ((u32)countryId << 16) | ((u32)languageId << 8) | ((u32)regionId << 4) | (u32)mask , progId);
            if(!patchLayeredFs(progId, code, size, textSize, roSize, dataSize,
                               roAddress, dataAddress, &layeredFsOpenFile))
                goto error;
        }
    }

    if(isApp)
    {
        // A title whose SDK layout the redirect cannot recognise still boots
        // with its official save path instead of taking the system down.
        u32 saveStage = patchRawSaveDirectory(progId, code, textSize, dataSize,
                                              bssSize, dataAddress,
                                              layeredFsOpenFile);
        if(saveStage != RAW_SAVE_PATCH_APPLIED)
            logRawSavePatchFailure(progId, saveStage);
    }

    nextGamePatchDisabled = false;
    return;

error:
    svcBreak(USERBREAK_ASSERT);
}
