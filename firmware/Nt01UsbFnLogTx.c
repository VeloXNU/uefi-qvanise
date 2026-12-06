#include "Nt01UsbFnLogTx.h"

_Static_assert(offsetof(EFI_USBFN_IO_PROTOCOL, EventHandler) == 0x48, "AArch64 USBFN event ABI");
_Static_assert(offsetof(EFI_USBFN_IO_PROTOCOL, Transfer) == 0x50, "AArch64 USBFN transfer ABI");
_Static_assert(offsetof(EFI_USBFN_IO_PROTOCOL, AllocateTransferBuffer) == 0x60, "AArch64 USBFN alloc ABI");
_Static_assert(offsetof(EFI_USBFN_IO_PROTOCOL, FreeTransferBuffer) == 0x68, "AArch64 USBFN free ABI");

EFI_STATUS Nt01UsbFnOpen(Nt01UsbFnLogTx *Tx, EFI_USBFN_IO_PROTOCOL *Io,
                         const Nt01LogRing *Log, UINT8 Endpoint, UINTN BufferBytes)
{
    if (!Tx || Tx->Buffer || !Io || !Log || !Endpoint || Endpoint > 15 ||
        !BufferBytes || BufferBytes > NT01_LOG_BYTES ||
        Io->Revision < EFI_USBFN_IO_PROTOCOL_REVISION || !Io->Transfer ||
        !Io->AllocateTransferBuffer || !Io->FreeTransferBuffer)
        return EFI_INVALID_PARAMETER;

    VOID *buffer = NULL;
    EFI_STATUS status = Io->AllocateTransferBuffer(Io, BufferBytes, &buffer);
    if (EFI_ERROR(status))
        return status;
    if (!buffer)
        return EFI_DEVICE_ERROR;

    Tx->Io = Io;
    Tx->Log = Log;
    Tx->Buffer = buffer;
    Tx->BufferBytes = BufferBytes;
    Tx->Offset = 0;
    Tx->Pending = 0;
    Tx->Endpoint = Endpoint;
    Tx->Uncertain = FALSE;
    return EFI_SUCCESS;
}

EFI_STATUS Nt01UsbFnPump(Nt01UsbFnLogTx *Tx, BOOLEAN HostReady)
{
    if (!Tx || !Tx->Buffer)
        return EFI_INVALID_PARAMETER;
    if (!HostReady || Tx->Pending || Tx->Uncertain)
        return EFI_NOT_READY;
    UINTN length = Nt01LogRead(Tx->Log, Tx->Offset, Tx->Buffer, Tx->BufferBytes);
    if (!length)
        return EFI_SUCCESS;

    UINTN queued = length;
    EFI_STATUS status = Tx->Io->Transfer(Tx->Io, Tx->Endpoint, EfiUsbEndpointDirectionDeviceTx,
                                          &queued, Tx->Buffer);
    if (EFI_ERROR(status))
        return status;
    if (!queued || queued > length) {
        Tx->Uncertain = TRUE;
        return EFI_COMPROMISED_DATA;
    }
    Tx->Pending = queued;
    return EFI_SUCCESS;
}

EFI_STATUS Nt01UsbFnComplete(Nt01UsbFnLogTx *Tx, const EFI_USBFN_TRANSFER_RESULT *Result)
{
    if (!Tx || !Tx->Buffer || !Result)
        return EFI_INVALID_PARAMETER;
    if (!Tx->Pending && !Tx->Uncertain)
        return EFI_NOT_READY;
    if (Result->Buffer != Tx->Buffer || Result->EndpointIndex != Tx->Endpoint ||
        Result->EndpointDirection != EfiUsbEndpointDirectionDeviceTx)
        return EFI_NOT_FOUND;
    if (Result->TransferStatus != UsbTransferStatusComplete &&
        Result->TransferStatus != UsbTransferStatusAborted)
        return EFI_NOT_READY;

    UINTN queued = Tx->Pending;
    Tx->Pending = 0;
    if (Tx->Uncertain || Result->BytesTransferred > queued) {
        Tx->Uncertain = FALSE;
        return EFI_COMPROMISED_DATA;
    }
    if (Result->TransferStatus == UsbTransferStatusAborted)
        return EFI_ABORTED;
    Tx->Offset += Result->BytesTransferred;
    return Result->BytesTransferred ? EFI_SUCCESS : EFI_DEVICE_ERROR;
}

EFI_STATUS Nt01UsbFnClose(Nt01UsbFnLogTx *Tx)
{
    if (!Tx || !Tx->Buffer)
        return EFI_INVALID_PARAMETER;
    if (Tx->Pending || Tx->Uncertain)
        return EFI_NOT_READY;
    EFI_STATUS status = Tx->Io->FreeTransferBuffer(Tx->Io, Tx->Buffer);
    if (!EFI_ERROR(status))
        Tx->Buffer = NULL;
    return status;
}
