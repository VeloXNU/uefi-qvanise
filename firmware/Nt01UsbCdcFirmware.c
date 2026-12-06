#include "Nt01UsbCdcFirmware.h"
#include "Nt01CdcControl.h"
#include "Nt01UsbFnLogTx.h"

static EFI_GUID UsbFnGuid = EFI_USBFN_IO_PROTOCOL_GUID;
/* USB controller start event from public Qualcomm FastbootMain.c and
 * verified in the NT01 stock UsbConfigDxe initialization callback. */
static EFI_GUID InitUsbGuid = { 0x1c0cffce, 0xfc8d, 0x4e44,
                              { 0x8c,0x78,0x9c,0x9e,0x5b,0x53,0x0d,0x36 } };
static EFI_GUID UsbConfigGuid = { 0xe722b03f, 0xb250, 0x42ce,
                                { 0x8e,0xbd,0x5b,0xd5,0x18,0x12,0xd0,0x37 } };
/* These stock providers are used after DEPEX dispatch during USB start. */
static EFI_GUID UsbStartupProviders[] = {
    { 0x54b6d3b4, 0x5d33, 0x4f91, { 0x86,0x00,0x6c,0x41,0xd5,0xde,0xb1,0x9a } },
    { 0x241afae6, 0x885f, 0x4f6c, { 0xa7,0xea,0xc2,0x8e,0xab,0x79,0xc3,0xe5 } },
};


typedef enum { Idle, DataIn, LineOut, StatusIn, StatusOut } Ep0Stage;

typedef struct {
    EFI_USBFN_IO_PROTOCOL *io;
    Nt01UsbFnLogTx tx;
    Nt01CdcControl cdc;
    UINT8 *ep0;
    Ep0Stage stage;
    BOOLEAN high_speed;
} UsbSession;

static VOID EFIAPI DummyNotify(EFI_EVENT event, VOID *context)
{
    (VOID)event;
    (VOID)context;
}

static EFI_STATUS OpenController(EFI_BOOT_SERVICES *boot, EFI_USBFN_IO_PROTOCOL **io)
{
    for (UINTN index = 0; index < sizeof(UsbStartupProviders) / sizeof(UsbStartupProviders[0]); ++index) {
        VOID *provider = NULL;
        EFI_STATUS status = boot->LocateProtocol(&UsbStartupProviders[index], NULL, &provider);
        if (EFI_ERROR(status))
            return status;
        if (!provider)
            return EFI_DEVICE_ERROR;
    }

    EFI_EVENT event;
    EFI_STATUS status = boot->CreateEventEx(EVT_NOTIFY_SIGNAL, TPL_CALLBACK, DummyNotify,
                                            NULL, &InitUsbGuid, &event);
    if (EFI_ERROR(status))
        return status;
    status = boot->SignalEvent(event);
    boot->CloseEvent(event);
    if (EFI_ERROR(status))
        return status;

    EFI_HANDLE *handles = NULL;
    UINTN count = 0;
    status = boot->LocateHandleBuffer(ByProtocol, &UsbConfigGuid, NULL, &count, &handles);
    if (EFI_ERROR(status))
        return status;
    if (count == 1)
        boot->ConnectController(handles[0], NULL, NULL, FALSE);
    boot->FreePool(handles);
    if (count != 1)
        return EFI_NOT_FOUND;

    status = boot->LocateProtocol(&UsbFnGuid, NULL, (VOID **)io);
    if (EFI_ERROR(status))
        return status;
    if (!*io || (*io)->Revision < EFI_USBFN_IO_PROTOCOL_REVISION ||
        !(*io)->StartController || !(*io)->StopController || !(*io)->ConfigureEnableEndpoints ||
        !(*io)->EventHandler || !(*io)->SetEndpointStallState || !(*io)->Transfer ||
        !(*io)->AllocateTransferBuffer || !(*io)->FreeTransferBuffer)
        return EFI_UNSUPPORTED;
    return EFI_SUCCESS;
}

typedef struct {
    UINT8 device[18];
    UINT8 config[NT01_CDC_CONFIG_BYTES];
    EFI_USB_ENDPOINT_DESCRIPTOR *notification[1];
    EFI_USB_ENDPOINT_DESCRIPTOR *data[2];
    EFI_USB_INTERFACE_INFO interfaces[2];
    EFI_USB_INTERFACE_INFO *interface_table[2];
    EFI_USB_CONFIG_INFO config_info;
    EFI_USB_CONFIG_INFO *config_table[1];
    EFI_USB_DEVICE_INFO info;
} UsbDescriptors;

static void Copy(UINT8 *dest, const UINT8 *source, UINTN size)
{
    for (UINTN index = 0; index < size; ++index)
        dest[index] = source[index];
}

static void ConnectDescriptors(UsbDescriptors *layout)
{
    Copy(layout->device, Nt01DeviceDescriptor, sizeof(layout->device));
    Copy(layout->config, Nt01ConfigHigh, sizeof(layout->config));
    layout->notification[0] = (EFI_USB_ENDPOINT_DESCRIPTOR *)(layout->config + 45);
    layout->data[0] = (EFI_USB_ENDPOINT_DESCRIPTOR *)(layout->config + 61);
    layout->data[1] = (EFI_USB_ENDPOINT_DESCRIPTOR *)(layout->config + 68);
    layout->interfaces[0].InterfaceDescriptor = (EFI_USB_INTERFACE_DESCRIPTOR *)(layout->config + 17);
    layout->interfaces[0].EndpointDescriptorTable = layout->notification;
    layout->interfaces[1].InterfaceDescriptor = (EFI_USB_INTERFACE_DESCRIPTOR *)(layout->config + 52);
    layout->interfaces[1].EndpointDescriptorTable = layout->data;
    layout->interface_table[0] = &layout->interfaces[0];
    layout->interface_table[1] = &layout->interfaces[1];
    layout->config_info.ConfigDescriptor = (EFI_USB_CONFIG_DESCRIPTOR *)layout->config;
    layout->config_info.InterfaceInfoTable = layout->interface_table;
    layout->config_table[0] = &layout->config_info;
    layout->info.DeviceDescriptor = (EFI_USB_DEVICE_DESCRIPTOR *)layout->device;
    layout->info.ConfigInfoTable = layout->config_table;
}

static EFI_STATUS QueueControl(UsbSession *session, Ep0Stage stage, UINTN count)
{
    EFI_USBFN_ENDPOINT_DIRECTION direction = stage == LineOut || stage == StatusOut ?
        EfiUsbEndpointDirectionDeviceRx : EfiUsbEndpointDirectionDeviceTx;
    EFI_STATUS status = session->io->Transfer(session->io, 0, direction, &count, session->ep0);
    if (!EFI_ERROR(status))
        session->stage = stage;
    return status;
}

static EFI_STATUS Setup(UsbSession *session, const EFI_USB_DEVICE_REQUEST *request)
{
    if (session->stage != Idle)
        return EFI_NOT_READY;
    const UINT8 *bytes = (const UINT8 *)request;
    Nt01CdcReply reply = Nt01CdcSetup(&session->cdc, bytes, session->high_speed);
    switch (reply.action) {
        case NT01_CDC_STALL:
            return session->io->SetEndpointStallState(session->io, 0,
                bytes[0] & 0x80 ? EfiUsbEndpointDirectionDeviceTx : EfiUsbEndpointDirectionDeviceRx,
                TRUE);
        case NT01_CDC_ACK:
            return QueueControl(session, StatusIn, 0);
        case NT01_CDC_SEND:
            Copy(session->ep0, reply.data, reply.length);
            return QueueControl(session, DataIn, reply.length);
        case NT01_CDC_LINE_CODING:
            return QueueControl(session, LineOut, reply.length);
    }
    return EFI_PROTOCOL_ERROR;
}

static EFI_STATUS ControlComplete(UsbSession *session, const EFI_USBFN_TRANSFER_RESULT *result)
{
    if (result->EndpointIndex != 0 || result->Buffer != session->ep0)
        return EFI_NOT_FOUND;
    Ep0Stage stage = session->stage;
    session->stage = Idle;
    if (result->TransferStatus == UsbTransferStatusAborted)
        return EFI_SUCCESS;
    if (result->TransferStatus != UsbTransferStatusComplete)
        return EFI_PROTOCOL_ERROR;
    if (stage == DataIn)
        return QueueControl(session, StatusOut, 0);
    if (stage == LineOut) {
        if (result->BytesTransferred != sizeof(session->cdc.line))
            return EFI_PROTOCOL_ERROR;
        Copy(session->cdc.line, session->ep0, sizeof(session->cdc.line));
        return QueueControl(session, StatusIn, 0);
    }
    return EFI_SUCCESS;
}

static EFI_STATUS ProcessEvent(UsbSession *session)
{
    EFI_USBFN_MESSAGE message;
    EFI_USBFN_MESSAGE_PAYLOAD payload;
    UINTN size = sizeof(payload);
    EFI_STATUS status = session->io->EventHandler(session->io, &message, &size, &payload);
    if (EFI_ERROR(status))
        return status;

    switch (message) {
        case EfiUsbMsgSetupPacket:
            return size >= sizeof(payload.udr) ? Setup(session, &payload.udr) : EFI_PROTOCOL_ERROR;
        case EfiUsbMsgEndpointStatusChangedRx:
        case EfiUsbMsgEndpointStatusChangedTx:
            if (size < sizeof(payload.utr))
                return EFI_PROTOCOL_ERROR;
            if (payload.utr.EndpointIndex == 0)
                return ControlComplete(session, &payload.utr);
            if (message == EfiUsbMsgEndpointStatusChangedTx)
                return Nt01UsbFnComplete(&session->tx, &payload.utr);
            break;
        case EfiUsbMsgBusEventDetach:
        case EfiUsbMsgBusEventReset:
            Nt01CdcReset(&session->cdc);
            session->stage = Idle;
            break;
        case EfiUsbMsgBusEventSpeed:
            if (size < sizeof(payload.ubs) || payload.ubs > UsbBusSpeedHigh)
                return EFI_UNSUPPORTED;
            session->high_speed = payload.ubs == UsbBusSpeedHigh;
            break;
        default:
            break;
    }
    return EFI_SUCCESS;
}

static BOOLEAN Retryable(EFI_STATUS status)
{
    return !EFI_ERROR(status) || status == EFI_NOT_READY ||
           status == EFI_NOT_FOUND || status == EFI_ABORTED;
}

static EFI_STATUS Replay(UsbSession *session, EFI_BOOT_SERVICES *boot)
{
    for (UINTN pass = 0; pass < 20000; ++pass) {
        EFI_STATUS status = ProcessEvent(session);
        if (!Retryable(status))
            return status;
        BOOLEAN ready = session->cdc.configured && session->cdc.dtr && session->stage == Idle;
        if (ready && session->tx.Offset == session->tx.Log->count && !session->tx.Pending) {
            boot->Stall(100000);
            return EFI_SUCCESS;
        }
        status = Nt01UsbFnPump(&session->tx, ready);
        if (!Retryable(status))
            return status;
        boot->Stall(1000);
    }
    return EFI_TIMEOUT;
}

EFI_STATUS Nt01UsbCdcReplay(EFI_BOOT_SERVICES *boot, const Nt01LogRing *log)
{
    /* Storage remains live until StopController confirms DMA has stopped. */
    static UsbDescriptors layout;
    static UsbSession session;
    if (session.ep0 || session.tx.Buffer)
        return EFI_ALREADY_STARTED;

    EFI_STATUS status = OpenController(boot, &session.io);
    if (EFI_ERROR(status))
        return status;
    ConnectDescriptors(&layout);
    Nt01CdcReset(&session.cdc);
    session.stage = Idle;
    session.high_speed = TRUE;

    status = session.io->StartController(session.io);
    if (EFI_ERROR(status))
        return status;
    VOID *buffer = NULL;
    status = session.io->AllocateTransferBuffer(session.io, 256, &buffer);
    if (!EFI_ERROR(status) && buffer == NULL)
        status = EFI_DEVICE_ERROR;
    if (!EFI_ERROR(status)) {
        session.ep0 = buffer;
        status = Nt01UsbFnOpen(&session.tx, session.io, log, NT01_CDC_IN, 512);
    }
    if (!EFI_ERROR(status))
        status = session.io->ConfigureEnableEndpoints(session.io, &layout.info);
    if (!EFI_ERROR(status))
        status = Replay(&session, boot);

    EFI_STATUS stopped = session.io->StopController(session.io);
    if (EFI_ERROR(stopped))
        return stopped;
    if (session.tx.Buffer) {
        session.tx.Pending = 0;
        session.tx.Uncertain = FALSE;
        EFI_STATUS closed = Nt01UsbFnClose(&session.tx);
        if (!EFI_ERROR(status))
            status = closed;
    }
    if (session.ep0) {
        EFI_STATUS freed = session.io->FreeTransferBuffer(session.io, session.ep0);
        if (!EFI_ERROR(freed))
            session.ep0 = NULL;
        if (!EFI_ERROR(status))
            status = freed;
    }
    return status;
}
