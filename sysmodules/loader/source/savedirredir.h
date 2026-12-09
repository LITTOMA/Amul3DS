#pragma once

#include <3ds/types.h>

extern const u8 savedirRedirPatch[];
extern const u8 savedirRedirPatchMount[];
extern const u8 savedirRedirPatchFormatSaveData[];
extern const u8 savedirRedirPatchDeleteSaveData[];
extern const u8 savedirRedirPatchDirectory[];
extern const u8 savedirRedirPatchCreateFile[];
extern const u8 savedirRedirPatchDeleteFile[];
extern const u8 savedirRedirPatchCreateDirectory[];
extern const u8 savedirRedirPatchDeleteDirectory[];
extern const u32 savedirRedirPatchSize;

extern u32 savedirRedirPatchSubstitutedFile;
extern u32 savedirRedirPatchHookFile;
extern u32 savedirRedirPatchSubstitutedDirectory;
extern u32 savedirRedirPatchHookDirectory;
extern u32 savedirRedirPatchSubstitutedCreateFile;
extern u32 savedirRedirPatchHookCreateFile;
extern u32 savedirRedirPatchSubstitutedDeleteFile;
extern u32 savedirRedirPatchHookDeleteFile;
extern u32 savedirRedirPatchSubstitutedCreateDirectory;
extern u32 savedirRedirPatchHookCreateDirectory;
extern u32 savedirRedirPatchSubstitutedDeleteDirectory;
extern u32 savedirRedirPatchHookDeleteDirectory;
extern u32 savedirRedirPatchMountOriginal;
extern u32 savedirRedirPatchInitializedAddress;
extern u32 savedirRedirPatchInitialState;
extern char savedirRedirPatchCustomPath[];
extern char savedirRedirPatchArchivePath[];
extern char savedirRedirPatchArchiveTitleId[];
extern char savedirRedirPatchArchiveRomId[];
extern char savedirRedirPatchTitleId[];
extern char savedirRedirPatchRomId[];

extern const u8 savedirRedirCompactPatch[];
extern const u8 savedirRedirCompactPatchDirectory[];
extern const u8 savedirRedirCompactPatchCreateFile[];
extern const u8 savedirRedirCompactPatchDeleteFile[];
extern const u8 savedirRedirCompactPatchCreateDirectory[];
extern const u8 savedirRedirCompactPatchDeleteDirectory[];
extern const u32 savedirRedirCompactPatchSize;

extern u32 savedirRedirCompactPatchSubstitutedFile;
extern u32 savedirRedirCompactPatchHookFile;
extern u32 savedirRedirCompactPatchSubstitutedDirectory;
extern u32 savedirRedirCompactPatchHookDirectory;
extern u32 savedirRedirCompactPatchSubstitutedCreateFile;
extern u32 savedirRedirCompactPatchHookCreateFile;
extern u32 savedirRedirCompactPatchSubstitutedDeleteFile;
extern u32 savedirRedirCompactPatchHookDeleteFile;
extern u32 savedirRedirCompactPatchSubstitutedCreateDirectory;
extern u32 savedirRedirCompactPatchHookCreateDirectory;
extern u32 savedirRedirCompactPatchSubstitutedDeleteDirectory;
extern u32 savedirRedirCompactPatchHookDeleteDirectory;
extern char savedirRedirCompactPatchCustomPath[];
extern char savedirRedirCompactPatchTitleId[];
extern char savedirRedirCompactPatchRomId[];
