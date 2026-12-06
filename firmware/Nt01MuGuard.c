#include "Nt01MuGuard.h"
#include <stddef.h>

#ifdef NT01_TRACE
#include <stdio.h>
#define TRACE(...) fprintf(stderr, __VA_ARGS__)
#else
#define TRACE(...) do { } while (0)
#endif

/*
 * Diagnostic evidence and recovery arming.
 *
 * This block runs after Nt01MuLayoutSafe() has accepted the incoming image and
 * before the firmware device volume is copied.  The machine is still at EL1
 * with the MMU and caches off, so every store below is a direct physical store.
 *
 * The splash buffer is the ABL continuous-splash reservation taken from the
 * live device tree: 0xe3940000, 0x2b00000 bytes.  It is described as reserved
 * System RAM in the captured Linux iomem, not as MMIO, and it does not overlap
 * the incoming image, the incoming FDT, the FD, the stack or the heap that the
 * guard has just checked.  A board revision that moves the splash reservation
 * makes this write land in unrelated RAM: the FD copy and the boot continue,
 * but the photographic evidence is lost.  Nothing is read back.
 *
 * The watchdog arming uses the Gunyah vendor-hyp SMCCC interface that the
 * vendor kernel drives through gh_virt_wdt.ko (see
 * diagnostics/bds-checkpoint/watchdog-evidence/gh_virt_wdt.c and its live
 * disassembly).  The calls are advisory: a non-zero return means the
 * hypervisor refused the request, and the boot continues unchanged.
 */
#ifndef SPLASH_BASE
#define SPLASH_BASE 0xe3940000ULL
#endif
#ifndef SPLASH_BYTES
#define SPLASH_BYTES 0x2b00000ULL
#endif
#ifndef SPLASH_BARS
#define SPLASH_BARS 1
#endif
#ifndef SPLASH_STRIDE0
#define SPLASH_STRIDE0 7200U
#endif
#ifndef SPLASH_STRIDE1
#define SPLASH_STRIDE1 7424U
#endif
#ifndef SPLASH_STRIDE2
#define SPLASH_STRIDE2 7680U
#endif
#ifndef SPLASH_ROW
#define SPLASH_ROW 200U
#endif
#ifndef SPLASH_BAR_ROWS
#define SPLASH_BAR_ROWS 16U
#endif
#ifndef WDT_BARK_MS
#define WDT_BARK_MS 30000U
#endif
#ifndef WDT_BITE_MS
#define WDT_BITE_MS 45000U
#endif

#define SPLASH_GREEN 0xff00ff00U
#define SPLASH_RED 0xffff0000U
#define SPLASH_BLUE 0xff0000ffU
#define SPLASH_WHITE 0xffffffffU

#define NT01_VIRT_WDT_CONTROL 0x86000005ULL
#define NT01_VIRT_WDT_NO_CHANGE 0xffffU
#define NT01_VIRT_WDT_ENABLE 3U
#define NT01_VIRT_WDT_EXPIRED (1U << 31)
#define NT01_VIRT_WDT_STATUS 0x86000006ULL
#define NT01_VIRT_WDT_PET 0x86000007ULL
#define NT01_VIRT_WDT_SET_TIME 0x86000008ULL


#if SPLASH_BYTES > 0
static void SplashFill(uint32_t color)
{
    volatile uint32_t *pixels = (volatile uint32_t *)(uintptr_t)SPLASH_BASE;
    uint32_t count = (uint32_t)(SPLASH_BYTES / 4);

    for (uint32_t index = 0; index < count; ++index)
        pixels[index] = color;
}
#endif

#if SPLASH_BYTES > 0 && SPLASH_BARS
static void SplashBar(uint32_t stride, uint32_t color)
{
    volatile uint32_t *pixels = (volatile uint32_t *)(uintptr_t)SPLASH_BASE;
    uint32_t start = SPLASH_ROW * stride;
    uint32_t end = start + SPLASH_BAR_ROWS * stride;

    if (stride == 0 || stride % 4 || end > SPLASH_BYTES)
        return;
    for (uint32_t row = start; row < end; row += stride)
        for (uint32_t column = 0; column < stride; column += 4)
            pixels[(row + column) / 4] = color;
}
#endif

#if !defined(NT01_GUARD_NO_SMC)
typedef struct {
    uint64_t rc;
    uint64_t control;
} GuardWdtReply;

static GuardWdtReply GuardSmc(uint64_t id, uint64_t arg1, uint64_t arg2)
{
    register uint64_t x0 __asm__("x0") = id;
    register uint64_t x1 __asm__("x1") = arg1;
    register uint64_t x2 __asm__("x2") = arg2;

    __asm__ volatile("smc #0"
                     : "+r"(x0), "+r"(x1), "+r"(x2)
                     :
                     : "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11",
                       "x12", "x13", "x14", "x15", "x16", "x17", "memory");
    return (GuardWdtReply){ x0, x1 };
}

#ifndef CHECKPOINT_BASE
#define CHECKPOINT_BASE 0xd7f80000
#endif

static void GuardFlushLine(const void *Address)
{
    __asm__ volatile("dc civac, %0" : : "r"(Address) : "memory");
}

/* Report the compiled-in watchdog limits to the RAMCON checkpoints. */
static void GuardPublishWdt(void)
{
    volatile uint32_t *Slot = (volatile uint32_t *)(uintptr_t)(CHECKPOINT_BASE + 0x2f0);

    Slot[0] = (uint32_t)WDT_BARK_MS;
    Slot[1] = (uint32_t)WDT_BITE_MS;
    GuardFlushLine((const void *)(uintptr_t)(CHECKPOINT_BASE + 0x2f0));
}

#define GUARD_WDT_SLOTS 1

/* Nt01TimeMark(4) owns this 32-byte slot on a DarwinBoot return. Such a return
 * overwrites our record and is ineligible for a kernel handoff measurement. */
static uint64_t GuardTicks(void)
{
    uint64_t ticks;
    __asm__ volatile("isb\n\tmrs %0, cntvct_el0" : "=r"(ticks) :: "memory");
    return ticks;
}

static void GuardPublishClock(uint64_t entry, uint64_t before, uint64_t after)
{
    volatile uint64_t *slot = (volatile uint64_t *)(uintptr_t)0xd7fb0080ULL;
    slot[1] = entry;
    slot[2] = before;
    slot[3] = after;
    __asm__ volatile("dsb sy" ::: "memory");
    slot[0] = (0x47544331ULL << 32) | (uint32_t)NT01_RUN_TAG;
    GuardFlushLine((const void *)slot);
    __asm__ volatile("dsb sy" ::: "memory");
}

/* STATUS returns enabled in bit 0, expired in bit 31. The other
 * status bits are not interpreted by the vendor driver. */
static int GuardWatchdogArm(void)
{
    uint64_t entry;
    GuardWdtReply status = GuardSmc(NT01_VIRT_WDT_STATUS, 0, 0);
    if (status.rc != 0 || (status.control & NT01_VIRT_WDT_EXPIRED))
        return 0;
    if (status.control & 1U) {
        entry = GuardTicks();
        if (GuardSmc(NT01_VIRT_WDT_SET_TIME, WDT_BARK_MS, WDT_BITE_MS).rc != 0)
            return 0;
    } else {
        /* The vendor start path requests each limit before enabling. */
        if (GuardSmc(NT01_VIRT_WDT_SET_TIME, WDT_BARK_MS, NT01_VIRT_WDT_NO_CHANGE).rc != 0)
            return 0;
        if (GuardSmc(NT01_VIRT_WDT_SET_TIME, NT01_VIRT_WDT_NO_CHANGE, WDT_BITE_MS).rc != 0)
            return 0;
        if (GuardSmc(NT01_VIRT_WDT_CONTROL, NT01_VIRT_WDT_ENABLE, 0).rc != 0)
            return 0;
        entry = GuardTicks();
    }
    uint64_t before = GuardTicks();
    if (GuardSmc(NT01_VIRT_WDT_PET, 0, 0).rc != 0)
        return 0;
    uint64_t after = GuardTicks();
    status = GuardSmc(NT01_VIRT_WDT_STATUS, 0, 0);
    int accepted = status.rc == 0 && (status.control & (NT01_VIRT_WDT_EXPIRED | 1U)) == 1U;
    if (accepted)
        GuardPublishClock(entry, before, after);
    return accepted;
}

#endif

/*
 * Called from Nt01MuEntry.S with the scratch stack still active, only on the
 * accepted-layout path.  The timing probe builds set SPLASH_BYTES to 0 (no
 * splash at all) or 64 KiB (one green block) and SPLASH_BARS to 0; the full
 * evidence build uses the 0x2b00000-byte fill and three stride bands.
 */
int Nt01MuDiagnostics(void)
{
#if !defined(NT01_GUARD_NO_SMC)
    if (!GuardWatchdogArm())
        return 0;
    GuardPublishWdt();
#endif
#if SPLASH_BYTES > 0
    SplashFill(SPLASH_GREEN);
#if SPLASH_BARS
    SplashBar(SPLASH_STRIDE0, SPLASH_RED);
    SplashBar(SPLASH_STRIDE1, SPLASH_WHITE);
    SplashBar(SPLASH_STRIDE2, SPLASH_BLUE);
#endif
#endif
    return 1;
}

static uint32_t Read32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint64_t Read64(const uint8_t *p)
{
    return (uint64_t)Read32(p) << 32 | Read32(p + 4);
}

static int Overlap(Nt01Span a, Nt01Span b)
{
    return a.base < b.end && b.base < a.end;
}

static int ClearOfTargets(const Nt01MuLayout *layout, Nt01Span occupied)
{
    for (unsigned index = 0; index < 3; ++index)
        if (Overlap(layout->target[index], occupied))
            return 0;
    return 1;
}

static int OnPath(const uint8_t *p, size_t n, const char *name)
{
    for (size_t index = 0; index < n; ++index) {
        if (p[index] != (uint8_t)name[index])
            return 0;
        if (!p[index])
            return 1;
    }
    return 0;
}

static size_t StringSize(const uint8_t *p, size_t n)
{
    for (size_t index = 0; index < n; ++index)
        if (!p[index])
            return index + 1;
    return 0;
}

static int MakeSpan(uint64_t base, uint64_t size, Nt01Span *result)
{
    if (size > UINT64_MAX - base)
        return 0;
    result->base = base;
    result->end = base + size;
    return 1;
}

static int ReservationsSafe(const uint8_t *fdt, uint32_t reserve, uint32_t structure,
                            const Nt01MuLayout *layout)
{
    if (reserve < 40 || (reserve & 7) || reserve > structure)
        return 0;

    for (; structure - reserve >= 16; reserve += 16) {
        uint64_t base = Read64(fdt + reserve);
        uint64_t size = Read64(fdt + reserve + 8);
        if (!size && !base)
            return 1;
        Nt01Span span;
        if (!MakeSpan(base, size, &span) || (size && (!ClearOfTargets(layout, span) || Overlap(layout->image, span))))
            return 0;
    }
    return 0;
}

static int CheckRegisters(const uint8_t *p, uint32_t length, int memory,
                          const Nt01MuLayout *layout, unsigned *covered)
{
    if (!length || length % 16)
        return 0;
    for (uint32_t offset = 0; offset < length; offset += 16) {
        uint64_t base = Read64(p + offset);
        uint64_t size = Read64(p + offset + 8);
        Nt01Span span;
        if (!MakeSpan(base, size, &span))
            return 0;
        if (!size)
            continue;
        if (!memory && (!ClearOfTargets(layout, span) || Overlap(layout->image, span)))
            return 0;
        if (memory) {
            if (span.base <= layout->image.base && span.end >= layout->image.end)
                *covered |= 8;
            for (unsigned index = 0; index < 3; ++index)
                if (span.base <= layout->target[index].base && span.end >= layout->target[index].end)
                    *covered |= (1U << index);
        }
    }
    return 1;
}

static int ReadCells(const uint8_t *p, uint32_t length, uint64_t *result)
{
    if (length == 4) {
        *result = Read32(p);
        return 1;
    }
    if (length == 8) {
        *result = Read64(p);
        return 1;
    }
    return 0;
}

enum BranchKind { OTHER, MEMORY, RESERVED, CHOSEN };

static int CheckTree(const uint8_t *fdt, uint32_t pos, uint32_t end,
                     uint32_t strings, uint32_t strings_size,
                     Nt01Span fdt_span, const Nt01MuLayout *layout)
{
    unsigned depth = 0, covered = 0, seen = 0;
    unsigned root_cells = 0, reserved_cells = 0;
    unsigned initrd_cells = 0;
    TRACE("CheckTree: pos=%u end=%u strings=%u strings_size=%u\n",
          pos, end, strings, strings_size);
    uint64_t initrd_start = 0, initrd_end = 0;
    int root_seen = 0, memory_type = 0;
    enum BranchKind branch = OTHER;

    while (end - pos >= 4) {
        uint32_t tag = Read32(fdt + pos);
        pos += 4;
        const uint8_t *value = fdt + pos;
        if (tag == 1) {
            size_t length = StringSize(value, end - pos);
            if (!length || ((length + 3) & ~3U) > end - pos)
                return 0;
            if (!depth) {
                if (root_seen || length != 1)
                    return 0;
                root_seen = 1;
            }
            if (++depth == 2) {
                branch = OnPath(value, length, "memory") ? MEMORY :
                         OnPath(value, length, "reserved-memory") ? RESERVED :
                         OnPath(value, length, "chosen") ? CHOSEN : OTHER;
                if (branch != OTHER) {
                    unsigned mask = 1U << branch;
                    if (seen & mask)
                        return 0;
                    seen |= mask;
                }
            }
            pos += (length + 3) & ~3U;
        } else if (tag == 2) {
            if (!depth)
                return 0;
            if (depth-- == 2)
                branch = OTHER;
        } else if (tag == 3) {
            if (!depth || end - pos < 8)
                return 0;
            uint32_t size = Read32(value);
            uint32_t name = Read32(value + 4);
            pos += 8;
            value = fdt + pos;
            if (name >= strings_size || size > end - pos || ((size + 3) & ~3U) > end - pos)
                return 0;
            const uint8_t *key = fdt + strings + name;
            size_t key_len = StringSize(key, strings_size - name);
            if (!key_len)
                return 0;

            if (depth == 1 || (depth == 2 && branch == RESERVED)) {
                unsigned *cells = depth == 1 ? &root_cells : &reserved_cells;
                if (OnPath(key, key_len, "#address-cells")) {
                    if (size != 4 || Read32(value) != 2)
                        return 0;
                    *cells |= 1U;
                }
                if (OnPath(key, key_len, "#size-cells")) {
                    if (size != 4 || Read32(value) != 2)
                        return 0;
                    *cells |= 2U;
                }
                if (depth == 2 && OnPath(key, key_len, "ranges")) {
                    if (size)
                        return 0;
                    *cells |= 4U;
                }
            }
            if (branch == MEMORY && depth == 2) {
                if (OnPath(key, key_len, "status") &&
                    !OnPath(value, size, "okay") && !OnPath(value, size, "ok"))
                    return 0;
                if (OnPath(key, key_len, "device_type"))
                    memory_type = OnPath(value, size, "memory");
                if (OnPath(key, key_len, "reg") && !CheckRegisters(value, size, 1, layout, &covered))
                    return 0;
            }
            if (branch == RESERVED && depth == 3 && OnPath(key, key_len, "reg") &&
                !CheckRegisters(value, size, 0, layout, &covered))
                return 0;
            if (branch == CHOSEN && depth == 2) {
                if (OnPath(key, key_len, "linux,initrd-start")) {
                    if (initrd_cells & 1 || !ReadCells(value, size, &initrd_start))
                        return 0;
                    initrd_cells |= 1;
                }
                if (OnPath(key, key_len, "linux,initrd-end")) {
                    if (initrd_cells & 2 || !ReadCells(value, size, &initrd_end))
                        return 0;
                    initrd_cells |= 2;
                }
            }
            pos += (size + 3) & ~3U;
        } else if (tag == 9) {
            if (depth || !root_seen || pos != end || root_cells != 3 || reserved_cells != 7 ||
                !memory_type || covered != 15 || seen != 14) {
                TRACE("CheckTree end reject: depth=%u root_seen=%d pos=%u end=%u "
                      "root_cells=%u reserved_cells=%u mem=%d covered=%u seen=%u\n",
                      depth, root_seen, pos, end, root_cells, reserved_cells,
                      memory_type, covered, seen);
                return 0;
            }
            if (initrd_cells) {
                Nt01Span initrd = { initrd_start, initrd_end };
                if (initrd_cells != 3 || initrd.end <= initrd.base ||
                    Overlap(initrd, layout->image) || Overlap(initrd, fdt_span) ||
                    !ClearOfTargets(layout, initrd)) {
                    TRACE("CheckTree initrd reject: cells=%u start=0x%llx end=0x%llx\n",
                          initrd_cells, (unsigned long long)initrd_start,
                          (unsigned long long)initrd_end);
                    return 0;
                }
            }
            TRACE("CheckTree OK: covered=%u seen=%u\n", covered, seen);
            return 1;
        } else if (tag != 4) {
            TRACE("CheckTree reject: unexpected tag %u at %u\n", tag, pos - 4);
            return 0;
        }
    }
    TRACE("CheckTree reject: no end tag, pos=%u end=%u\n", pos, end);
    return 0;
}

int Nt01MuLayoutSafe(const uint8_t *fdt, uint64_t fdt_pa,
                     uint64_t image_pa, uint64_t current_el, uint64_t sctlr,
                     const Nt01MuLayout *layout)
{
    TRACE("layout: fdt=%p pa=0x%llx image=0x%llx el=%llu sctlr=0x%llx\n",
          (const void *)fdt, (unsigned long long)fdt_pa, (unsigned long long)image_pa,
          (unsigned long long)current_el, (unsigned long long)sctlr);
    if (!fdt || !layout || fdt_pa != layout->fdt_address || !fdt_pa || (fdt_pa & 7) ||
        image_pa != layout->image.base || !image_pa || image_pa % 0x200000 ||
        current_el != layout->exception_level || (sctlr & 0x1005) ||
        layout->image.end <= layout->image.base || !ClearOfTargets(layout, layout->image)) {
        TRACE("layout: early reject (fdt/pa/image/el/sctlr/targets)\n");
        return 0;
    }

    for (unsigned index = 0; index < 3; ++index) {
        Nt01Span region = layout->target[index];
        if (region.end <= region.base || (region.base & 4095) || (region.end & 4095)) {
            TRACE("layout: bad target %u [0x%llx,0x%llx)\n", index,
                  (unsigned long long)region.base, (unsigned long long)region.end);
            return 0;
        }
        for (unsigned earlier = 0; earlier < index; ++earlier)
            if (Overlap(region, layout->target[earlier])) {
                TRACE("layout: target %u overlaps %u\n", index, earlier);
                return 0;
            }
    }
    if (Read32(fdt) != 0xd00dfeed) {
        TRACE("layout: bad magic 0x%08x\n", Read32(fdt));
        return 0;
    }
    uint32_t total = Read32(fdt + 4);
    if (total < 40 || total > layout->fdt_bytes || total > 0x200000 || Read32(fdt + 20) != 17) {
        TRACE("layout: bad total=%u fdt_bytes=%llu version=%u\n",
              total, (unsigned long long)layout->fdt_bytes, Read32(fdt + 20));
        return 0;
    }
    Nt01Span fdt_span;
    if (!MakeSpan(fdt_pa, layout->fdt_bytes, &fdt_span) || Overlap(fdt_span, layout->image) ||
        !ClearOfTargets(layout, fdt_span)) {
        TRACE("layout: fdt span overlaps image/targets\n");
        return 0;
    }

    uint32_t structure = Read32(fdt + 8);
    uint32_t strings = Read32(fdt + 12);
    uint32_t reserve = Read32(fdt + 16);
    uint32_t strings_size = Read32(fdt + 32);
    uint32_t structure_size = Read32(fdt + 36);
    if (structure < 40 || (structure & 3) || structure > total ||
        structure_size > total - structure || strings < structure + structure_size ||
        strings > total || strings_size > total - strings ||
        !ReservationsSafe(fdt, reserve, structure, layout)) {
        TRACE("layout: bad tree: total=%u struct=%u/%u strings=%u/%u reserve=%u\n",
              total, structure, structure_size, strings, strings_size, reserve);
        return 0;
    }

    int tree = CheckTree(fdt, structure, structure + structure_size, strings, strings_size,
                         fdt_span, layout);
    TRACE("layout: CheckTree=%d\n", tree);
    return tree;
}

/* v19: same call shape as Nt01MuLayoutSafe but no FDT access.  The volatile
 * scratch frame keeps a real stack frame and forces the caller-saved register
 * clobbers, so the only difference from v14 is the validation body. */
int Nt01MuNoop(const uint8_t *fdt, uint64_t fdt_pa,
               uint64_t image_pa, uint64_t current_el, uint64_t sctlr,
               const Nt01MuLayout *layout)
{
    volatile uint64_t sink = fdt_pa ^ image_pa ^ current_el ^ sctlr ^
                             (uint64_t)(uintptr_t)fdt ^ (uint64_t)(uintptr_t)layout;
    volatile uint8_t frame[256];
    for (unsigned i = 0; i < sizeof(frame); ++i)
        frame[i] = (uint8_t)(sink + i);
    return 1;
}
