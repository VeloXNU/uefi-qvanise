#include "Nt01VirtWdt.h"

#include <Library/BaseLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/Reset.h>

#include "DiagnosticLayout.h"

#ifndef NT01_WDT_BARK_MS
#define NT01_WDT_BARK_MS 30000U
#endif
#ifndef NT01_WDT_BITE_MS
#define NT01_WDT_BITE_MS 45000U
#endif

/* ARM SMCCC fast call, SMC32, owner vendor-hyp (0b0110). */
#define NT01_VIRT_WDT_CONTROL 0x86000005ULL
#define NT01_VIRT_WDT_PET 0x86000007ULL
#define NT01_VIRT_WDT_SET_TIME 0x86000008ULL
#define NT01_VIRT_WDT_NO_CHANGE 0xffffULL

/* PSCI SYSTEM_RESET, the same call ArmPsciResetSystemLib makes. */
#define NT01_PSCI_SYSTEM_RESET 0x84000009ULL

static UINT64
Nt01Smc (
  IN UINT64 Id,
  IN UINT64 Arg1,
  IN UINT64 Arg2
  )
{
  register UINT64 x0 __asm__ ("x0") = Id;
  register UINT64 x1 __asm__ ("x1") = Arg1;
  register UINT64 x2 __asm__ ("x2") = Arg2;

  __asm__ volatile ("smc #0"
                    : "+r" (x0), "+r" (x1), "+r" (x2)
                    :
                    : "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11",
                      "x12", "x13", "x14", "x15", "x16", "x17", "memory");
  return x0;
}

/*
 * Match qcom_wdt_core.c/gh_virt_wdt.c: disable, set bark, set bite, enable,
 * pet.  gh_virt_wdt writes 3 to enable (bit 0 enable + bit 1 required
 * reserved bit) and 2 to disable.  bark/bite are u16 milliseconds in x1/x2;
 * the half that is not being changed is 0xffff.
 */
VOID
Nt01VirtWdtArm (
  VOID
  )
{
  (VOID)Nt01Smc (NT01_VIRT_WDT_CONTROL, 2, 0);
  (VOID)Nt01Smc (NT01_VIRT_WDT_SET_TIME, NT01_WDT_BARK_MS, NT01_VIRT_WDT_NO_CHANGE);
  (VOID)Nt01Smc (NT01_VIRT_WDT_SET_TIME, NT01_VIRT_WDT_NO_CHANGE, NT01_WDT_BITE_MS);
  (VOID)Nt01Smc (NT01_VIRT_WDT_CONTROL, 3, 0);
  (VOID)Nt01Smc (NT01_VIRT_WDT_PET, 0, 0);
}

VOID
Nt01VirtWdtDisarm (
  VOID
  )
{
  (VOID)Nt01Smc (NT01_VIRT_WDT_CONTROL, 2, 0);
}

VOID
Nt01VirtWdtPet (
  VOID
  )
{
  (VOID)Nt01Smc (NT01_VIRT_WDT_PET, 0, 0);
}

VOID
Nt01PlatformResetCold (
  VOID
  )
{
  VOID       *Interface = NULL;
  EFI_STATUS Status = gBS->LocateProtocol (&gEfiResetArchProtocolGuid, NULL, &Interface);

  if (!EFI_ERROR (Status)) {
    gRT->ResetSystem (EfiResetCold, EFI_TIMEOUT, 0, NULL);
  }

  (VOID)Nt01Smc (NT01_PSCI_SYSTEM_RESET, 0, 0);
  CpuDeadLoop ();
}
