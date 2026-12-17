#include "Library/Nt01BootUiLib/boot_ui.h"

#ifndef NT01_FIRMWARE_VERSION
#define NT01_FIRMWARE_VERSION "local"
#endif
#ifndef NT01_DARWINBOOT_VERSION
#define NT01_DARWINBOOT_VERSION "2"
#endif
#ifndef NT01_XNU_VERSION
#define NT01_XNU_VERSION "12377.121.6"
#endif
#ifndef NT01_PAYLOAD_VERSION
#define NT01_PAYLOAD_VERSION "24A446"
#endif

STATIC BOOLEAN mFbFilled;
STATIC BOOLEAN mUiReady;
STATIC boot_ui_context mBootUi;
STATIC boot_ui_state mBootUiState;
STATIC boot_ui_stage mBootUiStages[] = {
  { "Firmware", "Firmware initialization", "Device initialization", NULL },
  { "Payload", "Payload ready", "Kernel inputs ready", NULL },
  { "Loader", "Loading kernel", "DarwinBoot is preparing XNU", NULL },
#if defined(NT01_VELOBOOT) && NT01_VELOBOOT
  { "XNU", "Booting XNU", "Kernel initializing...", NULL }
#else
  { "XNU", "Starting XNU", "Firmware handoff complete", NULL }
#endif
};
#if defined(NT01_VELOBOOT) && NT01_VELOBOOT
STATIC boot_ui_plan mBootUiPlan = {
  mBootUiStages,
  4,
  "VeloBoot",
  "VeloBoot Mini-UEFI",
  "DSU Dual-Boot"
};
#else
STATIC boot_ui_plan mBootUiPlan = {
  mBootUiStages,
  4,
  "NT01 / UniXNU",
  "UEFI / Project Mu",
  "QVANISE"
};
#endif

UINT8 GetFontScale (VOID);

STATIC BOOLEAN
Nt01ScreenValid (VOID)
{
  return mFbBase == (UINT8 *)(UINTN)NT01_SPLASH_BASE && mFbWidth == 1800 &&
         mFbHeight == 2880 && mFbPitch == 7200 &&
         (UINT64)mFbHeight * mFbPitch <= NT01_SPLASH_BYTES;
}

STATIC UINT32
Nt01SerialLineHeight (VOID)
{
  return 12U * GetFontScale ();
}

STATIC UINT32
Nt01StageIndex (
  IN CONST CHAR8 *Title
  )
{
  if (Title == NULL) return 0;
  if (AsciiStrCmp (Title, "PAYLOAD") == 0) return 1;
  if (AsciiStrCmp (Title, "KERNEL LOADER") == 0) return 2;
  if (AsciiStrCmp (Title, "XNU") == 0) return 3;
  if (AsciiStrCmp (Title, "BOOT STOPPED") == 0) return 2;
  return 0;
}

#define NT01_UI_BACKBUF_BASE  0xe4d08000ULL
#define NT01_UI_BACKBUF_BYTES 0x13c6800ULL
#define VELO_UI_PROG_META_BASE 0xe60d0000ULL

typedef struct __attribute__((packed)) {
  UINT32  Magic;    /* 'VPRG' = 0x56505247 */
  UINT32  Version;  /* 1 */
  UINT32  Width;
  UINT32  Height;
  UINT32  Stride;
  UINT32  X;
  UINT32  Y;
  UINT32  W;
  UINT32  H;
  UINT32  TrackPx;
  UINT32  AccentPx;
} VELO_UI_PROGRESS_META;

STATIC VOID
Nt01UiRenderContext (
  IN boot_ui_context        *Ctx,
  IN CONST boot_ui_plan     *Plan,
  IN CONST boot_ui_state    *State
  )
{
  boot_ui_framebuffer Framebuffer;
  UINT32 Height;
  UINT8 *BackBuf;

  if (!Nt01ScreenValid ()) return;
  Height = mFbHeight - Nt01SerialLineHeight ();
  Framebuffer.size = (UINTN)Height * mFbPitch;
  Framebuffer.width = mFbWidth;
  Framebuffer.height = Height;
  Framebuffer.stride = mFbPitch;
  Framebuffer.format = BOOT_UI_PIXEL_BGRX8888;
  /* Render off-screen in the reserved display backbuffer so the live DPU scanout never tears or flashes black. */
  BackBuf = Framebuffer.size <= NT01_UI_BACKBUF_BYTES ? (UINT8 *)(UINTN)NT01_UI_BACKBUF_BASE : mFbBase;
  Framebuffer.pixels = BackBuf;
  if (boot_ui_context_render (Ctx, &Framebuffer, Plan, State) == BOOT_UI_OK) {
    if (BackBuf != mFbBase) {
      CopyMem (mFbBase, BackBuf, Framebuffer.size);
    }
    WriteBackDataCacheRange (mFbBase, Framebuffer.size);
  }
}

STATIC VOID
Nt01UiRender (VOID)
{
  if (!mUiReady) return;
  Nt01UiRenderContext (&mBootUi, &mBootUiPlan, &mBootUiState);
}

STATIC VOID
Nt01UiInitialize (VOID)
{
  if (mUiReady) return;
  if (boot_ui_init (&mBootUi) != BOOT_UI_OK) return;
  mBootUiState.current_stage = 0;
  mBootUiState.status = BOOT_UI_STATUS_ACTIVE;
  mBootUiState.progress_permille = BOOT_UI_PROGRESS_FROM_STAGE;
  mBootUiState.firmware_version = NT01_FIRMWARE_VERSION;
  mBootUiState.darwinboot_version = NT01_DARWINBOOT_VERSION;
  mBootUiState.xnu_version = NT01_XNU_VERSION;
  mBootUiState.payload_version = NT01_PAYLOAD_VERSION;
  mUiReady = TRUE;
}

VOID
Nt01FbStage (
  IN CONST CHAR8 *Title,
  IN CONST CHAR8 *Detail
  )
{
  UINT32 Index;
  BOOLEAN Error;

  if (!Nt01ScreenValid ()) return;
  Nt01UiInitialize ();
  if (!mUiReady) return;
  Index = Nt01StageIndex (Title);
  Error = Title != NULL && AsciiStrCmp (Title, "BOOT STOPPED") == 0;
  if (Detail != NULL && Detail[0] != '\0') mBootUiStages[Index].detail = Detail;
  mBootUiState.current_stage = Index;
#if defined(NT01_VELOBOOT) && NT01_VELOBOOT
  {
    STATIC CONST UINT32  mVeloStagePermille[4] = { 100U, 200U, 280U, 350U };
    mBootUiState.status = Error ? BOOT_UI_STATUS_ERROR : BOOT_UI_STATUS_ACTIVE;
    mBootUiState.progress_permille = (Index < 4U) ? mVeloStagePermille[Index] : 350U;
  }
#else
  mBootUiState.status = Error ? BOOT_UI_STATUS_ERROR :
                        Index == 3 ? BOOT_UI_STATUS_COMPLETE : BOOT_UI_STATUS_ACTIVE;
  mBootUiState.progress_permille = BOOT_UI_PROGRESS_FROM_STAGE;
#endif
  if (Error) {
    mBootUiState.error_title = "Boot stopped";
    mBootUiState.error_detail = Detail;
    mBootUiState.error_code = "Kernel loader returned";
  }
  Nt01UiRender ();
#if defined(NT01_VELOBOOT) && NT01_VELOBOOT
  if (!Error) {
    volatile VELO_UI_PROGRESS_META *Meta = (volatile VELO_UI_PROGRESS_META *)(UINTN)VELO_UI_PROG_META_BASE;
    UINT32 TrackX = 0, TrackY = 0, TrackW = 0, TrackH = 0;
    boot_ui_get_last_track_rect (&TrackX, &TrackY, &TrackW, &TrackH);
    if (TrackW > 0U && TrackH > 0U) {
      Meta->Magic    = 0x56505247U;
      Meta->Version  = 1U;
      Meta->Width    = mFbWidth;
      Meta->Height   = mFbHeight;
      Meta->Stride   = mFbPitch;
      Meta->X        = TrackX;
      Meta->Y        = TrackY;
      Meta->W        = TrackW;
      Meta->H        = TrackH;
      Meta->TrackPx  = 0x0025302fU;
      Meta->AccentPx = 0x009be7c4U;
      WriteBackDataCacheRange ((VOID *)(UINTN)VELO_UI_PROG_META_BASE, sizeof (*Meta));
    }
  }
#endif
}

VOID
Nt01StagePush (
  IN CONST CHAR8 *Line
  )
{
  if (!mUiReady || Line == NULL || !Nt01ScreenValid ()) return;
  (VOID)boot_ui_log (&mBootUi, Line);
}

#if defined(NT01_VELOBOOT) && NT01_VELOBOOT
#define VELO_UI_MAX_MENU_OS  4U

VOID
VeloBootUiShowPicker (
  IN CONST CHAR8   *ActiveSlotStr,
  IN UINT32        OsCount,
  IN CONST CHAR8   *OsLabels[VELO_UI_MAX_MENU_OS],
  IN CONST CHAR8   *OsSlots[VELO_UI_MAX_MENU_OS],
  IN UINT32        ChoiceIdx,
  IN UINT32        TotalMs,
  IN UINT32        RemainMs
  )
{
  boot_ui_context  MenuCtx;
  CONST UINT32     EffectiveOs = (OsCount > VELO_UI_MAX_MENU_OS) ? VELO_UI_MAX_MENU_OS : OsCount;
  CONST UINT32     ChoiceCount = EffectiveOs + 1U;
  CONST BOOLEAN    SelAndroid = (ChoiceIdx + 1U >= ChoiceCount);
  boot_ui_stage    MenuStages[VELO_UI_MAX_MENU_OS + 1U];
  boot_ui_plan     MenuPlan;
  boot_ui_state    MenuState;
  CHAR8            Lines[VELO_UI_MAX_MENU_OS + 2U][BOOT_UI_LOG_MESSAGE_BYTES];
  CHAR8            Titles[VELO_UI_MAX_MENU_OS][64];
  UINT32           FracSec = (RemainMs + 99U) / 100U;
  UINT32           Idx = 0U;

  if (!Nt01ScreenValid ()) return;
  Nt01UiInitialize ();
  if (boot_ui_init (&MenuCtx) != BOOT_UI_OK) return;

  for (Idx = 0U; Idx < EffectiveOs; ++Idx) {
    CONST CHAR8  *Lbl  = (OsLabels[Idx] != NULL && OsLabels[Idx][0] != '\0') ? OsLabels[Idx] : "DSU OS";
    CONST CHAR8  *Slt  = (OsSlots[Idx] != NULL && OsSlots[Idx][0] != '\0') ? OsSlots[Idx] : "dsu";
    AsciiSPrint (Titles[Idx], sizeof (Titles[Idx]), "VeloBoot DSU (%a)", Lbl);
    MenuStages[Idx].name   = Lbl;
    MenuStages[Idx].title  = Titles[Idx];
    MenuStages[Idx].detail = "Vol+/Vol-: Switch OS   |   Power: Boot Now";
    MenuStages[Idx].status = NULL;
    AsciiSPrint (
      Lines[Idx],
      sizeof (Lines[Idx]),
      "%a [%u] VeloBoot DSU   - %a (%a / %a)",
      (ChoiceIdx == Idx) ? ">>" : "  ",
      Idx + 1U,
      Lbl,
      Slt,
      (ActiveSlotStr != NULL) ? ActiveSlotStr : "slot_a"
      );
    (VOID)boot_ui_log (&MenuCtx, Lines[Idx]);
  }
  MenuStages[Idx].name   = "Android";
  MenuStages[Idx].title  = "Stock Android (Reboot)";
  MenuStages[Idx].detail = "Vol+/Vol-: Switch OS   |   Power: Reboot Now";
  MenuStages[Idx].status = NULL;
  AsciiSPrint (
    Lines[Idx],
    sizeof (Lines[Idx]),
    "%a [%u] Stock Android  - Reboot to default Android",
    (ChoiceIdx == Idx) ? ">>" : "  ",
    Idx + 1U
    );
  (VOID)boot_ui_log (&MenuCtx, Lines[Idx]);

  AsciiSPrint (
    Lines[Idx + 1U],
    sizeof (Lines[Idx + 1U]),
    "Target: %a   |   Auto-boot in %u.%us",
    SelAndroid ? "Stock Android" : ((ChoiceIdx < EffectiveOs && OsLabels[ChoiceIdx] != NULL) ? OsLabels[ChoiceIdx] : "DSU OS"),
    FracSec / 10U,
    FracSec % 10U
    );
  (VOID)boot_ui_log (&MenuCtx, Lines[Idx + 1U]);

  MenuPlan.stages       = MenuStages;
  MenuPlan.stage_count  = ChoiceCount;
  MenuPlan.product_name = "VeloBoot";
  MenuPlan.environment  = (EffectiveOs > 1U) ? "Multi-OS Bootloader" : "Dual-OS Bootloader";
  MenuPlan.device_name  = (EffectiveOs > 1U) ? "Multi-DSU + Android" : "DSU + Android";

  ZeroMem (&MenuState, sizeof (MenuState));
  MenuState.current_stage      = (ChoiceIdx < ChoiceCount) ? ChoiceIdx : 0U;
  MenuState.status             = BOOT_UI_STATUS_ACTIVE;
  MenuState.progress_permille  = (TotalMs > 0U) ? (UINT32)(((UINT64)RemainMs * 1000ULL) / TotalMs) : 0U;
  if (MenuState.progress_permille > 1000U) MenuState.progress_permille = 1000U;
  MenuState.firmware_version   = "VeloBoot";
  MenuState.darwinboot_version = (ActiveSlotStr != NULL) ? ActiveSlotStr : "slot_a";
  MenuState.xnu_version        = NT01_XNU_VERSION;
  MenuState.payload_version    = NT01_PAYLOAD_VERSION;

  Nt01UiRenderContext (&MenuCtx, &MenuPlan, &MenuState);
}

VOID
VeloBootUiShowFallbackError (
  IN CONST CHAR8  *Reason
  )
{
  boot_ui_context  ErrCtx;
  boot_ui_stage    ErrStages[2] = {
    { "DSU Scan", "No VeloBoot DSU Found", "Rebooting to Stock Android...", NULL },
    { "Stock Android", "Stock Android Fallback", "Cold resetting device", NULL }
  };
  boot_ui_plan     ErrPlan = {
    ErrStages,
    2,
    "VeloBoot",
    "Dual-OS Bootloader",
    "DSU + Android"
  };
  boot_ui_state    ErrState;

  if (!Nt01ScreenValid ()) return;
  Nt01UiInitialize ();
  if (boot_ui_init (&ErrCtx) != BOOT_UI_OK) return;
  if (Reason != NULL && Reason[0] != '\0') {
    (VOID)boot_ui_log (&ErrCtx, Reason);
  }
  (VOID)boot_ui_log (&ErrCtx, "Defaulting to Stock Android (cold reset in 1.5s)...");

  ZeroMem (&ErrState, sizeof (ErrState));
  ErrState.current_stage      = 0U;
  ErrState.status             = BOOT_UI_STATUS_ERROR;
  ErrState.progress_permille  = 1000U;
  ErrState.firmware_version   = "VeloBoot";
  ErrState.darwinboot_version = "none";
  ErrState.xnu_version        = NT01_XNU_VERSION;
  ErrState.payload_version    = NT01_PAYLOAD_VERSION;
  ErrState.error_title        = "No Bootable DSU Partition Found";
  ErrState.error_detail       = (Reason != NULL) ? Reason : "Falling back to Stock Android";
  ErrState.error_code         = "VELOBOOT_NO_DSU";

  Nt01UiRenderContext (&ErrCtx, &ErrPlan, &ErrState);
}
#endif
