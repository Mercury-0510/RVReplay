#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64

#include "virtio_internal.h"
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>

static uint64_t offered_features(const SimVirtio *device)
{
    return VIRTIO_F_VERSION_1 | VIRTIO_BLK_F_SIZE_MAX | VIRTIO_BLK_F_SEG_MAX |
           VIRTIO_BLK_F_FLUSH | (device->readonly ? VIRTIO_BLK_F_RO : 0);
}

void sim_virtio_init(SimVirtio *device, uint8_t *ram, uint64_t base, size_t size)
{
    *device = (SimVirtio){.ram = ram, .ram_base = base, .ram_size = size};
}

int sim_virtio_open(SimVirtio *device, const char *path, bool readonly)
{
    if (device->image)
        return -1;
    int fd = open(path, (readonly ? O_RDONLY : O_RDWR) | O_NONBLOCK);
    if (fd < 0)
        return -1;
    struct stat info;
    if (fstat(fd, &info) || !S_ISREG(info.st_mode) || info.st_size <= 0 ||
        info.st_size % VIRTIO_SECTOR_SIZE)
    {
        close(fd);
        return -1;
    }
    FILE *image = fdopen(fd, readonly ? "rb" : "r+b");
    if (!image)
    {
        close(fd);
        return -1;
    }
    device->image = image;
    device->sectors = (uint64_t)info.st_size / VIRTIO_SECTOR_SIZE;
    device->readonly = readonly;
    device->state = (SimVirtioState){0};
    return 0;
}

int sim_virtio_close(SimVirtio *device)
{
    int result = device->image ? fclose(device->image) : 0;
    device->image = NULL;
    device->sectors = 0;
    device->state = (SimVirtioState){0};
    if (result)
        device->failed = true;
    return result ? -1 : 0;
}

int sim_virtio_irq(const SimVirtio *device)
{
    return device->state.interrupt_status != 0;
}

int sim_virtio_probe(uint64_t address, unsigned width, int access)
{
    if ((access != 0 && access != 1) || address < SIM_VIRTIO_BASE)
        return -1;
    uint64_t offset = address - SIM_VIRTIO_BASE;
    if (offset >= VIRTIO_REG_CONFIG && offset < VIRTIO_REG_CONFIG + VIRTIO_CONFIG_SIZE)
        return (width == 1 || width == 2 || width == 4 || width == 8) &&
               !(address & (width - 1)) &&
               width <= VIRTIO_REG_CONFIG + VIRTIO_CONFIG_SIZE - offset ? 0 : -1;
    if (width != 4 || (address & 3))
        return -1;
    switch (offset)
    {
    case VIRTIO_REG_MAGIC: case VIRTIO_REG_VERSION: case VIRTIO_REG_DEVICE_ID:
    case VIRTIO_REG_VENDOR_ID: case VIRTIO_REG_DEVICE_FEATURES:
    case VIRTIO_REG_DEVICE_FEATURES_SEL: case VIRTIO_REG_DRIVER_FEATURES:
    case VIRTIO_REG_DRIVER_FEATURES_SEL: case VIRTIO_REG_QUEUE_SEL:
    case VIRTIO_REG_QUEUE_NUM_MAX: case VIRTIO_REG_QUEUE_NUM:
    case VIRTIO_REG_QUEUE_READY: case VIRTIO_REG_QUEUE_NOTIFY:
    case VIRTIO_REG_INTERRUPT_STATUS: case VIRTIO_REG_INTERRUPT_ACK:
    case VIRTIO_REG_STATUS: case VIRTIO_REG_QUEUE_DESC_LOW:
    case VIRTIO_REG_QUEUE_DESC_HIGH: case VIRTIO_REG_QUEUE_AVAIL_LOW:
    case VIRTIO_REG_QUEUE_AVAIL_HIGH: case VIRTIO_REG_QUEUE_USED_LOW:
    case VIRTIO_REG_QUEUE_USED_HIGH: case VIRTIO_REG_CONFIG_GENERATION:
        return 0;
    default:
        return -1;
    }
}

int sim_virtio_read(const SimVirtio *device, uint64_t address, unsigned width, uint64_t *value)
{
    if (sim_virtio_probe(address, width, 0))
        return -1;
    const SimVirtioState *s = &device->state;
    uint64_t offset = address - SIM_VIRTIO_BASE;
    *value = 0;
    if (offset >= VIRTIO_REG_CONFIG)
    {
        uint8_t config[VIRTIO_CONFIG_SIZE] = {0};
        put_le(config, 8, device->sectors);
        put_le(config + 8, 4, VIRTIO_SEGMENT_MAX);
        put_le(config + 12, 4, VIRTIO_BLK_QUEUES);
        *value = get_le(config + (offset - VIRTIO_REG_CONFIG), width);
        return 0;
    }
    switch (offset)
    {
    case VIRTIO_REG_MAGIC: *value = 0x74726976; break;
    case VIRTIO_REG_VERSION: *value = 2; break;
    case VIRTIO_REG_DEVICE_ID: *value = device->image ? 2 : 0; break;
    case VIRTIO_REG_VENDOR_ID: *value = 0x554d4551; break; /* Matches fixed xv6's QEMU vendor check. */
    case VIRTIO_REG_DEVICE_FEATURES:
        if (device->image && s->device_features_sel < 2)
            *value = (uint32_t)(offered_features(device) >> (32 * s->device_features_sel));
        break;
    case VIRTIO_REG_QUEUE_NUM_MAX:
        *value = device->image && !s->queue_sel ? VIRTIO_QUEUE_MAX : 0;
        break;
    case VIRTIO_REG_QUEUE_READY: *value = !s->queue_sel ? s->queue_ready : 0; break;
    case VIRTIO_REG_INTERRUPT_STATUS: *value = s->interrupt_status; break;
    case VIRTIO_REG_STATUS: *value = s->status; break;
    default: break; /* Write-only registers and fixed ConfigGeneration read zero. */
    }
    return 0;
}

static void write_status(SimVirtio *device, uint32_t value)
{
    SimVirtioState *s = &device->state;
    if (!value)
    {
        *s = (SimVirtioState){0};
        return;
    }
    value &= VIRTIO_STATUS_WRITABLE; /* NEEDS_RESET is device-owned. */
    value |= s->status;
    if ((value & VIRTIO_FEATURES_OK) && !(s->status & VIRTIO_FEATURES_OK) &&
        (!(value & VIRTIO_DRIVER) || !(value & VIRTIO_ACKNOWLEDGE) ||
         !(s->features & VIRTIO_F_VERSION_1) || (s->features & ~offered_features(device))))
        value &= ~(VIRTIO_FEATURES_OK | VIRTIO_DRIVER_OK);
    if ((value & VIRTIO_DRIVER_OK) && (!(value & VIRTIO_FEATURES_OK) || !s->queue_ready))
        value &= ~VIRTIO_DRIVER_OK;
    s->status = value;
}

int sim_virtio_write(SimVirtio *device, uint64_t address, unsigned width, uint64_t value)
{
    if (sim_virtio_probe(address, width, 1))
        return -1;
    if (!device->image)
        return 0;
    SimVirtioState *s = &device->state;
    uint64_t offset = address - SIM_VIRTIO_BASE;
    uint32_t v = (uint32_t)value;
    switch (offset)
    {
    case VIRTIO_REG_DEVICE_FEATURES_SEL: s->device_features_sel = v; break;
    case VIRTIO_REG_DRIVER_FEATURES_SEL: s->driver_features_sel = v; break;
    case VIRTIO_REG_DRIVER_FEATURES:
        if (!(s->status & VIRTIO_FEATURES_OK) && s->driver_features_sel < 2)
        {
            unsigned shift = 32 * s->driver_features_sel;
            s->features = (s->features & ~(UINT64_C(0xffffffff) << shift)) | ((uint64_t)v << shift);
        }
        break;
    case VIRTIO_REG_QUEUE_SEL: s->queue_sel = v; break;
    case VIRTIO_REG_QUEUE_NUM:
        if (!s->queue_sel && !s->queue_ready) s->queue_num = v;
        break;
    case VIRTIO_REG_QUEUE_READY:
        if (!s->queue_sel && v == 1 && !s->queue_ready)
        {
            if ((s->status & VIRTIO_FEATURES_OK) && virtio_queue_valid(device))
                s->queue_ready = 1;
            else
                virtio_broken_queue(device);
        }
        break;
    case VIRTIO_REG_QUEUE_NOTIFY:
        if (!v) virtio_notify(device);
        break;
    case VIRTIO_REG_INTERRUPT_ACK: s->interrupt_status &= ~(v & VIRTIO_INT_ALL); break;
    case VIRTIO_REG_STATUS: write_status(device, v); break;
    case VIRTIO_REG_QUEUE_DESC_LOW: case VIRTIO_REG_QUEUE_DESC_HIGH:
    case VIRTIO_REG_QUEUE_AVAIL_LOW: case VIRTIO_REG_QUEUE_AVAIL_HIGH:
    case VIRTIO_REG_QUEUE_USED_LOW: case VIRTIO_REG_QUEUE_USED_HIGH:
        if (!s->queue_sel && !s->queue_ready)
        {
            uint64_t *reg = offset < VIRTIO_REG_QUEUE_AVAIL_LOW ? &s->desc :
                            offset < VIRTIO_REG_QUEUE_USED_LOW ? &s->avail : &s->used;
            unsigned shift = (offset & 4) ? 32 : 0;
            *reg = (*reg & ~(UINT64_C(0xffffffff) << shift)) | ((uint64_t)v << shift);
        }
        break;
    default: break; /* Read-only/configuration fields ignore writes. */
    }
    return 0;
}
