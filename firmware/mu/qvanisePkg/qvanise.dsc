[Defines]
  PLATFORM_NAME             = qvanise
  PLATFORM_GUID             = E21C7308-B352-442F-B010-BA1A59BBDBB6
  PLATFORM_VERSION          = 0.1
  DSC_SPECIFICATION         = 0x00010005
!if $(NT01_XNU_FIRSTENTRY) == 1
  OUTPUT_DIRECTORY          = Build/qvaniseXnuFirstEntry
!elseif $(NT01_USB_CDC) == 1
  OUTPUT_DIRECTORY          = Build/qvaniseUsbDiagnostics
!else
  OUTPUT_DIRECTORY          = Build/qvaniseDiagnostics
!endif
  SUPPORTED_ARCHITECTURES   = AARCH64
  BUILD_TARGETS             = RELEASE
  SKUID_IDENTIFIER          = DEFAULT
  FLASH_DEFINITION          = qvanisePkg/qvanise.fdf
!if $(NT01_FB_LOGO) == 1
  USE_CUSTOM_DISPLAY_DRIVER = 0
!else
  USE_CUSTOM_DISPLAY_DRIVER = 1
!endif
  SOC_TYPE                  = 2

!include LanaiPkg/LanaiPkg.dsc.inc

[PcdsFixedAtBuild]
  gArmTokenSpaceGuid.PcdSystemMemoryBase|0x80000000
  gArmTokenSpaceGuid.PcdSystemMemorySize|$(DXE_HEAP_SIZE)
  gArmPlatformTokenSpaceGuid.PcdCPUCoresStackBase|$(SEC_STACK_BASE)
  gArmPlatformTokenSpaceGuid.PcdCPUCorePrimaryStackSize|$(SEC_STACK_SIZE)
  gQcomPkgTokenSpaceGuid.PcdBuildXblHobs|FALSE
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemManufacturer|"ZTE"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemModel|"nubia Pad Pro NT01"
  #
  # NT01 panel bf068_hx8394d 10p99 DSC 144Hz: 1800x2880 active (dual-DSI 900 x2),
  # 32 bpp.  The early DEBUG frame-buffer log draws with this geometry into the
  # ABL Display Reserved region; scale 2 fits ~112 columns, delay 0 keeps it live.
  #
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferWidth|1800
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferHeight|2880
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferColorDepth|32
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferFontScale|2
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferDelay|0

[LibraryClasses]
  PlatformSecLib|SiliciumNullPkg/Library/PlatformSecLibNull/PlatformSecLibNull.inf
  MemoryMapLib|qvanisePkg/MemoryMapLib.inf
  ConfigurationMapLib|qvanisePkg/ConfigurationMapLib.inf
  DeviceBootManagerLib|SiliciumNullPkg/Library/PlatformBootManagerLibNull/PlatformBootManagerLibNull.inf
  FdtLib|MdePkg/Library/BaseFdtLib/BaseFdtLib.inf
  TimerLib|ArmPkg/Library/ArmArchTimerLib/ArmArchTimerLib.inf

[LibraryClasses.common.DXE_DRIVER]
  HobLib|MdePkg/Library/DxeHobLib/DxeHobLib.inf

[LibraryClasses.common.SEC]
  DebugLib|MdePkg/Library/BaseDebugLibSerialPort/BaseDebugLibSerialPort.inf

[Components]
  qvanisePkg/Nt01FdtDxe.inf
  qvanisePkg/Nt01ProbeBds.inf {
    <LibraryClasses>
      Nt01BootUiLib|qvanisePkg/Library/Nt01BootUiLib/Nt01BootUiLib.inf
!if $(NT01_FB_LOG) == 1
      SerialPortLib|SiliciumPkg/Library/FrameBufferSerialPortLib/FrameBufferSerialPortLib.inf
!endif
  }
  qvanisePkg/QcomMemorySetupDxe.inf
  EmbeddedPkg/MetronomeDxe/MetronomeDxe.inf
  MdeModulePkg/Universal/CapsuleRuntimeDxe/CapsuleRuntimeDxe.inf
!if $(NT01_XNU_FIRSTENTRY) == 1
!if $(NT01_VELOBOOT) == 1
  MdeModulePkg/Universal/Disk/PartitionDxe/PartitionDxe.inf
!endif
  MdeModulePkg/Universal/Disk/DiskIoDxe/DiskIoDxe.inf
  FatPkg/EnhancedFatDxe/Fat.inf
  MdeModulePkg/Universal/Disk/UnicodeCollation/EnglishDxe/EnglishDxe.inf
  EmbeddedPkg/EmbeddedMonotonicCounter/EmbeddedMonotonicCounter.inf
  EmbeddedPkg/RealTimeClockRuntimeDxe/RealTimeClockRuntimeDxe.inf
!endif





# C-line variant C2b
