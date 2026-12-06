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
  { "XNU", "Starting XNU", "Firmware handoff complete", NULL }
};
STATIC boot_ui_plan mBootUiPlan = {
  mBootUiStages,
  4,
  "NT01 / UniXNU",
  "UEFI / Project Mu",
  "QVANISE"
};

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

STATIC VOID
Nt01UiRender (VOID)
{
  boot_ui_framebuffer Framebuffer;
  UINT32 Height;
  UINT8 *BackBuf;

  if (!mUiReady || !Nt01ScreenValid ()) return;
  Height = mFbHeight - Nt01SerialLineHeight ();
  Framebuffer.size = (UINTN)Height * mFbPitch;
  Framebuffer.width = mFbWidth;
  Framebuffer.height = Height;
  Framebuffer.stride = mFbPitch;
  Framebuffer.format = BOOT_UI_PIXEL_BGRX8888;
  /* Render off-screen in the reserved display backbuffer so the live DPU scanout never tears or flashes black. */
  BackBuf = Framebuffer.size <= NT01_UI_BACKBUF_BYTES ? (UINT8 *)(UINTN)NT01_UI_BACKBUF_BASE : mFbBase;
  Framebuffer.pixels = BackBuf;
  if (boot_ui_context_render (&mBootUi, &Framebuffer, &mBootUiPlan, &mBootUiState) == BOOT_UI_OK) {
    if (BackBuf != mFbBase) {
      CopyMem (mFbBase, BackBuf, Framebuffer.size);
    }
    WriteBackDataCacheRange (mFbBase, Framebuffer.size);
  }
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
  mBootUiState.status = Error ? BOOT_UI_STATUS_ERROR :
                        Index == 3 ? BOOT_UI_STATUS_COMPLETE : BOOT_UI_STATUS_ACTIVE;
  mBootUiState.progress_permille = BOOT_UI_PROGRESS_FROM_STAGE;
  if (Error) {
    mBootUiState.error_title = "Boot stopped";
    mBootUiState.error_detail = Detail;
    mBootUiState.error_code = "Kernel loader returned";
  }
  Nt01UiRender ();
}

VOID
Nt01StagePush (
  IN CONST CHAR8 *Line
  )
{
  if (!mUiReady || Line == NULL || !Nt01ScreenValid ()) return;
  (VOID)boot_ui_log (&mBootUi, Line);
}
