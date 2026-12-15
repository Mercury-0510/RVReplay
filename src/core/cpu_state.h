#ifndef RISCVSIM_CPU_STATE_H
#define RISCVSIM_CPU_STATE_H

#include "xlen.h"
#include <stdbool.h>

typedef struct RISCVSIMCPUState
{
    uint64_t clock;
    uint64_t regs[32];
    uint64_t reservation_addr;
    unsigned reservation_width;
    bool reservation_valid;
    bool trapped;
    uint64_t trap_cause, trap_pc, trap_value;

    uint64_t csr[4096]; /* CSR 地址为 12 位，寄存器值为 XLEN 位。 */
    uint32_t priv;
    uint64_t instret;
    uint64_t time; /* Device time, sampled before each cycle; independent of cycle CSR. */
    uint64_t interrupt_lines; /* Hardware pending bits, separate from writable mip state. */
#if RISCV_XLEN == 64
    uint64_t tlb_generation;
#endif
} RISCVSIMCPUState;

#endif
