#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/DxeServicesLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include "DiagnosticLayout.h"
#include "Nt01DxeCheckpoint.h"
#include "Nt01VirtWdt.h"
#include "Nt01XnuBoot.h"
#include "Nt01FbLog.h"

#if defined(NT01_VELOBOOT) && NT01_VELOBOOT
#define NT01_BOOT_XNU 1
#elif NT01_XNU_FAT_BYTES
#define NT01_BOOT_XNU 1
#else
#define NT01_BOOT_XNU 0
#endif
#define QUL_USE_EDK2_TYPES 1
#include "QulFwLog.h"
#include <Library/PrintLib.h>
#include <Library/TimerLib.h>
#include <Library/SerialPortLib.h>
#include <Library/MemoryMapHelperLib.h>
#include <Library/BootGraphicsLib.h>
#include <Library/FrameBufferHandoff.h>
#include <Protocol/Bds.h>
#include <Protocol/GraphicsOutput.h>

#ifndef NT01_SPLASH_BASE
#define NT01_SPLASH_BASE 0xe3940000ULL
#endif
#ifndef NT01_SPLASH_BYTES
#define NT01_SPLASH_BYTES 0x2b00000ULL
#endif
#ifndef NT01_SPLASH_STRIDE0
#define NT01_SPLASH_STRIDE0 7200U
#endif
#ifndef NT01_SPLASH_STRIDE1
#define NT01_SPLASH_STRIDE1 7424U
#endif
#ifndef NT01_SPLASH_STRIDE2
#define NT01_SPLASH_STRIDE2 7680U
#endif
#ifndef NT01_SPLASH_ROW
#define NT01_SPLASH_ROW 200U
#endif
#ifndef NT01_SPLASH_BAR_ROWS
#define NT01_SPLASH_BAR_ROWS 16U
#endif
#ifndef NT01_DXE_RESET_SECONDS
#define NT01_DXE_RESET_SECONDS 90
#endif
#ifndef NT01_BDS_SPLASH
#define NT01_BDS_SPLASH 1
#endif
#ifndef NT01_BDS_SPLASH_BYTES
#define NT01_BDS_SPLASH_BYTES NT01_SPLASH_BYTES
#endif
#ifndef NT01_BDS_SPLASH_BARS
#define NT01_BDS_SPLASH_BARS 1
#endif
#ifndef NT01_BDS_WDT_SMC
#define NT01_BDS_WDT_SMC 1
#endif
#ifndef NT01_BDS_TIMER
#define NT01_BDS_TIMER 1
#endif
#ifndef NT01_BDS_TIMER_INIT
#define NT01_BDS_TIMER_INIT 1
#endif
#ifndef NT01_BDS_EARLY_CHECKPOINT
#define NT01_BDS_EARLY_CHECKPOINT 0
#endif
#ifndef NT01_BDS_WDT_PET
#define NT01_BDS_WDT_PET 0
#endif
#ifndef NT01_BDS_WDT_SEC
#define NT01_BDS_WDT_SEC 0
#endif
#ifndef NT01_CHECKPOINT_BASE
#define NT01_CHECKPOINT_BASE 0xd7f80000ULL
#endif


#ifndef NT01_FB_LOG
#define NT01_FB_LOG 1
#endif
#ifndef NT01_FB_LOGO
#define NT01_FB_LOGO 1
#endif

#define NT01_GUARD_MARK_BASE 0xD7EAE000ULL
#define NT01_GUARD_MARK_TAG  0x4E54311CU

#define NT01_QUL_ARENA_BASE  0xD7EC0000ULL
#define NT01_QUL_ARENA_BYTES 0x000C0000U
#define NT01_QUL_FW_BYTES    0x00010000U
#define NT01_QUL_KERN_BYTES  0x00060000U
#define NT01_QUL_IOS_BYTES   0x00040000U

STATIC QulFwLog mQulFwLog;
STATIC BOOLEAN  mQulFwReady = FALSE;
STATIC UINT64   mQulFwT0    = 0;
STATIC UINT64   mQulFwHz    = 19200000ULL;

STATIC VOID
Nt01QulFwInitOnce (
  VOID
  )
{
  UINT32  Tag;
  UINT64  Start = 0;
  UINT64  End   = 0;
  UINT64  Freq;

  if (mQulFwReady) {
    return;
  }
  Tag = *(const volatile UINT32 *)(UINTN)(NT01_CHECKPOINT_BASE + 0x1F0U);
  Freq = GetPerformanceCounterProperties (&Start, &End);
  if (Freq != 0) {
    mQulFwHz = Freq;
  }
  mQulFwT0 = GetPerformanceCounter ();
  if (qul_fw_log_init (
        &mQulFwLog,
        (VOID *)(UINTN)NT01_QUL_ARENA_BASE,
        NT01_QUL_ARENA_BYTES,
        (UINT64)Tag,
        NT01_QUL_FW_BYTES,
        NT01_QUL_KERN_BYTES,
        NT01_QUL_IOS_BYTES
        )) {
    mQulFwReady = TRUE;
    qul_fw_log_line (&mQulFwLog, 0ULL, "QcomUsbLink UEFI firmware arena ready");
    WriteBackDataCacheRange ((VOID *)(UINTN)NT01_QUL_ARENA_BASE, NT01_QUL_ARENA_BYTES);
  }
}

STATIC VOID
Nt01QulFwMirrorLine (
  IN CONST CHAR8  *Line
  )
{
  if (!mQulFwReady) {
    Nt01QulFwInitOnce ();
  }
  if (mQulFwReady && Line != NULL) {
    qul_fw_log_write (&mQulFwLog, Line, AsciiStrLen (Line));
    WriteBackDataCacheRange (
      (VOID *)(UINTN)NT01_QUL_ARENA_BASE,
      sizeof (QulSharedArenaHeader) + sizeof (QulLogStreamHeader) + NT01_QUL_FW_BYTES
      );
  }
}

VOID
Nt01GuardMark (
  IN UINT32 Id,
  IN UINT32 A,
  IN UINT32 B,
  IN UINT32 C,
  IN UINT32 D,
  IN UINT32 E,
  IN UINT32 F
  )
{
  volatile UINT32 *p = (volatile UINT32 *)(UINTN)(NT01_GUARD_MARK_BASE + (UINTN)Id * 32);
  p[0] = NT01_GUARD_MARK_TAG;
  p[1] = Id;
  p[2] = A; p[3] = B; p[4] = C; p[5] = D; p[6] = E; p[7] = F;
  WriteBackDataCacheRange ((VOID *)p, 32);
}

#if (NT01_FB_LOG || NT01_FB_LOGO)
STATIC UINT8  *mFbBase;
STATIC UINT32  mFbWidth = 1800;
STATIC UINT32  mFbHeight = 2880;
STATIC UINT32  mFbPitch = 7200;

typedef struct {
  UINT32 XPos;
  UINT32 YPos;
} NT01_FB_CURSOR;

EFI_STATUS
GetFrameBufferMemory (
  OUT EFI_PHYSICAL_ADDRESS *Base,
  OUT UINT64               *Length
  );

VOID
EFIAPI
SerialPortSetLogOrigin (
  IN UINT32  XPos,
  IN UINT32  YPos
  )
{
  EFI_PHYSICAL_ADDRESS Base;
  UINT64 Length;
  NT01_FB_CURSOR *Cursor;

  if (EFI_ERROR (GetFrameBufferMemory (&Base, &Length)) ||
      Length < sizeof (NT01_FB_CURSOR)) {
    return;
  }
  Cursor = (NT01_FB_CURSOR *)(UINTN)(Base + Length - sizeof (*Cursor));
  Cursor->XPos = XPos;
  Cursor->YPos = YPos;
  WriteBackDataCacheRange (Cursor, sizeof (*Cursor));
}

STATIC
VOID
Nt01FbLocate (
  VOID
  )
{
  EFI_MEMORY_REGION_DESCRIPTOR Region;
  EFI_PHYSICAL_ADDRESS         Base = 0;
  UINT64                       Length = 0;
  CONST volatile FB_HANDOFF   *Handoff;

  ZeroMem (&Region, sizeof (Region));
#if NT01_FB_LOGO
  LocateMemoryRegionByName ("Display Reserved", &Region);
#else
  LocateMemoryRegionByName ("Splash buffer", &Region);
  if ((Region.Address == 0) || (Region.Length < 0x1000)) {
    LocateMemoryRegionByName ("Display Reserved", &Region);
  }
#endif
  Base = Region.Address;
  Length = Region.Length;
  if ((Base == 0) || (Length < 0x1000)) {
    Base = NT01_SPLASH_BASE;
    Length = NT01_SPLASH_BYTES;
  }
  mFbBase = (UINT8 *)(UINTN)Base;
  mFbWidth = 1800;
  mFbHeight = 2880;
  mFbPitch = 7200;
  if (Length > 0x40) {
    Handoff = (CONST volatile FB_HANDOFF *)(UINTN)(Base + Length - 0x40);
    if ((Handoff->Magic == FB_HANDOFF_MAGIC) && (Handoff->Width > 0) &&
        (Handoff->Height > 0) && (Handoff->PitchBytes >= Handoff->Width * 4)) {
      mFbBase = (UINT8 *)(UINTN)Handoff->Base;
      mFbWidth = Handoff->Width;
      mFbHeight = Handoff->Height;
      mFbPitch = Handoff->PitchBytes;
    }
  }
  Nt01GuardMark (2, (UINT32)(UINTN)mFbBase, mFbWidth, mFbHeight, mFbPitch, Length > 0x1000, 0);
}

#if NT01_FB_LOGO
#include "Nt01StageScreen.inc"
#endif /* NT01_FB_LOGO */

VOID
Nt01FbDisplay (
  VOID
  )
{
#if NT01_FB_LOGO
  Nt01GuardMark (1, 0, 0, 0, 0, 0, 0);
  Nt01FbLocate ();
  if (!Nt01ScreenValid ()) {
    Nt01GuardMark (1, 0xffffffff, 0, 0, 0, 0, 0);
    return;
  }
  if (!mFbFilled) {
    Nt01FbStage ("FIRMWARE", "DEVICE INITIALIZATION");
    mFbFilled = TRUE;
    Nt01GuardMark (5, 1, 0, 0, 0, 0, 0);
  }
#endif
}

#if NT01_FB_LOG
STATIC BOOLEAN mFbReady;
STATIC UINT32  mFbLogRow = 0;
STATIC UINT32  mFbLogCount;
STATIC UINT64  mFbT0;
STATIC UINT64  mFbHz = 1000000;

// Preserve recent firmware messages off-screen. SerialPortWrite drives this same framebuffer.
STATIC CHAR8 mFirmwareMessages[16][224];

VOID
Nt01FbLog (
  IN CONST CHAR8 *Fmt,
  ...
  )
{
  CHAR8    Message[192];
  CHAR8    LineBuf[224];
  CHAR8    *Line;
  VA_LIST  Marker;
  UINT64   Now;
  UINT64   BaseT0;
  UINT64   Hz;
  UINT32   Seconds;
  UINT32   Millis;

  Nt01QulFwInitOnce ();
  BaseT0 = mFbReady ? mFbT0 : mQulFwT0;
  Hz = mFbReady ? mFbHz : mQulFwHz;
  if (Hz == 0) {
    Hz = 19200000ULL;
  }
  Now = GetPerformanceCounter ();
  Millis = (UINT32)(((Now - BaseT0) * 1000) / Hz);
  Seconds = Millis / 1000;
  Millis %= 1000;
  VA_START (Marker, Fmt);
  AsciiVSPrint (Message, sizeof (Message), Fmt, Marker);
  VA_END (Marker);
  Line = mFbReady ? mFirmwareMessages[mFbLogCount % ARRAY_SIZE (mFirmwareMessages)] : LineBuf;
  AsciiSPrint (Line, sizeof (LineBuf), "[%5u.%03u] %a\n", Seconds, Millis, Message);
  Nt01QulFwMirrorLine (Line);
  if (!mFbReady) {
    return;
  }
  ++mFbLogCount;
#if NT01_FB_LOGO
  Nt01StagePush (Line);
#endif
  Nt01GuardMark (6, mFbLogCount, mFbLogRow, Seconds, Millis, (UINT32)(UINTN)mFbBase, 0);
}

VOID
Nt01FbInit (
  VOID
  )
{
  UINT64 Frequency = 0;
  UINT64 Start = 0;
  UINT64 End = 0;

  Nt01QulFwInitOnce ();
  if (mFbReady) {
    return;
  }
#if NT01_FB_LOGO
  Nt01FbDisplay ();
#endif
  if (mFbBase == NULL) {
    Nt01FbLocate ();
  }
  if (mFbBase == NULL) {
    return;
  }
#if NT01_FB_LOGO
  if (Nt01ScreenValid ()) {
    mFbLogRow = mFbHeight / Nt01SerialLineHeight () - 1U;
    SerialPortSetLogOrigin (0, mFbLogRow);
  }
#else
  mFbLogRow = 0;
  SerialPortSetLogOrigin (0, mFbLogRow);
#endif
  Frequency = GetPerformanceCounterProperties (&Start, &End);
  if (Frequency == 0) {
    Frequency = 19200000;
  }
  mFbHz = Frequency;
  mFbT0 = GetPerformanceCounter ();
  mFbReady = TRUE;
  Nt01GuardMark (7, mFbLogRow, 0, 0, 0, 0, 0);
}

VOID
Nt01FbHandoff (
  VOID
  )
{
  Nt01FbLog ("KC load complete");
  Nt01FbLog ("handing off to XNU ...");
  Nt01FbStage ("XNU", "STARTING KERNEL");
}
#else
VOID Nt01FbInit (VOID) { }
VOID Nt01FbLog (CONST CHAR8 *Fmt, ...) { (VOID)Fmt; }
VOID Nt01FbHandoff (VOID) { }
#endif /* NT01_FB_LOG */

#else
VOID Nt01FbInit (VOID) { }
VOID Nt01FbDisplay (VOID) { }
VOID Nt01FbLog (CONST CHAR8 *Fmt, ...) { (VOID)Fmt; }
VOID Nt01FbHandoff (VOID) { }
#endif /* (NT01_FB_LOG || NT01_FB_LOGO) */

#define NT01_SPLASH_MAGENTA 0xffff00ffU
#define NT01_SPLASH_RED 0xffff0000U
#define NT01_SPLASH_BLUE 0xff0000ffU
#define NT01_SPLASH_WHITE 0xffffffffU

#define NT01_TIMER_ONE_SECOND 10000000ULL
#define NT01_PET_PERIOD       20000000ULL

static EFI_HANDLE mImageHandle;

STATIC EFI_GUID mNt01BackBufferGuid = {0xa8a010fb,0x7a53,0x4820,{0x8c,0x65,0x90,0x78,0x32,0x02,0xd7,0xec}};
// Board display memory remains Reserved to ordinary EFI/XNU allocators.
// Only the board's preidentified, inactive second surface is assigned.
STATIC UINT64 mNt01BackBuffer[8] = {
  0x3142464eULL, 1, 0xe3940000ULL, 0xe4d08000ULL, 0x15c8000ULL,
  0x13c6800ULL, 7200, 1800ULL | (2880ULL << 32)
};
STATIC EFI_GUID mTraceGuid = {0x062b6b09,0xe2fe,0x44f6,{0x95,0x20,0x71,0x2c,0xc0,0x8c,0xeb,0xf4}};
STATIC UINT64 mTraceRecord[4] = {0x3154524eULL, 1, 0xd7fbc000ULL, 0x4000};
STATIC VOID Nt01PublishReservedRange (
    CONST CHAR8 *Name, UINT64 RegionBase, UINT64 RegionSize,
    EFI_PHYSICAL_ADDRESS Base, UINT64 Size, EFI_GUID *Guid, UINT64 *Record)
{
  EFI_MEMORY_REGION_DESCRIPTOR Region;
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR Desc;
  ZeroMem (&Region, sizeof (Region));
  LocateMemoryRegionByName ((CHAR8 *)Name, &Region);
  if (Region.Address != RegionBase || Region.Length != RegionSize ||
      Base < RegionBase || Base - RegionBase > RegionSize || Size > RegionSize - (Base - RegionBase) ||
      Region.MemoryType != EfiReservedMemoryType ||
      EFI_ERROR (gDS->GetMemorySpaceDescriptor (Base, &Desc)) ||
      Desc.GcdMemoryType != EfiGcdMemoryTypeReserved || Desc.ImageHandle != NULL ||
      Desc.BaseAddress > Base || Base - Desc.BaseAddress > Desc.Length ||
      Size > Desc.Length - (Base - Desc.BaseAddress)) return;
  if (EFI_ERROR (gDS->AllocateMemorySpace (EfiGcdAllocateAddress, EfiGcdMemoryTypeReserved,
                                           14, Size, &Base, mImageHandle, NULL))) return;
  if (EFI_ERROR (gDS->GetMemorySpaceDescriptor (Base, &Desc)) ||
      Desc.ImageHandle != mImageHandle || Desc.BaseAddress != Base || Desc.Length != Size ||
      EFI_ERROR (gBS->InstallConfigurationTable (Guid, Record))) {
    gDS->FreeMemorySpace (Base, Size);
  }
}

#if NT01_BDS_TIMER
static EFI_EVENT mDxeWatchdog;
static volatile UINTN mDxeWatchdogTicks;
#endif
#if NT01_BDS_WDT_PET
static EFI_EVENT mPetEvent;
static UINT32    mPetTicks;

STATIC
VOID
EFIAPI
Nt01BdsPetNotify (
  IN EFI_EVENT Event,
  IN VOID      *Context
  )
{
  (VOID)Event;
  (VOID)Context;
  ++mPetTicks;
  Nt01VirtWdtPet ();
  if ((mPetTicks % 10) == 0) {
    *(volatile UINT32 *)(UINTN)(NT01_CHECKPOINT_BASE + 0x110) = mPetTicks / 10;
    WriteBackDataCacheRange ((VOID *)(UINTN)(NT01_CHECKPOINT_BASE + 0x110), sizeof (UINT32));
  }
}
#endif
#if NT01_BDS_WDT_SEC
static EFI_EVENT mSecPetEvent;
static UINT32    mSecPetTicks;

STATIC
VOID
EFIAPI
Nt01BdsSecNotify (
  IN EFI_EVENT Event,
  IN VOID      *Context
  )
{
  (VOID)Event;
  (VOID)Context;
  ++mSecPetTicks;
  Nt01VirtWdtPet ();
  if ((mSecPetTicks % 10) == 0) {
    *(volatile UINT32 *)(UINTN)(NT01_CHECKPOINT_BASE + 0x110) = mSecPetTicks / 10;
    WriteBackDataCacheRange ((VOID *)(UINTN)(NT01_CHECKPOINT_BASE + 0x110), sizeof (UINT32));
  }
}
#endif

#if NT01_BDS_SPLASH
/*
 * Paint the ABL continuous-splash reservation directly.  This deliberately
 * does not use GOP, the display driver, or any UEFI console: the point is to
 * leave a mark even when every later stage hangs.  The buffer is mapped
 * identity, write-back, by qvanisePkg/MemoryMapLib.c; clean it so the display
 * engine sees the stores.
 */
STATIC
VOID
SplashFill (
  IN UINT32 Color
  )
{
  volatile UINT32 *pixels = (volatile UINT32 *)(UINTN)NT01_SPLASH_BASE;
  UINT32           count = (UINT32)(NT01_BDS_SPLASH_BYTES / 4);

  for (UINT32 index = 0; index < count; ++index) {
    pixels[index] = Color;
  }
}

#if NT01_BDS_SPLASH_BARS
STATIC
VOID
SplashBar (
  IN UINT32 Stride,
  IN UINT32 Color
  )
{
  volatile UINT32 *pixels = (volatile UINT32 *)(UINTN)NT01_SPLASH_BASE;
  UINT32           start = NT01_SPLASH_ROW * Stride;
  UINT32           end = start + NT01_SPLASH_BAR_ROWS * Stride;

  if ((Stride == 0) || ((Stride % 4) != 0) || (end > NT01_BDS_SPLASH_BYTES)) {
    return;
  }

  for (UINT32 row = start; row < end; row += Stride) {
    for (UINT32 column = 0; column < Stride; column += 4) {
      pixels[(row + column) / 4] = Color;
    }
  }
}
#endif

STATIC
VOID
SplashPaint (
  IN UINT32 Fill
  )
{
  SplashFill (Fill);
#if NT01_BDS_SPLASH_BARS
  /* Three candidate strides: 1800, 1856 and 1920 pixels at 32 bpp.  The band
   * whose colour reaches row 200 identifies the real stride in a photograph. */
  SplashBar (NT01_SPLASH_STRIDE0, NT01_SPLASH_RED);
  SplashBar (NT01_SPLASH_STRIDE1, NT01_SPLASH_WHITE);
  SplashBar (NT01_SPLASH_STRIDE2, NT01_SPLASH_BLUE);
#endif
  WriteBackDataCacheRange ((VOID *)(UINTN)NT01_SPLASH_BASE, (UINTN)NT01_BDS_SPLASH_BYTES);
}
#endif /* NT01_BDS_SPLASH */

#if NT01_BDS_TIMER
/*
 * 90-second DXE fallback.  The notification runs at TPL_NOTIFY from the timer
 * interrupt's TPL restoration, so it still runs while BDS is spinning in
 * CpuDeadLoop at TPL_APPLICATION (MdeModulePkg/Core/Dxe/Event/Tpl.c dispatches
 * pending notifications below the restored TPL).  The primary recovery is the
 * Gunyah virtual watchdog armed by the guard at 45 s; this one covers the case
 * where the SMCCC calls were refused.
 */
STATIC
VOID
EFIAPI
DxeWatchdogNotify (
  IN EFI_EVENT Event,
  IN VOID      *Context
  )
{
  (VOID)Event;
  (VOID)Context;

  if (++mDxeWatchdogTicks < NT01_DXE_RESET_SECONDS) {
    return;
  }

  DEBUG ((DEBUG_ERROR, "NT01: DXE watchdog expired after %u s\n", NT01_DXE_RESET_SECONDS));
  Nt01PlatformResetCold ();
}

STATIC
VOID
ArmDxeWatchdog (
  VOID
  )
{
  EFI_STATUS Status;

  if (mDxeWatchdog != NULL) {
    return;
  }

  Status = gBS->CreateEvent (
                  EVT_TIMER | EVT_NOTIFY_SIGNAL,
                  TPL_NOTIFY,
                  DxeWatchdogNotify,
                  NULL,
                  &mDxeWatchdog
                  );
  if (EFI_ERROR (Status)) {
    mDxeWatchdog = NULL;
    DEBUG ((DEBUG_ERROR, "NT01: cannot create DXE watchdog event: %r\n", Status));
    return;
  }

  Status = gBS->SetTimer (mDxeWatchdog, TimerPeriodic, NT01_TIMER_ONE_SECOND);
  if (EFI_ERROR (Status)) {
    gBS->CloseEvent (mDxeWatchdog);
    mDxeWatchdog = NULL;
    DEBUG ((DEBUG_WARN, "NT01: timer not available yet: %r\n", Status));
  }
}
#endif /* NT01_BDS_TIMER */


STATIC
VOID
EFIAPI
ProbeBdsEntry (IN EFI_BDS_ARCH_PROTOCOL *This)
{
  Nt01DxeCheckpoint (0x10c, 0x4e543044);
  Nt01GuardMark (8, 1, 0, 0, 0, 0, 0);
  Nt01FbStage ("BOOT MANAGER", "FINDING KERNEL");
#if NT01_FB_LOG
  Nt01FbLog ("BDS entry");
#endif
  EFI_HANDLE *handles = NULL;
  UINTN count = 0;

  (VOID)This;

#if NT01_BDS_WDT_SEC
  // NT01 v21: SEC already armed the watchdog. Write 43, install a 2 s periodic
  // DXE timer and stay in CpuDeadLoop; the timer interrupt keeps invoking the
  // pet callback. +0x110 counts every 10 pets (20 s).
  *(volatile UINT32 *)(UINTN)(NT01_CHECKPOINT_BASE + 0x108) = 0x4e543043;
  WriteBackDataCacheRange ((VOID *)(UINTN)(NT01_CHECKPOINT_BASE + 0x108), sizeof (UINT32));
  gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, Nt01BdsSecNotify, NULL, &mSecPetEvent);
  gBS->SetTimer (mSecPetEvent, TimerPeriodic, NT01_PET_PERIOD);
#if !NT01_BOOT_XNU
  CpuDeadLoop ();
#endif
#elif NT01_BDS_WDT_PET
  // NT01 v20b: BDS reached. Write 43, arm the Gunyah virtual watchdog, install
  // a 2 s periodic DXE timer, pet every tick and keep servicing events.
  // +0x110 counts every 10 pets (20 s).
  *(volatile UINT32 *)(UINTN)(NT01_CHECKPOINT_BASE + 0x108) = 0x4e543043;
  WriteBackDataCacheRange ((VOID *)(UINTN)(NT01_CHECKPOINT_BASE + 0x108), sizeof (UINT32));
  Nt01VirtWdtArm ();
  gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, Nt01BdsPetNotify, NULL, &mPetEvent);
  gBS->SetTimer (mPetEvent, TimerPeriodic, NT01_PET_PERIOD);
  for (;;) {
    UINTN index;
    gBS->WaitForEvent (1, &mPetEvent, &index);
  }
#elif NT01_BDS_EARLY_CHECKPOINT
  // NT01 v18: BDS reached. The RAMCON reservation is identity-mapped
  // WRITE_BACK, so store and clean the line; then stop (measurement only).
  // first-entry builds fall through to Nt01XnuBoot instead of stopping.
  *(volatile UINT32 *)(UINTN)(NT01_CHECKPOINT_BASE + 0x108) = 0x4e543043;
  WriteBackDataCacheRange ((VOID *)(UINTN)(NT01_CHECKPOINT_BASE + 0x108), sizeof (UINT32));
#if !NT01_BOOT_XNU
  CpuDeadLoop ();
#endif
#endif

  /*
   * Timing probe: reaching BDS cancels the guard's 45 s Gunyah watchdog, and
   * the 90 s DXE timer becomes the only reset source.  A 45 s reset therefore
   * means BDS was never reached; a 90 s reset means it was.  The no-SMC build
   * compiles this call out.
   */
#if NT01_BDS_WDT_SMC
  Nt01VirtWdtDisarm ();
#endif
#if NT01_BDS_TIMER
  ArmDxeWatchdog ();
#endif
#if NT01_BDS_SPLASH
  SplashPaint (NT01_SPLASH_MAGENTA);
#endif

  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiGraphicsOutputProtocolGuid,
                                           NULL, &count, &handles))) {
    for (UINTN index = 0; index < count; ++index) {
      gBS->ConnectController (handles[index], NULL, NULL, TRUE);
    }
    gBS->FreePool (handles);
  }
#if NT01_FB_LOGO
  Nt01GuardMark (9, mFbFilled, 0, 0, 0, 0, 0);
#endif
  Nt01QulFwInitOnce ();
#if NT01_FB_LOG
  Nt01FbLog ("Entering Nt01XnuBoot");
#endif
  /*
   * Do not start the read-only Nt01FirmwareProbe here.  It prints its memory
   * map through ConOut; on the graphics console that scrolls the framebuffer
   * and would paint black over the magenta evidence mark before it can be
   * photographed.  The probe remains in the FV for a separate diagnostic run.
   */
#if NT01_BOOT_XNU
  Nt01PublishReservedRange ("Display Reserved", 0xe3940000, 0x2b00000, mNt01BackBuffer[3],
                            mNt01BackBuffer[4], &mNt01BackBufferGuid, mNt01BackBuffer);
  Nt01PublishReservedRange ("RAMCON reservation", 0xd7e00000, 0x200000, mTraceRecord[2],
                            mTraceRecord[3], &mTraceGuid, mTraceRecord);
  EFI_STATUS Status = Nt01XnuBoot (mImageHandle);
  Nt01FbLog ("Kernel loader returned %r", Status);
  Nt01FbStage ("BOOT STOPPED", "LOADER RETURNED");
  /* NT01 diagnostic: do not reset; keep firmware alive for watchdog EDL. */
#endif
  CpuDeadLoop ();
}

static EFI_BDS_ARCH_PROTOCOL mProbeBds = { ProbeBdsEntry };

EFI_STATUS
EFIAPI
Nt01ProbeBdsInitialize (IN EFI_HANDLE ImageHandle, IN EFI_SYSTEM_TABLE *SystemTable)
{
  (VOID)SystemTable;
  mImageHandle = ImageHandle;
  Nt01GuardMark (0, 0x4e54311c, *(volatile UINT32 *)(UINTN)(NT01_CHECKPOINT_BASE + 0x1f0), 0, 0, 0, 0);
#if NT01_FB_LOG
  Nt01FbInit ();
#if defined(NT01_VELOBOOT) && NT01_VELOBOOT
  Nt01FbLog ("VeloBoot Mini-UEFI started");
#else
  Nt01FbLog ("fastboot boot received");
  Nt01FbLog ("A5 firmware FB_LOG=%u FB_LOGO=%u", NT01_FB_LOG, NT01_FB_LOGO);
  Nt01FbLog ("run-tag=0x%08x", *(volatile UINT32 *)(UINTN)(NT01_CHECKPOINT_BASE + 0x1f0));
#endif
  Nt01FbLog ("WDT BARK=30s BITE=45s");
  Nt01FbLog ("display reserved %ux%u pitch=%u", mFbWidth, mFbHeight, mFbPitch);
#elif NT01_FB_LOGO
  Nt01FbDisplay ();
#endif
  /*
   * Start the fallback clock during dispatch, so a hang in a later driver is
   * also covered.  SetTimer may not be available yet; BDS entry retries.
   * NT01_BDS_TIMER=0 removes the timer entirely; NT01_BDS_TIMER_INIT=0 moves
   * the arm to BDS entry only (dispatch-time vs timer probe).
   */
#if NT01_BDS_TIMER && NT01_BDS_TIMER_INIT
  ArmDxeWatchdog ();
#endif
  return gBS->InstallProtocolInterface (&ImageHandle, &gEfiBdsArchProtocolGuid,
                                        EFI_NATIVE_INTERFACE, &mProbeBds);
}
