#ifndef NT01_CDC_CONTROL_H
#define NT01_CDC_CONTROL_H

#include <stdint.h>

#define NT01_CDC_IN 3
#define NT01_CDC_OUT 2
#define NT01_CDC_INTERRUPT 1
#define NT01_CDC_CONFIG_BYTES 75

typedef enum {
    NT01_CDC_STALL,
    NT01_CDC_ACK,
    NT01_CDC_SEND,
    NT01_CDC_LINE_CODING
} Nt01CdcAction;

typedef struct {
    uint8_t configured;
    uint8_t dtr;
    uint8_t line[7];
    uint8_t response[NT01_CDC_CONFIG_BYTES];
} Nt01CdcControl;

typedef struct {
    Nt01CdcAction action;
    const uint8_t *data;
    uint16_t length;
} Nt01CdcReply;

extern const uint8_t Nt01DeviceDescriptor[18];
extern const uint8_t Nt01ConfigHigh[NT01_CDC_CONFIG_BYTES];

void Nt01CdcReset(Nt01CdcControl *control);
Nt01CdcReply Nt01CdcSetup(Nt01CdcControl *control, const uint8_t request[8], int high_speed);

#endif
