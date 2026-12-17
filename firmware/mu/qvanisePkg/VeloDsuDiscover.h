#ifndef VELO_DSU_DISCOVER_H
#define VELO_DSU_DISCOVER_H

#include <Uefi.h>
#include "VeloUfsBlockIo.h"

#define VELO_DSU_MAX_EXTENTS  2048U
#define VELO_DSU_MAX_SLOTS    8U

typedef struct {
  UINT64 Logical4k;
  UINT64 Physical4k;
  UINT64 Count4k;
} VELO_DSU_EXTENT;

typedef struct {
  CHAR8            SlotName[32];
  UINT64           TotalBlocks4k;
  UINT64           GptBase4k;
  UINT32           ExtentCount;
  VELO_DSU_EXTENT  Extents[VELO_DSU_MAX_EXTENTS];
  BOOLEAN          Active;
} VELO_DSU_DISK;

/**
 * Dynamically discover DSU virtual disk extents on LUN0:
 * GPT("metadata") -> F2FS("/gsi/dsu/<slot>/lp_metadata") -> liblp(PartName).
 * When RequireGpt is TRUE, selects the first slot whose virtual block 0..1 has
 * a valid EFI PART GPT header at 512-byte LBA 1.
 */
EFI_STATUS
VeloDsuDiscover (
  IN  VELO_UFS_CTX   *Ufs,
  IN  CONST CHAR8    *OptSlot,
  IN  CONST CHAR8    *PartName,
  IN  BOOLEAN        RequireGpt,
  OUT VELO_DSU_DISK  *Disk
  );

/**
 * Read 512-byte logical sectors from the discovered DSU virtual disk.
 */
EFI_STATUS
VeloDsuRead512 (
  IN  VELO_UFS_CTX         *Ufs,
  IN  CONST VELO_DSU_DISK  *Disk,
  IN  UINT64               Lba512,
  IN  UINT32               Count512,
  OUT VOID                 *Buffer
  );

#endif
