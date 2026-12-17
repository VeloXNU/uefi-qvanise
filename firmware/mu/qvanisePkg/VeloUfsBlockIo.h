#ifndef VELO_UFS_BLOCK_IO_H
#define VELO_UFS_BLOCK_IO_H

#include <Uefi.h>

#define VELO_UFS_HC_BASE    0x01d84000ULL
#define VELO_UFS_SMMU_BASE  0x15000000ULL
#define VELO_UFS_STREAM_ID  0x0060U
#define VELO_UFS_DMA_PAGES  72U /* 8 KiB descriptors + 256 KiB data (64 x 4K blocks) */
#define VELO_UFS_MAX_4K     64U

typedef struct {
  UINT64 PhysBase;
  UINT8  *VirtBase;
  UINT32 LastBlock4k;
  UINT32 BlockSize;
  UINT32 SmmuSlot;
  UINT32 SmmuBank;
  UINT32 WakeStatus;
  BOOLEAN Ready;
} VELO_UFS_CTX;

EFI_STATUS
VeloUfsInit (
  OUT VELO_UFS_CTX  *Ctx
  );

EFI_STATUS
VeloUfsRead4kBlocks (
  IN  VELO_UFS_CTX  *Ctx,
  IN  UINT64        Lba4k,
  IN  UINT32        Count4k,
  OUT VOID          *Buffer
  );

#endif
