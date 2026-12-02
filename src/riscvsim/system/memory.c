#include "memory.h"
#include <stdlib.h>
#include <string.h>

typedef enum MemoryRegion
{
    REGION_NONE,
    REGION_UART,
    REGION_TIMER,
    REGION_PLIC,
    REGION_VIRTIO
} MemoryRegion;

static int contains(uint64_t base, size_t size, uint64_t addr, unsigned width)
{
    return addr >= base && addr - base <= size && width <= size - (addr - base);
}

static MemoryRegion find_mmio(uint64_t addr, unsigned width)
{
    if (contains(SIM_UART_BASE, SIM_UART_SIZE, addr, width))
        return REGION_UART;
    if (contains(SIM_MTIME, 8, addr, width) || contains(SIM_MTIMECMP, 8, addr, width))
        return REGION_TIMER;
    if (contains(SIM_PLIC_BASE, SIM_PLIC_SIZE, addr, width))
        return REGION_PLIC;
    if (contains(SIM_VIRTIO_BASE, SIM_VIRTIO_SIZE, addr, width))
        return REGION_VIRTIO;
    return REGION_NONE;
}

int sim_memory_init(SimMemory *m, uint64_t base, size_t size)
{
    memset(m, 0, sizeof(*m));
    if (!size || (size & 4095) || (base & 4095) ||
        size > UINT64_MAX - base)
        return -1;
    if (base < (uint64_t)SIM_UART_BASE + SIM_UART_SIZE &&
        (uint64_t)base + size > SIM_UART_BASE)
        return -1;
    if (base < (uint64_t)SIM_PLIC_BASE + SIM_PLIC_SIZE && base + size > SIM_PLIC_BASE)
        return -1;
    if (base < (uint64_t)SIM_VIRTIO_BASE + SIM_VIRTIO_SIZE && base + size > SIM_VIRTIO_BASE)
        return -1;
    if ((base < (uint64_t)SIM_MTIME + 8 && (uint64_t)base + size > SIM_MTIME) ||
        (base < (uint64_t)SIM_MTIMECMP + 8 && (uint64_t)base + size > SIM_MTIMECMP))
        return -1;
    m->ram = calloc(1, size);
    if (!m->ram)
        return -1;
    m->base = base;
    m->size = size;
    sim_timer_init(&m->timer, SIM_TIMER_CYCLES_PER_TICK);
    sim_uart_init(&m->uart);
    sim_plic_init(&m->plic);
    sim_virtio_init(&m->disk, m->ram, base, size);
    return 0;
}

void sim_memory_end(SimMemory *m)
{
    sim_virtio_close(&m->disk);
    free(m->ram);
    memset(m, 0, sizeof(*m));
}

static int valid_access(const SimMemory *m, uint64_t addr, unsigned width)
{
    return m->ram && (width == 1 || width == 2 || width == 4 || width == 8) &&
           !(addr & (width - 1));
}

static int probe_mmio(MemoryRegion region, uint64_t addr, unsigned width, int access)
{
    switch (region)
    {
    case REGION_UART:
        return access == 3 ? -1 : sim_uart_probe(addr, width, access);
    case REGION_TIMER:
        return access == 3 ? -1 : sim_timer_probe(addr, width, access);
    case REGION_PLIC:
        return sim_plic_probe(addr, width, access);
    case REGION_VIRTIO:
        return sim_virtio_probe(addr, width, access);
    default:
        return -1;
    }
}

static int probe(void *opaque, uint64_t addr, unsigned width, int access)
{
    const SimMemory *m = opaque;
    if ((unsigned)access > 3 || !valid_access(m, addr, width))
        return -1;
    if (contains(m->base, m->size, addr, width))
        return 0;
    return probe_mmio(find_mmio(addr, width), addr, width, access);
}

static uint64_t read_ram(const uint8_t *ptr, unsigned width)
{
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    /* Constant-size copies compile to native loads without aliasing RAM as integers. */
    switch (width)
    {
    case 8: {
        uint64_t value;
        memcpy(&value, ptr, sizeof(value));
        return value;
    }
    case 4: {
        uint32_t value;
        memcpy(&value, ptr, sizeof(value));
        return value;
    }
    case 2: {
        uint16_t value;
        memcpy(&value, ptr, sizeof(value));
        return value;
    }
    default:
        return *ptr;
    }
#else
    uint64_t value = 0;
    for (unsigned i = 0; i < width; ++i)
        value |= (uint64_t)ptr[i] << (i * 8);
    return value;
#endif
}

static void write_ram(uint8_t *ptr, unsigned width, uint64_t value)
{
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    switch (width)
    {
    case 8:
        memcpy(ptr, &value, sizeof(value));
        break;
    case 4: {
        uint32_t word = (uint32_t)value;
        memcpy(ptr, &word, sizeof(word));
        break;
    }
    case 2: {
        uint16_t half = (uint16_t)value;
        memcpy(ptr, &half, sizeof(half));
        break;
    }
    default:
        *ptr = (uint8_t)value;
        break;
    }
#else
    for (unsigned i = 0; i < width; ++i)
        ptr[i] = (uint8_t)(value >> (i * 8));
#endif
}

static int read_bus(void *opaque, uint64_t addr, unsigned width, uint64_t *value)
{
    SimMemory *m = opaque;
    if (!valid_access(m, addr, width))
        return -1;
    if (contains(m->base, m->size, addr, width))
    {
        m->reads++;
        *value = read_ram(m->ram + (addr - m->base), width);
        return 0;
    }
    MemoryRegion region = find_mmio(addr, width);
    if (probe_mmio(region, addr, width, 0))
        return -1;

    m->reads++;
    switch (region)
    {
    case REGION_VIRTIO:
        m->device_reads++;
        return sim_virtio_read(&m->disk, addr, width, value);
    case REGION_PLIC:
        m->device_reads++;
        return sim_plic_read(&m->plic, addr, value);
    case REGION_TIMER:
        return sim_timer_read(&m->timer, addr, width, value);
    case REGION_UART:
        m->device_reads++;
        return sim_uart_read(&m->uart, addr, value);
    default:
        return -1;
    }
}

static int write_bus(void *opaque, uint64_t addr, unsigned width, uint64_t value)
{
    SimMemory *m = opaque;
    if (!valid_access(m, addr, width))
        return -1;
    if (contains(m->base, m->size, addr, width))
    {
        m->writes++;
        write_ram(m->ram + (addr - m->base), width, value);
        return 0;
    }
    MemoryRegion region = find_mmio(addr, width);
    if (probe_mmio(region, addr, width, 1))
        return -1;

    m->writes++;
    switch (region)
    {
    case REGION_VIRTIO:
        m->device_writes++;
        return sim_virtio_write(&m->disk, addr, width, value);
    case REGION_PLIC:
        m->device_writes++;
        return sim_plic_write(&m->plic, addr, value);
    case REGION_TIMER:
        return sim_timer_write(&m->timer, addr, width, value);
    case REGION_UART:
        m->device_writes++;
        return sim_uart_write(&m->uart, addr, value);
    default:
        return -1;
    }
}

SimBus sim_memory_bus(SimMemory *m)
{
    return (SimBus){m, probe, read_bus, write_bus};
}
