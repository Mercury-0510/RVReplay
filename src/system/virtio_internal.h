#ifndef SIM_VIRTIO_INTERNAL_H
#define SIM_VIRTIO_INTERNAL_H

#include "virtio.h"

/* virtio-mmio transport register offsets. */
enum
{
    VIRTIO_REG_MAGIC = 0x000,
    VIRTIO_REG_VERSION = 0x004,
    VIRTIO_REG_DEVICE_ID = 0x008,
    VIRTIO_REG_VENDOR_ID = 0x00c,
    VIRTIO_REG_DEVICE_FEATURES = 0x010,
    VIRTIO_REG_DEVICE_FEATURES_SEL = 0x014,
    VIRTIO_REG_DRIVER_FEATURES = 0x020,
    VIRTIO_REG_DRIVER_FEATURES_SEL = 0x024,
    VIRTIO_REG_QUEUE_SEL = 0x030,
    VIRTIO_REG_QUEUE_NUM_MAX = 0x034,
    VIRTIO_REG_QUEUE_NUM = 0x038,
    VIRTIO_REG_QUEUE_READY = 0x044,
    VIRTIO_REG_QUEUE_NOTIFY = 0x050,
    VIRTIO_REG_INTERRUPT_STATUS = 0x060,
    VIRTIO_REG_INTERRUPT_ACK = 0x064,
    VIRTIO_REG_STATUS = 0x070,
    VIRTIO_REG_QUEUE_DESC_LOW = 0x080,
    VIRTIO_REG_QUEUE_DESC_HIGH = 0x084,
    VIRTIO_REG_QUEUE_AVAIL_LOW = 0x090,
    VIRTIO_REG_QUEUE_AVAIL_HIGH = 0x094,
    VIRTIO_REG_QUEUE_USED_LOW = 0x0a0,
    VIRTIO_REG_QUEUE_USED_HIGH = 0x0a4,
    VIRTIO_REG_CONFIG_GENERATION = 0x0fc,
    VIRTIO_REG_CONFIG = 0x100,
    VIRTIO_CONFIG_SIZE = 0x10
};

enum
{
    VIRTIO_STATUS_WRITABLE = VIRTIO_ACKNOWLEDGE | VIRTIO_DRIVER | VIRTIO_DRIVER_OK |
                             VIRTIO_FEATURES_OK | VIRTIO_FAILED,
    VIRTIO_INT_QUEUE = 1u,
    VIRTIO_INT_CONFIG = 2u,
    VIRTIO_INT_ALL = VIRTIO_INT_QUEUE | VIRTIO_INT_CONFIG,
    VIRTIO_AVAIL_F_NO_INTERRUPT = 1u,
    VIRTIO_DESC_SIZE = 16u,
    VIRTIO_AVAIL_HEADER_SIZE = 4u,
    VIRTIO_AVAIL_ENTRY_SIZE = 2u,
    VIRTIO_USED_HEADER_SIZE = 4u,
    VIRTIO_USED_ENTRY_SIZE = 8u,
    VIRTIO_USED_ID_SIZE = 4u
};

static inline uint64_t get_le(const uint8_t *bytes, unsigned width)
{
    uint64_t value = 0;
    for (unsigned i = 0; i < width; ++i)
        value |= (uint64_t)bytes[i] << (8 * i);
    return value;
}

static inline void put_le(uint8_t *bytes, unsigned width, uint64_t value)
{
    for (unsigned i = 0; i < width; ++i)
        bytes[i] = (uint8_t)(value >> (8 * i));
}

/* Block-queue state used by the transport register layer. */
void virtio_broken_queue(SimVirtio *device);
int virtio_queue_valid(SimVirtio *device);
void virtio_notify(SimVirtio *device);

#endif
