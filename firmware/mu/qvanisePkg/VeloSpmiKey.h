#ifndef VELO_SPMI_KEY_H
#define VELO_SPMI_KEY_H

#include <Uefi.h>

#define VELO_KEY_NONE    0U
#define VELO_KEY_VOL_UP  (1U << 0)
#define VELO_KEY_VOL_DN  (1U << 1)
#define VELO_KEY_POWER   (1U << 2)

typedef struct {
  INT32    PonApid;
  INT32    VolUpApid;
  UINT32   BaselineMask;
  UINT32   PrevMask;
  BOOLEAN  Ready;
} VELO_KEY_STATE;

VOID
VeloKeyInit (
  OUT VELO_KEY_STATE  *State
  );

UINT32
VeloKeyPollEdges (
  IN OUT VELO_KEY_STATE  *State
  );

#endif
