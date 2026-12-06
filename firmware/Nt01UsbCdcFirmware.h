#ifndef NT01_USB_CDC_FIRMWARE_H
#define NT01_USB_CDC_FIRMWARE_H

#include <Uefi.h>
#include "Nt01LogRing.h"

EFI_STATUS Nt01UsbCdcReplay(EFI_BOOT_SERVICES *boot, const Nt01LogRing *log);

#endif
