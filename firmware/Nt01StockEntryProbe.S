/* Preserve Linux's x0-x3 inputs and resume the stock direct entry after marking. */
.section .text.entry, "ax"
.global ProbeEntry
ProbeEntry:
#ifdef NT01_WATCHDOG_STATUS
    mrs x12, CurrentEL
    cmp x12, #4
    b.ne Stock
    mrs x12, SCTLR_EL1
    mov x13, #0x1005
    tst x12, x13
    b.ne Stock
#endif
    adr x10, ScratchStackEnd
    mov x11, sp
    mov sp, x10
    stp x0, x1, [sp, #-64]!
    stp x2, x3, [sp, #16]
    stp x18, x30, [sp, #32]
    str x11, [sp, #48]
#ifdef NT01_HANDOFF_TELEMETRY
    adr x1, ProbeEntry
    ldr x2, ProbeRva
    sub x1, x1, x2
    mrs x2, CurrentEL
    mov x3, xzr
    cmp x2, #4
    b.ne .LtryEl2
    mrs x3, SCTLR_EL1
    b .Lrecord
.LtryEl2:
    cmp x2, #8
    b.ne .Lrecord
    mrs x3, SCTLR_EL2
.Lrecord:
#endif
    bl Nt01MarkDirectEntry
    ldp x0, x1, [sp]
    ldp x2, x3, [sp, #16]
    ldp x18, x30, [sp, #32]
    ldr x11, [sp, #48]
    mov sp, x11
    dsb sy
Stock:
    adr x16, ProbeEntry
    ldr x17, StockDelta
    add x16, x16, x17
    br x16

#ifdef NT01_WATCHDOG_STATUS
.balign 4
.global Nt01ReadWatchdogStatus
Nt01ReadWatchdogStatus:
    stp x19, x30, [sp, #-16]!
    mov x19, x0
    mov w0, #6
    movk w0, #0x8600, lsl #16
    mov x1, xzr
    mov x2, xzr
    mov x3, xzr
    smc #0
    stp w0, w1, [x19]
    str w2, [x19, #8]
    ldp x19, x30, [sp], #16
    ret
#endif

.balign 8
StockDelta:
    .quad STOCK_DELTA
#ifdef NT01_HANDOFF_TELEMETRY
ProbeRva:
    .quad STOCK_EXTENT
#endif
.balign 16
ScratchStack:
    .space 2048
ScratchStackEnd:
