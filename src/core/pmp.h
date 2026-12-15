#ifndef RISCVSIM_PMP_H
#define RISCVSIM_PMP_H

#include "xlen.h"
#include <stdint.h>

struct RISCVSIMCPUState;

/* PMP CSR addresses. */
#define CSR_PMPCFG0    0x3a0u
#define CSR_PMPCFG1    0x3a1u
#define CSR_PMPCFG2    0x3a2u
#define CSR_PMPCFG3    0x3a3u
#define CSR_PMPADDR0   0x3b0u
#define CSR_PMPADDR15  0x3bfu
#define PMPADDR_MASK (RV_MASK >> 2)
#define PMP_ENTRY_COUNT 16u
#define PMP_ENTRIES_PER_CFG 8u
#define PMP_CFG_BYTE_MASK 0xffu
#define PMP_CFG_WRITABLE_MASK 0x1fu

/* PMP configuration byte: permission bits and address-matching mode. */
#define PMP_R (1u << 0)
#define PMP_W (1u << 1)
#define PMP_X (1u << 2)
#define PMP_A_SHIFT 3u
#define PMP_A_MASK (3u << PMP_A_SHIFT)
#define PMP_A_OFF 0u
#define PMP_A_TOR (1u << PMP_A_SHIFT)
#define PMP_A_NA4 (2u << PMP_A_SHIFT)
#define PMP_A_NAPOT (3u << PMP_A_SHIFT)

enum
{
    PMP_ACCESS_FETCH = PMP_X,
    PMP_ACCESS_LOAD = PMP_R,
    PMP_ACCESS_STORE = PMP_W,
    PMP_ACCESS_AMO = PMP_R | PMP_W
};

/* PMP check: need is a combination of PMP_R / PMP_W / PMP_X. M mode is unrestricted.
 * Returns 1 when allowed, 0 when denied (S/U with no match or insufficient permission). */
int pmp_ok(const struct RISCVSIMCPUState *cpu, uint64_t addr, unsigned width,
           unsigned need);
int pmp_ok_for_priv(const struct RISCVSIMCPUState *cpu, uint64_t addr, unsigned width,
                    unsigned need, unsigned priv);

#endif
