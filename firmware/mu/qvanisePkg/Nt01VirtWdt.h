#ifndef NT01_VIRT_WDT_H
#define NT01_VIRT_WDT_H

#include <Uefi.h>

/*
 * Gunyah vendor-hyp virtual watchdog (the interface used by gh_virt_wdt.ko).
 * All calls are best effort: errors are ignored by the callers.
 */
VOID Nt01VirtWdtArm (VOID);
VOID Nt01VirtWdtDisarm (VOID);
VOID Nt01VirtWdtPet (VOID);

/* gRT->ResetSystem when the Reset architectural protocol exists, then a direct
 * PSCI SYSTEM_RESET SMC, then CpuDeadLoop().  Never returns. */
VOID Nt01PlatformResetCold (VOID);

#endif /* NT01_VIRT_WDT_H */
