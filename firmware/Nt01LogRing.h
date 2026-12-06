#ifndef NT01_LOG_RING_H
#define NT01_LOG_RING_H

#include <stddef.h>
#include <stdint.h>

#define NT01_LOG_BYTES (32U * 1024U)

typedef struct {
    uint8_t bytes[NT01_LOG_BYTES];
    size_t head;
    size_t count;
    uint64_t next_offset;
} Nt01LogRing;

static inline void Nt01LogAppend(Nt01LogRing *ring, uint8_t byte)
{
    ring->bytes[ring->head] = byte;
    ++ring->next_offset;
    ring->head = (ring->head + 1) % NT01_LOG_BYTES;
    if (ring->count < NT01_LOG_BYTES)
        ++ring->count;
}

static inline size_t Nt01LogRead(const Nt01LogRing *ring, size_t offset,
                                uint8_t *output, size_t wanted)
{
    if (offset >= ring->count)
        return 0;
    size_t available = ring->count - offset;
    size_t count = wanted < available ? wanted : available;
    size_t oldest = (ring->head + NT01_LOG_BYTES - ring->count) % NT01_LOG_BYTES;
    for (size_t index = 0; index < count; ++index)
        output[index] = ring->bytes[(oldest + offset + index) % NT01_LOG_BYTES];
    return count;
}

#endif
