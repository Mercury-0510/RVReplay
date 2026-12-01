#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64

#include "virtio.h"
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>

enum { DESC_NEXT = 1, DESC_WRITE = 2, BLK_IN = 0, BLK_OUT = 1, BLK_FLUSH = 4 };
enum { BLK_OK = 0, BLK_IOERR = 1, BLK_UNSUPP = 2 };

typedef struct Descriptor
{
    uint64_t address;
    uint32_t length;
    uint16_t flags, next;
} Descriptor;

static uint64_t get_le(const uint8_t *bytes, unsigned width)
{
    uint64_t value = 0;
    for (unsigned i = 0; i < width; ++i)
        value |= (uint64_t)bytes[i] << (8 * i);
    return value;
}

static void put_le(uint8_t *bytes, unsigned width, uint64_t value)
{
    for (unsigned i = 0; i < width; ++i)
        bytes[i] = (uint8_t)(value >> (8 * i));
}

static uint8_t *dma(SimVirtio *device, uint64_t address, size_t length)
{
    if (!device->ram || address < device->ram_base ||
        address - device->ram_base > device->ram_size ||
        length > device->ram_size - (address - device->ram_base))
        return NULL;
    return device->ram + (address - device->ram_base);
}

static void dma_written(SimVirtio *device)
{
    device->dma_writes++;
    if (device->dma_written)
        device->dma_written(device->dma_opaque);
}

static uint64_t offered_features(const SimVirtio *device)
{
    return VIRTIO_F_VERSION_1 | VIRTIO_BLK_F_SIZE_MAX | VIRTIO_BLK_F_SEG_MAX |
           VIRTIO_BLK_F_FLUSH | (device->readonly ? VIRTIO_BLK_F_RO : 0);
}

void sim_virtio_init(SimVirtio *device, uint8_t *ram, uint64_t base, size_t size)
{
    *device = (SimVirtio){.ram = ram, .ram_base = base, .ram_size = size};
}

int sim_virtio_open(SimVirtio *device, const char *path, int readonly)
{
    if (device->image)
        return -1;
    int fd = open(path, (readonly ? O_RDONLY : O_RDWR) | O_NONBLOCK);
    if (fd < 0)
        return -1;
    struct stat info;
    if (fstat(fd, &info) || !S_ISREG(info.st_mode) || info.st_size <= 0 ||
        info.st_size % 512)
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
    device->sectors = (uint64_t)info.st_size / 512;
    device->readonly = readonly != 0;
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
        device->failed = 1;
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
    if (offset >= 0x100 && offset < 0x110)
        return (width == 1 || width == 2 || width == 4 || width == 8) &&
               !(address & (width - 1)) && width <= 0x110 - offset ? 0 : -1;
    if (width != 4 || (address & 3))
        return -1;
    switch (offset)
    {
    case 0x000: case 0x004: case 0x008: case 0x00c:
    case 0x010: case 0x014: case 0x020: case 0x024:
    case 0x030: case 0x034: case 0x038: case 0x044:
    case 0x050: case 0x060: case 0x064: case 0x070:
    case 0x080: case 0x084: case 0x090: case 0x094:
    case 0x0a0: case 0x0a4: case 0x0fc:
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
    if (offset >= 0x100)
    {
        uint8_t config[16] = {0};
        put_le(config, 8, device->sectors);
        put_le(config + 8, 4, VIRTIO_SEGMENT_MAX);
        put_le(config + 12, 4, VIRTIO_QUEUE_MAX - 2);
        *value = get_le(config + offset - 0x100, width);
        return 0;
    }
    switch (offset)
    {
    case 0x000: *value = 0x74726976; break;
    case 0x004: *value = 2; break;
    case 0x008: *value = device->image ? 2 : 0; break;
    case 0x00c: *value = 0x554d4551; break; /* Matches fixed xv6's QEMU vendor check. */
    case 0x010:
        if (device->image && s->device_features_sel < 2)
            *value = (uint32_t)(offered_features(device) >> (32 * s->device_features_sel));
        break;
    case 0x034: *value = device->image && !s->queue_sel ? VIRTIO_QUEUE_MAX : 0; break;
    case 0x044: *value = !s->queue_sel ? s->queue_ready : 0; break;
    case 0x060: *value = s->interrupt_status; break;
    case 0x070: *value = s->status; break;
    default: break; /* Write-only registers and fixed ConfigGeneration read zero. */
    }
    return 0;
}

static void broken_queue(SimVirtio *device)
{
    device->state.status |= VIRTIO_NEEDS_RESET;
    device->state.interrupt_status |= 2;
    device->errors++;
}

static int queue_valid(SimVirtio *device)
{
    const SimVirtioState *s = &device->state;
    unsigned n = s->queue_num;
    return n && n <= VIRTIO_QUEUE_MAX && !(n & (n - 1)) &&
           !(s->desc & 15) && !(s->avail & 1) && !(s->used & 3) &&
           dma(device, s->desc, 16 * n) && dma(device, s->avail, 4 + 2 * n) &&
           dma(device, s->used, 4 + 8 * n);
}

static int descriptor_chain(SimVirtio *device, unsigned head, Descriptor *chain, unsigned *count)
{
    unsigned seen = 0;
    *count = 0;
    for (unsigned id = head;;)
    {
        if (id >= device->state.queue_num || (seen & (1u << id)))
            return -1;
        seen |= 1u << id;
        const uint8_t *raw = dma(device, device->state.desc + 16 * id, 16);
        Descriptor d = {get_le(raw, 8), (uint32_t)get_le(raw + 8, 4),
                        (uint16_t)get_le(raw + 12, 2), (uint16_t)get_le(raw + 14, 2)};
        if ((d.flags & ~(DESC_NEXT | DESC_WRITE)) || !dma(device, d.address, d.length))
            return -1;
        chain[(*count)++] = d; /* Snapshot before any DMA can overwrite descriptors. */
        if (!(d.flags & DESC_NEXT))
            return 0;
        id = d.next;
    }
}

/* Validate metadata and DMA ranges before payload or disk data changes. */
static int request(SimVirtio *device, unsigned head, uint32_t *written)
{
    Descriptor chain[VIRTIO_QUEUE_MAX];
    unsigned count;
    if (descriptor_chain(device, head, chain, &count) || count < 2)
        return -1;
    Descriptor *header = &chain[0], *tail = &chain[count - 1];
    if (header->flags & DESC_WRITE || header->length != 16 ||
        !(tail->flags & DESC_WRITE) || tail->length != 1)
        return -1;
    uint8_t *h = dma(device, header->address, 16);
    uint32_t type = (uint32_t)get_le(h, 4);
    uint64_t sector = get_le(h + 8, 8);
    uint8_t status = BLK_OK;
    size_t total = 0;
    for (unsigned i = 1; i + 1 < count; ++i)
    {
        if (chain[i].length > VIRTIO_SEGMENT_MAX ||
            ((chain[i].flags & DESC_WRITE) != 0) != (type == BLK_IN))
            status = BLK_IOERR;
        total += chain[i].length;
    }
    if (type != BLK_IN && type != BLK_OUT && type != BLK_FLUSH)
        status = BLK_UNSUPP;
    else if (type == BLK_FLUSH)
    {
        if (!(device->state.features & VIRTIO_BLK_F_FLUSH))
            status = BLK_UNSUPP;
        else if (count != 2)
            status = BLK_IOERR;
    }
    else if ((total & 511) || sector > device->sectors ||
             total / 512 > device->sectors - sector || (type == BLK_OUT && device->readonly))
        status = BLK_IOERR;
    uint8_t *buffer = NULL;
    if (status == BLK_OK && total)
    {
        buffer = malloc(total);
        if (!buffer)
            status = BLK_IOERR;
    }
    if (status == BLK_OK && type == BLK_OUT)
    {
        size_t offset = 0;
        for (unsigned i = 1; i + 1 < count; ++i)
        {
            if (chain[i].length)
                memcpy(buffer + offset, dma(device, chain[i].address, chain[i].length),
                       chain[i].length);
            offset += chain[i].length;
        }
    }
    if (status == BLK_OK)
    {
        clearerr(device->image);
        int failed = 0;
        if (type == BLK_FLUSH)
            failed = fflush(device->image) || (!device->readonly && fsync(fileno(device->image)));
        else
        {
            failed = fseeko(device->image, (off_t)(sector * 512), SEEK_SET) != 0;
            if (!failed && total)
                failed = type == BLK_IN ? fread(buffer, 1, total, device->image) != total :
                                         fwrite(buffer, 1, total, device->image) != total;
            if (!failed && type == BLK_OUT)
                failed = fflush(device->image) != 0;
        }
        if (failed)
        {
            device->failed = 1;
            status = BLK_IOERR;
        }
    }
    *written = 1;
    dma_written(device);
    if (status == BLK_OK && type == BLK_IN)
    {
        size_t offset = 0;
        for (unsigned i = 1; i + 1 < count; ++i)
        {
            if (chain[i].length)
                memcpy(dma(device, chain[i].address, chain[i].length), buffer + offset,
                       chain[i].length);
            offset += chain[i].length;
        }
        *written += (uint32_t)total;
        device->reads++;
    }
    else if (status == BLK_OK && type == BLK_OUT)
        device->writes++;
    if (status != BLK_OK)
        device->errors++;
    *dma(device, tail->address, 1) = status;
    free(buffer);
    return 0;
}

static void notify(SimVirtio *device)
{
    SimVirtioState *s = &device->state;
    if (!s->queue_ready || (s->status & (VIRTIO_DRIVER_OK | VIRTIO_FEATURES_OK |
                                      VIRTIO_NEEDS_RESET | VIRTIO_FAILED)) !=
                           (VIRTIO_DRIVER_OK | VIRTIO_FEATURES_OK))
        return;
    uint8_t *avail = dma(device, s->avail, 4 + 2 * s->queue_num);
    uint16_t idx = (uint16_t)get_le(avail + 2, 2);
    uint16_t count = (uint16_t)(idx - s->last_avail);
    if (count > s->queue_num)
    {
        broken_queue(device);
        return;
    }
    unsigned flags = (unsigned)get_le(avail, 2);
    unsigned heads[VIRTIO_QUEUE_MAX];
    for (unsigned i = 0; i < count; ++i)
        heads[i] = (unsigned)get_le(avail + 4 + 2 * ((s->last_avail + i) % s->queue_num), 2);
    for (unsigned i = 0; i < count; ++i)
    {
        uint32_t written;
        if (request(device, heads[i], &written))
        {
            broken_queue(device);
            return;
        }
        uint8_t *used = dma(device, s->used, 4 + 8 * s->queue_num);
        put_le(used + 4 + 8 * (s->used_idx % s->queue_num), 4, heads[i]);
        put_le(used + 8 + 8 * (s->used_idx % s->queue_num), 4, written);
        s->used_idx++;
        s->last_avail++;
        put_le(used + 2, 2, s->used_idx); /* Publish after data, status and used element. */
        if (!(flags & 1))
            s->interrupt_status |= 1;
    }
}

static void write_status(SimVirtio *device, uint32_t value)
{
    SimVirtioState *s = &device->state;
    if (!value)
    {
        *s = (SimVirtioState){0};
        return;
    }
    value &= 0x8f; /* NEEDS_RESET is device-owned. */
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
    case 0x014: s->device_features_sel = v; break;
    case 0x024: s->driver_features_sel = v; break;
    case 0x020:
        if (!(s->status & VIRTIO_FEATURES_OK) && s->driver_features_sel < 2)
        {
            unsigned shift = 32 * s->driver_features_sel;
            s->features = (s->features & ~(UINT64_C(0xffffffff) << shift)) | ((uint64_t)v << shift);
        }
        break;
    case 0x030: s->queue_sel = v; break;
    case 0x038: if (!s->queue_sel && !s->queue_ready) s->queue_num = v; break;
    case 0x044:
        if (!s->queue_sel && v == 1 && !s->queue_ready)
        {
            if ((s->status & VIRTIO_FEATURES_OK) && queue_valid(device))
                s->queue_ready = 1;
            else
                broken_queue(device);
        }
        break;
    case 0x050: if (!v) notify(device); break;
    case 0x064: s->interrupt_status &= ~(v & 3u); break;
    case 0x070: write_status(device, v); break;
    case 0x080: case 0x084: case 0x090: case 0x094: case 0x0a0: case 0x0a4:
        if (!s->queue_sel && !s->queue_ready)
        {
            uint64_t *reg = offset < 0x090 ? &s->desc : offset < 0x0a0 ? &s->avail : &s->used;
            unsigned shift = (offset & 4) ? 32 : 0;
            *reg = (*reg & ~(UINT64_C(0xffffffff) << shift)) | ((uint64_t)v << shift);
        }
        break;
    default: break; /* Read-only/configuration fields ignore writes. */
    }
    return 0;
}
