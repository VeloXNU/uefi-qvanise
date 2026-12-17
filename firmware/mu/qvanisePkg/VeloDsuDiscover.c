#include "VeloDsuDiscover.h"
#include "DiagnosticLayout.h"
#include "Nt01FbLog.h"
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>

static inline UINT16
Rd16 (
  IN CONST UINT8  *P
  )
{
  return (UINT16)P[0] | ((UINT16)P[1] << 8);
}

static inline UINT32
Rd32 (
  IN CONST UINT8  *P
  )
{
  return (UINT32)P[0] | ((UINT32)P[1] << 8) |
         ((UINT32)P[2] << 16) | ((UINT32)P[3] << 24);
}

static inline UINT64
Rd64 (
  IN CONST UINT8  *P
  )
{
  return (UINT64)Rd32 (P) | ((UINT64)Rd32 (P + 4U) << 32);
}

STATIC BOOLEAN
Read4k1 (
  IN  VELO_UFS_CTX  *Ufs,
  IN  UINT64        Lba4k,
  OUT UINT8         Buf[4096]
  )
{
  return !EFI_ERROR (VeloUfsRead4kBlocks (Ufs, Lba4k, 1U, Buf));
}

STATIC BOOLEAN
FindGptPart (
  IN  VELO_UFS_CTX  *Ufs,
  IN  CONST CHAR8   *Name,
  OUT UINT64        *FirstOut,
  OUT UINT64        *LastOut,
  IN  UINT8         Blk[4096]
  )
{
  UINTN   NameLen;
  UINT64  PtStart;
  UINT32  PtCount;
  UINT32  EntSz;
  UINT32  PerBlk;
  UINT32  NumBlks;
  UINT32  b;

  if (!Read4k1 (Ufs, 1ULL, Blk) || (CompareMem (Blk, "EFI PART", 8U) != 0)) {
    return FALSE;
  }
  NameLen = AsciiStrLen (Name);
  PtStart = Rd64 (Blk + 72U);
  PtCount = Rd32 (Blk + 80U);
  EntSz   = Rd32 (Blk + 84U);
  if ((EntSz < 128U) || (EntSz > 512U) || (PtCount == 0U)) {
    return FALSE;
  }
  PerBlk  = 4096U / EntSz;
  NumBlks = (PtCount + PerBlk - 1U) / PerBlk;
  for (b = 0U; b < NumBlks; ++b) {
    UINT32  i;
    if (!Read4k1 (Ufs, PtStart + b, Blk)) {
      return FALSE;
    }
    for (i = 0U; (i < PerBlk) && (b * PerBlk + i < PtCount); ++i) {
      CONST UINT8  *E     = Blk + (UINTN)i * EntSz;
      BOOLEAN      Match  = TRUE;
      UINTN        c;
      if ((Rd64 (E) == 0ULL) && (Rd64 (E + 8U) == 0ULL)) {
        continue;
      }
      for (c = 0U; c < 36U; ++c) {
        CONST UINT8  Want = (c < NameLen) ? (UINT8)Name[c] : 0U;
        if ((E[56U + 2U * c] != Want) || (E[57U + 2U * c] != 0U)) {
          Match = FALSE;
          break;
        }
      }
      if (Match) {
        *FirstOut = Rd64 (E + 32U);
        *LastOut  = Rd64 (E + 40U);
        return TRUE;
      }
    }
  }
  return FALSE;
}

typedef struct {
  UINT64  PartFirst;
  UINT32  BlocksPerSeg;
  UINT32  CpBlkAddr;
  UINT32  NatBlkAddr;
  UINT32  RootIno;
  UINT32  NatBitmapBytes;
  UINT8   NatBitmap[4096];
  UINT8   Blk[4096];
  UINT8   Tmp[4096];
  UINT8   Cp0[4096];
  UINT8   Cp1[4096];
} VELO_F2FS_CTX;

STATIC BOOLEAN
F2fsMount (
  IN  VELO_UFS_CTX   *Ufs,
  OUT VELO_F2FS_CTX  *Fs,
  IN  UINT64         PartFirst4k
  )
{
  CONST UINT8  *Sb;
  UINT32       LogBlkSeg;
  BOOLEAN      Ok0;
  BOOLEAN      Ok1;
  UINT64       V0;
  UINT64       V1;
  CONST UINT8  *Cp;
  UINT32       Flags;
  UINT32       SitBmSz;
  UINT32       NatBmSz;
  UINT32       NatOff;
  UINT32       CopyLen;

  Fs->PartFirst = PartFirst4k;
  if (!Read4k1 (Ufs, PartFirst4k, Fs->Blk)) {
    return FALSE;
  }
  Sb = Fs->Blk + 1024U;
  if (Rd32 (Sb + 0U) != 0xF2F52010U) {
    return FALSE;
  }
  LogBlkSeg = Rd32 (Sb + 20U);
  if (LogBlkSeg > 16U) {
    return FALSE;
  }
  Fs->BlocksPerSeg = 1U << LogBlkSeg;
  Fs->CpBlkAddr    = Rd32 (Sb + 76U);
  Fs->NatBlkAddr   = Rd32 (Sb + 84U);
  Fs->RootIno      = Rd32 (Sb + 96U);

  Ok0 = Read4k1 (Ufs, PartFirst4k + Fs->CpBlkAddr, Fs->Cp0);
  Ok1 = Read4k1 (Ufs, PartFirst4k + Fs->CpBlkAddr + Fs->BlocksPerSeg, Fs->Cp1);
  if (!Ok0 && !Ok1) {
    return FALSE;
  }
  V0 = Ok0 ? Rd64 (Fs->Cp0) : 0ULL;
  V1 = Ok1 ? Rd64 (Fs->Cp1) : 0ULL;
  Cp = (Ok1 && (!Ok0 || (V1 > V0))) ? Fs->Cp1 : Fs->Cp0;

  Flags   = Rd32 (Cp + 132U);
  SitBmSz = Rd32 (Cp + 156U);
  NatBmSz = Rd32 (Cp + 160U);
  NatOff  = (Flags & 0x400U) ? 196U : (192U + SitBmSz);
  if ((NatOff >= 4096U) || (NatBmSz == 0U)) {
    return FALSE;
  }
  CopyLen = (NatOff + NatBmSz <= 4096U) ? NatBmSz : (4096U - NatOff);
  ZeroMem (Fs->NatBitmap, sizeof (Fs->NatBitmap));
  CopyMem (Fs->NatBitmap, Cp + NatOff, CopyLen);
  Fs->NatBitmapBytes = CopyLen;
  return TRUE;
}

STATIC UINT32
F2fsNidToBlkAddr (
  IN VELO_UFS_CTX         *Ufs,
  IN CONST VELO_F2FS_CTX  *Fs,
  IN UINT32               Nid,
  IN UINT8                Tmp[4096]
  )
{
  CONST UINT32  NatBlk  = Nid / 455U;
  CONST UINT32  NatIdx  = Nid % 455U;
  CONST UINT32  ByteIdx = NatBlk >> 3;
  CONST UINT32  BitMask = 1U << (7U - (NatBlk & 7U));
  CONST UINT32  Set     = ((ByteIdx < Fs->NatBitmapBytes) && ((Fs->NatBitmap[ByteIdx] & BitMask) != 0U)) ? 1U : 0U;
  CONST UINT32  SegOff  = (NatBlk / Fs->BlocksPerSeg) * 2U + Set;
  CONST UINT32  BlkAddr = Fs->NatBlkAddr + SegOff * Fs->BlocksPerSeg + (NatBlk % Fs->BlocksPerSeg);

  if (!Read4k1 (Ufs, Fs->PartFirst + BlkAddr, Tmp)) {
    return 0U;
  }
  return Rd32 (Tmp + NatIdx * 9U + 5U);
}

typedef BOOLEAN (*VELO_F2FS_CHILD_CB) (
  IN UINT32       Ino,
  IN UINT8        Ftype,
  IN CONST CHAR8  *Name,
  IN UINT16       NameLen,
  IN VOID         *Ctx
  );

STATIC BOOLEAN
F2fsForEachDentry (
  IN CONST UINT8         *Bitmap,
  IN CONST UINT8         *Dentries,
  IN CONST UINT8         *Fnames,
  IN UINT32              NrSlots,
  IN VELO_F2FS_CHILD_CB  Cb,
  IN VOID                *CbCtx
  )
{
  UINT32  i = 0U;

  while (i < NrSlots) {
    CONST UINT8   *De;
    UINT32        Ino;
    UINT16        Nlen;
    UINT8         Ftype;
    UINT32        Slots;

    if ((Bitmap[i >> 3] & (1U << (i & 7U))) == 0U) {
      ++i;
      continue;
    }
    De    = Dentries + (UINTN)i * 11U;
    Ino   = Rd32 (De + 4U);
    Nlen  = Rd16 (De + 8U);
    Ftype = De[10U];
    Slots = (Nlen + 7U) / 8U;
    if ((Slots == 0U) || (i + Slots > NrSlots)) {
      break;
    }
    if (Cb (Ino, Ftype, (CONST CHAR8 *)(Fnames + (UINTN)i * 8U), Nlen, CbCtx)) {
      return TRUE;
    }
    i += Slots;
  }
  return FALSE;
}

STATIC BOOLEAN
F2fsForEachChild (
  IN VELO_UFS_CTX        *Ufs,
  IN VELO_F2FS_CTX       *Fs,
  IN UINT32              DirIno,
  IN VELO_F2FS_CHILD_CB  Cb,
  IN VOID                *CbCtx
  )
{
  CONST UINT32  BlkAddr = F2fsNidToBlkAddr (Ufs, Fs, DirIno, Fs->Tmp);
  UINT8         IInline;
  UINT32        ExtraBytes;
  UINT32        AddrStart;
  UINT32        MaxAddrs;
  UINT32        a;

  if ((BlkAddr == 0U) || !Read4k1 (Ufs, Fs->PartFirst + BlkAddr, Fs->Blk)) {
    return FALSE;
  }
  IInline    = Fs->Blk[3];
  ExtraBytes = ((IInline & 0x20U) != 0U) ? (UINT32)Rd16 (Fs->Blk + 360U) : 0U;

  if ((IInline & 0x04U) != 0U) {
    UINT32       XattrBytes = 0U;
    UINT32       AreaStart;
    UINT32       AreaEnd;
    UINT32       AreaBytes;
    UINT32       NrSlots;
    CONST UINT8  *Area;
    CONST UINT8  *Fnames;
    CONST UINT8  *Dentries;

    if ((IInline & 0x01U) != 0U) {
      CONST UINT16  Xsz = ((IInline & 0x20U) != 0U) ? Rd16 (Fs->Blk + 362U) : 50U;
      XattrBytes = (UINT32)(Xsz ? Xsz : 50U) * 4U;
    }
    AreaStart = 360U + ExtraBytes + 4U;
    AreaEnd   = 360U + 923U * 4U - XattrBytes;
    if (AreaEnd <= AreaStart + 32U) {
      return FALSE;
    }
    AreaBytes = AreaEnd - AreaStart;
    NrSlots   = (AreaBytes * 8U) / (19U * 8U + 1U);
    Area      = Fs->Blk + AreaStart;
    Fnames    = Area + AreaBytes - NrSlots * 8U;
    Dentries  = Fnames - NrSlots * 11U;
    (VOID)F2fsForEachDentry (Area, Dentries, Fnames, NrSlots, Cb, CbCtx);
    return TRUE;
  }

  AddrStart = 360U + ExtraBytes;
  MaxAddrs  = (360U + 923U * 4U - AddrStart) / 4U;
  for (a = 0U; (a < MaxAddrs) && (a < 64U); ++a) {
    CONST UINT32  DBlk = Rd32 (Fs->Blk + AddrStart + a * 4U);
    if ((DBlk == 0U) || (DBlk == 0xFFFFFFFFU)) {
      continue;
    }
    if (!Read4k1 (Ufs, Fs->PartFirst + DBlk, Fs->Tmp)) {
      continue;
    }
    if (F2fsForEachDentry (Fs->Tmp, Fs->Tmp + 30U, Fs->Tmp + 2384U, 214U, Cb, CbCtx)) {
      return TRUE;
    }
  }
  return TRUE;
}

typedef struct {
  CONST CHAR8  *WantName;
  UINTN        WantLen;
  UINT32       OutIno;
  BOOLEAN      Found;
} VELO_LOOKUP_CTX;

STATIC BOOLEAN
LookupChildCb (
  IN UINT32       Ino,
  IN UINT8        Ftype,
  IN CONST CHAR8  *Name,
  IN UINT16       NameLen,
  IN VOID         *CtxVoid
  )
{
  VELO_LOOKUP_CTX  *Ctx = (VELO_LOOKUP_CTX *)CtxVoid;
  (VOID)Ftype;

  if ((NameLen == Ctx->WantLen) && (CompareMem (Name, Ctx->WantName, Ctx->WantLen) == 0)) {
    Ctx->OutIno = Ino;
    Ctx->Found  = TRUE;
    return TRUE;
  }
  return FALSE;
}

STATIC BOOLEAN
F2fsLookupChild (
  IN  VELO_UFS_CTX   *Ufs,
  IN  VELO_F2FS_CTX  *Fs,
  IN  UINT32         DirIno,
  IN  CONST CHAR8    *Name,
  OUT UINT32         *ChildInoOut
  )
{
  VELO_LOOKUP_CTX  Ctx;

  Ctx.WantName = Name;
  Ctx.WantLen  = AsciiStrLen (Name);
  Ctx.OutIno   = 0U;
  Ctx.Found    = FALSE;
  (VOID)F2fsForEachChild (Ufs, Fs, DirIno, LookupChildCb, &Ctx);
  if (Ctx.Found) {
    *ChildInoOut = Ctx.OutIno;
  }
  return Ctx.Found;
}

typedef struct {
  CHAR8   (*NamesOut)[32];
  UINT32  MaxNames;
  UINT32  Count;
} VELO_SUBDIR_CTX;

STATIC BOOLEAN
ListSubdirsCb (
  IN UINT32       Ino,
  IN UINT8        Ftype,
  IN CONST CHAR8  *Name,
  IN UINT16       NameLen,
  IN VOID         *CtxVoid
  )
{
  VELO_SUBDIR_CTX  *Ctx = (VELO_SUBDIR_CTX *)CtxVoid;
  (VOID)Ino;

  if ((Ftype != 2U) || (NameLen == 0U) || (NameLen >= 32U)) {
    return FALSE;
  }
  if (((NameLen == 1U) && (Name[0] == '.')) ||
      ((NameLen == 2U) && (Name[0] == '.') && (Name[1] == '.'))) {
    return FALSE;
  }
  CopyMem (Ctx->NamesOut[Ctx->Count], Name, NameLen);
  Ctx->NamesOut[Ctx->Count][NameLen] = '\0';
  ++Ctx->Count;
  return (Ctx->Count >= Ctx->MaxNames);
}

STATIC BOOLEAN
F2fsReadInodeFile (
  IN  VELO_UFS_CTX   *Ufs,
  IN  VELO_F2FS_CTX  *Fs,
  IN  UINT32         Ino,
  OUT UINT8          *OutBuf,
  IN  UINT32         MaxBytes,
  OUT UINT32         *OutSize
  )
{
  CONST UINT32  BlkAddr = F2fsNidToBlkAddr (Ufs, Fs, Ino, Fs->Tmp);
  UINT64        Fsize;
  UINT8         IInline;
  UINT32        ExtraBytes;
  UINT32        AddrStart;
  UINT32        MaxAddrs;
  UINT32        Done = 0U;
  UINT32        a;

  if ((BlkAddr == 0U) || !Read4k1 (Ufs, Fs->PartFirst + BlkAddr, Fs->Blk)) {
    return FALSE;
  }
  Fsize = Rd64 (Fs->Blk + 16U);
  if ((Fsize == 0ULL) || (Fsize > MaxBytes)) {
    return FALSE;
  }
  IInline    = Fs->Blk[3];
  ExtraBytes = ((IInline & 0x20U) != 0U) ? (UINT32)Rd16 (Fs->Blk + 360U) : 0U;

  if ((IInline & 0x02U) != 0U) {
    CONST UINT32  DataStart = 360U + ExtraBytes + 4U;
    if (DataStart + Fsize > 4096U) {
      return FALSE;
    }
    CopyMem (OutBuf, Fs->Blk + DataStart, (UINTN)Fsize);
    *OutSize = (UINT32)Fsize;
    return TRUE;
  }

  AddrStart = 360U + ExtraBytes;
  MaxAddrs  = (360U + 923U * 4U - AddrStart) / 4U;
  for (a = 0U; (Done < Fsize) && (a < MaxAddrs); ++a) {
    CONST UINT32  DBlk = Rd32 (Fs->Blk + AddrStart + a * 4U);
    CONST UINT32  Take = ((Fsize - Done) < 4096U) ? (UINT32)(Fsize - Done) : 4096U;
    if ((DBlk == 0U) || (DBlk == 0xFFFFFFFFU)) {
      ZeroMem (OutBuf + Done, Take);
    } else {
      if (!Read4k1 (Ufs, Fs->PartFirst + DBlk, Fs->Tmp)) {
        return FALSE;
      }
      CopyMem (OutBuf + Done, Fs->Tmp, Take);
    }
    Done += Take;
  }
  *OutSize = Done;
  return (Done == Fsize);
}

STATIC BOOLEAN
ParseLpMetadata (
  IN  CONST UINT8    *Buf,
  IN  UINT32         Len,
  IN  UINT64         UdFirst4k,
  IN  UINT64         UdLast4k,
  IN  CONST CHAR8    *PartName,
  OUT VELO_DSU_DISK  *Disk
  )
{
  UINT32       HdrOff = 0xFFFFFFFFU;
  UINT32       Off;
  CONST UINT8  *Hdr;
  UINT32       HdrSize;
  UINT32       TablesSize;
  CONST UINT8  *Tables;
  UINT32       PartOff;
  UINT32       PartCount;
  UINT32       PartEntSz;
  UINT32       ExtOff;
  UINT32       ExtCount;
  UINT32       ExtEntSz;
  UINTN        WantLen;
  UINT32       FirstExt = 0U;
  UINT32       NumExt   = 0U;
  BOOLEAN      Found    = FALSE;
  UINT32       i;

  for (Off = 0U; Off + 128U <= Len; Off += 512U) {
    if (Rd32 (Buf + Off) == 0x414C5030U) {
      HdrOff = Off;
      break;
    }
  }
  if (HdrOff == 0xFFFFFFFFU) {
    return FALSE;
  }
  Hdr        = Buf + HdrOff;
  HdrSize    = Rd32 (Hdr + 8U);
  TablesSize = Rd32 (Hdr + 44U);
  if ((HdrSize < 128U) || (HdrOff + HdrSize + TablesSize > Len)) {
    return FALSE;
  }
  Tables    = Hdr + HdrSize;
  PartOff   = Rd32 (Hdr + 80U);
  PartCount = Rd32 (Hdr + 84U);
  PartEntSz = Rd32 (Hdr + 88U);
  ExtOff    = Rd32 (Hdr + 92U);
  ExtCount  = Rd32 (Hdr + 96U);
  ExtEntSz  = Rd32 (Hdr + 100U);
  if ((PartEntSz < 52U) || (ExtEntSz < 24U) ||
      (PartOff + PartCount * PartEntSz > TablesSize) ||
      (ExtOff + ExtCount * ExtEntSz > TablesSize)) {
    return FALSE;
  }

  WantLen = AsciiStrLen (PartName);
  for (i = 0U; i < PartCount; ++i) {
    CONST UINT8  *Pe = Tables + PartOff + (UINTN)i * PartEntSz;
    if ((WantLen < 36U) && (CompareMem (Pe, PartName, WantLen) == 0) && (Pe[WantLen] == '\0')) {
      FirstExt = Rd32 (Pe + 40U);
      NumExt   = Rd32 (Pe + 44U);
      Found    = TRUE;
      break;
    }
  }
  if (!Found || (NumExt == 0U) || (FirstExt + NumExt > ExtCount)) {
    return FALSE;
  }

  Disk->ExtentCount   = 0U;
  Disk->TotalBlocks4k = 0ULL;
  for (i = 0U; i < NumExt; ++i) {
    CONST UINT8   *Ee           = Tables + ExtOff + (UINTN)(FirstExt + i) * ExtEntSz;
    CONST UINT64  NumSectors512 = Rd64 (Ee + 0U);
    CONST UINT32  TargetType    = Rd32 (Ee + 8U);
    CONST UINT64  TargetData512 = Rd64 (Ee + 12U);
    CONST UINT64  Count4k       = NumSectors512 >> 3;
    CONST UINT64  Phys4k        = UdFirst4k + (TargetData512 >> 3);

    if ((TargetType != 0U) || ((NumSectors512 & 7ULL) != 0ULL) || ((TargetData512 & 7ULL) != 0ULL) ||
        (Count4k == 0ULL) || (Phys4k < UdFirst4k) || (Phys4k + Count4k - 1ULL > UdLast4k)) {
      return FALSE;
    }
    if (Disk->ExtentCount > 0U) {
      VELO_DSU_EXTENT  *Prev = &Disk->Extents[Disk->ExtentCount - 1U];
      if (Prev->Physical4k + Prev->Count4k == Phys4k) {
        Prev->Count4k       += Count4k;
        Disk->TotalBlocks4k += Count4k;
        continue;
      }
    }
    if (Disk->ExtentCount >= VELO_DSU_MAX_EXTENTS) {
      return FALSE;
    }
    {
      VELO_DSU_EXTENT  *Cur = &Disk->Extents[Disk->ExtentCount++];
      Cur->Logical4k       = Disk->TotalBlocks4k;
      Cur->Physical4k      = Phys4k;
      Cur->Count4k         = Count4k;
      Disk->TotalBlocks4k += Count4k;
    }
  }
  return (Disk->ExtentCount > 0U) && (Disk->TotalBlocks4k > 0ULL);
}

STATIC CONST VELO_DSU_EXTENT *
FindExtent (
  IN CONST VELO_DSU_DISK  *Disk,
  IN UINT64               Block4k
  )
{
  UINT32  i;
  for (i = 0U; i < Disk->ExtentCount; ++i) {
    CONST VELO_DSU_EXTENT  *E = &Disk->Extents[i];
    if ((Block4k >= E->Logical4k) && (Block4k < E->Logical4k + E->Count4k)) {
      return E;
    }
  }
  return NULL;
}

STATIC EFI_STATUS
VeloDsuReadRaw4k (
  IN  VELO_UFS_CTX         *Ufs,
  IN  CONST VELO_DSU_DISK  *Disk,
  IN  UINT64               Block4k,
  OUT UINT8                Buf[4096]
  )
{
  CONST VELO_DSU_EXTENT  *Ext = FindExtent (Disk, Block4k);
  if (Ext == NULL) {
    return EFI_DEVICE_ERROR;
  }
  return VeloUfsRead4kBlocks (Ufs, Ext->Physical4k + (Block4k - Ext->Logical4k), 1U, Buf);
}

EFI_STATUS
VeloDsuDiscover (
  IN  VELO_UFS_CTX   *Ufs,
  IN  CONST CHAR8    *OptSlot,
  IN  CONST CHAR8    *PartName,
  IN  BOOLEAN        RequireGpt,
  OUT VELO_DSU_DISK  *Disk
  )
{
  VELO_F2FS_CTX    *Fs    = NULL;
  UINT8            *LpBuf = NULL;
  UINT64           MetaFirst = 0ULL, MetaLast = 0ULL;
  UINT64           UdFirst   = 0ULL, UdLast   = 0ULL;
  UINT32           GsiIno = 0U, DsuDirIno = 0U;
  CHAR8            Slots[VELO_DSU_MAX_SLOTS][32];
  VELO_SUBDIR_CTX  SubCtx;
  UINT32           s;
  EFI_STATUS       Status = EFI_NOT_FOUND;

  ZeroMem (Disk, sizeof (*Disk));
  if (!Ufs->Ready || (PartName == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  Fs    = AllocateZeroPool (sizeof (*Fs));
  LpBuf = AllocateZeroPool (65536U);
  if ((Fs == NULL) || (LpBuf == NULL)) {
    if (Fs != NULL) {
      FreePool (Fs);
    }
    if (LpBuf != NULL) {
      FreePool (LpBuf);
    }
    return EFI_OUT_OF_RESOURCES;
  }

  if (!FindGptPart (Ufs, "metadata", &MetaFirst, &MetaLast, Fs->Blk) ||
      !FindGptPart (Ufs, "userdata", &UdFirst, &UdLast, Fs->Blk)) {
    goto Done;
  }
  if (!F2fsMount (Ufs, Fs, MetaFirst)) {
    goto Done;
  }
  if (!F2fsLookupChild (Ufs, Fs, Fs->RootIno, "gsi", &GsiIno) ||
      !F2fsLookupChild (Ufs, Fs, GsiIno, "dsu", &DsuDirIno)) {
    goto Done;
  }

  ZeroMem (Slots, sizeof (Slots));
  if (OptSlot != NULL) {
    AsciiStrCpyS (Slots[0], sizeof (Slots[0]), OptSlot);
    SubCtx.Count = 1U;
  } else {
    SubCtx.NamesOut = Slots;
    SubCtx.MaxNames = VELO_DSU_MAX_SLOTS;
    SubCtx.Count    = 0U;
    (VOID)F2fsForEachChild (Ufs, Fs, DsuDirIno, ListSubdirsCb, &SubCtx);
  }

  for (s = 0U; s < SubCtx.Count; ++s) {
    UINT32  SlotIno = 0U;
    UINT32  LpIno   = 0U;
    UINT32  LpSize  = 0U;

    ZeroMem (Disk, sizeof (*Disk));
    if (!F2fsLookupChild (Ufs, Fs, DsuDirIno, Slots[s], &SlotIno) ||
        !F2fsLookupChild (Ufs, Fs, SlotIno, "lp_metadata", &LpIno) ||
        !F2fsReadInodeFile (Ufs, Fs, LpIno, LpBuf, 65536U, &LpSize) ||
        !ParseLpMetadata (LpBuf, LpSize, UdFirst, UdLast, PartName, Disk)) {
      continue;
    }

    AsciiStrCpyS (Disk->SlotName, sizeof (Disk->SlotName), Slots[s]);
    Disk->GptBase4k = 0ULL;
    Disk->Active    = TRUE;

    {
      BOOLEAN  HasGpt = FALSE;
      if (!EFI_ERROR (VeloDsuReadRaw4k (Ufs, Disk, 0ULL, Fs->Blk))) {
        if (CompareMem (Fs->Blk + 512U, "EFI PART", 8U) == 0) {
          Disk->GptBase4k = 0ULL;
          HasGpt          = TRUE;
        } else if ((CompareMem (Fs->Blk, "VELOROOT", 8U) == 0) &&
                   (Rd64 (Fs->Blk + 16U) >= 4096ULL)) {
          UINT64  ImgBlks = (Rd64 (Fs->Blk + 16U) + 4095ULL) / 4096ULL;
          UINT64  Tail4k  = (ImgBlks + 511ULL) & ~511ULL;
          if ((Tail4k + 64ULL < Disk->TotalBlocks4k) &&
              !EFI_ERROR (VeloDsuReadRaw4k (Ufs, Disk, Tail4k, Fs->Blk)) &&
              (CompareMem (Fs->Blk + 512U, "EFI PART", 8U) == 0)) {
            Disk->GptBase4k = Tail4k;
            HasGpt          = TRUE;
          }
        }
      }
      if (RequireGpt && !HasGpt) {
        Disk->Active = FALSE;
        continue;
      }
    }

#if NT01_FB_LOG
    Nt01FbLog (
      "VeloDsu slot=%a exts=%u blks4k=%lu gpt4k=%lu",
      Disk->SlotName,
      Disk->ExtentCount,
      (UINT64)Disk->TotalBlocks4k,
      (UINT64)Disk->GptBase4k
      );
#endif
    Status = EFI_SUCCESS;
    break;
  }

Done:
  FreePool (LpBuf);
  FreePool (Fs);
  return Status;
}

EFI_STATUS
VeloDsuRead512 (
  IN  VELO_UFS_CTX         *Ufs,
  IN  CONST VELO_DSU_DISK  *Disk,
  IN  UINT64               Lba512,
  IN  UINT32               Count512,
  OUT VOID                 *Buffer
  )
{
  UINT8   *Out        = (UINT8 *)Buffer;
  UINT64  Total512    = (Disk->TotalBlocks4k > Disk->GptBase4k)
                        ? ((Disk->TotalBlocks4k - Disk->GptBase4k) << 3) : 0ULL;
  UINT64  Cur512      = (Disk->GptBase4k << 3) + Lba512;
  UINT32  Remain512   = Count512;
  UINT8   Tmp4k[4096];

  if (!Disk->Active || (Buffer == NULL)) {
    return EFI_INVALID_PARAMETER;
  }
  if (Count512 == 0U) {
    return EFI_SUCCESS;
  }
  if ((Lba512 > Total512) || (Count512 > (Total512 - Lba512))) {
    return EFI_INVALID_PARAMETER;
  }

  while (Remain512 > 0U) {
    CONST UINT64           Block4k = Cur512 >> 3;
    CONST UINT32           SecOff  = (UINT32)(Cur512 & 7ULL);
    CONST VELO_DSU_EXTENT  *Ext    = FindExtent (Disk, Block4k);
    CONST UINT64           Phys4k  = (Ext != NULL) ? (Ext->Physical4k + (Block4k - Ext->Logical4k)) : 0ULL;
    EFI_STATUS             Status;

    if (Ext == NULL) {
      return EFI_DEVICE_ERROR;
    }

    if ((SecOff == 0U) && (Remain512 >= 8U)) {
      CONST UINT64  Avail4k  = (Ext->Logical4k + Ext->Count4k) - Block4k;
      CONST UINT32  Want4k   = Remain512 >> 3;
      UINT32        Chunk4k  = (Want4k < Avail4k) ? Want4k : (UINT32)Avail4k;
      if (Chunk4k > VELO_UFS_MAX_4K) {
        Chunk4k = VELO_UFS_MAX_4K;
      }
      Status = VeloUfsRead4kBlocks (Ufs, Phys4k, Chunk4k, Out);
      if (EFI_ERROR (Status)) {
        return Status;
      }
      Out       += (UINTN)Chunk4k * 4096U;
      Cur512    += (UINT64)Chunk4k << 3;
      Remain512 -= Chunk4k << 3;
    } else {
      UINT32  Take512 = 8U - SecOff;
      if (Take512 > Remain512) {
        Take512 = Remain512;
      }
      Status = VeloUfsRead4kBlocks (Ufs, Phys4k, 1U, Tmp4k);
      if (EFI_ERROR (Status)) {
        return Status;
      }
      CopyMem (Out, Tmp4k + ((UINTN)SecOff * 512U), (UINTN)Take512 * 512U);
      Out       += (UINTN)Take512 * 512U;
      Cur512    += Take512;
      Remain512 -= Take512;
    }
  }

  return EFI_SUCCESS;
}
