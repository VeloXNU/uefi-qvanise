#include "VeloUfsBlockIo.h"
#include "DiagnosticLayout.h"
#include "Nt01FbLog.h"
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/UefiBootServicesTableLib.h>

#define UFS_REG_IS       0x20U
#define UFS_REG_IE       0x24U
#define UFS_REG_HCS      0x30U
#define UFS_REG_UTRLBA   0x50U
#define UFS_REG_UTRLBAU  0x54U
#define UFS_REG_UTRLDBR  0x58U
#define UFS_REG_UTRLRSR  0x60U
#define UFS_REG_UTMRLDBR 0x78U

#define VELO_UCD_OFF     4096U
#define VELO_RSP_OFF     512U
#define VELO_PRDT_OFF    1024U
#define VELO_DATA_OFF    8192U
#define VELO_MAX_XFER    (VELO_UFS_MAX_4K * 4096U)

static inline UINT32
MmioR32 (
  IN UINT64  Base,
  IN UINT32  Offset
  )
{
  return *(volatile UINT32 *)(UINTN)(Base + Offset);
}

static inline VOID
MmioW32 (
  IN UINT64  Base,
  IN UINT32  Offset,
  IN UINT32  Value
  )
{
  *(volatile UINT32 *)(UINTN)(Base + Offset) = Value;
  MemoryFence ();
}

static inline UINT32
Be32Read (
  IN CONST UINT8  *Buf
  )
{
  return ((UINT32)Buf[0] << 24) | ((UINT32)Buf[1] << 16) |
         ((UINT32)Buf[2] << 8) | (UINT32)Buf[3];
}

STATIC UINT32
SmmuAddrBits (
  IN UINT32  Code
  )
{
  switch (Code) {
    case 0: return 32U;
    case 1: return 36U;
    case 2: return 40U;
    case 3: return 42U;
    case 4: return 44U;
    case 5: return 48U;
    default: return 0U;
  }
}

STATIC EFI_STATUS
VeloSmmuBypassUfs (
  IN  UINT64  DmaPhys,
  IN  UINT64  DmaBytes,
  OUT UINT32  *SlotOut,
  OUT UINT32  *BankOut
  )
{
  CONST UINT64  Smmu  = VELO_UFS_SMMU_BASE;
  CONST UINT32  Idr0  = MmioR32 (Smmu, 0x20U);
  CONST UINT32  Idr1  = MmioR32 (Smmu, 0x24U);
  CONST UINT32  Idr2  = MmioR32 (Smmu, 0x28U);
  UINT32        Count = Idr0 & 255U;
  CONST UINT32  Banks = Idr1 & 255U;
  CONST UINT32  Pages = 1U << (((Idr1 >> 28) & 7U) + 1U);

  if (((Idr0 & (1U << 30)) == 0) || ((Idr2 & (1U << 12)) == 0)) {
    return EFI_UNSUPPORTED;
  }
  for (UINT32 Shift = 0U; Shift <= 8U; Shift += 4U) {
    UINT32  Bits  = SmmuAddrBits ((Idr2 >> Shift) & 15U);
    UINT64  Limit = (Bits >= 64U) ? MAX_UINT64 : (1ULL << Bits);
    if ((Bits == 0U) || (DmaBytes == 0ULL) || (DmaPhys >= Limit) || (DmaBytes > Limit - DmaPhys)) {
      return EFI_BAD_BUFFER_SIZE;
    }
  }
  if (((Idr1 >> 31) != 0U) || (Count == 0U) || (Pages > 128U) || (Banks < 2U) || (Banks > 128U) ||
      ((Pages + Banks) * 4096U > 0xd0000U)) {
    return EFI_UNSUPPORTED;
  }
  if (Count > 128U) {
    Count = 128U;
  }

  UINT32  LastFailStage = 0U;
  UINT32  LastFailA     = 0U;
  UINT32  LastFailB     = 0U;

  for (UINT32 Attempt = 0U; Attempt < 8U && Attempt + 1U < Banks; ++Attempt) {
    CONST UINT32  Bank     = Banks - 1U - Attempt;
    UINT32        Slot     = 0xFFFFFFFFU;
    UINT32        Matches  = 0U;
    BOOLEAN       Reuse    = FALSE;
    BOOLEAN       Conflict = FALSE;

    for (UINT32 i = 0U; i < Count; ++i) {
      CONST UINT32  Smr = MmioR32 (Smmu, 0x800U + 4U * i);
      if ((Smr & 0x80000000U) == 0U) {
        if (!Reuse) {
          Slot = i;
        }
        continue;
      }
      CONST UINT32   S2cr    = MmioR32 (Smmu, 0xc00U + 4U * i);
      CONST UINT32   Mask    = (Smr >> 16) & 0x7FFFU;
      CONST BOOLEAN  Match   = (((Smr ^ VELO_UFS_STREAM_ID) & 0xFFFFU & ~Mask) == 0U);
      CONST BOOLEAN  OurBank = ((((S2cr >> 16) & 3U) == 0U) && ((S2cr & 255U) == Bank));
      if (Match) {
        ++Matches;
        if ((Matches > 1U) || (Mask != 0U) || !OurBank) {
          Conflict = TRUE;
          LastFailStage = 1U;
          LastFailA = Smr;
          LastFailB = S2cr;
          break;
        }
        Reuse = TRUE;
        Slot  = i;
      } else if (OurBank) {
        Conflict = TRUE;
        LastFailStage = 2U;
        LastFailA = Smr;
        LastFailB = S2cr;
        break;
      }
    }

    if (Conflict || (Slot == 0xFFFFFFFFU)) {
      if (!Conflict) {
        LastFailStage = 3U;
      }
      continue;
    }

    CONST UINT32  CbOff = (Pages + Bank) * 4096U;
    CONST UINT32  Sctlr = MmioR32 (Smmu, CbOff);
    if ((Sctlr & 1U) != 0U) {
      LastFailStage = 4U;
      LastFailA = Bank;
      LastFailB = Sctlr;
      continue;
    }
    if (Reuse && ((Sctlr != 0U) || (MmioR32 (Smmu, 0x1000U + 4U * Bank) != 0x10000U) ||
                  ((MmioR32 (Smmu, 0x1800U + 4U * Bank) & ~1U) != 0U))) {
      LastFailStage = 5U;
      LastFailA = Bank;
      LastFailB = Sctlr;
      continue;
    }

    if (!Reuse) {
      MmioW32 (Smmu, CbOff, 0U);
    }
    if (MmioR32 (Smmu, CbOff) != 0U) {
      return EFI_DEVICE_ERROR;
    }
    if (MmioR32 (Smmu, 0x1800U + 4U * Bank) != 1U) {
      MmioW32 (Smmu, 0x1800U + 4U * Bank, 1U);
    }
    if (!Reuse) {
      MmioW32 (Smmu, 0x1000U + 4U * Bank, 0x10000U);
    }
    if ((MmioR32 (Smmu, 0x1800U + 4U * Bank) != 1U) ||
        (MmioR32 (Smmu, 0x1000U + 4U * Bank) != 0x10000U) ||
        (MmioR32 (Smmu, CbOff) != 0U)) {
      return EFI_DEVICE_ERROR;
    }
    if (!Reuse) {
      MmioW32 (Smmu, 0xc00U + 4U * Slot, Bank);
      if (MmioR32 (Smmu, 0xc00U + 4U * Slot) != Bank) {
        return EFI_DEVICE_ERROR;
      }
      MmioW32 (Smmu, 0x800U + 4U * Slot, 0x80000000U | VELO_UFS_STREAM_ID);
    }
    if ((MmioR32 (Smmu, 0x800U + 4U * Slot) != (0x80000000U | VELO_UFS_STREAM_ID)) ||
        (MmioR32 (Smmu, 0xc00U + 4U * Slot) != Bank)) {
      return EFI_DEVICE_ERROR;
    }

    *SlotOut = Slot;
    *BankOut = Bank;
    return EFI_SUCCESS;
  }

  /* Fallback: check if ABL pre-configured bank 0 bypass (Matches==1, S2CR==0, SCTLR.M==0, CBA2R==1) */
  {
    CONST UINT32  Cb0    = Pages * 4096U;
    CONST UINT32  Sctlr0 = MmioR32 (Smmu, Cb0);
    CONST UINT32  Cbar0  = MmioR32 (Smmu, 0x1000U);
    CONST UINT32  Cba2r0 = MmioR32 (Smmu, 0x1800U);
    if ((LastFailStage == 1U) && ((LastFailB & 0x300FFU) == 0U) &&
        ((Sctlr0 & 1U) == 0U) && (Cba2r0 == 1U) &&
        ((Cbar0 == 0x10000U) || (Cbar0 == 0x1F000U))) {
      *SlotOut = 0xFEU;
      *BankOut = 0U;
      return EFI_SUCCESS;
    }
  }

#if NT01_FB_LOG
  Nt01FbLog (
    "VeloSmmu fail id0=%x id1=%x st=%u a=%x b=%x",
    Idr0,
    Idr1,
    LastFailStage,
    LastFailA,
    LastFailB
    );
#endif
  return EFI_NOT_FOUND;
}

STATIC EFI_STATUS
VeloUfsCommand (
  IN  VELO_UFS_CTX  *Ctx,
  IN  UINT8         Lun,
  IN  CONST UINT8   *Cdb,
  IN  UINTN         CdbLen,
  IN  BOOLEAN       ToHost,
  IN  UINT32        Length,
  OUT UINT32        *StatusWordOut OPTIONAL
  )
{
  UINT8        *Utrd     = Ctx->VirtBase;
  UINT8        *Ucd      = Ctx->VirtBase + VELO_UCD_OFF;
  CONST UINT64 UcdPhys   = Ctx->PhysBase + VELO_UCD_OFF;
  CONST UINT32 Direction = (Length > 0U) ? (ToHost ? 2U : 1U) : 0U;
  UINT32       Loops;

  if ((Length > VELO_MAX_XFER) || (CdbLen > 16U)) {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem (Utrd, 32U);
  ZeroMem (Ucd, VELO_PRDT_OFF + 16U);

  Ucd[0]  = 0x01U; /* COMMAND UPIU */
  Ucd[1]  = ToHost ? 0x40U : 0x00U;
  Ucd[2]  = Lun;
  Ucd[3]  = 0U;
  Ucd[12] = (UINT8)(Length >> 24);
  Ucd[13] = (UINT8)(Length >> 16);
  Ucd[14] = (UINT8)(Length >> 8);
  Ucd[15] = (UINT8)Length;
  CopyMem (Ucd + 16U, Cdb, CdbLen);

  *(UINT32 *)(Utrd + 0U)  = 0x10000000U | (Direction << 25);
  *(UINT32 *)(Utrd + 8U)  = 0x0FU; /* OCS: not completed */
  *(UINT32 *)(Utrd + 16U) = (UINT32)UcdPhys;
  *(UINT32 *)(Utrd + 20U) = (UINT32)(UcdPhys >> 32);
  *(UINT32 *)(Utrd + 24U) = (512U >> 2) | ((VELO_RSP_OFF >> 2) << 16);
  *(UINT32 *)(Utrd + 28U) = ((Length > 0U) ? 1U : 0U) | ((VELO_PRDT_OFF >> 2) << 16);

  if (Length > 0U) {
    CONST UINT64  DataPhys = Ctx->PhysBase + VELO_DATA_OFF;
    UINT8         *Prd     = Ucd + VELO_PRDT_OFF;
    *(UINT32 *)(Prd + 0U)  = (UINT32)DataPhys;
    *(UINT32 *)(Prd + 4U)  = (UINT32)(DataPhys >> 32);
    *(UINT32 *)(Prd + 12U) = Length - 1U;
  }

  WriteBackInvalidateDataCacheRange (Ctx->VirtBase, VELO_DATA_OFF + Length);
  MemoryFence ();

  MmioW32 (VELO_UFS_HC_BASE, UFS_REG_IS, 0xFFFFFFFFU);
  MmioW32 (VELO_UFS_HC_BASE, UFS_REG_UTRLDBR, 1U);

  for (Loops = 0U; Loops < 200000U; ++Loops) {
    if ((MmioR32 (VELO_UFS_HC_BASE, UFS_REG_UTRLDBR) & 1U) == 0U) {
      break;
    }
    gBS->Stall (1U);
  }
  if ((MmioR32 (VELO_UFS_HC_BASE, UFS_REG_UTRLDBR) & 1U) != 0U) {
    return EFI_TIMEOUT;
  }

  WriteBackInvalidateDataCacheRange (Ctx->VirtBase, VELO_DATA_OFF + Length);
  MemoryFence ();

  CONST UINT32  Ocs  = (*(volatile UINT32 *)(Utrd + 8U)) & 0xFFU;
  CONST UINT8   *Rsp = Ucd + VELO_RSP_OFF;
  CONST UINT32  Word = (Ocs << 16) | ((UINT32)Rsp[6] << 8) | (UINT32)Rsp[7];
  if (StatusWordOut != NULL) {
    *StatusWordOut = Word;
  }
  if ((Ocs != 0U) || (Rsp[6] != 0U) || (Rsp[7] != 0U)) {
    return EFI_DEVICE_ERROR;
  }
  return EFI_SUCCESS;
}

EFI_STATUS
VeloUfsInit (
  OUT VELO_UFS_CTX  *Ctx
  )
{
  EFI_PHYSICAL_ADDRESS  Phys = 0ULL;
  EFI_STATUS            Status;
  UINT32                WaitLoops;

  ZeroMem (Ctx, sizeof (*Ctx));

  /* Wait briefly if ABL left any request outstanding */
  for (WaitLoops = 0U; WaitLoops < 10000U; ++WaitLoops) {
    if ((MmioR32 (VELO_UFS_HC_BASE, UFS_REG_UTRLDBR) == 0U) &&
        (MmioR32 (VELO_UFS_HC_BASE, UFS_REG_UTMRLDBR) == 0U)) {
      break;
    }
    gBS->Stall (10U);
  }
  if ((MmioR32 (VELO_UFS_HC_BASE, UFS_REG_UTRLDBR) != 0U) ||
      (MmioR32 (VELO_UFS_HC_BASE, UFS_REG_UTMRLDBR) != 0U)) {
    return EFI_DEVICE_ERROR;
  }

  MmioW32 (VELO_UFS_HC_BASE, UFS_REG_IE, 0U);
  MmioW32 (VELO_UFS_HC_BASE, UFS_REG_UTRLRSR, 0U);
  for (WaitLoops = 0U; WaitLoops < 10000U; ++WaitLoops) {
    if ((MmioR32 (VELO_UFS_HC_BASE, UFS_REG_UTRLRSR) & 1U) == 0U) {
      break;
    }
    gBS->Stall (10U);
  }
  if ((MmioR32 (VELO_UFS_HC_BASE, UFS_REG_UTRLRSR) & 1U) != 0U) {
    return EFI_TIMEOUT;
  }

  Status = gBS->AllocatePages (
                  AllocateAnyPages,
                  EfiBootServicesData,
                  VELO_UFS_DMA_PAGES,
                  &Phys
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Ctx->PhysBase = (UINT64)Phys;
  Ctx->VirtBase = (UINT8 *)(UINTN)Phys;
  ZeroMem (Ctx->VirtBase, VELO_UFS_DMA_PAGES * 4096U);
  WriteBackInvalidateDataCacheRange (Ctx->VirtBase, VELO_UFS_DMA_PAGES * 4096U);

  Status = VeloSmmuBypassUfs (
             Ctx->PhysBase,
             (UINT64)VELO_UFS_DMA_PAGES * 4096ULL,
             &Ctx->SmmuSlot,
             &Ctx->SmmuBank
             );
  if (EFI_ERROR (Status)) {
#if NT01_FB_LOG
    Nt01FbLog ("VeloUfs SMMU bypass err=%r", Status);
#endif
    gBS->FreePages (Phys, VELO_UFS_DMA_PAGES);
    return Status;
  }

  MmioW32 (VELO_UFS_HC_BASE, UFS_REG_UTRLBA, (UINT32)Ctx->PhysBase);
  MmioW32 (VELO_UFS_HC_BASE, UFS_REG_UTRLBAU, (UINT32)(Ctx->PhysBase >> 32));
  MmioW32 (VELO_UFS_HC_BASE, UFS_REG_IS, 0xFFFFFFFFU);
  MmioW32 (VELO_UFS_HC_BASE, UFS_REG_UTRLRSR, 1U);

  for (WaitLoops = 0U; WaitLoops < 100000U; ++WaitLoops) {
    if ((MmioR32 (VELO_UFS_HC_BASE, UFS_REG_HCS) & 0x2U) != 0U) {
      break;
    }
    gBS->Stall (1U);
  }
  if ((MmioR32 (VELO_UFS_HC_BASE, UFS_REG_HCS) & 0x2U) == 0U) {
    gBS->FreePages (Phys, VELO_UFS_DMA_PAGES);
    return EFI_NOT_READY;
  }

  /* Wake device from UFS-PowerDown (0x33) via well-known LU 0xD0 START STOP UNIT ACTIVE */
  {
    CONST UINT8  Ssu[6] = { 0x1BU, 0U, 0U, 0U, 0x10U, 0U };
    (VOID)VeloUfsCommand (Ctx, 0xD0U, Ssu, sizeof (Ssu), FALSE, 0U, &Ctx->WakeStatus);
    gBS->Stall (50000U);
  }

  {
    CONST UINT8  Tur[6] = { 0x00U, 0U, 0U, 0U, 0U, 0U };
    UINT32       Try;
    Status = EFI_DEVICE_ERROR;
    for (Try = 0U; Try < 5U; ++Try) {
      Status = VeloUfsCommand (Ctx, 0U, Tur, sizeof (Tur), FALSE, 0U, NULL);
      if (!EFI_ERROR (Status)) {
        break;
      }
      gBS->Stall (10000U);
    }
    if (EFI_ERROR (Status)) {
#if NT01_FB_LOG
      Nt01FbLog ("VeloUfs TUR fail=%r wake=0x%x", Status, Ctx->WakeStatus);
#endif
      gBS->FreePages (Phys, VELO_UFS_DMA_PAGES);
      return Status;
    }
  }

  {
    CONST UINT8  Cap[10] = { 0x25U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U };
    Status = VeloUfsCommand (Ctx, 0U, Cap, sizeof (Cap), TRUE, 8U, NULL);
    if (EFI_ERROR (Status)) {
      gBS->FreePages (Phys, VELO_UFS_DMA_PAGES);
      return Status;
    }
    Ctx->LastBlock4k = Be32Read (Ctx->VirtBase + VELO_DATA_OFF);
    Ctx->BlockSize   = Be32Read (Ctx->VirtBase + VELO_DATA_OFF + 4U);
    if (Ctx->BlockSize != 4096U) {
      gBS->FreePages (Phys, VELO_UFS_DMA_PAGES);
      return EFI_UNSUPPORTED;
    }
  }

  Ctx->Ready = TRUE;
#if NT01_FB_LOG
  Nt01FbLog (
    "VeloUfs ready slot=%u bank=%u last4k=%u",
    Ctx->SmmuSlot,
    Ctx->SmmuBank,
    Ctx->LastBlock4k
    );
#endif
  return EFI_SUCCESS;
}

EFI_STATUS
VeloUfsRead4kBlocks (
  IN  VELO_UFS_CTX  *Ctx,
  IN  UINT64        Lba4k,
  IN  UINT32        Count4k,
  OUT VOID          *Buffer
  )
{
  UINT8   *Out  = (UINT8 *)Buffer;
  UINT32  Done  = 0U;

  if (!Ctx->Ready || (Buffer == NULL)) {
    return EFI_INVALID_PARAMETER;
  }
  if (Count4k == 0U) {
    return EFI_SUCCESS;
  }
  if (Lba4k > Ctx->LastBlock4k || Count4k > (Ctx->LastBlock4k + 1ULL - Lba4k)) {
    return EFI_INVALID_PARAMETER;
  }

  while (Done < Count4k) {
    CONST UINT32  Chunk    = ((Count4k - Done) > VELO_UFS_MAX_4K) ? VELO_UFS_MAX_4K : (Count4k - Done);
    CONST UINT32  CurLba   = (UINT32)(Lba4k + Done);
    CONST UINT8   Cdb[10]  = {
      0x28U, 0U,
      (UINT8)(CurLba >> 24), (UINT8)(CurLba >> 16), (UINT8)(CurLba >> 8), (UINT8)CurLba,
      0U, (UINT8)(Chunk >> 8), (UINT8)Chunk, 0U
    };
    EFI_STATUS    Status   = VeloUfsCommand (Ctx, 0U, Cdb, sizeof (Cdb), TRUE, Chunk * 4096U, NULL);
    if (EFI_ERROR (Status)) {
      return Status;
    }
    CopyMem (Out + ((UINTN)Done * 4096U), Ctx->VirtBase + VELO_DATA_OFF, (UINTN)Chunk * 4096U);
    Done += Chunk;
  }

  return EFI_SUCCESS;
}
