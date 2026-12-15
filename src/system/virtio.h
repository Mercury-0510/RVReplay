#ifndef SIM_VIRTIO_H
#define SIM_VIRTIO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define SIM_VIRTIO_BASE UINT32_C(0x10001000)
#define SIM_VIRTIO_SIZE 4096u
#define VIRTIO_SECTOR_SIZE 512u
#define VIRTIO_SECTOR_MASK (VIRTIO_SECTOR_SIZE - 1u)
#define VIRTIO_QUEUE_MAX 8u
#define VIRTIO_BLK_QUEUES (VIRTIO_QUEUE_MAX - 2u)
#define VIRTIO_SEGMENT_MAX (1024u * 1024u)
#define VIRTIO_F_VERSION_1 (UINT64_C(1) << 32)
#define VIRTIO_BLK_F_SIZE_MAX (UINT64_C(1) << 1)
#define VIRTIO_BLK_F_SEG_MAX (UINT64_C(1) << 2)
#define VIRTIO_BLK_F_RO (UINT64_C(1) << 5)
#define VIRTIO_BLK_F_FLUSH (UINT64_C(1) << 9)

enum
{
    VIRTIO_ACKNOWLEDGE = 1,
    VIRTIO_DRIVER = 2,
    VIRTIO_DRIVER_OK = 4,
    VIRTIO_FEATURES_OK = 8,
    VIRTIO_NEEDS_RESET = 64,
    VIRTIO_FAILED = 128
};

typedef struct SimVirtioState
{
    uint32_t device_features_sel, driver_features_sel, queue_sel, queue_num, queue_ready;
    uint32_t status, interrupt_status;
    uint64_t features, desc, avail, used;
    uint16_t last_avail, used_idx;
} SimVirtioState;

typedef struct SimVirtio
{
    uint8_t *ram;
    uint64_t ram_base;
    size_t ram_size;
    FILE *image;
    uint64_t sectors;
    bool readonly, failed; /* failed is a sticky host I/O error, distinct from bad guest input. */
    uint64_t reads, writes, errors, dma_writes;
    void *dma_opaque;
    void (*dma_written)(void *); /* Synchronously invalidate CPU reservations before DMA writes. */
    SimVirtioState state;
} SimVirtio;

void sim_virtio_init(SimVirtio *device, uint8_t *ram, uint64_t base, size_t size);
/* Opens an existing regular, nonempty image whose size is a multiple of VIRTIO_SECTOR_SIZE. */
int sim_virtio_open(SimVirtio *device, const char *path, bool readonly);
int sim_virtio_close(SimVirtio *device);
int sim_virtio_irq(const SimVirtio *device);
/* Transport registers use aligned 32-bit accesses; block config also supports 1/2/8 bytes. */
int sim_virtio_probe(uint64_t address, unsigned width, int access);
int sim_virtio_read(const SimVirtio *device, uint64_t address, unsigned width, uint64_t *value);
int sim_virtio_write(SimVirtio *device, uint64_t address, unsigned width, uint64_t value);

#endif
