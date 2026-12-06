#include <Uefi.h>
#include <Guid/Fdt.h>
#include <Library/HobLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include "DiagnosticLayout.h"

EFI_STATUS EFIAPI Nt01FdtInitialize(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable)
{
  (VOID)ImageHandle;
  (VOID)SystemTable;
  VOID *hob = GetFirstGuidHob(&gSiliciumEntryArgHobGuid);
  if (hob == NULL || GET_GUID_HOB_DATA_SIZE(hob) != sizeof(UINT64))
    return EFI_NOT_FOUND;

  UINT64 address = *(const UINT64 *)GET_GUID_HOB_DATA(hob);
  if (address != NT01_FDT_BASE)
    return EFI_COMPROMISED_DATA;
  const UINT8 *fdt = (const UINT8 *)(UINTN)address;
  if (fdt[0] != 0xd0 || fdt[1] != 0x0d || fdt[2] != 0xfe || fdt[3] != 0xed)
    return EFI_COMPROMISED_DATA;

  UINT32 bytes = (UINT32)fdt[4] << 24 | (UINT32)fdt[5] << 16 |
                 (UINT32)fdt[6] << 8 | fdt[7];
  if (bytes < 40 || bytes > NT01_FDT_SIZE)
    return EFI_COMPROMISED_DATA;
  return gBS->InstallConfigurationTable(&gFdtTableGuid, (VOID *)(UINTN)address);
}
