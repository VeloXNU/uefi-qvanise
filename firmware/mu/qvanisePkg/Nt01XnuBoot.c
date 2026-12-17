#include "DiagnosticLayout.h"
#include "Nt01DxeCheckpoint.h"
#include "Nt01XnuBoot.h"
#include "Nt01FbLog.h"
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/TimerLib.h>
#include "Nt01VirtWdt.h"

#if defined(NT01_VELOBOOT) && NT01_VELOBOOT
#define NT01_BOOT_XNU 1
#include <Library/PrintLib.h>
#include "VeloUfsBlockIo.h"
#include "VeloDsuDiscover.h"
#include "VeloSpmiKey.h"
#elif NT01_XNU_FAT_BYTES
#define NT01_BOOT_XNU 1
#else
#define NT01_BOOT_XNU 0
#endif

#if NT01_BOOT_XNU
#include <Library/BaseMemoryLib.h>
#include <Library/DxeServicesLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
#include <Protocol/DiskIo.h>
#include <Protocol/SimpleFileSystem.h>
#include <Guid/FileInfo.h>
#include "UniXNULoader.h"
#include "Nt01BootArgsToml.h"

#define NT01_SECTOR_BYTES 512

STATIC EFI_BLOCK_IO_MEDIA mMedia = {
  .MediaId = 1,
  .MediaPresent = TRUE,
  .ReadOnly = TRUE,
  .BlockSize = NT01_SECTOR_BYTES,
  .IoAlign = 1,
#if NT01_XNU_FAT_BYTES
  .LastBlock = NT01_XNU_FAT_BYTES / NT01_SECTOR_BYTES - 1
#else
  .LastBlock = 0
#endif
};

STATIC struct {
  VENDOR_DEVICE_PATH Vendor;
  EFI_DEVICE_PATH_PROTOCOL End;
} mPath = {
  .Vendor = {
    { HARDWARE_DEVICE_PATH, HW_VENDOR_DP, { sizeof (VENDOR_DEVICE_PATH), 0 } },
    { 0x7f6545e8, 0xd024, 0x4d57, { 0x81, 0x90, 0x11, 0x02, 0x0e, 0x24, 0x04, 0x46 } }
  },
  .End = { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 } }
};

STATIC EFI_GUID mDarwinBootFile = {
  0x1b64af87, 0x8415, 0x4b57, { 0x9b, 0x16, 0x68, 0x0d, 0x70, 0x91, 0x3b, 0x9f }
};
STATIC EFI_GUID mLoaderGuid = UNIXNU_LOADER_PROTOCOL_GUID;

/* The diagnostic FV omits architectural services required to auto-dispatch
 * drivers without a DEPEX. Start only the filesystem providers. */
STATIC EFI_GUID mRamFatProviders[] = {
  { 0xcd3bafb6, 0x50fb, 0x4fe8, { 0x8e, 0x4e, 0xab, 0x74, 0xd2, 0xc1, 0xa6, 0x00 } }, /* EnglishDxe */
  { 0x6b38f7b4, 0xad98, 0x40e9, { 0x90, 0x93, 0xac, 0xa2, 0xb5, 0xa2, 0x53, 0xc4 } }, /* DiskIoDxe */
#if defined(NT01_VELOBOOT) && NT01_VELOBOOT
  { 0x1fa1f39e, 0xfeff, 0x4aae, { 0xbd, 0x7b, 0x38, 0xa0, 0x70, 0xa3, 0xb6, 0x09 } }, /* PartitionDxe */
#endif
  { 0x961578fe, 0xb6b7, 0x44c3, { 0xaf, 0x35, 0x6b, 0xc7, 0x05, 0xcd, 0x2b, 0x1f } }  /* EnhancedFatDxe */
};

STATIC EFI_STATUS EFIAPI
Reset (EFI_BLOCK_IO_PROTOCOL *This, BOOLEAN Verification)
{
  (VOID)This;
  (VOID)Verification;
  return EFI_SUCCESS;
}

STATIC UINT32 mReadMediaIdBad = 0;
STATIC UINT32 mReadAlignBad   = 0;

#if defined(NT01_VELOBOOT) && NT01_VELOBOOT
#define VELO_MAX_DISKS 4
typedef struct {
  VELO_DSU_DISK  Disk;
  CHAR8          PartName[32];
  CHAR8          BootArg[32];
  CHAR8          Label[48];
} VELO_DISK_CANDIDATE;

STATIC VELO_UFS_CTX        mVeloUfs;
STATIC VELO_DSU_DISK       mVeloDsu;
STATIC VELO_DISK_CANDIDATE mVeloDisks[VELO_MAX_DISKS];
STATIC UINTN               mVeloDiskCount = 0;
STATIC UINTN               mVeloActiveDiskIdx = 0;
STATIC BOOLEAN             mVeloUseSlotB = FALSE;
STATIC CHAR8               mVeloDefaultOsName[32] = "";
STATIC CHAR8               mVeloActiveSlotStr[16] = "slot_a";
STATIC CHAR8               mVeloDsuArg[32] = "dsu";

typedef struct __attribute__((packed)) {
  UINT32 Magic;
  UINT32 Version;
  UINT8  ActiveSlot;
  UINT8  FallbackSlot;
  UINT8  Status;
  UINT8  TriesLeft;
  UINT32 BootCount;
  UINT32 RollbackCount;
  UINT32 WdtBarkMs;
  UINT32 WdtBiteMs;
  UINT64 UpdatedEpoch;
  CHAR8  SlotARelease[64];
  CHAR8  SlotBRelease[64];
  CHAR8  LastError[128];
  UINT32 Crc32;
} VELO_BOOT_STATE_DISK;

STATIC UINT32
VeloCrc32 (
  IN CONST VOID  *Data,
  IN UINTN       Len
  )
{
  CONST UINT8  *P   = (CONST UINT8 *)Data;
  UINT32       Crc  = 0xFFFFFFFFU;
  UINTN        i;
  UINTN        b;

  for (i = 0U; i < Len; ++i) {
    Crc ^= P[i];
    for (b = 0U; b < 8U; ++b) {
      UINT32  Mask = (UINT32)(-(INT32)(Crc & 1U));
      Crc = (Crc >> 1) ^ (0xEDB88320U & Mask);
    }
  }
  return ~Crc;
}

STATIC BOOLEAN
VeloFileExists (
  IN EFI_FILE_HANDLE  Root,
  IN CHAR16           *Path
  )
{
  EFI_FILE_HANDLE  F = NULL;
  if (EFI_ERROR (Root->Open (Root, &F, Path, EFI_FILE_MODE_READ, 0ULL))) {
    return FALSE;
  }
  F->Close (F);
  return TRUE;
}

STATIC BOOLEAN
VeloTryReadBootState (
  IN  EFI_FILE_HANDLE  Root,
  OUT BOOLEAN          *UseSlotBOut
  )
{
  EFI_FILE_HANDLE       F   = NULL;
  VELO_BOOT_STATE_DISK  St;
  UINTN                 Sz  = sizeof (St);

  if (EFI_ERROR (Root->Open (Root, &F, L"\\boot_state.bin", EFI_FILE_MODE_READ, 0ULL))) {
    return FALSE;
  }
  if (EFI_ERROR (F->Read (F, &Sz, &St)) || (Sz != sizeof (St))) {
    F->Close (F);
    return FALSE;
  }
  F->Close (F);
  if ((St.Magic != 0x564C4253U) || (St.Version != 1U) ||
      (St.WdtBarkMs != 30000U) || (St.WdtBiteMs != 45000U) ||
      (VeloCrc32 (&St, OFFSET_OF (VELO_BOOT_STATE_DISK, Crc32)) != St.Crc32)) {
    return FALSE;
  }
  {
    UINT8  Chosen = St.ActiveSlot;
    if ((St.Status == 1U /* TRYING */ && St.TriesLeft == 0U) || (St.Status == 2U /* FAILED */)) {
      Chosen = St.FallbackSlot;
    }
    *UseSlotBOut = (Chosen == 1U);
#if NT01_FB_LOG
    Nt01FbLog (
      "VeloState act=%u fb=%u st=%u try=%u -> slot_%a",
      St.ActiveSlot,
      St.FallbackSlot,
      St.Status,
      St.TriesLeft,
      *UseSlotBOut ? "b" : "a"
      );
#endif
  }
  return TRUE;
}
#endif

STATIC EFI_STATUS EFIAPI
Read (EFI_BLOCK_IO_PROTOCOL *This, UINT32 MediaId, EFI_LBA Lba, UINTN Bytes, VOID *Buffer)
{
  (VOID)This;
  if (MediaId != mMedia.MediaId) {
    mReadMediaIdBad++;
    Nt01DxeCheckpoint (0x290, mReadMediaIdBad);
    return EFI_MEDIA_CHANGED;
  }
  if (Bytes % NT01_SECTOR_BYTES) {
    mReadAlignBad++;
    Nt01DxeCheckpoint (0x294, mReadAlignBad);
    return EFI_BAD_BUFFER_SIZE;
  }
  if (Bytes == 0) {
    return EFI_SUCCESS;
  }
  if (Buffer == NULL || Lba > mMedia.LastBlock ||
      Bytes / NT01_SECTOR_BYTES > mMedia.LastBlock + 1 - Lba) {
    return EFI_INVALID_PARAMETER;
  }

#if defined(NT01_VELOBOOT) && NT01_VELOBOOT
  return VeloDsuRead512 (&mVeloUfs, &mVeloDsu, (UINT64)Lba, (UINT32)(Bytes / NT01_SECTOR_BYTES), Buffer);
#else
  CopyMem (Buffer, (CONST VOID *)(UINTN)(NT01_XNU_FAT_BASE + Lba * NT01_SECTOR_BYTES), Bytes);
  return EFI_SUCCESS;
#endif
}

STATIC EFI_STATUS EFIAPI
Write (EFI_BLOCK_IO_PROTOCOL *This, UINT32 MediaId, EFI_LBA Lba, UINTN Bytes, VOID *Buffer)
{
  (VOID)This;
  (VOID)MediaId;
  (VOID)Lba;
  (VOID)Bytes;
  (VOID)Buffer;
  return EFI_WRITE_PROTECTED;
}

STATIC EFI_STATUS EFIAPI
Flush (EFI_BLOCK_IO_PROTOCOL *This)
{
  (VOID)This;
  return EFI_SUCCESS;
}

STATIC EFI_BLOCK_IO_PROTOCOL mBlock = {
  EFI_BLOCK_IO_PROTOCOL_REVISION, &mMedia, Reset, Read, Write, Flush
};

STATIC EFI_STATUS
StartFvImage (EFI_HANDLE Parent, EFI_GUID *File)
{
  EFI_DEVICE_PATH_PROTOCOL *Path;
  EFI_HANDLE Image;
  EFI_STATUS Status = GetFileDevicePathFromAnyFv (File, EFI_SECTION_PE32, 0, &Path);
  Nt01DxeCheckpoint (0x1c4, 0x4e543081);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = gBS->LoadImage (FALSE, Parent, Path, NULL, 0, &Image);
  Nt01DxeCheckpoint (0x1c8, EFI_ERROR (Status) ? 0x4e543083 : 0x4e543082);
  Nt01DxeCheckpoint (0x1d8, (UINT32)Status);
  FreePool (Path);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Nt01DxeCheckpoint (0x1cc, 0x4e543084);
  Status = gBS->StartImage (Image, NULL, NULL);
  Nt01DxeCheckpoint (0x1d0, 0x4e543085);
  Nt01DxeCheckpoint (0x1d4, (UINT32)Status);
  return Status;
}

STATIC EFI_STATUS
StartRamFatProviders (EFI_HANDLE Parent)
{
  for (UINTN Index = 0; Index < ARRAY_SIZE (mRamFatProviders); ++Index) {
    EFI_STATUS Status = StartFvImage (Parent, &mRamFatProviders[Index]);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
StartDarwinBoot (EFI_HANDLE Parent, UNIXNU_LOADER_PROTOCOL **Loader)
{
  Nt01DxeCheckpoint (0x1c0, 0x4e543080);
  EFI_STATUS Status = StartFvImage (Parent, &mDarwinBootFile);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Nt01DxeCheckpoint (0x1b4, 0x4e543090);
  Status = gBS->LocateProtocol (&mLoaderGuid, NULL, (VOID **)Loader);
  Nt01DxeCheckpoint (0x1b8, 0x4e543091);
  Nt01DxeCheckpoint (0x1ec, (UINT32)Status);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  return *Loader != NULL && (*Loader)->Revision == UNIXNU_LOADER_REVISION && (*Loader)->Boot != NULL ?
         EFI_SUCCESS : EFI_UNSUPPORTED;
}

STATIC EFI_STATUS
ValidateConventionalMemory (VOID)
{
  UINTN Length = 0, Key, Stride = 0;
  UINT32 Version;
  EFI_STATUS Status = gBS->GetMemoryMap (&Length, NULL, &Key, &Stride, &Version);
  if (Status != EFI_BUFFER_TOO_SMALL || Stride < sizeof (EFI_MEMORY_DESCRIPTOR) ||
      Length > MAX_UINTN - 4096) {
    return EFI_COMPROMISED_DATA;
  }

  Length += 4096;
  const UINTN Capacity = Length;
  EFI_MEMORY_DESCRIPTOR *Map = AllocatePool (Capacity);
  if (Map == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }
  Status = gBS->GetMemoryMap (&Length, Map, &Key, &Stride, &Version);
  if (EFI_ERROR (Status)) {
    FreePool (Map);
    return Status;
  }
  if (Stride < sizeof (*Map) || Stride % sizeof (UINT64) ||
      Length > Capacity || Length % Stride) {
    FreePool (Map);
    return EFI_COMPROMISED_DATA;
  }

  UINT64 FreePages = 0;
  for (UINTN Offset = 0; Offset < Length; Offset += Stride) {
    CONST EFI_MEMORY_DESCRIPTOR *Region =
      (CONST EFI_MEMORY_DESCRIPTOR *)((CONST UINT8 *)Map + Offset);
    if (Region->Type != EfiConventionalMemory) {
      continue;
    }

    /* High-seg DRAM (0x880000000+) lives far above the diagnostic heap; accept it.
       Only reject conventional regions that are not page-aligned. */
    if ((Region->PhysicalStart & EFI_PAGE_MASK) != 0) {
      FreePool (Map);
      return EFI_COMPROMISED_DATA;
    }
    FreePages += Region->NumberOfPages;
  }
  FreePool (Map);
  return FreePages >= EFI_SIZE_TO_PAGES (0x10000000) ? EFI_SUCCESS : EFI_OUT_OF_RESOURCES;
}


#define NT01_TIME_BASE 0xd7fb0000ULL

STATIC
VOID
Nt01TimeMark (
  IN UINT64  Slot,
  IN UINT64  Tag,
  IN UINT64  Status
  )
{
  volatile UINT64 *Entry = (volatile UINT64 *)(UINTN)(NT01_TIME_BASE + Slot * 32);
  UINT64           Start = 0;
  UINT64           End = 0;
  UINT64           Hz = GetPerformanceCounterProperties (&Start, &End);

  if (Hz == 0) {
    Hz = 24000000;
  }
  Entry[0] = Tag;
  Entry[1] = GetPerformanceCounter ();
  Entry[2] = Status;
  Entry[3] = Hz;
  WriteBackDataCacheRange ((VOID *)(UINTN)(NT01_TIME_BASE + Slot * 32), 32);
}


STATIC EFI_STATUS
Nt01ReadInitrd (
  IN EFI_FILE_HANDLE  Root,
  OUT VOID            **Buffer,
  OUT UINTN           *BufferSize
  )
{
  EFI_FILE_HANDLE  File = NULL;
  EFI_FILE_INFO    *Info = NULL;
  UINTN            InfoSize = 0;
  UINTN            ReadSize = 0;
  EFI_STATUS       Status;

  *Buffer = NULL;
  *BufferSize = 0;
  Status = Root->Open (Root, &File, L"\\EFI\\UniXNU\\Payloads\\kernel.macho.initrd",
                       EFI_FILE_MODE_READ, 0);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, NULL);
  if (Status != EFI_BUFFER_TOO_SMALL) {
    File->Close (File);
    return Status;
  }
  Info = AllocatePool (InfoSize);
  if (Info == NULL) {
    File->Close (File);
    return EFI_OUT_OF_RESOURCES;
  }
  Status = File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, Info);
  if (EFI_ERROR (Status) || (Info->FileSize == 0) || (Info->FileSize > (256ULL << 20))) {
    FreePool (Info);
    File->Close (File);
    return EFI_LOAD_ERROR;
  }
  *Buffer = AllocatePool ((UINTN)Info->FileSize);
  if (*Buffer == NULL) {
    FreePool (Info);
    File->Close (File);
    return EFI_OUT_OF_RESOURCES;
  }
  *BufferSize = (UINTN)Info->FileSize;
  ReadSize = *BufferSize;
  Status = File->Read (File, &ReadSize, *Buffer);
  FreePool (Info);
  File->Close (File);
  if (EFI_ERROR (Status) || (ReadSize != *BufferSize)) {
    FreePool (*Buffer);
    *Buffer = NULL;
    *BufferSize = 0;
    return EFI_LOAD_ERROR;
  }
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
Nt01ReadBootArgsFromToml (
  IN EFI_FILE_HANDLE  Root,
  OUT CHAR16          **OutArgs
  )
{
  EFI_FILE_HANDLE  File = NULL;
  EFI_FILE_INFO    *Info = NULL;
  UINTN            InfoSize = 0;
  UINTN            ReadSize = 0;
  CHAR8            *TomlBuf = NULL;
  CHAR8            Parsed[2048];
  INTN             ParsedLen;
  CHAR16           *WideArgs = NULL;
  EFI_STATUS       Status;
  UINTN            Idx;

  *OutArgs = NULL;
  Status = Root->Open (Root, &File, L"\\EFI\\UniXNU\\unixnu.toml", EFI_FILE_MODE_READ, 0);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, NULL);
  if (Status != EFI_BUFFER_TOO_SMALL) {
    File->Close (File);
    return Status;
  }
  Info = AllocatePool (InfoSize);
  if (Info == NULL) {
    File->Close (File);
    return EFI_OUT_OF_RESOURCES;
  }
  Status = File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, Info);
  if (EFI_ERROR (Status) || (Info->FileSize == 0) || (Info->FileSize > (64ULL << 10))) {
    FreePool (Info);
    File->Close (File);
    return EFI_LOAD_ERROR;
  }
  ReadSize = (UINTN)Info->FileSize;
  FreePool (Info);
  TomlBuf = AllocatePool (ReadSize + 1);
  if (TomlBuf == NULL) {
    File->Close (File);
    return EFI_OUT_OF_RESOURCES;
  }
  Status = File->Read (File, &ReadSize, TomlBuf);
  File->Close (File);
  if (EFI_ERROR (Status)) {
    FreePool (TomlBuf);
    return Status;
  }
  TomlBuf[ReadSize] = '\0';

  ParsedLen = Nt01ExtractXnuBootArgs (TomlBuf, ReadSize, Parsed, sizeof (Parsed));
  FreePool (TomlBuf);
  if (ParsedLen <= 0) {
    return EFI_NOT_FOUND;
  }
  WideArgs = AllocatePool (((UINTN)ParsedLen + 1) * sizeof (CHAR16));
  if (WideArgs == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }
  for (Idx = 0; Idx < (UINTN)ParsedLen; ++Idx) {
    WideArgs[Idx] = (CHAR16)(UINT8)Parsed[Idx];
  }
  WideArgs[ParsedLen] = L'\0';
  *OutArgs = WideArgs;
  return EFI_SUCCESS;
}

/* RAMCON 0x9A000: record the initrd pointer DarwinBoot receives. */
STATIC VOID
Nt01RecordInitrd (
  IN UINT64  Base,
  IN UINT64  Size
  )
{
  volatile UINT64 *Entry = (volatile UINT64 *)(UINTN)(0xd7e9a000ULL);

  Entry[0] = 0x4452544e4931304eULL; /* "N01INTRD" */
  Entry[1] = Base;
  Entry[2] = Size;
  WriteBackDataCacheRange ((VOID *)(UINTN)0xd7e9a000ULL, 24);
}

#if defined(NT01_VELOBOOT) && NT01_VELOBOOT
STATIC VOID
VeloFallbackToAndroid (
  IN CONST CHAR8  *Reason
  )
{
  Nt01FbLog ("%a -> rebooting to Android", (Reason != NULL) ? Reason : "No DSU");
#if NT01_FB_LOGO
  VeloBootUiShowFallbackError (Reason);
#endif
  MicroSecondDelay (1500000ULL);
  Nt01PlatformResetCold ();
}

STATIC BOOLEAN
VeloAsciiContainsI (
  IN CONST CHAR8  *Haystack,
  IN CONST CHAR8  *Needle
  )
{
  UINTN  i, j;
  if ((Haystack == NULL) || (Needle == NULL) || (Needle[0] == '\0')) return FALSE;
  for (i = 0; Haystack[i] != '\0'; ++i) {
    for (j = 0; Needle[j] != '\0'; ++j) {
      CHAR8  a = Haystack[i + j];
      CHAR8  b = Needle[j];
      if (a == '\0') break;
      if (a >= 'A' && a <= 'Z') a = (CHAR8)(a + ('a' - 'A'));
      if (b >= 'A' && b <= 'Z') b = (CHAR8)(b + ('a' - 'A'));
      if (a != b) break;
    }
    if (Needle[j] == '\0') return TRUE;
  }
  return FALSE;
}

STATIC VOID
VeloReadTomlTitle (
  IN  EFI_FILE_HANDLE  Root,
  OUT CHAR8            *Out,
  IN  UINTN            OutMax
  )
{
  EFI_FILE_HANDLE  F = NULL;
  CHAR8            Buf[512];
  UINTN            Sz = sizeof (Buf) - 1U;
  UINTN            i;

  if ((Out == NULL) || (OutMax == 0U)) return;
  if (EFI_ERROR (Root->Open (Root, &F, L"\\EFI\\UniXNU\\unixnu.toml", EFI_FILE_MODE_READ, 0ULL))) {
    return;
  }
  ZeroMem (Buf, sizeof (Buf));
  if (!EFI_ERROR (F->Read (F, &Sz, Buf))) {
    for (i = 0; i + 8U < Sz; ++i) {
      if (AsciiStrnCmp (Buf + i, "title", 5U) == 0) {
        UINTN  p = i + 5U;
        while (p < Sz && (Buf[p] == ' ' || Buf[p] == '\t' || Buf[p] == '=')) p++;
        if (p < Sz && Buf[p] == '"') {
          UINTN  k = 0;
          p++;
          while (p < Sz && Buf[p] != '"' && Buf[p] != '\r' && Buf[p] != '\n' && k + 1U < OutMax) {
            Out[k++] = Buf[p++];
          }
          Out[k] = '\0';
          break;
        }
      }
    }
  }
  F->Close (F);
}

STATIC VOID
VeloTryReadDefaultOs (
  IN  EFI_FILE_HANDLE  Root,
  OUT CHAR8            *Out,
  IN  UINTN            OutMax
  )
{
  EFI_FILE_HANDLE  F = NULL;
  CHAR8            Buf[32];
  UINTN            Sz = sizeof (Buf) - 1U;
  UINTN            k = 0;

  if ((Out == NULL) || (OutMax == 0U)) return;
  if (EFI_ERROR (Root->Open (Root, &F, L"\\default_os.txt", EFI_FILE_MODE_READ, 0ULL))) {
    return;
  }
  ZeroMem (Buf, sizeof (Buf));
  if (!EFI_ERROR (F->Read (F, &Sz, Buf))) {
    while (k < Sz && k + 1U < OutMax && Buf[k] != '\r' && Buf[k] != '\n' && Buf[k] != ' ') {
      Out[k] = Buf[k];
      k++;
    }
    Out[k] = '\0';
  }
  F->Close (F);
}

STATIC VOID
VeloScanCurrentDiskHandles (
  OUT EFI_HANDLE  *SlotAOut,
  OUT EFI_HANDLE  *SlotBOut,
  OUT EFI_HANDLE  *GenericOut,
  IN OUT CHAR8    *LabelBuf,
  IN  UINTN       LabelMax
  )
{
  EFI_HANDLE  *FsHandles = NULL;
  UINTN       FsCount = 0;

  *SlotAOut   = NULL;
  *SlotBOut   = NULL;
  *GenericOut = NULL;
  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &FsCount, &FsHandles)) ||
      (FsHandles == NULL)) {
    return;
  }
  Nt01DxeCheckpoint (0x21c, (UINT32)FsCount);
  for (UINTN Idx = 0; Idx < FsCount; ++Idx) {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *CandFs = NULL;
    EFI_FILE_HANDLE                   CandRoot = NULL;
    if (EFI_ERROR (gBS->HandleProtocol (FsHandles[Idx], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&CandFs)) ||
        (CandFs == NULL) || EFI_ERROR (CandFs->OpenVolume (CandFs, &CandRoot)) || (CandRoot == NULL)) {
      continue;
    }
    (VOID)VeloTryReadBootState (CandRoot, &mVeloUseSlotB);
    VeloTryReadDefaultOs (CandRoot, mVeloDefaultOsName, sizeof (mVeloDefaultOsName));
    if (VeloFileExists (CandRoot, L"\\EFI\\UniXNU\\Payloads\\kernel.macho")) {
      if ((LabelBuf != NULL) && (LabelBuf[0] == '\0')) {
        VeloReadTomlTitle (CandRoot, LabelBuf, LabelMax);
      }
      if (VeloFileExists (CandRoot, L"\\slot_b.tag")) {
        *SlotBOut = FsHandles[Idx];
      } else if (VeloFileExists (CandRoot, L"\\slot_a.tag")) {
        *SlotAOut = FsHandles[Idx];
      } else if (*GenericOut == NULL) {
        *GenericOut = FsHandles[Idx];
      }
    }
    CandRoot->Close (CandRoot);
  }
  gBS->FreePool (FsHandles);
}

STATIC VOID
VeloRunDualBootPicker (
  IN  CONST CHAR8  *ActiveSlotStr,
  IN  UINT32       OsCount,
  IN  CONST CHAR8  *OsLabels[4],
  IN  CONST CHAR8  *OsSlots[4],
  IN  UINT32       DefaultOsIdx,
  OUT UINT32       *PickedOsIdxOut
  )
{
  VELO_KEY_STATE  Keys;
  CONST UINT32    TickMs           = 50U;
  CONST UINT32    TotalMs          = 3000U;
  CONST UINT32    MaxInteractiveMs = 15000U;
  CONST UINT32    EffectiveOs      = (OsCount > 4U) ? 4U : OsCount;
  CONST UINT32    ChoiceCount      = EffectiveOs + 1U;
  UINT32          RemainMs         = TotalMs;
  UINT32          ElapsedMs        = 0U;
  UINT32          WdtAccMs         = 0U;
  UINT32          ChoiceIdx        = (DefaultOsIdx < EffectiveOs) ? DefaultOsIdx : 0U;
  BOOLEAN         Dirty            = TRUE;

  VeloKeyInit (&Keys);

  for (;;) {
    UINT32         Edges;
    EFI_INPUT_KEY  Key;

    if (Dirty || (RemainMs == 0U) || ((RemainMs % 200U) == 0U)) {
#if NT01_FB_LOGO
      VeloBootUiShowPicker (ActiveSlotStr, EffectiveOs, OsLabels, OsSlots, ChoiceIdx, TotalMs, RemainMs);
#endif
      Dirty = FALSE;
    }

    if (RemainMs == 0U || ElapsedMs >= MaxInteractiveMs) {
      break;
    }

    MicroSecondDelay ((UINT64)TickMs * 1000ULL);
    ElapsedMs += TickMs;
    WdtAccMs  += TickMs;
    if (WdtAccMs >= 1000U) {
      WdtAccMs = 0U;
      Nt01VirtWdtPet ();
    }

    Edges = VeloKeyPollEdges (&Keys);
    if ((Edges & VELO_KEY_VOL_DN) != 0U) {
      ChoiceIdx = (ChoiceIdx + 1U) % ChoiceCount;
      RemainMs = TotalMs;
      Dirty = TRUE;
    } else if ((Edges & VELO_KEY_VOL_UP) != 0U) {
      ChoiceIdx = (ChoiceIdx + ChoiceCount - 1U) % ChoiceCount;
      RemainMs = TotalMs;
      Dirty = TRUE;
    }
    if ((Edges & VELO_KEY_POWER) != 0U) {
      break;
    }

    if ((gST != NULL) && (gST->ConIn != NULL)) {
      if (!EFI_ERROR (gST->ConIn->ReadKeyStroke (gST->ConIn, &Key))) {
        if (Key.ScanCode == SCAN_DOWN) {
          ChoiceIdx = (ChoiceIdx + 1U) % ChoiceCount;
          RemainMs = TotalMs;
          Dirty = TRUE;
        } else if (Key.ScanCode == SCAN_UP) {
          ChoiceIdx = (ChoiceIdx + ChoiceCount - 1U) % ChoiceCount;
          RemainMs = TotalMs;
          Dirty = TRUE;
        } else if ((Key.UnicodeChar >= L'1') && (Key.UnicodeChar <= (CHAR16)(L'0' + ChoiceCount))) {
          ChoiceIdx = (UINT32)(Key.UnicodeChar - L'1');
          RemainMs = TotalMs;
          Dirty = TRUE;
        } else if ((Key.UnicodeChar == CHAR_CARRIAGE_RETURN) || (Key.UnicodeChar == L' ')) {
          break;
        }
      }
    }

    if (!Dirty) {
      RemainMs = (RemainMs > TickMs) ? (RemainMs - TickMs) : 0U;
    }
  }

  {
    CONST BOOLEAN  SelectAndroid = (ChoiceIdx + 1U >= ChoiceCount);
    if (PickedOsIdxOut != NULL) {
      *PickedOsIdxOut = ChoiceIdx;
    }
    Nt01FbLog (
      "VeloBoot target=%a idx=%u slot=%a",
      SelectAndroid ? "android" : "dsu",
      ChoiceIdx,
      ActiveSlotStr
      );
    if (SelectAndroid) {
#if NT01_FB_LOGO
      VeloBootUiShowPicker (ActiveSlotStr, EffectiveOs, OsLabels, OsSlots, ChoiceCount - 1U, TotalMs, 0U);
#endif
      MicroSecondDelay (250000ULL);
      Nt01PlatformResetCold ();
    }
  }
}
#endif

EFI_STATUS
Nt01XnuBoot (EFI_HANDLE Parent)
{
  EFI_HANDLE Volume = NULL;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *FileSystem = NULL;
  Nt01TimeMark (0, 0x4e5430f1, 0);
  Nt01DxeCheckpoint (0x1a0, 0x4e543070);
  EFI_STATUS Status = StartRamFatProviders (Parent);
  Nt01DxeCheckpoint (0x1a4, 0x4e543071);
  Nt01TimeMark (1, 0x4e5430f2, (UINT64)Status);
  if (EFI_ERROR (Status)) {
    return Status;
  }

#if defined(NT01_VELOBOOT) && NT01_VELOBOOT
  Nt01FbStage ("VELOBOOT", "SCANNING UFS DSU");
  Status = VeloUfsInit (&mVeloUfs);
  if (EFI_ERROR (Status)) {
    VeloFallbackToAndroid ("VeloUfs storage init failed");
    return Status;
  }
  {
    CONST CHAR8  *PartNames[2] = { "userdata_gsi", "system_gsi" };
    UINTN         p;

    mVeloDiskCount = 0;
    for (p = 0; (p < 2U) && (mVeloDiskCount < VELO_MAX_DISKS); ++p) {
      VELO_DISK_CANDIDATE  *Cand = &mVeloDisks[mVeloDiskCount];
      ZeroMem (Cand, sizeof (*Cand));
      Status = VeloDsuDiscover (&mVeloUfs, "veloboot", PartNames[p], TRUE, &Cand->Disk);
      if (EFI_ERROR (Status)) {
        Status = VeloDsuDiscover (&mVeloUfs, NULL, PartNames[p], TRUE, &Cand->Disk);
      }
      if (!EFI_ERROR (Status)) {
        AsciiStrCpyS (Cand->PartName, sizeof (Cand->PartName), PartNames[p]);
        if (AsciiStrCmp (PartNames[p], "userdata_gsi") == 0) {
          AsciiStrCpyS (Cand->BootArg, sizeof (Cand->BootArg), Cand->Disk.SlotName);
        } else {
          AsciiSPrint (Cand->BootArg, sizeof (Cand->BootArg), "%a:%a", Cand->Disk.SlotName, PartNames[p]);
        }
        mVeloDiskCount++;
      }
    }
  }
  if (mVeloDiskCount > 0) {
    mVeloActiveDiskIdx = 0;
    CopyMem (&mVeloDsu, &mVeloDisks[0].Disk, sizeof (mVeloDsu));
    AsciiStrCpyS (mVeloDsuArg, sizeof (mVeloDsuArg), mVeloDisks[0].BootArg);
    Status = EFI_SUCCESS;
  } else {
    VELO_DSU_DISK  ProbeDisk;
    if (!EFI_ERROR (VeloDsuDiscover (&mVeloUfs, NULL, "userdata_gsi", FALSE, &ProbeDisk)) ||
        !EFI_ERROR (VeloDsuDiscover (&mVeloUfs, NULL, "system_gsi", FALSE, &ProbeDisk))) {
      Nt01FbLog ("VeloDsu found %a (unpartitioned, no GPT)", ProbeDisk.SlotName);
      VeloFallbackToAndroid ("DSU exists but has no VeloBoot GPT");
    } else {
      Nt01FbLog ("VeloDsu discovery failed: %r", Status);
      VeloFallbackToAndroid ("No VeloBoot DSU partition found");
    }
    return EFI_NOT_FOUND;
  }
  mMedia.LastBlock = ((mVeloDsu.TotalBlocks4k - mVeloDsu.GptBase4k) << 3) - 1ULL;
#endif

  Status = gBS->InstallMultipleProtocolInterfaces (
    &Volume, &gEfiDevicePathProtocolGuid, &mPath, &gEfiBlockIoProtocolGuid, &mBlock, NULL
    );
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = gBS->ConnectController (Volume, NULL, NULL, TRUE);
  Nt01DxeCheckpoint (0x1a8, 0x4e543072);
  Nt01DxeCheckpoint (0x1dc, 0x4e543092);
  Nt01DxeCheckpoint (0x1e0, (UINT32)Status);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  {
    VOID       *Probe = NULL;
    EFI_STATUS  DpStatus = gBS->HandleProtocol (Volume, &gEfiDevicePathProtocolGuid, &Probe);
    Nt01DxeCheckpoint (0x1fc, (UINT32)DpStatus);
    EFI_STATUS  BioStatus = gBS->HandleProtocol (Volume, &gEfiBlockIoProtocolGuid, &Probe);
    Nt01DxeCheckpoint (0x200, (UINT32)BioStatus);
    EFI_STATUS  DioStatus = gBS->HandleProtocol (Volume, &gEfiDiskIoProtocolGuid, &Probe);
    Nt01DxeCheckpoint (0x204, (UINT32)DioStatus);

    /* v17: verify the RAM FAT payload really starts at LBA0 through BlockIo. */
    EFI_BLOCK_IO_PROTOCOL  *FatBlockIo = NULL;
    EFI_STATUS              FatBlockStatus = gBS->HandleProtocol (Volume, &gEfiBlockIoProtocolGuid, (VOID **)&FatBlockIo);
    if (!EFI_ERROR (FatBlockStatus) && (FatBlockIo != NULL) && (FatBlockIo->Media != NULL) &&
        (FatBlockIo->Media->BlockSize >= 512)) {
      UINT8       Sector0[512];
      EFI_STATUS  ReadStatus = FatBlockIo->ReadBlocks (
                                              FatBlockIo,
                                              FatBlockIo->Media->MediaId,
                                              0,
                                              512,
                                              Sector0
                                              );
      if (!EFI_ERROR (ReadStatus)) {
        Nt01DxeCheckpoint (0x220, (Sector0[510] == 0x55 && Sector0[511] == 0xAA) ? 0x4e5430c0 : 0x4e5430c1);
        Nt01DxeCheckpoint (0x224, (CompareMem (Sector0 + 0x52, "FAT32", 5) == 0) ? 0x4e5430c2 : 0x4e5430c3);
      }
    }
  }
#if defined(NT01_VELOBOOT) && NT01_VELOBOOT
  EFI_HANDLE   SlotA = NULL;
  EFI_HANDLE   SlotB = NULL;
  EFI_HANDLE   Generic = NULL;
  UINT32       PickedOsIdx = 0U;
  UINT32       DefaultOsIdx = 0U;
  CONST CHAR8  *OsLabels[4] = {};
  CONST CHAR8  *OsSlots[4] = {};
#endif
  Status = gBS->HandleProtocol (Volume, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&FileSystem);
  Nt01DxeCheckpoint (0x1e4, 0x4e543093);
  Nt01DxeCheckpoint (0x1e8, (UINT32)Status);
  if (EFI_ERROR (Status) || (FileSystem == NULL)) {
    FileSystem = NULL;
#if defined(NT01_VELOBOOT) && NT01_VELOBOOT
    VeloScanCurrentDiskHandles (&SlotA, &SlotB, &Generic, mVeloDisks[0].Label, sizeof (mVeloDisks[0].Label));
    if (mVeloDiskCount > 1U) {
      for (UINTN di = 1; di < mVeloDiskCount; ++di) {
        EFI_HANDLE  TmpA = NULL, TmpB = NULL, TmpG = NULL;
        gBS->DisconnectController (Volume, NULL, NULL);
        CopyMem (&mVeloDsu, &mVeloDisks[di].Disk, sizeof (mVeloDsu));
        mMedia.MediaId++;
        mMedia.LastBlock = ((mVeloDsu.TotalBlocks4k - mVeloDsu.GptBase4k) << 3) - 1ULL;
        gBS->ConnectController (Volume, NULL, NULL, TRUE);
        VeloScanCurrentDiskHandles (&TmpA, &TmpB, &TmpG, mVeloDisks[di].Label, sizeof (mVeloDisks[di].Label));
      }
      gBS->DisconnectController (Volume, NULL, NULL);
      CopyMem (&mVeloDsu, &mVeloDisks[0].Disk, sizeof (mVeloDsu));
      mMedia.MediaId++;
      mMedia.LastBlock = ((mVeloDsu.TotalBlocks4k - mVeloDsu.GptBase4k) << 3) - 1ULL;
      gBS->ConnectController (Volume, NULL, NULL, TRUE);
      VeloScanCurrentDiskHandles (&SlotA, &SlotB, &Generic, NULL, 0U);
    }
    for (UINTN di = 0; di < mVeloDiskCount && di < 4U; ++di) {
      if (mVeloDisks[di].Label[0] == '\0') {
        AsciiStrCpyS (mVeloDisks[di].Label, sizeof (mVeloDisks[di].Label), mVeloDisks[di].PartName);
      }
      OsLabels[di] = mVeloDisks[di].Label;
      OsSlots[di]  = mVeloDisks[di].BootArg;
      if (mVeloDefaultOsName[0] != '\0') {
        if ((AsciiStrCmp (mVeloDefaultOsName, mVeloDisks[di].BootArg) == 0) ||
            (AsciiStrCmp (mVeloDefaultOsName, mVeloDisks[di].PartName) == 0) ||
            VeloAsciiContainsI (mVeloDisks[di].Label, mVeloDefaultOsName) ||
            ((mVeloDefaultOsName[0] >= '0') && ((UINTN)(mVeloDefaultOsName[0] - '0') == di))) {
          DefaultOsIdx = (UINT32)di;
        }
      }
    }
    Nt01FbLog ("VeloBoot disks=%u def=%u (%a)", (UINT32)mVeloDiskCount, DefaultOsIdx, mVeloDefaultOsName);
#else
    {
      EFI_HANDLE  *FsHandles = NULL;
      UINTN       FsCount = 0;
      EFI_STATUS  LocateStatus = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &FsCount, &FsHandles);
      Nt01DxeCheckpoint (0x21c, (UINT32)FsCount);
      if (!EFI_ERROR (LocateStatus) && (FsCount > 0) && (FsHandles != NULL)) {
        EFI_STATUS  FsStatus = gBS->HandleProtocol (FsHandles[0], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&FileSystem);
        Nt01DxeCheckpoint (0x23c, (UINT32)FsStatus);
        if (!EFI_ERROR (FsStatus) && (FileSystem != NULL)) {
          Volume = FsHandles[0];
        }
      }
      if (FsHandles != NULL) {
        gBS->FreePool (FsHandles);
      }
    }
#endif
  }
#if defined(NT01_VELOBOOT) && NT01_VELOBOOT
  if ((SlotA == NULL) && (SlotB == NULL) && (Generic == NULL) && (mVeloDiskCount == 0U) && (FileSystem == NULL)) {
    VeloFallbackToAndroid ("No bootable DSU slot FAT32 found");
    return EFI_NOT_FOUND;
  }
  VeloRunDualBootPicker (
    mVeloActiveSlotStr,
    (UINT32)mVeloDiskCount,
    OsLabels,
    OsSlots,
    DefaultOsIdx,
    &PickedOsIdx
    );
  if ((FileSystem == NULL) && (PickedOsIdx < mVeloDiskCount) && (PickedOsIdx != mVeloActiveDiskIdx)) {
    mVeloActiveDiskIdx = PickedOsIdx;
    gBS->DisconnectController (Volume, NULL, NULL);
    CopyMem (&mVeloDsu, &mVeloDisks[PickedOsIdx].Disk, sizeof (mVeloDsu));
    AsciiStrCpyS (mVeloDsuArg, sizeof (mVeloDsuArg), mVeloDisks[PickedOsIdx].BootArg);
    mMedia.MediaId++;
    mMedia.LastBlock = ((mVeloDsu.TotalBlocks4k - mVeloDsu.GptBase4k) << 3) - 1ULL;
    gBS->ConnectController (Volume, NULL, NULL, TRUE);
    VeloScanCurrentDiskHandles (&SlotA, &SlotB, &Generic, NULL, 0U);
    Nt01FbLog ("VeloBoot switched disk to %a (%a)", mVeloDisks[PickedOsIdx].PartName, mVeloDsuArg);
  }
  if (FileSystem == NULL) {
    EFI_HANDLE  Picked = NULL;
    if (mVeloUseSlotB && (SlotB != NULL)) {
      Picked = SlotB;
      AsciiStrCpyS (mVeloActiveSlotStr, sizeof (mVeloActiveSlotStr), "slot_b");
    } else if (SlotA != NULL) {
      Picked = SlotA;
      AsciiStrCpyS (mVeloActiveSlotStr, sizeof (mVeloActiveSlotStr), "slot_a");
    } else if (SlotB != NULL) {
      Picked = SlotB;
      AsciiStrCpyS (mVeloActiveSlotStr, sizeof (mVeloActiveSlotStr), "slot_b");
    } else {
      Picked = Generic;
    }
    if (Picked != NULL) {
      EFI_STATUS  FsStatus = gBS->HandleProtocol (Picked, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&FileSystem);
      Nt01DxeCheckpoint (0x23c, (UINT32)FsStatus);
      if (!EFI_ERROR (FsStatus) && (FileSystem != NULL)) {
        Volume = Picked;
      }
    }
    Nt01FbLog ("VeloBoot sel=%a slot=%a", mVeloDsuArg, mVeloActiveSlotStr);
  }
  if (FileSystem == NULL) {
    VeloFallbackToAndroid ("Selected DSU slot FAT32 missing");
    return EFI_NOT_FOUND;
  }
#else
  if (FileSystem == NULL) {
    return EFI_NOT_FOUND;
  }
#endif

  Nt01FbStage ("PAYLOAD", "KERNEL INPUTS READY");
  Nt01FbLog ("Boot filesystem ready");
  UNIXNU_LOADER_PROTOCOL *Loader = NULL;
  Status = StartDarwinBoot (Parent, &Loader);
  Nt01DxeCheckpoint (0x1ac, 0x4e543073);
  Nt01TimeMark (2, 0x4e5430f3, (UINT64)Status);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Nt01FbLog ("DarwinBoot protocol ready");
  Nt01FbStage ("KERNEL LOADER", "PREPARING XNU");
  Status = ValidateConventionalMemory ();
  if (EFI_ERROR (Status)) {
    return Status;
  }

  EFI_FILE_HANDLE  Root = NULL;
  VOID             *Initrd = NULL;
  UINTN            InitrdSize = 0;
  CHAR16           *TomlBootArgs = NULL;
  STATIC CHAR16    mDefaultBootArgs[] =
    L"debug=0x14e uefi-watchdog=1 autoreset=180 pmgr=2 use_contiguous_hint=0 kt_fixed_zones=120 "
    L"-no_slto_panic smp=1 armcpu-spi-ipi=1 armcpu-self-ipi=1 timebase-hz=24000000 "
    L"native-source-storage=1 native-ufs-root=1 log=0 data-persist=0 sheng-video=0";

  Status = FileSystem->OpenVolume (FileSystem, &Root);
  if (!EFI_ERROR (Status) && (Root != NULL)) {
    if (EFI_ERROR (Nt01ReadBootArgsFromToml (Root, &TomlBootArgs))) {
      TomlBootArgs = NULL;
    }
    Status = Nt01ReadInitrd (Root, &Initrd, &InitrdSize);
    Root->Close (Root);
    if (EFI_ERROR (Status)) {
      Initrd = NULL;
      InitrdSize = 0;
    }
  }
  Nt01DxeCheckpoint (0x240, (TomlBootArgs != NULL) ? 0x4e5430d1 : 0x4e5430d0);
  if (TomlBootArgs != NULL) {
    Nt01FbLog ("BootArgs from unixnu.toml");
    Print (L"NT01: BootArgs loaded from \\EFI\\UniXNU\\unixnu.toml\n");
  } else {
    Nt01FbLog ("BootArgs using built-in default");
    Print (L"NT01: unixnu.toml args absent; using built-in BootArgs\n");
  }
  if (Initrd != NULL) {
    Print (L"NT01: initrd base=%lx size=%lx\n", (UINT64)(UINTN)Initrd, (UINT64)InitrdSize);
    Nt01RecordInitrd ((UINT64)(UINTN)Initrd, (UINT64)InitrdSize);
  }
  CHAR16  *BaseArgs = (TomlBootArgs != NULL) ? TomlBootArgs : mDefaultBootArgs;
#if defined(NT01_VELOBOOT) && NT01_VELOBOOT
  CHAR16  *FinalArgs = AllocateZeroPool (4096U);
  if (FinalArgs != NULL) {
    UnicodeSPrint (FinalArgs, 4096U, L"%s velo_slot=%a velo_dsu=%a", BaseArgs, mVeloActiveSlotStr, mVeloDsuArg);
    BaseArgs = FinalArgs;
  }
#endif
  UNIXNU_LOADER_BOOT_REQUEST Request = {
    .Volume = Volume,
    .KernelPath = L"\\EFI\\UniXNU\\Payloads\\kernel.macho",
    .BootArgs = BaseArgs,
    .Ramdisk = Initrd,
    .RamdiskSize = InitrdSize
  };
  Print (L"NT01: handing RAM kernel to DarwinBoot\n");
  /*
   * SEC armed Gunyah's virtual watchdog and the BDS 2 s timer keeps petting it.
   * Do not disarm: the last firmware ping happens right here, immediately
   * before Boot (ExitBootServices stops the UEFI timer).  The kernel is booted
   * with uefi-watchdog=1 so its inherited path pings at EARLY_BOOT and keeps
   * servicing the same timer every 10 s.
   */
#if !NT01_XNU_NO_FINAL_PET
  Nt01VirtWdtPet ();
#endif
  Nt01TimeMark (3, 0x4e5430f4, 0);
  Nt01FbHandoff ();
  Status = Loader->Boot (Loader, &Request);
  Nt01TimeMark (4, 0x4e5430f5, (UINT64)Status);
  Nt01DxeCheckpoint (0x1b0, 0x4e543074);
  return Status;
}
#else
EFI_STATUS


Nt01XnuBoot (EFI_HANDLE Parent)
{
  (VOID)Parent;
  return EFI_UNSUPPORTED;
}
#endif
