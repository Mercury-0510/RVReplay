#ifndef SIM_MEMORY_H
#define SIM_MEMORY_H
#include "../core/core.h"
#include "timer.h"
#include "uart.h"
#include "plic.h"
#include "virtio.h"

typedef struct SimMemory {
    uint64_t base;
    size_t size;
    uint8_t *ram;
    uint64_t reads, writes, device_reads, device_writes;
    SimUart uart;
    SimTimer timer;
    SimPlic plic;
    SimVirtio disk;
} SimMemory;

int sim_memory_init(SimMemory *m, uint64_t base, size_t size);
void sim_memory_end(SimMemory *m);
SimBus sim_memory_bus(SimMemory *m);
#endif
