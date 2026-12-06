#ifndef NT01_LOG_SNAPSHOT_H
#define NT01_LOG_SNAPSHOT_H

#include "Nt01LogRing.h"

#define NT01_LOG_SNAPSHOT_TABLE_GUID \
    { 0xd9347ff0, 0xf6fa, 0x49f4, { 0xb4, 0x31, 0xd3, 0x2a, 0x72, 0x13, 0x3b, 0x33 } }
#define NT01_LOG_SNAPSHOT_VERSION 1

/*
 * EFI configuration table, little-endian and read-only. Allocate in
 * EfiBootServicesData. Copy the validated header and text before
 * ExitBootServices if later stages need to retain the snapshot.
 * Text consists of byte_count bytes and may start mid-line after wrapping.
 */
typedef struct {
    uint32_t version;
    uint32_t header_bytes;
    uint64_t first_offset;
    uint32_t byte_count;
    uint32_t reserved;
    uint8_t data[];
} Nt01LogSnapshot;

_Static_assert(sizeof(Nt01LogSnapshot) == 24, "NT01 log snapshot ABI");

static inline void Nt01LogMakeSnapshot(const Nt01LogRing *ring, Nt01LogSnapshot *snapshot)
{
    snapshot->version = NT01_LOG_SNAPSHOT_VERSION;
    snapshot->header_bytes = sizeof(*snapshot);
    snapshot->first_offset = ring->next_offset - ring->count;
    snapshot->byte_count = ring->count;
    snapshot->reserved = 0;
    Nt01LogRead(ring, 0, snapshot->data, ring->count);
}

static inline size_t Nt01LogSnapshotSize(const Nt01LogSnapshot *snapshot, size_t readable)
{
    if (!snapshot || (uintptr_t)snapshot % _Alignof(Nt01LogSnapshot) ||
        readable < sizeof(*snapshot) || snapshot->version != NT01_LOG_SNAPSHOT_VERSION ||
        snapshot->header_bytes != sizeof(*snapshot) || snapshot->byte_count > NT01_LOG_BYTES ||
        snapshot->reserved || snapshot->byte_count > readable - sizeof(*snapshot) ||
        snapshot->first_offset > UINT64_MAX - snapshot->byte_count)
        return 0;
    return sizeof(*snapshot) + snapshot->byte_count;
}

#endif
