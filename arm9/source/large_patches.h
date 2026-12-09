/*
*   This file is part of Luma3DS
*   Copyright (C) 2016-2020 Aurora Wright, TuxSH
*
*   This program is free software: you can redistribute it and/or modify
*   it under the terms of the GNU General Public License as published by
*   the Free Software Foundation, either version 3 of the License, or
*   (at your option) any later version.
*
*   This program is distributed in the hope that it will be useful,
*   but WITHOUT ANY WARRANTY; without even the implied warranty of
*   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
*   GNU General Public License for more details.
*
*   You should have received a copy of the GNU General Public License
*   along with this program.  If not, see <http://www.gnu.org/licenses/>.
*
*   Additional Terms 7.b and 7.c of GPLv3 apply to this file:
*       * Requiring preservation of specified reasonable legal notices or
*         author attributions in that material or in the Appropriate Legal
*         Notices displayed by works containing it.
*       * Prohibiting misrepresentation of the origin of that material,
*         or requiring that modified versions of such material be marked in
*         reasonable ways as different from the original version.
*/

#pragma once

#include "types.h"

extern const u8 emunandPatch[];
extern const u8 emunandProtoPatch[];
extern const u8 emunandProtoCidPatch[];
extern const u8 emunandProtoPatch238[];
extern const u8 emunandProtoCidPatch1200[];
extern const u8 emunandProtoPatch1200[];
extern const u32 emunandPatchSize, emunandPatchBssSize;
extern u32 emunandPatchSdmmcStructPtr, emunandPatchNandOffset, emunandPatchNcsdHeaderOffset;
extern u32 emunandPatchNandCid[4];

extern const u8 rebootPatch[];
extern const u32 rebootPatchSize;
extern u32 rebootPatchFopenPtr;
extern u16 rebootPatchFileName[80+1];

extern const u8 readFileSHA256Vtab11Patch[];
extern u32 readFileSHA256Vtab11PatchCtorPtr;
extern u32 readFileSHA256Vtab11PatchInitPtr;
extern u32 readFileSHA256Vtab11PatchProcessPtr;

extern const u8 rawImgDiagPatch[], rawImgBackendPatch[];
extern const u8 rawImgOpenCaptureHook[], rawImgInstalledStatePostInitHook[];
extern const u8 rawImgRawFactoryOpen[], rawImgRawFactoryRelease[];
extern const u8 rawImgRawFactoryVtable[];
extern const u8 rawImgRawFactoryOpenFailed[];
extern const u8 rawImgRawFileReadContinue[];
extern const u8 rawImgRawFileGetSize[], rawImgContentSizeCompareHook[];
extern u16 rawImgContentSizeCompareOp1, rawImgContentSizeCompareOp2;
extern u16 rawImgContentSizeOwnerLoad;
extern const u8 rawImgInstalledContentCheckHook[];
extern const u8 rawImgInstalledDigestHook[];
extern const u8 rawImgBackendInnerRead[], rawImgBackendRead[];
extern const u32 rawImgDiagPatchSize, rawImgBackendPatchSize;
extern u32 rawImgBackendAddress;
extern u32 rawImgAllocatorVeneerPtr, rawImgStateContinuationPtr;
extern u32 rawImgDigestHelperPtr;
extern u32 rawImgRawFactoryNoopPtr1, rawImgRawFactoryNoopPtr2;
extern u32 rawImgRawFactoryOpenPtr, rawImgRawFactoryReleasePtr;
extern u32 rawImgBackendGetSizePtr;
extern u32 rawImgBackendRawFileVtablePtr;
extern u32 rawImgBackendRawFileNoopPtr;
extern u32 rawImgBackendInnerReadPtr;
extern u32 rawImgBackendExtendedReadPtr, rawImgBackendSpecialReadPtr;
extern u32 rawImgBackendReadContinuePtr;

extern const u8 rawImgLegacy2DiagPatch[], rawImgLegacy2BackendPatch[];
extern const u8 rawImgLegacy2OpenCaptureHook[];
extern const u8 rawImgLegacy2InstalledStatePostInitHook[];
extern const u8 rawImgLegacy2RawFactoryOpen[];
extern const u8 rawImgLegacy2ContentSizeCompareHook[];
extern const u8 rawImgLegacy2InstalledContentCheckHook[];
extern const u8 rawImgLegacy2InstalledDigestHook[];
extern const u8 rawImgLegacy2RawFileRead[], rawImgLegacy2RawFileGetSize[];
extern const u32 rawImgLegacy2DiagPatchSize, rawImgLegacy2BackendPatchSize;
extern u32 rawImgLegacy2BackendAddress, rawImgLegacy2AllocatorPtr;
extern u32 rawImgLegacy2StateContinuationPtr, rawImgLegacy2DigestHelperPtr;
extern u32 rawImgLegacy2RawFactoryNoopPtr1;
extern u32 rawImgLegacy2RawFactoryNoopPtr2;
extern u32 rawImgLegacy2RawFactoryOpenPtr;
extern u32 rawImgLegacy2RawFactoryReleasePtr;
extern u32 rawImgLegacy2BackendRawFileVtablePtr;
extern u32 rawImgLegacy2BackendRawFileDtorPtr;
extern u32 rawImgLegacy2BackendRawFileReleasePtr;
extern u32 rawImgLegacy2BackendRawFileNoopPtr;
extern u32 rawImgLegacy2BackendRawFileReadPtr;
extern u32 rawImgLegacy2BackendRawFileGetSizePtr;

extern const u8 rawImgLegacy1PrimaryPatch[], rawImgLegacy1ConfigValidatePatch[];
extern const u8 rawImgLegacy1ConfigAllocPatch[], rawImgLegacy1ConfigInitPatch[];
extern const u8 rawImgLegacy1ConfigPublishPatch[], rawImgLegacy1StatePatch[];
extern const u8 rawImgLegacy1ReadPatch[], rawImgLegacy1BoundsPatch[];
extern const u8 rawImgLegacy1DispatchPatch[], rawImgLegacy1CapturePatch[];
extern const u8 rawImgLegacy1BuildArchivePatch[], rawImgLegacy1BuildFilePatch[];
extern const u8 rawImgLegacy1BuildClonePatch[], rawImgLegacy1MethodsPatch[];
extern const u8 rawImgLegacy1GetSizePatch[];
extern const u8 rawImgLegacy1OpenCaptureHook[], rawImgLegacy1StateHook[];
extern const u8 rawImgLegacy1RawFileRead[], rawImgLegacy1RawFileGetSize[];
extern const u8 rawImgLegacy1ArchiveOpen[], rawImgLegacy1StateCount[];
extern const u8 rawImgLegacy1StateSelect[], rawImgLegacy1Noop[];
extern const u8 rawImgLegacy1BackendRoot[];
extern const u8 rawImgLegacy1CommandReply[];
extern const u32 rawImgLegacy1PrimaryPatchSize;
extern const u32 rawImgLegacy1ConfigValidatePatchSize;
extern const u32 rawImgLegacy1ConfigAllocPatchSize;
extern const u32 rawImgLegacy1ConfigInitPatchSize;
extern const u32 rawImgLegacy1ConfigPublishPatchSize;
extern const u32 rawImgLegacy1StatePatchSize, rawImgLegacy1ReadPatchSize;
extern const u32 rawImgLegacy1BoundsPatchSize, rawImgLegacy1DispatchPatchSize;
extern const u32 rawImgLegacy1CapturePatchSize;
extern const u32 rawImgLegacy1BuildArchivePatchSize;
extern const u32 rawImgLegacy1BuildFilePatchSize;
extern const u32 rawImgLegacy1BuildClonePatchSize;
extern const u32 rawImgLegacy1MethodsPatchSize;
extern const u32 rawImgLegacy1GetSizePatchSize;
extern u32 rawImgLegacy1BackendRootPtr, rawImgLegacy1ConfigurePtr;
extern u32 rawImgLegacy1ConfigAllocPtr, rawImgLegacy1ConfigValidateReplyPtr;
extern u32 rawImgLegacy1ConfigAllocatorPtr, rawImgLegacy1ConfigInitPtr;
extern u32 rawImgLegacy1ConfigAllocReplyPtr;
extern u32 rawImgLegacy1ConfigBuildArchivePtr, rawImgLegacy1ConfigPublishPtr;
extern u32 rawImgLegacy1ConfigPublishReplyPtr;
extern u32 rawImgLegacy1StateBackendRootPtr, rawImgLegacy1BoundsHandlerPtr;
extern u32 rawImgLegacy1CommandEntryPtr, rawImgLegacy1DispatcherContinuePtr;
extern u32 rawImgLegacy1BackendNoopPtr, rawImgLegacy1BuildFilePtr;
extern u32 rawImgLegacy1ReadPtr, rawImgLegacy1GetSizePtr;
extern u32 rawImgLegacy1BuildClonePtr, rawImgLegacy1OfficialStateVtablePtr;
extern u32 rawImgLegacy1CloneBackendRootPtr;
