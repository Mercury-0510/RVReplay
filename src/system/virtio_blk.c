#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64

#include "virtio_internal.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { DESC_NEXT = 1, DESC_WRITE = 2, BLK_IN = 0, BLK_OUT = 1, BLK_FLUSH = 4 };
enum { BLK_OK = 0, BLK_IOERR = 1, BLK_UNSUPP = 2 };

typedef struct Descriptor
{
    uint64_t address;
    uint32_t length;
    uint16_t flags, next;
} Descriptor;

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

void virtio_broken_queue(SimVirtio *device)
{
    device->state.status |= VIRTIO_NEEDS_RESET;
    device->state.interrupt_status |= VIRTIO_INT_CONFIG;
    device->errors++;
}

int virtio_queue_valid(SimVirtio *device)
{
    const SimVirtioState *s = &device->state;
    unsigned n = s->queue_num;
    return n && n <= VIRTIO_QUEUE_MAX && !(n & (n - 1)) &&
           !(s->desc & 15) && !(s->avail & 1) && !(s->used & 3) &&
           dma(device, s->desc, VIRTIO_DESC_SIZE * n) &&
           dma(device, s->avail, VIRTIO_AVAIL_HEADER_SIZE + VIRTIO_AVAIL_ENTRY_SIZE * n) &&
           dma(device, s->used, VIRTIO_USED_HEADER_SIZE + VIRTIO_USED_ENTRY_SIZE * n);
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
        const uint8_t *raw = dma(device, device->state.desc + VIRTIO_DESC_SIZE * id,
                                 VIRTIO_DESC_SIZE);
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

static void copy_chain(SimVirtio *device, const Descriptor *chain, unsigned count,
                       uint8_t *buffer, bool to_guest)
{
    size_t offset = 0;
    for (unsigned i = 1; i + 1 < count; ++i)
    {
        if (!chain[i].length) continue;
        uint8_t *guest = dma(device, chain[i].address, chain[i].length);
        if (to_guest)
            memcpy(guest, buffer + offset, chain[i].length);
        else
            memcpy(buffer + offset, guest, chain[i].length);
        offset += chain[i].length;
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
    else if ((total & VIRTIO_SECTOR_MASK) || sector > device->sectors ||
             total / VIRTIO_SECTOR_SIZE > device->sectors - sector ||
             (type == BLK_OUT && device->readonly))
        status = BLK_IOERR;
    uint8_t *buffer = NULL;
    if (status == BLK_OK && total)
    {
        buffer = malloc(total);
        if (!buffer)
            status = BLK_IOERR;
    }
    if (status == BLK_OK && type == BLK_OUT)
        copy_chain(device, chain, count, buffer, false);
    if (status == BLK_OK)
    {
        clearerr(device->image);
        bool failed = false;
        if (type == BLK_FLUSH)
            failed = fflush(device->image) || (!device->readonly && fsync(fileno(device->image)));
        else
        {
            failed = fseeko(device->image, (off_t)(sector * VIRTIO_SECTOR_SIZE), SEEK_SET) != 0;
            if (!failed && total)
                failed = type == BLK_IN ? fread(buffer, 1, total, device->image) != total :
                                         fwrite(buffer, 1, total, device->image) != total;
            if (!failed && type == BLK_OUT)
                failed = fflush(device->image) != 0;
        }
        if (failed)
        {
            device->failed = true;
            status = BLK_IOERR;
        }
    }
    *written = 1;
    dma_written(device);
    if (status == BLK_OK && type == BLK_IN)
    {
        copy_chain(device, chain, count, buffer, true);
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

void virtio_notify(SimVirtio *device)
{
    SimVirtioState *s = &device->state;
    if (!s->queue_ready || (s->status & (VIRTIO_DRIVER_OK | VIRTIO_FEATURES_OK |
                                      VIRTIO_NEEDS_RESET | VIRTIO_FAILED)) !=
                           (VIRTIO_DRIVER_OK | VIRTIO_FEATURES_OK))
        return;
    uint8_t *avail = dma(device, s->avail,
                         VIRTIO_AVAIL_HEADER_SIZE + VIRTIO_AVAIL_ENTRY_SIZE * s->queue_num);
    uint16_t idx = (uint16_t)get_le(avail + 2, 2);
    uint16_t count = (uint16_t)(idx - s->last_avail);
    if (count > s->queue_num)
    {
        virtio_broken_queue(device);
        return;
    }
    unsigned flags = (unsigned)get_le(avail, 2);
    unsigned heads[VIRTIO_QUEUE_MAX];
    for (unsigned i = 0; i < count; ++i)
        heads[i] = (unsigned)get_le(
            avail + VIRTIO_AVAIL_HEADER_SIZE +
                VIRTIO_AVAIL_ENTRY_SIZE * ((s->last_avail + i) % s->queue_num), 2);
    for (unsigned i = 0; i < count; ++i)
    {
        uint32_t written;
        if (request(device, heads[i], &written))
        {
            virtio_broken_queue(device);
            return;
        }
        const unsigned entry = s->used_idx % s->queue_num;
        uint8_t *used = dma(device, s->used,
                            VIRTIO_USED_HEADER_SIZE + VIRTIO_USED_ENTRY_SIZE * s->queue_num);
        uint8_t *element = used + VIRTIO_USED_HEADER_SIZE + VIRTIO_USED_ENTRY_SIZE * entry;
        put_le(element, VIRTIO_USED_ID_SIZE, heads[i]);
        put_le(element + VIRTIO_USED_ID_SIZE, VIRTIO_USED_ID_SIZE, written);
        s->used_idx++;
        s->last_avail++;
        put_le(used + 2, 2, s->used_idx); /* Publish after data, status and used element. */
        if (!(flags & VIRTIO_AVAIL_F_NO_INTERRUPT))
            s->interrupt_status |= VIRTIO_INT_QUEUE;
    }
}
