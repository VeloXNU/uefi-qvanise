#ifndef NT01_USB_FN_LOG_TX_H
#define NT01_USB_FN_LOG_TX_H

#include <Uefi.h>
#include "Nt01UsbFnAbi.h"
#include "Nt01LogRing.h"

/* Operates on a sealed log snapshot and one already configured CDC bulk-IN
 * endpoint. The class driver owns EP0, DTR, EventHandler and controller reset. */
typedef struct {
    EFI_USBFN_IO_PROTOCOL *Io;
    const Nt01LogRing *Log;
    UINT8 *Buffer;
    UINTN BufferBytes;
    UINTN Offset;
    UINTN Pending;
    UINT8 Endpoint;
    BOOLEAN Uncertain;
} Nt01UsbFnLogTx;

EFI_STATUS Nt01UsbFnOpen(Nt01UsbFnLogTx *Tx, EFI_USBFN_IO_PROTOCOL *Io,
                         const Nt01LogRing *Log, UINT8 Endpoint, UINTN BufferBytes);
EFI_STATUS Nt01UsbFnPump(Nt01UsbFnLogTx *Tx, BOOLEAN HostReady);
EFI_STATUS Nt01UsbFnComplete(Nt01UsbFnLogTx *Tx, const EFI_USBFN_TRANSFER_RESULT *Result);
EFI_STATUS Nt01UsbFnClose(Nt01UsbFnLogTx *Tx);

#endif
