#ifndef NT01_DXE_CHECKPOINT_H
#define NT01_DXE_CHECKPOINT_H

#include <Uefi.h>

STATIC __attribute__((noinline, used)) VOID
Nt01DxeCheckpoint (
  UINT32  Offset,
  UINT32  Value
  )
{
  volatile UINT32 *Address = (volatile UINT32 *)(UINTN)(0xd7f80000ULL + Offset);
  *Address = Value;
  __asm__ volatile ("dc cvac, %0" :: "r" ((UINTN)Address) : "memory");
  __asm__ volatile ("dsb sy" ::: "memory");
}

#endif
