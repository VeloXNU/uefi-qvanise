#include <Library/MemoryMapLib.h>
#include "DiagnosticLayout.h"

#ifndef NT01_SPLASH_BASE
#define NT01_SPLASH_BASE 0xe3940000ULL
#endif
#ifndef NT01_SPLASH_BYTES
#define NT01_SPLASH_BYTES 0x2b00000ULL
#endif
#ifndef NT01_SPLASH_MAP
#define NT01_SPLASH_MAP 1
#endif
#ifndef NT01_RAMCON_MAP
#define NT01_RAMCON_MAP 0
#endif

static EFI_MEMORY_REGION_DESCRIPTOR mRegions[] = {
  { "UEFI FD", NT01_FD_BASE, NT01_FD_SIZE,
    AddMem, SYS_MEM, SYS_MEM_CAP, BsCode, WRITE_BACK },
  { "UEFI Stack", NT01_STACK_BASE, NT01_STACK_SIZE,
    AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK },
  { "DXE Heap", NT01_HEAP_BASE, NT01_HEAP_SIZE,
    AddMem, SYS_MEM, SYS_MEM_CAP, Conv, WRITE_BACK },
  { "Incoming FDT", NT01_FDT_BASE, NT01_FDT_SIZE,
    AddMem, MEM_RES, WRITE_PROTECTED, Reserv, ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK_RO },
#if NT01_RAMCON_MAP
  { "RAMCON reservation", 0xd7e00000, 0x200000,
    AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK },
#endif
#if NT01_SPLASH_MAP
  #if NT01_FB_LOGO
  { "Display Reserved", NT01_SPLASH_BASE, NT01_SPLASH_BYTES,
#else
  { "Splash buffer", NT01_SPLASH_BASE, NT01_SPLASH_BYTES,
#endif
    AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK },
#endif
#if NT01_XNU_FAT_BYTES
  { "Read-only XNU payload", NT01_XNU_FAT_BASE, NT01_XNU_FAT_BYTES,
    AddMem, MEM_RES, WRITE_PROTECTED, Reserv, ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK_RO },
#endif
  { "GIC Distributor", 0x17100000, 0x10000,
    AddDev, MMAP_IO, UNCACHEABLE, MmIO, NS_DEVICE },
  { "GIC Redistributors", 0x17180000, 0x200000,
    AddDev, MMAP_IO, UNCACHEABLE, MmIO, NS_DEVICE },
#if defined(NT01_VELOBOOT) && NT01_VELOBOOT
  { "Qcom UFS HC", 0x01d80000, 0x30000,
    AddDev, MMAP_IO, UNCACHEABLE, MmIO, NS_DEVICE },
  { "Qcom APPS SMMU", 0x15000000, 0x100000,
    AddDev, MMAP_IO, UNCACHEABLE, MmIO, NS_DEVICE },
  { "Qcom SPMI Core", 0x0c400000, 0x3000,
    AddDev, MMAP_IO, UNCACHEABLE, MmIO, NS_DEVICE },
  { "Qcom SPMI Cnfg", 0x0c42d000, 0x4000,
    AddDev, MMAP_IO, UNCACHEABLE, MmIO, NS_DEVICE },
  { "Qcom SPMI Obsrvr", 0x0c440000, 0x80000,
    AddDev, MMAP_IO, UNCACHEABLE, MmIO, NS_DEVICE },
#endif
#include "UsbKnownRegions.inc"
};

VOID
GetMemoryMap (
  OUT EFI_MEMORY_REGION_DESCRIPTOR **MemoryDescriptor,
  OUT UINT8                         *MemoryDescriptorCount
  )
{
  *MemoryDescriptor = mRegions;
  *MemoryDescriptorCount = ARRAY_SIZE (mRegions);
}
