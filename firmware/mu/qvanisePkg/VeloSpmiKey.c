#include "VeloSpmiKey.h"

#if defined(NT01_VELOBOOT) && NT01_VELOBOOT
#include <Library/BaseLib.h>
#include <Library/TimerLib.h>

#define VELO_SPMI_CORE_BASE   0x0C400000ULL
#define VELO_SPMI_CNFG_BASE   0x0C42D000ULL
#define VELO_SPMI_OBSRVR_BASE 0x0C440000ULL

#define VELO_PPID_PON_HLOS    0x013U
#define VELO_PPID_VOL_UP      0x18DU
#define VELO_PMIC_INT_RT_STS  0x10U

STATIC
BOOLEAN
VeloSpmiReadByte (
  IN  INT32  Apid,
  IN  UINT8  RegOffset,
  OUT UINT8  *OutVal
  )
{
  volatile UINT32  *Ch;
  UINTN            Idx;
  UINT32           Status;

  if ((Apid < 0) || (Apid >= 1024) || (OutVal == NULL)) {
    return FALSE;
  }

  Ch = (volatile UINT32 *)(UINTN)(VELO_SPMI_OBSRVR_BASE + 0x20ULL * (UINT32)Apid);
  MemoryFence ();
  Ch[0] = (1U << 27) | ((UINT32)RegOffset << 4);
  MemoryFence ();

  for (Idx = 0; Idx < 200; ++Idx) {
    Status = Ch[2];
    if (Status != 0U) {
      if (Status == 1U) {
        *OutVal = (UINT8)(Ch[6] & 0xFFU);
        return TRUE;
      }
      return FALSE;
    }
    MicroSecondDelay (10);
  }
  return FALSE;
}

STATIC
UINT32
VeloKeySampleRaw (
  IN CONST VELO_KEY_STATE  *State
  )
{
  UINT32  Mask = 0U;
  UINT8   Val  = 0U;

  if (VeloSpmiReadByte (State->VolUpApid, VELO_PMIC_INT_RT_STS, &Val)) {
    /* PM8550 gpio6 is configured active-low (0 when pressed). */
    if ((Val & 0x01U) == 0U) {
      Mask |= VELO_KEY_VOL_UP;
    }
  }
  if (VeloSpmiReadByte (State->PonApid, VELO_PMIC_INT_RT_STS, &Val)) {
    if ((Val & 0x40U) != 0U) {
      Mask |= VELO_KEY_VOL_DN;
    }
    if ((Val & 0x80U) != 0U) {
      Mask |= VELO_KEY_POWER;
    }
  }
  return Mask;
}

VOID
VeloKeyInit (
  OUT VELO_KEY_STATE  *State
  )
{
  volatile UINT32  *Core;
  volatile UINT32  *Cnfg;
  UINT32           Count;
  UINT32           Idx;

  if (State == NULL) {
    return;
  }

  State->PonApid   = -1;
  State->VolUpApid = -1;
  State->BaselineMask = 0U;
  State->PrevMask  = 0U;
  State->Ready     = FALSE;

  Core = (volatile UINT32 *)(UINTN)VELO_SPMI_CORE_BASE;
  Cnfg = (volatile UINT32 *)(UINTN)VELO_SPMI_CNFG_BASE;
  Count = Core[0x4U / 4U] & 0x7FFU;
  if (Count > 1024U) {
    Count = 1024U;
  }

  for (Idx = 0; Idx < Count; ++Idx) {
    UINT32  Map   = Core[(0x2000U + 4U * Idx) / 4U];
    UINT32  Ppid  = (Map >> 8) & 0xFFFU;
    UINT32  Owner = Cnfg[Idx] & 0x7U;

    if (Ppid == VELO_PPID_PON_HLOS) {
      if ((State->PonApid < 0) || (Owner == 0U)) {
        State->PonApid = (INT32)Idx;
      }
    } else if (Ppid == VELO_PPID_VOL_UP) {
      if ((State->VolUpApid < 0) || (Owner == 0U)) {
        State->VolUpApid = (INT32)Idx;
      }
    }
  }

  State->BaselineMask = VeloKeySampleRaw (State);
  State->PrevMask     = 0U;
  State->Ready        = TRUE;
}

UINT32
VeloKeyPollEdges (
  IN OUT VELO_KEY_STATE  *State
  )
{
  UINT32  Raw;
  UINT32  Active;
  UINT32  Rising;

  if ((State == NULL) || !State->Ready) {
    return VELO_KEY_NONE;
  }

  Raw    = VeloKeySampleRaw (State);
  /* XOR with entry baseline protects against idle polarity mismatches causing phantom toggles. */
  Active = Raw ^ State->BaselineMask;
  Rising = Active & ~State->PrevMask;
  State->PrevMask = Active;
  return Rising;
}

#else

VOID
VeloKeyInit (
  OUT VELO_KEY_STATE  *State
  )
{
  if (State != NULL) {
    State->PonApid = -1;
    State->VolUpApid = -1;
    State->BaselineMask = 0U;
    State->PrevMask = 0U;
    State->Ready = FALSE;
  }
}

UINT32
VeloKeyPollEdges (
  IN OUT VELO_KEY_STATE  *State
  )
{
  (VOID)State;
  return VELO_KEY_NONE;
}

#endif
