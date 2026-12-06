#ifndef NT01_MU_GUARD_H
#define NT01_MU_GUARD_H

#include <stdint.h>
#include <stddef.h>

typedef struct {
    uint64_t base;
    uint64_t end;
} Nt01Span;

typedef struct {
    Nt01Span image;
    Nt01Span target[3];
    uint64_t fdt_address;
    uint64_t exception_level;
    uint64_t fdt_bytes;
} Nt01MuLayout;

_Static_assert(sizeof(Nt01MuLayout) == 88, "Nt01MuEntry wired layout");

int Nt01MuLayoutSafe(const uint8_t *fdt, uint64_t fdt_pa,
                     uint64_t image_pa, uint64_t current_el, uint64_t sctlr,
                     const Nt01MuLayout *layout);

/* v19 isolation probe: same signature/call shape as Nt01MuLayoutSafe, but it
 * only touches its arguments and a volatile scratch frame, then returns 1. */
int Nt01MuNoop(const uint8_t *fdt, uint64_t fdt_pa,
               uint64_t image_pa, uint64_t current_el, uint64_t sctlr,
               const Nt01MuLayout *layout);

#endif
