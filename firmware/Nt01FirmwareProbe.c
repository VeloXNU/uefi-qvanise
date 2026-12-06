/* Read-only UEFI memory-map and GOP probe. */
#include <Uefi.h>
#include <Guid/Fdt.h>
#include <Protocol/DebugPort.h>
#include <Protocol/GraphicsOutput.h>
#include "Nt01LogSnapshot.h"
#if NT01_USB_CDC
#include "Nt01UsbCdcFirmware.h"
#endif

static EFI_GUID GopGuid = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
static EFI_GUID FdtGuid = FDT_TABLE_GUID;
static EFI_GUID DebugPortGuid = EFI_DEBUGPORT_PROTOCOL_GUID;
static EFI_GUID LogSnapshotGuid = NT01_LOG_SNAPSHOT_TABLE_GUID;
static Nt01LogRing Log;

static void Emit(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *output, CHAR16 *value)
{
    for (UINTN index = 0; value[index]; ++index)
        Nt01LogAppend(&Log, value[index] < 128 ? (uint8_t)value[index] : '?');
    if (output != NULL)
        output->OutputString(output, value);
}

static EFI_STATUS PublishLogSnapshot(EFI_BOOT_SERVICES *boot)
{
    UINTN size = sizeof(Nt01LogSnapshot) + Log.count;
    Nt01LogSnapshot *snapshot = NULL;
    EFI_STATUS status = boot->AllocatePool(EfiBootServicesData, size, (VOID **)&snapshot);
    if (EFI_ERROR(status))
        return status;

    Nt01LogMakeSnapshot(&Log, snapshot);
    status = boot->InstallConfigurationTable(&LogSnapshotGuid, snapshot);
    if (EFI_ERROR(status))
        boot->FreePool(snapshot);
    return status;
}

static void ReplayDebugPort(EFI_BOOT_SERVICES *boot)
{
    EFI_DEBUGPORT_PROTOCOL *port = NULL;
    if (EFI_ERROR(boot->LocateProtocol(&DebugPortGuid, NULL, (VOID **)&port)) ||
        port == NULL || port->Write == NULL)
        return;

    UINT8 buffer[256];
    UINTN offset = 0;
    while (offset < Log.count) {
        UINTN length = Nt01LogRead(&Log, offset, buffer, sizeof(buffer));
        UINTN written = length;
        EFI_STATUS status = port->Write(port, 10000, &written, buffer);
        if (EFI_ERROR(status) || !written || written > length)
            return;
        offset += written;
    }
}

static void PrintValue(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *output, CHAR16 *label, UINT64 value)
{
    static const CHAR16 digits[] = L"0123456789abcdef";
    CHAR16 hexadecimal[17];

    for (UINTN index = 0; index < 16; ++index)
        hexadecimal[index] = digits[(value >> ((15 - index) * 4)) & 15];
    hexadecimal[16] = 0;
    Emit(output, label);
    Emit(output, hexadecimal);
}

static BOOLEAN HasFdt(EFI_SYSTEM_TABLE *system)
{
    const UINT8 *expected = (const UINT8 *)&FdtGuid;

    for (UINTN index = 0; index < system->NumberOfTableEntries; ++index) {
        EFI_CONFIGURATION_TABLE *table = &system->ConfigurationTable[index];
        const UINT8 *guid = (const UINT8 *)&table->VendorGuid;
        UINTN byte = 0;

        while (byte < sizeof(FdtGuid) && expected[byte] == guid[byte])
            ++byte;
        if (byte == sizeof(FdtGuid) && table->VendorTable != NULL)
            return TRUE;
    }
    return FALSE;
}

static EFI_STATUS PrintMemoryMap(EFI_SYSTEM_TABLE *system)
{
    EFI_BOOT_SERVICES *boot = system->BootServices;
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *output = system->ConOut;
    static UINT64 buffer[65536];
    UINTN size = sizeof(buffer);
    UINTN key, stride;
    UINT32 version;
    EFI_STATUS status = boot->GetMemoryMap(&size, (EFI_MEMORY_DESCRIPTOR *)buffer,
                                          &key, &stride, &version);
    if (EFI_ERROR(status)) {
        PrintValue(output, L"NT01PROBE map_status=", status);
        PrintValue(output, L" required_bytes=", size);
        Emit(output, L"\r\n");
        return status;
    }
    if (stride < sizeof(EFI_MEMORY_DESCRIPTOR) || size > sizeof(buffer) ||
        size % stride || stride % sizeof(UINT64))
        return EFI_COMPROMISED_DATA;

    PrintValue(output, L"NT01PROBE map_entries=", size / stride);
    PrintValue(output, L" descriptor_version=", version);
    Emit(output, L"\r\n");
    for (UINTN index = 0; index < size; index += stride) {
        const EFI_MEMORY_DESCRIPTOR *entry =
            (const EFI_MEMORY_DESCRIPTOR *)((const UINT8 *)buffer + index);
        PrintValue(output, L"NT01PROBE map type=", entry->Type);
        PrintValue(output, L" base=", entry->PhysicalStart);
        PrintValue(output, L" pages=", entry->NumberOfPages);
        PrintValue(output, L" attr=", entry->Attribute);
        Emit(output, L"\r\n");
    }
    return EFI_SUCCESS;
}

EFI_STATUS EFIAPI EfiMain(EFI_HANDLE image, EFI_SYSTEM_TABLE *system)
{
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *output = system->ConOut;
    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = NULL;
    EFI_STATUS status;

    (void)image;
    Emit(output, L"NT01PROBE begin\r\n");
    PrintValue(output, L"NT01PROBE fdt_table_present=", HasFdt(system));
    Emit(output, L"\r\n");
    status = system->BootServices->LocateProtocol(&GopGuid, NULL, (VOID **)&gop);
    if (!EFI_ERROR(status) && gop != NULL && gop->Mode != NULL && gop->Mode->Info != NULL) {
        EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE *mode = gop->Mode;
        PrintValue(output, L"NT01PROBE gop width=", mode->Info->HorizontalResolution);
        PrintValue(output, L" height=", mode->Info->VerticalResolution);
        PrintValue(output, L" stride=", mode->Info->PixelsPerScanLine);
        PrintValue(output, L" format=", mode->Info->PixelFormat);
        PrintValue(output, L" base=", mode->FrameBufferBase);
        PrintValue(output, L" bytes=", mode->FrameBufferSize);
    } else {
        PrintValue(output, L"NT01PROBE no_gop status=", status);
    }
    Emit(output, L"\r\n");
    status = PrintMemoryMap(system);
    PrintValue(output, L"NT01PROBE end status=", status);
    Emit(output, L"\r\n");
#if NT01_USB_CDC
    EFI_STATUS usb = Nt01UsbCdcReplay(system->BootServices, &Log);
    PrintValue(output, L"NT01PROBE usb_status=", usb);
    Emit(output, L"\r\n");
#endif
    EFI_STATUS snapshot = PublishLogSnapshot(system->BootServices);
    if (EFI_ERROR(snapshot)) {
        PrintValue(output, L"NT01PROBE snapshot_status=", snapshot);
        Emit(output, L"\r\n");
    }
    ReplayDebugPort(system->BootServices);
    return status;
}
