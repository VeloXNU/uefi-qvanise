#ifndef NT01_USB_FN_ABI_H
#define NT01_USB_FN_ABI_H

#include <Uefi.h>
#include <Protocol/UsbIo.h>

/* The Qualcomm extension publishes older descriptor aliases with the same
 * names as Mu_Basecore. Isolate those source identifiers while preserving
 * the Qualcomm USBFN declarations and binary function signatures. */
#define USB_BOS_DESCRIPTOR NT01_QCOM_USB_BOS_DESCRIPTOR
#define EFI_USB_BOS_DESCRIPTOR NT01_QCOM_EFI_USB_BOS_DESCRIPTOR
#define USB_INTERFACE_ASSOCIATION_DESCRIPTOR NT01_QCOM_USB_INTERFACE_ASSOCIATION_DESCRIPTOR
#define USB_DESC_TYPE_INTERFACE_ASSOCIATION NT01_QCOM_USB_DESC_TYPE_INTERFACE_ASSOCIATION
#define USB_DESC_TYPE_BOS NT01_QCOM_USB_DESC_TYPE_BOS
#include <Protocol/EFIUsbfnIo.h>
#undef USB_BOS_DESCRIPTOR
#undef EFI_USB_BOS_DESCRIPTOR
#undef USB_INTERFACE_ASSOCIATION_DESCRIPTOR
#undef USB_DESC_TYPE_INTERFACE_ASSOCIATION
#undef USB_DESC_TYPE_BOS

#endif
