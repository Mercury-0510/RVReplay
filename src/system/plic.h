#ifndef SIM_PLIC_H
#define SIM_PLIC_H

#include <stdint.h>

/* Single hart, QEMU virt layout: context 0=M, context 1=S. Source 0 is reserved. */
#define SIM_PLIC_BASE UINT32_C(0x0c000000)
#define SIM_PLIC_SIZE UINT32_C(0x00400000)
#define SIM_PLIC_SOURCES 32u
#define SIM_PLIC_CONTEXTS 2u
#define SIM_PLIC_VIRTIO_IRQ 1u
#define SIM_PLIC_UART_IRQ 10u
#define SIM_PLIC_ENABLE(c) (SIM_PLIC_BASE + 0x2000u + (c) * 0x80u)
#define SIM_PLIC_THRESHOLD(c) (SIM_PLIC_BASE + 0x200000u + (c) * 0x1000u)
#define SIM_PLIC_CLAIM(c) (SIM_PLIC_THRESHOLD(c) + 4u)

typedef struct SimPlic
{
    uint32_t priority[SIM_PLIC_SOURCES];
    uint32_t enable[SIM_PLIC_CONTEXTS], threshold[SIM_PLIC_CONTEXTS];
    uint32_t level, pending, active; /* active: gateway busy, pending or claimed. */
} SimPlic;

void sim_plic_init(SimPlic *plic);
/* Level-sensitive gateway: one outstanding request per source until completion. */
void sim_plic_set_level(SimPlic *plic, unsigned source, int level);
int sim_plic_pending(const SimPlic *plic, unsigned context);
/* Only implemented, aligned 32-bit registers support read/write; probe is pure. */
int sim_plic_probe(uint64_t addr, unsigned width, int access);
int sim_plic_read(SimPlic *plic, uint64_t addr, uint64_t *value);
int sim_plic_write(SimPlic *plic, uint64_t addr, uint64_t value);

#endif
