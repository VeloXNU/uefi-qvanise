#include "Nt01CdcControl.h"

/* pid.codes 1209:0001 is reserved for private testing. It is not a unique
 * production ID. The host must match the exact serial as well as CDC class. */
const uint8_t Nt01DeviceDescriptor[18] = {
    18, 1, 0x00, 0x02, 0x02, 0, 0, 64,
    0x09, 0x12, 0x01, 0x00, 0x00, 0x01, 1, 2, 3, 1
};

const uint8_t Nt01ConfigHigh[NT01_CDC_CONFIG_BYTES] = {
    9, 2, NT01_CDC_CONFIG_BYTES, 0, 2, 1, 0, 0x80, 50,
    8, 0x0b, 0, 2, 2, 2, 1, 0,                  /* IAD */
    9, 4, 0, 0, 1, 2, 2, 1, 0,                  /* communication */
    5, 0x24, 0, 0x10, 0x01,                      /* CDC header */
    5, 0x24, 1, 0, 1,                             /* call management */
    4, 0x24, 2, 2,                                /* ACM */
    5, 0x24, 6, 0, 1,                             /* union */
    7, 5, 0x80 | NT01_CDC_INTERRUPT, 3, 16, 0, 9,
    9, 4, 1, 0, 2, 0x0a, 0, 0, 0,                /* data */
    7, 5, NT01_CDC_OUT, 2, 0, 2, 0,
    7, 5, 0x80 | NT01_CDC_IN, 2, 0, 2, 0
};

static const uint8_t Qualifier[] = { 10, 6, 0, 2, 2, 0, 0, 64, 1, 0 };
static const uint8_t Language[] = { 4, 3, 0x09, 0x04 };
static const uint8_t Manufacturer[] = { 14, 3, 'U',0,'n',0,'i',0,'X',0,'N',0,'U',0 };
static const uint8_t Product[] = {
    36, 3, 'N',0,'T',0,'0',0,'1',0,' ',0,'F',0,'i',0,'r',0,'m',0,
    'w',0,'a',0,'r',0,'e',0,' ',0,'L',0,'o',0,'g',0
};
static const uint8_t Serial[] = {
    26, 3, 'N',0,'T',0,'0',0,'1',0,'F',0,'W',0,'D',0,'B',0,'G',0,'0',0,'0',0,'1',0
};

static Nt01CdcReply Send(const uint8_t *data, uint16_t size, uint16_t requested)
{
    return (Nt01CdcReply){ NT01_CDC_SEND, data, size < requested ? size : requested };
}

static uint16_t Le16(const uint8_t *value)
{
    return (uint16_t)value[0] | (uint16_t)value[1] << 8;
}

void Nt01CdcReset(Nt01CdcControl *control)
{
    static const uint8_t line[7] = { 0x00, 0xc2, 0x01, 0, 0, 0, 8 };
    control->configured = 0;
    control->dtr = 0;
    for (unsigned index = 0; index < 7; ++index)
        control->line[index] = line[index];
}

static Nt01CdcReply Configuration(Nt01CdcControl *control, uint16_t length, int high_speed,
                                  uint8_t type)
{
    for (unsigned index = 0; index < NT01_CDC_CONFIG_BYTES; ++index)
        control->response[index] = Nt01ConfigHigh[index];
    control->response[1] = type;
    if (!high_speed) {
        control->response[51] = 16;
        control->response[65] = control->response[72] = 64;
        control->response[66] = control->response[73] = 0;
    }
    return Send(control->response, NT01_CDC_CONFIG_BYTES, length);
}

static Nt01CdcReply Descriptor(Nt01CdcControl *control, uint16_t value,
                               uint16_t index, uint16_t length, int high_speed)
{
    unsigned type = value >> 8;
    unsigned number = value & 0xff;
    if (number == 0 && index == 0) {
        if (type == 1)
            return Send(Nt01DeviceDescriptor, sizeof(Nt01DeviceDescriptor), length);
        if (type == 2)
            return Configuration(control, length, high_speed, 2);
        if (type == 6)
            return Send(Qualifier, sizeof(Qualifier), length);
        if (type == 7)
            return Configuration(control, length, !high_speed, 7);
        if (type == 3)
            return Send(Language, sizeof(Language), length);
    }
    if (type == 3 && (index == 0x0409 || index == 0)) {
        if (number == 1)
            return Send(Manufacturer, sizeof(Manufacturer), length);
        if (number == 2)
            return Send(Product, sizeof(Product), length);
        if (number == 3)
            return Send(Serial, sizeof(Serial), length);
    }
    return (Nt01CdcReply){ NT01_CDC_STALL, 0, 0 };
}

Nt01CdcReply Nt01CdcSetup(Nt01CdcControl *control, const uint8_t request[8], int high_speed)
{
    const Nt01CdcReply stall = { NT01_CDC_STALL, 0, 0 };
    const Nt01CdcReply ack = { NT01_CDC_ACK, 0, 0 };
    uint8_t type = request[0];
    uint8_t command = request[1];
    uint16_t value = Le16(request + 2);
    uint16_t index = Le16(request + 4);
    uint16_t length = Le16(request + 6);

    if (type == 0x80 && command == 6 && length)
        return Descriptor(control, value, index, length, high_speed);
    if (type == 0 && command == 5 && index == 0 && length == 0 && value <= 127)
        return ack; /* the USBFN controller handles the actual device address */
    if (type == 0 && command == 9 && index == 0 && length == 0 && value <= 1) {
        control->configured = (uint8_t)value;
        control->dtr = 0;
        return ack;
    }
    if (type == 0x80 && command == 8 && value == 0 && index == 0 && length == 1)
        return Send(&control->configured, 1, length);
    if ((type == 0x80 || type == 0x81 || type == 0x82) &&
        command == 0 && value == 0 && length == 2) {
        control->response[0] = control->response[1] = 0;
        return Send(control->response, 2, length);
    }
    if (control->configured && type == 0x81 && command == 10 && index <= 1 &&
        value == 0 && length == 1) {
        control->response[0] = 0;
        return Send(control->response, 1, length);
    }
    if (control->configured && type == 0x01 && command == 11 && index <= 1 &&
        value == 0 && length == 0)
        return ack;
    if (!control->configured || index != 0)
        return stall;
    if (type == 0xa1 && command == 0x21 && value == 0 && length == 7)
        return Send(control->line, sizeof(control->line), length);
    if (type == 0x21 && command == 0x20 && value == 0 && length == 7)
        return (Nt01CdcReply){ NT01_CDC_LINE_CODING, 0, 7 };
    if (type == 0x21 && command == 0x22 && value <= 3 && length == 0) {
        control->dtr = value & 1;
        return ack;
    }
    if (type == 0x21 && command == 0x23 && length == 0)
        return ack;
    return stall;
}
